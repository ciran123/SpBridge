#include "src/lua_host.h"

#include <Windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "hde64.h"
#include "src/log.h"

namespace spbridge {
namespace {

using LuaCFunction = int (BACKLANE_CALL *)(void*);
using LuaL_loadbufferxFn = int (BACKLANE_CALL *)(void* L, const char* buff, size_t sz,
                                                 const char* name, const char* mode);
using LuaL_pcallkFn = int (BACKLANE_CALL *)(void* L, int nargs, int nresults, int errfunc,
                                            intptr_t ctx, void* k);
using LuaL_tolstringFn = const char* (BACKLANE_CALL *)(void* L, int idx, size_t* len);
using LuaL_gettopFn = int (BACKLANE_CALL *)(void* L);
using LuaL_settopFn = void (BACKLANE_CALL *)(void* L, int idx);

std::atomic<void*> g_lua_state{nullptr};
std::atomic<unsigned> g_capture_calls{0};
std::atomic<unsigned long long> g_capture_logged{0};
std::atomic<int> g_inject_state{0};
std::atomic<unsigned> g_inject_attempts{0};
std::atomic<unsigned long long> g_last_inject_tick{0};
constexpr int kMaxCaptureHooks = 2;
constexpr size_t kAbsPatchMin = 14;   // FF 25 00 00 00 00 <abs64>
constexpr size_t kAbsSavedMax = 32;

struct CaptureSlot {
    const BacklaneHookServiceV2* hook = nullptr;
    BacklaneGenerationHandleV1 handle{};
    LuaCFunction original = nullptr;

    // Absolute-jump fallback state (when the hook service / MinHook cannot allocate).
    bool absolute = false;
    uintptr_t target = 0;
    uint8_t saved[kAbsSavedMax] = {};
    size_t saved_len = 0;
    void* trampoline = nullptr;
};
CaptureSlot g_slots[kMaxCaptureHooks];
LuaHost* g_active_host = nullptr;

// Depth of Lua API work started by this plugin on the current thread. Calls into the hooked
// base function made by our own injected chunk bypass the lease/capture logic and go straight
// to the original implementation.
thread_local int t_inject_depth = 0;

constexpr unsigned kMaxInjectAttempts = 30;
constexpr unsigned long long kInjectRetryMs = 500;

// Reference prologues from an MSVC x64 /O2 build of Lua 5.4.3 (used as validation signatures).
// lua_gettop: mov rax,[rcx+0x20]; mov rdx,[rcx+0x10]; sub rdx,[rax]; lea rax,[rdx-0x10];
//             sar rax,4; ret
constexpr uint8_t kLuaGetTopSig[] = {0x48, 0x8B, 0x41, 0x20, 0x48, 0x8B, 0x51, 0x10, 0x48, 0x2B,
                                     0x10, 0x48, 0x8D, 0x42, 0xF0, 0x48, 0xC1, 0xF8, 0x04, 0xC3};
// lua_settop: mov [rsp+8],rbx; push rdi; sub rsp,0x20; movsxd rax,edx
constexpr uint8_t kLuaSetTopSig[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57,
                                     0x48, 0x83, 0xEC, 0x20, 0x48, 0x63, 0xC2};
// luaL_loadbufferx: sub rsp,0x48; mov rax,[rsp+0x70]; ...
constexpr uint8_t kLuaLoadBufferxSig[] = {0x48, 0x83, 0xEC, 0x48, 0x48, 0x8B, 0x44, 0x24, 0x70};
// lua_pcallk: mov [rsp+0x18],rsi; push rdi; sub rsp,0x40; xor esi,esi
constexpr uint8_t kLuaPcallkSig[] = {0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                                     0x48, 0x83, 0xEC, 0x40};
// lua_tolstring body (byte-identical in the MSVC x64 build of Lua 5.4.3 used by both the mock
// and the shipping game):
//   mov rbx,r8; mov esi,edx; mov rdi,rcx; call index2value;
//   movzx ecx,byte ptr [rax+8]; and cl,0xf; cmp cl,4; je ...
// The call displacement is masked out. Matching this among luaB_load's callees is robust to
// inlining differences (the shipping build has 14 calls in luaB_load vs 10 in the mock, and the
// old positional heuristic picked a helper that passed a bogus length pointer to lua_tolstring).
constexpr uint8_t kLuaTolstringSig[] = {0x49, 0x8B, 0xD8, 0x8B, 0xF2, 0x48, 0x8B, 0xF9,
                                        0xE8, 0x00, 0x00, 0x00, 0x00, 0x0F, 0xB6, 0x48,
                                        0x08, 0x80, 0xE1, 0x0F, 0x80, 0xF9, 0x04};
constexpr uint8_t kLuaTolstringMask[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                         0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF,
                                         0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Two base-library functions are enough: `type` is called constantly by Lua code (including our
// own chunks) and `pcall` covers protected calls; either one hands us the lua_State*.
const char* const kCaptureCandidates[kMaxCaptureHooks] = {"type", "pcall"};
const char* const kCaptureLabels[kMaxCaptureHooks] = {"sp-lua-capture-type",
                                                      "sp-lua-capture-pcall"};

// Detour for one of the hooked lua_CFunctions (luaB_type / luaB_tostring / luaB_print /
// luaB_pcall). It records the lua_State* on the first call from any of them and then forwards
// to the next hook / original implementation.
int BACKLANE_CALL CaptureDetourImpl(int slot, void* L) {
    const auto& state = g_slots[slot];
    const auto original = state.original;
    if (t_inject_depth > 0) {
        // Re-entered from our own injected chunk: just run the original function.
        return original != nullptr ? original(L) : 0;
    }
    const auto hook = state.hook;
    const bool use_service = hook != nullptr && hook->begin_callback != nullptr &&
                             state.handle.id != 0;
    BacklaneGenerationHandleV1 lease{};
    bool leased = false;
    if (use_service) {
        leased = hook->begin_callback(hook->user, state.handle, &lease).code ==
                 BACKLANE_STATUS_V1_OK;
    }
    g_capture_calls.fetch_add(1, std::memory_order_relaxed);
    if (g_active_host != nullptr && (!use_service || leased)) {
        const std::string label = std::string("luaB_") + kCaptureCandidates[slot];
        g_active_host->OnCapturedCall(L, label.c_str());
    }
    const int result = original != nullptr ? original(L) : 0;
    if (leased) {
        hook->end_callback(hook->user, lease);
    }
    return result;
}

int BACKLANE_CALL CaptureDetour0(void* L) { return CaptureDetourImpl(0, L); }
int BACKLANE_CALL CaptureDetour1(void* L) { return CaptureDetourImpl(1, L); }
void* const kCaptureDetours[kMaxCaptureHooks] = {
    reinterpret_cast<void*>(&CaptureDetour0), reinterpret_cast<void*>(&CaptureDetour1)};

// ---------------------------------------------------------------------------------------------
// Absolute-jump inline hook helpers (used when the hook service cannot allocate a trampoline
// within reach of the target). The trampoline is allocated anywhere and reaches back with an
// absolute indirect jump; relative branches and RIP-relative operands in the copied prologue
// are rewritten so the trampoline does not depend on its own address.
// ---------------------------------------------------------------------------------------------

size_t EmitAbsJump(uint8_t* out, uintptr_t destination) {
    out[0] = 0xFF;
    out[1] = 0x25;
    out[2] = 0x00;
    out[3] = 0x00;
    out[4] = 0x00;
    out[5] = 0x00;
    std::memcpy(out + 6, &destination, sizeof(destination));
    return 14;
}

size_t EmitAbsCall(uint8_t* out, uintptr_t destination) {
    // call qword ptr [rip+2]; jmp +8; dq destination
    // The return address pushed by the call points at the short jump, which skips the
    // embedded 8-byte pointer and resumes at the next relocated instruction.
    out[0] = 0xFF;
    out[1] = 0x15;
    out[2] = 0x02;
    out[3] = 0x00;
    out[4] = 0x00;
    out[5] = 0x00;
    out[6] = 0xEB;
    out[7] = 0x08;
    std::memcpy(out + 8, &destination, sizeof(destination));
    return 16;
}

size_t EmitMovAbs(uint8_t* out, unsigned reg, uint64_t value) {
    out[0] = static_cast<uint8_t>(0x48 | ((reg >> 3) & 1u));
    out[1] = static_cast<uint8_t>(0xB8 + (reg & 7u));
    std::memcpy(out + 2, &value, sizeof(value));
    return 10;
}

bool ReadProcessValue(uintptr_t address, size_t size, uint64_t& out) {
    out = 0;
    if (size != 4 && size != 8) return false;
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &info, sizeof(info)) != sizeof(info)) {
        return false;
    }
    if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
        return false;
    }
    const DWORD protection = info.Protect & 0xFFu;
    const bool readable = protection == PAGE_READONLY || protection == PAGE_READWRITE ||
                          protection == PAGE_WRITECOPY || protection == PAGE_EXECUTE_READ ||
                          protection == PAGE_EXECUTE_READWRITE ||
                          protection == PAGE_EXECUTE_WRITECOPY;
    if (!readable) return false;
    const uintptr_t region_end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    if (address + size > region_end) return false;
    std::memcpy(&out, reinterpret_cast<const void*>(address), size);
    return true;
}

// Copies `length` bytes of whole instructions starting at `source` into `dest`, rewriting
// relative branches and RIP-relative operands. Returns bytes written, or 0 with `error` set.
size_t RelocatePrologue(uintptr_t source, const uint8_t* code, size_t length, uint8_t* dest,
                        size_t capacity, std::string& error) {
    size_t src = 0;
    size_t dst = 0;
    while (src < length) {
        hde64s hs{};
        const unsigned len = hde64_disasm(code + src, &hs);
        if (len == 0 || len > 15 || (hs.flags & F_ERROR) != 0 || src + len > length) {
            error = "instruction decode failed";
            return 0;
        }
        const uint8_t* ins = code + src;
        const uintptr_t addr = source + src;
        if (dst + 32 > capacity) {
            error = "trampoline overflow";
            return 0;
        }
        const uint8_t op = hs.opcode;
        const bool relative = (hs.flags & F_RELATIVE) != 0;
        if (relative) {
            int64_t displacement = 0;
            if (op == 0xE8 && (hs.flags & F_IMM32) != 0) {
                displacement = static_cast<int32_t>(hs.imm.imm32);
                const auto target = static_cast<uintptr_t>(
                    static_cast<int64_t>(addr + len) + displacement);
                dst += EmitAbsCall(dest + dst, target);
            } else if (op == 0xE9 && (hs.flags & F_IMM32) != 0) {
                displacement = static_cast<int32_t>(hs.imm.imm32);
                const auto target = static_cast<uintptr_t>(
                    static_cast<int64_t>(addr + len) + displacement);
                dst += EmitAbsJump(dest + dst, target);
            } else if (op == 0xEB && (hs.flags & F_IMM8) != 0) {
                displacement = static_cast<int8_t>(hs.imm.imm8);
                const auto target = static_cast<uintptr_t>(
                    static_cast<int64_t>(addr + len) + displacement);
                dst += EmitAbsJump(dest + dst, target);
            } else if (op >= 0x70 && op <= 0x7F && (hs.flags & F_IMM8) != 0) {
                displacement = static_cast<int8_t>(hs.imm.imm8);
                const auto target = static_cast<uintptr_t>(
                    static_cast<int64_t>(addr + len) + displacement);
                dest[dst] = static_cast<uint8_t>(op ^ 1u);
                dest[dst + 1] = 0x0E;  // skip the 14-byte absolute jump below
                dst += 2;
                dst += EmitAbsJump(dest + dst, target);
            } else if (op == 0x0F && hs.opcode2 >= 0x80 && hs.opcode2 <= 0x8F &&
                       (hs.flags & F_IMM32) != 0) {
                displacement = static_cast<int32_t>(hs.imm.imm32);
                const auto target = static_cast<uintptr_t>(
                    static_cast<int64_t>(addr + len) + displacement);
                dest[dst] = 0x0F;
                dest[dst + 1] = static_cast<uint8_t>(hs.opcode2 ^ 1u);
                dest[dst + 2] = 0x0E;
                dst += 3;
                dst += EmitAbsJump(dest + dst, target);
            } else {
                error = "unsupported relative branch";
                return 0;
            }
        } else if ((hs.flags & F_MODRM) != 0 && (hs.flags & F_SIB) == 0 &&
                   hs.modrm_mod == 0 && hs.modrm_rm == 5) {
            const auto operand = static_cast<uintptr_t>(
                static_cast<int64_t>(addr + len) + static_cast<int32_t>(hs.disp.disp32));
            const unsigned reg = static_cast<unsigned>(hs.modrm_reg) |
                                 (static_cast<unsigned>(hs.rex_r) << 3);
            if (op == 0x8D && hs.rex_w != 0) {
                dst += EmitMovAbs(dest + dst, reg, operand);
            } else if (op == 0x8B && hs.p_66 == 0 && hs.rex_w != 0) {
                uint64_t value = 0;
                if (!ReadProcessValue(operand, 8, value)) {
                    error = "rip-relative read failed";
                    return 0;
                }
                dst += EmitMovAbs(dest + dst, reg, value);
            } else if (op == 0x8B && hs.p_66 == 0 && hs.rex_w == 0) {
                uint64_t value = 0;
                if (!ReadProcessValue(operand, 4, value)) {
                    error = "rip-relative read failed";
                    return 0;
                }
                dst += EmitMovAbs(dest + dst, reg, value);
            } else {
                error = "unsupported rip-relative instruction";
                return 0;
            }
        } else {
            std::memcpy(dest + dst, ins, len);
            dst += len;
        }
        src += len;
    }
    return dst;
}

struct SuspendedThreads {
    std::vector<HANDLE> handles;
    void Resume() {
        for (HANDLE handle : handles) {
            ResumeThread(handle);
            CloseHandle(handle);
        }
        handles.clear();
    }
    ~SuspendedThreads() { Resume(); }
};

SuspendedThreads SuspendOtherThreads() {
    SuspendedThreads suspended;
    const DWORD process_id = GetCurrentProcessId();
    const DWORD thread_id = GetCurrentThreadId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return suspended;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID != process_id || entry.th32ThreadID == thread_id) continue;
            HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
            if (thread == nullptr) continue;
            if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
                suspended.handles.push_back(thread);
            } else {
                CloseHandle(thread);
            }
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return suspended;
}

const char* const kBaseFuncsTail[] = {
    "dofile", "error", "getmetatable", "ipairs", "loadfile", "load", "next", "pairs",
    "pcall", "print", "warn", "rawequal", "rawlen", "rawget", "rawset", "select",
    "setmetatable", "tonumber", "tostring", "type", "xpcall"};

const char* const kLoadedLibsTail[] = {
    "table", "io", "os", "string", "math", "utf8", "debug"};

}  // namespace

void* LuaHost::lua_state() const { return g_lua_state.load(std::memory_order_acquire); }
unsigned LuaHost::capture_calls() const { return g_capture_calls.load(std::memory_order_relaxed); }
unsigned long long LuaHost::capture_logged() const {
    return g_capture_logged.load(std::memory_order_relaxed);
}
InjectStatus LuaHost::inject_status() const {
    return static_cast<InjectStatus>(g_inject_state.load(std::memory_order_acquire));
}
unsigned LuaHost::inject_attempts() const {
    return g_inject_attempts.load(std::memory_order_relaxed);
}
bool LuaHost::tick_registered() const {
    return tick_registered_.load(std::memory_order_acquire);
}
unsigned long long LuaHost::runtime_ticks() const {
    return runtime_ticks_.load(std::memory_order_relaxed);
}

void LuaHost::SetWrapperFactory(std::function<std::string()> factory) {
    wrapper_factory_ = std::move(factory);
}

bool LuaHost::LocateModule(const wchar_t* module_name) {
    base_ = 0;
    image_size_ = 0;
    sections_.clear();
    regions_.clear();
    api_ = {};

    const HMODULE module = GetModuleHandleW(module_name);
    if (module == nullptr) return false;
    const auto* image = reinterpret_cast<const uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }

    base_ = reinterpret_cast<uintptr_t>(module);
    image_size_ = nt->OptionalHeader.SizeOfImage;
    const auto* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        PeSection info;
        char name[9]{};
        std::memcpy(name, section[i].Name, 8);
        info.name = name;
        info.address = base_ + section[i].VirtualAddress;
        info.size = section[i].Misc.VirtualSize != 0 ? section[i].Misc.VirtualSize
                                                     : section[i].SizeOfRawData;
        info.characteristics = section[i].Characteristics;
        info.executable = (info.characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
        info.readable = (info.characteristics & IMAGE_SCN_MEM_READ) != 0 || info.executable;
        sections_.push_back(std::move(info));
    }

    uintptr_t cursor = base_;
    const uintptr_t end = base_ + image_size_;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &mbi, sizeof(mbi)) == 0) break;
        const uintptr_t region_base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t region_end = region_base + mbi.RegionSize;
        const DWORD protection = mbi.Protect & 0xFFu;
        const bool readable = mbi.State == MEM_COMMIT &&
            (protection == PAGE_READONLY || protection == PAGE_READWRITE ||
             protection == PAGE_WRITECOPY || protection == PAGE_EXECUTE_READ ||
             protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY) &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0;
        if (readable) {
            if (!regions_.empty() && regions_.back().base + regions_.back().size == region_base) {
                regions_.back().size += region_end - region_base;
            } else {
                regions_.push_back(Region{region_base, region_end - region_base});
            }
        }
        if (region_end <= cursor) break;
        cursor = region_end;
    }
    return !sections_.empty() && !regions_.empty();
}

bool LuaHost::ReadableRange(uintptr_t address, size_t length) const {
    if (length == 0) return true;
    for (const auto& region : regions_) {
        if (address >= region.base && address + length <= region.base + region.size) return true;
    }
    return false;
}

bool LuaHost::ReadU64(uintptr_t address, uint64_t& out) const {
    if (!ReadableRange(address, sizeof(uint64_t))) return false;
    std::memcpy(&out, reinterpret_cast<const void*>(address), sizeof(out));
    return true;
}

bool LuaHost::ReadCString(uintptr_t address, std::string& out) const {
    out.clear();
    if (!ReadableRange(address, 1)) return false;
    for (size_t i = 0; i < 64; ++i) {
        if (!ReadableRange(address + i, 1)) return false;
        const char c = *reinterpret_cast<const char*>(address + i);
        if (c == '\0') return !out.empty();
        out.push_back(c);
    }
    return false;
}

bool LuaHost::ReadBytes(uintptr_t address, void* out, size_t length) const {
    if (length == 0) return true;
    if (ReadableRange(address, length)) {
        std::memcpy(out, reinterpret_cast<const void*>(address), length);
        return true;
    }
    // Execute-only code pages are excluded from regions_; temporarily add read access for the
    // exact range, copy, then restore the original protection chunk by chunk.
    static std::atomic<bool> fallback_logged{false};
    auto* destination = static_cast<uint8_t*>(out);
    size_t done = 0;
    while (done < length) {
        const uintptr_t current = address + done;
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(current), &info, sizeof(info)) != sizeof(info)) {
            return false;
        }
        if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
            return false;
        }
        const uintptr_t region_end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        size_t chunk = static_cast<size_t>(region_end - current);
        if (chunk > length - done) chunk = length - done;
        const DWORD protection = info.Protect & 0xFFu;
        const bool readable = protection == PAGE_READONLY || protection == PAGE_READWRITE ||
                              protection == PAGE_WRITECOPY ||
                              protection == PAGE_EXECUTE_READ ||
                              protection == PAGE_EXECUTE_READWRITE ||
                              protection == PAGE_EXECUTE_WRITECOPY;
        if (!readable) {
            const bool executable = protection == PAGE_EXECUTE ||
                                    protection == PAGE_EXECUTE_READ ||
                                    protection == PAGE_EXECUTE_READWRITE ||
                                    protection == PAGE_EXECUTE_WRITECOPY;
            if (!executable) return false;
            if (!fallback_logged.exchange(true, std::memory_order_acq_rel)) {
                LogLine("[lua] reading execute-only code via temporary VirtualProtect (addr=0x%llx protect=0x%lx)",
                        static_cast<unsigned long long>(current), static_cast<unsigned long>(protection));
            }
            DWORD previous = 0;
            if (VirtualProtect(reinterpret_cast<LPVOID>(current), chunk, PAGE_EXECUTE_READ,
                               &previous) == 0) {
                return false;
            }
            std::memcpy(destination + done, reinterpret_cast<const void*>(current), chunk);
            DWORD restored = 0;
            VirtualProtect(reinterpret_cast<LPVOID>(current), chunk, previous, &restored);
        } else {
            std::memcpy(destination + done, reinterpret_cast<const void*>(current), chunk);
        }
        done += chunk;
    }
    return true;
}

bool LuaHost::MatchesBytes(uintptr_t address, const uint8_t* bytes, size_t count) const {
    if (bytes == nullptr || count == 0) return false;
    std::vector<uint8_t> actual(count);
    if (!ReadBytes(address, actual.data(), count)) return false;
    return std::memcmp(actual.data(), bytes, count) == 0;
}

bool LuaHost::MatchesMaskedBytes(uintptr_t address, const uint8_t* bytes, const uint8_t* mask,
                                 size_t count) const {
    if (bytes == nullptr || mask == nullptr || count == 0) return false;
    std::vector<uint8_t> actual(count);
    if (!ReadBytes(address, actual.data(), count)) return false;
    for (size_t i = 0; i < count; ++i) {
        if ((actual[i] & mask[i]) != (bytes[i] & mask[i])) return false;
    }
    return true;
}

uintptr_t LuaHost::FindSignatureInFunction(uintptr_t function, size_t max_bytes,
                                           const uint8_t* bytes, const uint8_t* mask,
                                           size_t count) const {
    if (bytes == nullptr || mask == nullptr || count == 0) return 0;
    const size_t length = ReadableSpan(function, max_bytes);
    if (length < count) return 0;
    std::vector<uint8_t> code(length);
    if (!ReadBytes(function, code.data(), length)) return 0;
    for (size_t i = 0; i + count <= length; ++i) {
        bool match = true;
        for (size_t j = 0; j < count; ++j) {
            if ((code[i + j] & mask[j]) != (bytes[j] & mask[j])) {
                match = false;
                break;
            }
        }
        if (match) return function + i;
    }
    return 0;
}

bool LuaHost::IsExecutable(uintptr_t address) const {
    for (const auto& section : sections_) {
        if (section.executable && address >= section.address &&
            address < section.address + section.size) {
            return true;
        }
    }
    return false;
}

uintptr_t LuaHost::FollowThunks(uintptr_t address) const {
    // Incremental linking / linker thunks turn calls into jmp rel32 stubs; follow them so call
    // targets always refer to the real implementation.
    for (int hop = 0; hop < 4; ++hop) {
        uint8_t opcode = 0;
        if (!ReadBytes(address, &opcode, 1) || opcode != 0xE9) break;
        int32_t relative = 0;
        if (!ReadBytes(address + 1, &relative, sizeof(relative))) break;
        const uintptr_t target =
            static_cast<uintptr_t>(static_cast<intptr_t>(address + 5) + relative);
        if (!IsExecutable(target) || target == address) break;
        address = target;
    }
    return address;
}

size_t LuaHost::ReadableSpan(uintptr_t address, size_t max_bytes) const {
    size_t limit = max_bytes;
    bool found_section = false;
    for (const auto& section : sections_) {
        if (address >= section.address && address < section.address + section.size) {
            limit = static_cast<size_t>((section.address + section.size) - address);
            found_section = true;
            break;
        }
    }
    if (!found_section) return 0;
    for (const auto& region : regions_) {
        if (address >= region.base && address < region.base + region.size) {
            const size_t available = static_cast<size_t>((region.base + region.size) - address);
            if (available < limit) limit = available;
            break;
        }
    }
    return (std::min)(limit, max_bytes);
}

std::vector<uintptr_t> LuaHost::FindCallTargets(uintptr_t function, size_t max_bytes) const {
    std::vector<uintptr_t> targets;
    const size_t length = ReadableSpan(function, max_bytes);
    if (length < 5) return targets;
    std::vector<uint8_t> code(length);
    if (!ReadBytes(function, code.data(), length)) return targets;
    for (size_t i = 0; i + 5 <= length; ++i) {
        if (code[i] != 0xE8) continue;
        int32_t relative = 0;
        std::memcpy(&relative, &code[i + 1], sizeof(relative));
        const uintptr_t raw_target =
            static_cast<uintptr_t>(static_cast<intptr_t>(function + i + 5) + relative);
        if (!IsExecutable(raw_target)) continue;
        const uintptr_t target = FollowThunks(raw_target);
        if (!IsExecutable(target)) continue;
        if (targets.empty() || targets.back() != target) targets.push_back(target);
    }
    return targets;
}

bool LuaHost::FunctionCallsTarget(uintptr_t function, size_t max_bytes, uintptr_t target) const {
    for (const uintptr_t candidate : FindCallTargets(function, max_bytes)) {
        if (candidate == target) return true;
    }
    return false;
}

std::vector<uintptr_t> LuaHost::FindStringAddresses(const char* text) const {
    std::vector<uintptr_t> result;
    const size_t length = std::strlen(text) + 1;  // include the terminating NUL
    for (const auto& region : regions_) {
        const auto* begin = reinterpret_cast<const uint8_t*>(region.base);
        const size_t size = region.size;
        if (size < length) continue;
        size_t offset = 0;
        while (offset + length <= size) {
            const void* found = std::memchr(begin + offset, static_cast<unsigned char>(text[0]),
                                            size - offset - length + 1);
            if (found == nullptr) break;
            const size_t position = static_cast<size_t>(static_cast<const uint8_t*>(found) - begin);
            if (std::memcmp(begin + position, text, length) == 0) {
                result.push_back(region.base + position);
            }
            offset = position + 1;
        }
    }
    return result;
}

std::vector<uintptr_t> LuaHost::FindPointerAddresses(uintptr_t value) const {
    std::vector<uintptr_t> result;
    const uint64_t needle = static_cast<uint64_t>(value);
    for (const auto& region : regions_) {
        uintptr_t address = (region.base + 7u) & ~static_cast<uintptr_t>(7u);
        const uintptr_t end = region.base + region.size;
        for (; address + sizeof(uint64_t) <= end; address += 8) {
            uint64_t candidate = 0;
            std::memcpy(&candidate, reinterpret_cast<const void*>(address), sizeof(candidate));
            if (candidate == needle) result.push_back(address);
        }
    }
    return result;
}

bool LuaHost::ValidateBaseFuncs(uintptr_t entry_for_collectgarbage) {
    // Entry layout: { const char* name; lua_CFunction func; } (16 bytes).
    // Expected order in Lua 5.4.3 lbaselib.c base_funcs[]:
    //   assert, collectgarbage, dofile, error, getmetatable, ipairs, loadfile, load, next,
    //   pairs, pcall, print, warn, rawequal, rawlen, rawget, rawset, select, setmetatable,
    //   tonumber, tostring, type, xpcall, {NULL, NULL}
    if (entry_for_collectgarbage < 16) return false;
    std::vector<LuaEntry> entries;
    auto read_entry = [&](uintptr_t address, LuaEntry& entry) -> bool {
        uint64_t name_pointer = 0;
        uint64_t func_pointer = 0;
        if (!ReadU64(address, name_pointer) || !ReadU64(address + 8, func_pointer)) return false;
        if (name_pointer == 0 || func_pointer == 0) return false;
        if (!ReadCString(static_cast<uintptr_t>(name_pointer), entry.name)) return false;
        if (!IsExecutable(static_cast<uintptr_t>(func_pointer))) return false;
        entry.func = static_cast<uintptr_t>(func_pointer);
        return true;
    };

    LuaEntry first;
    if (!read_entry(entry_for_collectgarbage - 16, first) || first.name != "assert") return false;
    entries.push_back(first);

    const uintptr_t count = 1 + std::size(kBaseFuncsTail);
    for (uintptr_t i = 0; i < count; ++i) {
        LuaEntry entry;
        const uintptr_t address = entry_for_collectgarbage + i * 16;
        if (!read_entry(address, entry)) return false;
        const char* expected = i == 0 ? "collectgarbage" : kBaseFuncsTail[i - 1];
        if (entry.name != expected) return false;
        entries.push_back(std::move(entry));
    }
    // Trailing placeholders (e.g. {"_G", NULL}, {"_VERSION", NULL}) precede the {NULL, NULL}
    // terminator; entries with a name but no function are legal placeholders.
    uintptr_t cursor = entry_for_collectgarbage + count * 16;
    bool terminated = false;
    for (int guard = 0; guard < 8; ++guard) {
        uint64_t name_pointer = 0;
        uint64_t func_pointer = 0;
        if (!ReadU64(cursor, name_pointer) || !ReadU64(cursor + 8, func_pointer)) return false;
        if (name_pointer == 0) {
            terminated = func_pointer == 0;
            break;
        }
        if (func_pointer != 0) return false;
        cursor += 16;
    }
    if (!terminated) return false;

    base_funcs_ = std::move(entries);
    return true;
}

bool LuaHost::ValidateLoadedLibs(uintptr_t entry_for_coroutine) {
    // linit.c loadedlibs[] order: _G, package, coroutine, table, io, os, string, math, utf8,
    // debug, {NULL, NULL}
    if (entry_for_coroutine < 32) return false;
    std::vector<LuaEntry> entries;
    auto read_entry = [&](uintptr_t address, LuaEntry& entry) -> bool {
        uint64_t name_pointer = 0;
        uint64_t func_pointer = 0;
        if (!ReadU64(address, name_pointer) || !ReadU64(address + 8, func_pointer)) return false;
        if (name_pointer == 0 || func_pointer == 0) return false;
        if (!ReadCString(static_cast<uintptr_t>(name_pointer), entry.name)) return false;
        if (!IsExecutable(static_cast<uintptr_t>(func_pointer))) return false;
        entry.func = static_cast<uintptr_t>(func_pointer);
        return true;
    };

    LuaEntry package_entry;
    LuaEntry g_entry;
    if (!read_entry(entry_for_coroutine - 16, package_entry) || package_entry.name != "package") {
        return false;
    }
    if (!read_entry(entry_for_coroutine - 32, g_entry) || g_entry.name != "_G") return false;
    entries.push_back(std::move(g_entry));
    entries.push_back(std::move(package_entry));

    const uintptr_t count = 1 + std::size(kLoadedLibsTail);
    for (uintptr_t i = 0; i < count; ++i) {
        LuaEntry entry;
        if (!read_entry(entry_for_coroutine + i * 16, entry)) return false;
        const char* expected = i == 0 ? "coroutine" : kLoadedLibsTail[i - 1];
        if (entry.name != expected) return false;
        entries.push_back(std::move(entry));
    }
    uint64_t terminator_name = 0;
    uint64_t terminator_func = 0;
    if (!ReadU64(entry_for_coroutine + count * 16, terminator_name) ||
        !ReadU64(entry_for_coroutine + count * 16 + 8, terminator_func)) {
        return false;
    }
    if (terminator_name != 0 || terminator_func != 0) return false;

    loadedlibs_ = std::move(entries);
    return true;
}

bool LuaHost::LocateLua() {
    base_funcs_.clear();
    loadedlibs_.clear();
    if (regions_.empty()) return false;

    const auto string_hits = FindStringAddresses("collectgarbage");
    for (const uintptr_t string_address : string_hits) {
        const auto references = FindPointerAddresses(string_address);
        for (const uintptr_t reference : references) {
            if (ValidateBaseFuncs(reference)) {
                LogLine("[lua] base_funcs table @ 0x%llx entries=%zu (string @ 0x%llx)",
                        static_cast<unsigned long long>(reference), base_funcs_.size(),
                        static_cast<unsigned long long>(string_address));
                goto loaded_libs;
            }
        }
    }
    return false;

loaded_libs:
    {
        const auto lib_hits = FindStringAddresses("coroutine");
        for (const uintptr_t string_address : lib_hits) {
            const auto references = FindPointerAddresses(string_address);
            for (const uintptr_t reference : references) {
                if (ValidateLoadedLibs(reference)) {
                    LogLine("[lua] loadedlibs table @ 0x%llx entries=%zu",
                            static_cast<unsigned long long>(reference), loadedlibs_.size());
                    return true;
                }
            }
        }
    }
    LogLine("[lua] base_funcs found, loadedlibs not located (non-fatal)");
    return true;
}

uintptr_t LuaHost::ResolveBaseFunc(const char* name) const {
    for (const auto& entry : base_funcs_) {
        if (entry.name == name) return entry.func;
    }
    return 0;
}

bool LuaHost::ResolveLuaApi() {
    api_ = {};
    const uintptr_t luaB_type = ResolveBaseFunc("type");
    const uintptr_t luaB_load = ResolveBaseFunc("load");
    const uintptr_t luaB_pcall = ResolveBaseFunc("pcall");
    if (luaB_type == 0 || luaB_load == 0 || luaB_pcall == 0) {
        LogLine("[api] base functions missing (type=0x%llx load=0x%llx pcall=0x%llx)",
                static_cast<unsigned long long>(luaB_type),
                static_cast<unsigned long long>(luaB_load),
                static_cast<unsigned long long>(luaB_pcall));
        return false;
    }

    const auto calls_type = FindCallTargets(luaB_type, 0x60);
    const auto calls_load = FindCallTargets(luaB_load, 0x120);
    const auto calls_pcall = FindCallTargets(luaB_pcall, 0x80);
    LogLine("[api] call targets: luaB_type=%zu luaB_load=%zu luaB_pcall=%zu",
            calls_type.size(), calls_load.size(), calls_pcall.size());
    if (calls_type.size() < 2 || calls_load.size() < 4 || calls_pcall.size() < 2) {
        LogLine("[api] unexpected call layout in base library wrappers");
        auto log_protection = [](uintptr_t address, const char* name) {
            MEMORY_BASIC_INFORMATION info{};
            if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &info, sizeof(info)) == sizeof(info)) {
                LogLine("[api] %s page state=0x%lx protect=0x%lx type=0x%lx",
                        name, static_cast<unsigned long>(info.State),
                        static_cast<unsigned long>(info.Protect),
                        static_cast<unsigned long>(info.Type));
            }
        };
        log_protection(luaB_type, "luaB_type");
        log_protection(luaB_load, "luaB_load");
        log_protection(luaB_pcall, "luaB_pcall");
        return false;
    }

    const uintptr_t lua_type = calls_type.front();
    const uintptr_t lua_pushstring = calls_type.back();

    // luaB_load calls lua_type once (argument type check); lua_tolstring is two calls earlier
    // (the first call of the function) and luaL_loadbufferx two calls later (string branch).
    size_t type_index = SIZE_MAX;
    for (size_t i = 0; i < calls_load.size(); ++i) {
        if (calls_load[i] == lua_type) {
            type_index = i;
            break;
        }
    }
    if (type_index == SIZE_MAX || type_index < 2) {
        LogLine("[api] lua_type call not found in luaB_load");
        return false;
    }

    // Identify lua_tolstring by its body signature among luaB_load's callees; the positional
    // heuristic below only serves as a last-resort fallback.
    auto match_tolstring = [&](const std::vector<uintptr_t>& candidates) -> uintptr_t {
        for (const uintptr_t candidate : candidates) {
            if (FindSignatureInFunction(candidate, 0x40, kLuaTolstringSig, kLuaTolstringMask,
                                        sizeof(kLuaTolstringSig)) != 0) {
                return candidate;
            }
        }
        return 0;
    };
    uintptr_t lua_tolstring = match_tolstring(calls_load);
    if (lua_tolstring == 0) {
        for (const auto& entry : base_funcs_) {
            const auto targets = FindCallTargets(entry.func, 0x180);
            lua_tolstring = match_tolstring(targets);
            if (lua_tolstring != 0) break;
        }
    }
    if (lua_tolstring != 0) {
        LogLine("[api] lua_tolstring matched by signature: 0x%llx",
                static_cast<unsigned long long>(lua_tolstring));
    } else {
        lua_tolstring = calls_load[type_index - 2];
        LogLine("[api] warning: lua_tolstring signature not matched; positional candidate 0x%llx",
                static_cast<unsigned long long>(lua_tolstring));
    }

    uintptr_t luaL_loadbufferx = 0;
    if (type_index + 2 < calls_load.size()) {
        const uintptr_t candidate = calls_load[type_index + 2];
        if (type_index + 6 < calls_load.size() &&
            FunctionCallsTarget(candidate, 0x40, calls_load[type_index + 6])) {
            luaL_loadbufferx = candidate;
        }
    }
    if (luaL_loadbufferx == 0) {
        // Fallback: a luaB_load callee that itself calls another callee of luaB_load and has
        // the luaL_loadbufferx prologue.
        for (size_t c = type_index + 2; c < calls_load.size() && luaL_loadbufferx == 0; ++c) {
            if (!MatchesBytes(calls_load[c], kLuaLoadBufferxSig, sizeof(kLuaLoadBufferxSig))) {
                continue;
            }
            for (size_t j = c + 1; j < calls_load.size(); ++j) {
                if (FunctionCallsTarget(calls_load[c], 0x40, calls_load[j])) {
                    luaL_loadbufferx = calls_load[c];
                    break;
                }
            }
        }
    }
    if (luaL_loadbufferx == 0) {
        LogLine("[api] luaL_loadbufferx not identified");
        return false;
    }

    uintptr_t lua_settop = 0;
    if (type_index + 5 < calls_load.size() &&
        MatchesBytes(calls_load[type_index + 5], kLuaSetTopSig, sizeof(kLuaSetTopSig))) {
        lua_settop = calls_load[type_index + 5];
    } else {
        for (const uintptr_t candidate : calls_load) {
            if (MatchesBytes(candidate, kLuaSetTopSig, sizeof(kLuaSetTopSig))) {
                lua_settop = candidate;
                break;
            }
        }
    }
    if (lua_settop == 0) {
        LogLine("[api] lua_settop signature not found in luaB_load");
        return false;
    }

    // luaB_pcall calls lua_gettop right before lua_pcallk; identify lua_gettop by its exact
    // 20-byte body and take the next call target as lua_pcallk.
    uintptr_t lua_gettop = 0;
    uintptr_t lua_pcallk = 0;
    for (size_t i = 0; i + 1 < calls_pcall.size(); ++i) {
        if (MatchesBytes(calls_pcall[i], kLuaGetTopSig, sizeof(kLuaGetTopSig))) {
            lua_gettop = calls_pcall[i];
            lua_pcallk = calls_pcall[i + 1];
            break;
        }
    }
    if (lua_gettop == 0 || lua_pcallk == 0) {
        LogLine("[api] lua_gettop/lua_pcallk signature not found in luaB_pcall");
        return false;
    }
    if (!MatchesBytes(lua_pcallk, kLuaPcallkSig, sizeof(kLuaPcallkSig))) {
        LogLine("[api] note: lua_pcallk prologue differs from the reference build (continuing)");
    }

    api_.lua_pushstring = lua_pushstring;
    api_.lua_tolstring = lua_tolstring;
    api_.lua_gettop = lua_gettop;
    api_.lua_settop = lua_settop;
    api_.luaL_loadbufferx = luaL_loadbufferx;
    api_.lua_pcallk = lua_pcallk;
    LogLine("[api] lua_pushstring=0x%llx lua_tolstring=0x%llx lua_gettop=0x%llx "
            "lua_settop=0x%llx luaL_loadbufferx=0x%llx lua_pcallk=0x%llx",
            static_cast<unsigned long long>(lua_pushstring),
            static_cast<unsigned long long>(lua_tolstring),
            static_cast<unsigned long long>(lua_gettop),
            static_cast<unsigned long long>(lua_settop),
            static_cast<unsigned long long>(luaL_loadbufferx),
            static_cast<unsigned long long>(lua_pcallk));
    return api_.ready();
}

bool LuaHost::RunOnState(void* state, const char* source, size_t length, const char* chunk_name,
                         std::string& result, const char* log_tag, bool log_success) {
    result.clear();
    if (state == nullptr || source == nullptr || chunk_name == nullptr) {
        result = "invalid argument";
        return false;
    }
    if (!api_.ready()) {
        result = "lua api not resolved";
        return false;
    }
    const char* tag = log_tag != nullptr ? log_tag : "[inject]";
    const auto loadbufferx = reinterpret_cast<LuaL_loadbufferxFn>(api_.luaL_loadbufferx);
    const auto pcallk = reinterpret_cast<LuaL_pcallkFn>(api_.lua_pcallk);
    const auto tolstring = reinterpret_cast<LuaL_tolstringFn>(api_.lua_tolstring);
    const auto gettop = reinterpret_cast<LuaL_gettopFn>(api_.lua_gettop);
    const auto settop = reinterpret_cast<LuaL_settopFn>(api_.lua_settop);

    ++t_inject_depth;
    const int top = gettop(state);

    int status = loadbufferx(state, source, length, chunk_name, "t");
    if (status != 0) {
        size_t error_length = 0;
        const char* message = tolstring(state, -1, &error_length);
        result = "load error: ";
        if (message != nullptr && error_length > 0 && error_length <= 65536) {
            result.append(message, error_length);
        } else {
            result += "(no message)";
        }
        settop(state, top);
        --t_inject_depth;
        LogLine("%s chunk load failed status=%d: %s", tag, status, result.c_str());
        return false;
    }

    status = pcallk(state, 0, 1, 0, 0, nullptr);
    if (status != 0) {
        size_t error_length = 0;
        const char* message = tolstring(state, -1, &error_length);
        result = "run error: ";
        if (message != nullptr && error_length > 0 && error_length <= 65536) {
            result.append(message, error_length);
        } else {
            result += "(no message)";
        }
        settop(state, top);
        --t_inject_depth;
        LogLine("%s chunk run failed status=%d: %s", tag, status, result.c_str());
        return false;
    }

    size_t result_length = 0;
    const char* message = tolstring(state, -1, &result_length);
    if (message != nullptr && result_length > 0 && result_length <= 65536) {
        result.assign(message, result_length);
    } else {
        result = "(no result)";
    }
    settop(state, top);
    --t_inject_depth;
    if (log_success) {
        LogLine("%s chunk finished result='%s'", tag, result.c_str());
    }
    return true;
}

LuaHost::InjectOutcome LuaHost::InjectOnState(void* L, std::string& detail) {
    detail.clear();
    if (!api_.ready()) {
        detail = "lua api not resolved";
        return InjectOutcome::kError;
    }
    if (!wrapper_factory_) {
        detail = "no wrapper factory configured";
        return InjectOutcome::kError;
    }
    const std::string source = wrapper_factory_();
    if (source.empty()) {
        detail = "wrapper source is empty";
        return InjectOutcome::kError;
    }
    std::string result;
    if (!RunOnState(L, source.data(), source.size(), "@sp_bridge_inject", result)) {
        detail = result;
        return InjectOutcome::kError;
    }
    if (result == "injected") {
        detail = result;
        return InjectOutcome::kInjected;
    }
    if (result == "wait") {
        detail = result;
        return InjectOutcome::kWait;
    }
    detail = result.empty() ? "wrapper returned no status" : result;
    return InjectOutcome::kError;
}

void LuaHost::AttemptInject(void* L) {
    const auto current = static_cast<InjectStatus>(g_inject_state.load(std::memory_order_acquire));
    if (current == InjectStatus::kInjected || current == InjectStatus::kFailed ||
        current == InjectStatus::kInjecting) {
        return;
    }
    if (current == InjectStatus::kWaiting) {
        const unsigned attempts = g_inject_attempts.load(std::memory_order_relaxed);
        if (attempts >= kMaxInjectAttempts) {
            g_inject_state.store(static_cast<int>(InjectStatus::kFailed),
                                 std::memory_order_release);
            LogLine("[inject] giving up after %u attempts (environment never became ready)",
                    attempts);
            return;
        }
        const unsigned long long now = GetTickCount64();
        const unsigned long long last = g_last_inject_tick.load(std::memory_order_relaxed);
        if (now - last < kInjectRetryMs) return;
    }

    g_inject_state.store(static_cast<int>(InjectStatus::kInjecting), std::memory_order_release);
    const unsigned attempt = g_inject_attempts.fetch_add(1, std::memory_order_relaxed) + 1;
    g_last_inject_tick.store(GetTickCount64(), std::memory_order_relaxed);
    LogLine("[inject] attempt %u on lua_State* 0x%llx", attempt,
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(L)));

    std::string detail;
    const InjectOutcome outcome = InjectOnState(L, detail);
    if (outcome == InjectOutcome::kInjected) {
        g_inject_state.store(static_cast<int>(InjectStatus::kInjected),
                             std::memory_order_release);
        LogLine("[inject] ok (%s)", detail.c_str());
    } else if (outcome == InjectOutcome::kWait) {
        g_inject_state.store(static_cast<int>(InjectStatus::kWaiting),
                             std::memory_order_release);
        LogLine("[inject] environment not ready (bridge=wait); will retry");
    } else {
        g_inject_state.store(static_cast<int>(InjectStatus::kFailed), std::memory_order_release);
        LogLine("[inject] failed: %s", detail.c_str());
    }
}

void LuaHost::QueueLuaUpdate(std::string source) {
    if (source.empty()) return;
    std::lock_guard<std::mutex> lock(update_mutex_);
    pending_update_ = std::move(source);
    update_pending_.store(true, std::memory_order_release);
}

void LuaHost::ApplyPendingUpdate(void* L) {
    if (!update_pending_.load(std::memory_order_acquire)) return;
    std::string source;
    {
        std::lock_guard<std::mutex> lock(update_mutex_);
        if (!update_pending_.exchange(false, std::memory_order_acq_rel)) return;
        source = std::move(pending_update_);
        pending_update_.clear();
    }
    if (source.empty() || !api_.ready()) return;
    std::string result;
    if (RunOnState(L, source.data(), source.size(), "@sp_bridge_cfg", result, "[cfg]", false)) {
        LogLine("[cfg] live update applied: %s", result.c_str());
    } else {
        LogLine("[cfg] live update failed: %s", result.c_str());
    }
}

void LuaHost::PollRuntimeTick(void* L) {
    const bool was_registered = tick_registered_.load(std::memory_order_acquire);
    const unsigned long long now = GetTickCount64();
    const unsigned long long interval = was_registered ? 1000ULL : 400ULL;
    unsigned long long last = last_tick_poll_ms_.load(std::memory_order_relaxed);
    if (last != 0 && now - last < interval) return;
    if (!last_tick_poll_ms_.compare_exchange_strong(last, now, std::memory_order_acq_rel)) return;
    if (!api_.ready()) return;
    static const char kPollChunk[] =
        "local M = rawget(_G, '__rt')\n"
        "if type(M) ~= 'table' then return 'no-rt' end\n"
        "if not M._tickHandle and type(M.EnsureTick) == 'function' then pcall(M.EnsureTick) end\n"
        "local tc = tonumber(M._tickCount) or 0\n"
        "local err = tostring(M._tickError or '')\n"
        "local eff = tostring(M._effSummary or '')\n"
        "if M._tickHandle then return 'tick=' .. tostring(tc) .. ';handle=1;eff=' .. eff .. ';err=' .. err end\n"
        "return 'tick=' .. tostring(tc) .. ';handle=0;eff=' .. eff .. ';err=' .. err\n";
    std::string result;
    if (!RunOnState(L, kPollChunk, sizeof(kPollChunk) - 1, "@sp_bridge_tick", result, "[tick]",
                    false)) {
        return;
    }
    {
        const auto eff_pos = result.find("eff=");
        if (eff_pos != std::string::npos) {
            const auto eff_end = result.find(";err=", eff_pos + 4);
            const std::string eff =
                result.substr(eff_pos + 4, eff_end == std::string::npos ? std::string::npos
                                                                        : eff_end - eff_pos - 4);
            std::lock_guard<std::mutex> lock(effect_mutex_);
            last_effect_ = eff;
        }
    }
    const auto tick_pos = result.find("tick=");
    if (tick_pos != std::string::npos) {
        const unsigned long long ticks = std::strtoull(result.c_str() + tick_pos + 5, nullptr, 10);
        runtime_ticks_.store(ticks, std::memory_order_relaxed);
        if (ticks > 0 && !tick_active_logged_.exchange(true, std::memory_order_acq_rel)) {
            LogLine("[rt] OnTick is running (tickCount=%llu)", ticks);
        }
    }
    const bool has_handle = result.find("handle=1") != std::string::npos;
    if (has_handle && !was_registered) {
        tick_registered_.store(true, std::memory_order_release);
        LogLine("[rt] LuaCoreTicker tick registered");
    } else if (!has_handle && !was_registered) {
        const auto err_pos = result.find("err=");
        if (err_pos != std::string::npos) {
            const std::string err = result.substr(err_pos + 4);
            if (!err.empty() && err != "nil" &&
                !tick_error_logged_.exchange(true, std::memory_order_acq_rel)) {
                LogLine("[rt] LuaCoreTicker registration failed: %s", err.c_str());
            }
        }
    }
}

void LuaHost::OnCapturedCall(void* L, const char* label) {
    if (L == nullptr) return;
    void* captured = g_lua_state.load(std::memory_order_relaxed);
    if (captured == nullptr) {
        void* expected = nullptr;
        if (g_lua_state.compare_exchange_strong(expected, L, std::memory_order_acq_rel)) {
            g_capture_logged.store(1, std::memory_order_relaxed);
            LogLine("[lua] captured lua_State* L=0x%llx (%s)",
                    static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(L)),
                    label != nullptr ? label : hook_label_.c_str());
            AttemptInject(L);
        }
    } else if (captured == L &&
               static_cast<InjectStatus>(g_inject_state.load(std::memory_order_acquire)) ==
                   InjectStatus::kWaiting) {
        AttemptInject(L);
    }
    if (g_lua_state.load(std::memory_order_relaxed) == L &&
        static_cast<InjectStatus>(g_inject_state.load(std::memory_order_acquire)) ==
            InjectStatus::kInjected) {
        ApplyPendingUpdate(L);
        PollRuntimeTick(L);
    }
}

bool LuaHost::InstallAbsoluteHook(int slot, uintptr_t target, void* detour) {
    if (slot < 0 || slot >= kMaxCaptureHooks || target == 0 || detour == nullptr) return false;
    CaptureSlot& state = g_slots[slot];
    if (state.absolute) return true;

    uint8_t prologue[64]{};
    if (!ReadBytes(target, prologue, sizeof(prologue))) {
        LogLine("[lua] absolute hook: cannot read prologue at 0x%llx",
                static_cast<unsigned long long>(target));
        return false;
    }

    size_t patch_len = 0;
    while (patch_len < kAbsPatchMin) {
        hde64s hs{};
        const unsigned len = hde64_disasm(prologue + patch_len, &hs);
        if (len == 0 || len > 15 || (hs.flags & F_ERROR) != 0 ||
            patch_len + len > sizeof(prologue)) {
            LogLine("[lua] absolute hook: prologue decode failed at +%zu (byte=0x%02x)",
                    patch_len, prologue[patch_len]);
            return false;
        }
        patch_len += len;
    }
    if (patch_len > kAbsSavedMax) {
        LogLine("[lua] absolute hook: prologue too long (%zu bytes)", patch_len);
        return false;
    }

    constexpr size_t kTrampolineCapacity = 512;
    auto* trampoline = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (trampoline == nullptr) {
        LogLine("[lua] absolute hook: VirtualAlloc failed err=%lu", GetLastError());
        return false;
    }
    // Trampoline layout: relocated original prologue, then an absolute jump back to
    // target + patch_len (the first instruction after the patched bytes).
    std::string relocation_error;
    const size_t relocated = RelocatePrologue(target, prologue, patch_len, trampoline,
                                              kTrampolineCapacity - kAbsPatchMin,
                                              relocation_error);
    if (relocated == 0) {
        LogLine("[lua] absolute hook: prologue relocation failed at 0x%llx: %s",
                static_cast<unsigned long long>(target), relocation_error.c_str());
        VirtualFree(trampoline, 0, MEM_RELEASE);
        return false;
    }
    const size_t trampoline_size = relocated + EmitAbsJump(trampoline + relocated,
                                                           target + patch_len);
    FlushInstructionCache(GetCurrentProcess(), trampoline, trampoline_size);

    uint8_t patch[kAbsSavedMax]{};
    std::memset(patch, 0x90, patch_len);
    EmitAbsJump(patch, reinterpret_cast<uintptr_t>(detour));

    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(target), &info, sizeof(info)) != sizeof(info)) {
        LogLine("[lua] absolute hook: VirtualQuery failed at 0x%llx",
                static_cast<unsigned long long>(target));
        VirtualFree(trampoline, 0, MEM_RELEASE);
        return false;
    }
    DWORD old_protect = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(target), patch_len, PAGE_EXECUTE_READWRITE,
                        &old_protect)) {
        LogLine("[lua] absolute hook: VirtualProtect failed at 0x%llx err=%lu",
                static_cast<unsigned long long>(target), GetLastError());
        VirtualFree(trampoline, 0, MEM_RELEASE);
        return false;
    }
    {
        SuspendedThreads suspended;
        std::memcpy(reinterpret_cast<void*>(target), patch, patch_len);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(target), patch_len);
        suspended.Resume();
    }
    DWORD ignored = 0;
    VirtualProtect(reinterpret_cast<void*>(target), patch_len, old_protect, &ignored);

    state.absolute = true;
    state.target = target;
    state.saved_len = patch_len;
    std::memcpy(state.saved, prologue, patch_len);
    state.trampoline = trampoline;
    state.original = reinterpret_cast<LuaCFunction>(trampoline);
    state.hook = nullptr;
    state.handle = {};
    LogLine("[lua] absolute hook installed on target=0x%llx detour=0x%llx trampoline=0x%llx "
            "bytes=%zu",
            static_cast<unsigned long long>(target),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(detour)),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(trampoline)), patch_len);
    return true;
}

void LuaHost::RemoveAbsoluteHook(int slot) {
    if (slot < 0 || slot >= kMaxCaptureHooks) return;
    CaptureSlot& state = g_slots[slot];
    if (!state.absolute) return;
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(state.target), &info, sizeof(info)) ==
        sizeof(info)) {
        DWORD old_protect = 0;
        if (VirtualProtect(reinterpret_cast<void*>(state.target), state.saved_len,
                           PAGE_EXECUTE_READWRITE, &old_protect)) {
            {
                SuspendedThreads suspended;
                std::memcpy(reinterpret_cast<void*>(state.target), state.saved, state.saved_len);
                FlushInstructionCache(GetCurrentProcess(),
                                      reinterpret_cast<void*>(state.target), state.saved_len);
                suspended.Resume();
            }
            DWORD ignored = 0;
            VirtualProtect(reinterpret_cast<void*>(state.target), state.saved_len, old_protect,
                           &ignored);
        }
    }
    if (state.trampoline != nullptr) VirtualFree(state.trampoline, 0, MEM_RELEASE);
    LogLine("[lua] absolute hook removed: target=0x%llx",
            static_cast<unsigned long long>(state.target));
    state = {};
}

uintptr_t LuaHost::absolute_trampoline(int slot) const {
    if (slot < 0 || slot >= kMaxCaptureHooks || !g_slots[slot].absolute) return 0;
    return reinterpret_cast<uintptr_t>(g_slots[slot].trampoline);
}

bool LuaHost::CaptureTargetsExecutable() const {
    int found = 0;
    for (int slot = 0; slot < kMaxCaptureHooks; ++slot) {
        const uintptr_t target = ResolveBaseFunc(kCaptureCandidates[slot]);
        if (target == 0) continue;
        ++found;
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(target), &info, sizeof(info)) != sizeof(info)) {
            return false;
        }
        if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
            return false;
        }
        const DWORD protection = info.Protect & 0xFFu;
        if (protection != PAGE_EXECUTE && protection != PAGE_EXECUTE_READ &&
            protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY) {
            return false;
        }
    }
    return found > 0;
}

unsigned long LuaHost::CaptureTargetProtection() const {
    const uintptr_t target = ResolveBaseFunc(kCaptureCandidates[0]);
    if (target == 0) return 0;
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(target), &info, sizeof(info)) != sizeof(info)) {
        return 0;
    }
    return static_cast<unsigned long>(info.Protect);
}

bool LuaHost::InstallCaptureHook(const BacklaneHookServiceV2* hook) {
    if (hooks_active_) return true;
    const bool service_ok = hook != nullptr &&
        hook->struct_size >= offsetof(BacklaneHookServiceV2, create_v2) + sizeof(hook->create_v2) &&
        hook->create_v2 != nullptr && hook->release != nullptr && hook->enable != nullptr &&
        hook->begin_callback != nullptr && hook->end_callback != nullptr;
    if (hook != nullptr && !service_ok) {
        LogLine("[lua] hook service v2 is incomplete (struct_size=%u); using absolute hooks",
                hook->struct_size);
    } else if (hook == nullptr) {
        LogLine("[lua] hook service unavailable; using absolute hooks");
    }

    g_lua_state.store(nullptr, std::memory_order_release);
    g_capture_calls.store(0, std::memory_order_relaxed);
    g_capture_logged.store(0, std::memory_order_relaxed);
    g_inject_state.store(static_cast<int>(InjectStatus::kIdle), std::memory_order_release);
    g_inject_attempts.store(0, std::memory_order_relaxed);
    g_last_inject_tick.store(0, std::memory_order_relaxed);
    for (auto& slot : g_slots) slot = {};

    int created = 0;
    int absolute_count = 0;
    for (int slot = 0; slot < kMaxCaptureHooks; ++slot) {
        const uintptr_t target = ResolveBaseFunc(kCaptureCandidates[slot]);
        if (target == 0) continue;

        bool installed = false;
        if (service_ok) {
            BacklaneHookSpecV2 spec{};
            spec.struct_size = sizeof(spec);
            spec.kind = BACKLANE_HOOK_V2_FUNCTION;
            spec.flags = BACKLANE_HOOK_FLAG_V2_NONE;  // create disabled, then enable after setup
            spec.priority = BACKLANE_HOOK_PRIORITY_V2_NORMAL;
            spec.target = target;
            spec.detour = kCaptureDetours[slot];
            const char* label = kCaptureLabels[slot];
            spec.label = BacklaneStringViewV1{label, std::strlen(label)};

            BacklaneHookInfoV2 info{};
            info.struct_size = sizeof(info);
            BacklaneStatusV1 status = hook->create_v2(hook->user, &spec, &info);
            if (status.code == BACKLANE_STATUS_V1_OK && info.original != 0 &&
                info.handle.id != 0) {
                g_slots[slot].hook = hook;
                g_slots[slot].handle = info.handle;
                g_slots[slot].original = reinterpret_cast<LuaCFunction>(info.original);
                installed = true;
                LogLine("[lua] capture hook created on luaB_%s target=0x%llx original=0x%llx",
                        kCaptureCandidates[slot], static_cast<unsigned long long>(target),
                        static_cast<unsigned long long>(info.original));
            } else {
                const std::string message =
                    status.message.data != nullptr && status.message.size != 0
                        ? std::string(status.message.data, status.message.size)
                        : std::string();
                LogLine("[lua] capture hook create failed: status=%u target=0x%llx luaB_%s "
                        "msg='%s'",
                        status.code, static_cast<unsigned long long>(target),
                        kCaptureCandidates[slot], message.c_str());
            }
        }
        if (!installed) {
            if (InstallAbsoluteHook(slot, target, kCaptureDetours[slot])) {
                installed = true;
                ++absolute_count;
            } else {
                LogLine("[lua] capture hook unavailable on luaB_%s target=0x%llx",
                        kCaptureCandidates[slot], static_cast<unsigned long long>(target));
            }
        }
        if (installed) ++created;
    }
    if (created == 0) {
        LogLine("[lua] no base library function available for capture hook");
        return false;
    }

    int enabled = 0;
    if (service_ok) {
        for (auto& slot : g_slots) {
            if (slot.absolute || slot.handle.id == 0) continue;
            const BacklaneStatusV1 status = hook->enable(hook->user, slot.handle);
            if (status.code == BACKLANE_STATUS_V1_OK) {
                ++enabled;
            } else {
                const std::string message =
                    status.message.data != nullptr && status.message.size != 0
                        ? std::string(status.message.data, status.message.size)
                        : std::string();
                LogLine("[lua] capture hook enable failed: status=%u msg='%s'", status.code,
                        message.c_str());
                hook->release(hook->user, slot.handle);
                slot = {};
            }
        }
    }
    if (enabled + absolute_count == 0) {
        LogLine("[lua] capture hooks could not be enabled");
        return false;
    }

    std::string installed_names;
    for (int slot = 0; slot < kMaxCaptureHooks; ++slot) {
        const bool active = g_slots[slot].absolute ||
                            (g_slots[slot].hook != nullptr && g_slots[slot].handle.id != 0);
        if (!active) continue;
        if (!installed_names.empty()) installed_names += "+";
        installed_names += kCaptureCandidates[slot];
    }
    hook_ = hook;
    hooks_active_ = true;
    hook_label_ = installed_names;
    g_active_host = this;
    LogLine("[lua] capture hooks enabled: %s (%d service, %d absolute)", hook_label_.c_str(),
            enabled, absolute_count);
    return true;
}

void LuaHost::ReleaseHook() {
    for (int slot = 0; slot < kMaxCaptureHooks; ++slot) {
        if (g_slots[slot].absolute) {
            RemoveAbsoluteHook(slot);
            continue;
        }
        if (g_slots[slot].hook != nullptr && g_slots[slot].handle.id != 0) {
            const BacklaneStatusV1 status =
                g_slots[slot].hook->release(g_slots[slot].hook->user, g_slots[slot].handle);
            LogLine("[lua] capture hook released: status=%u", status.code);
        }
        g_slots[slot] = {};
    }
    if (g_active_host == this) g_active_host = nullptr;
    hook_ = nullptr;
    hooks_active_ = false;
    hook_label_.clear();
}

bool LuaHost::DumpExecutableSections(const std::wstring& directory, std::string& summary) const {
    summary.clear();
    if (base_ == 0 || sections_.empty()) return false;
    constexpr size_t kChunk = 4u * 1024u * 1024u;
    std::vector<uint8_t> buffer;
    std::string index;
    bool all_ok = true;

    for (const auto& section : sections_) {
        if (!section.executable || section.size == 0) continue;
        const uint32_t rva = static_cast<uint32_t>(section.address - base_);
        char file_name[64]{};
        std::snprintf(file_name, sizeof(file_name), "exec_%08x.bin", rva);
        const std::wstring full_path = directory + L"\\" + Utf8ToWide(file_name);
        HANDLE file = CreateFileW(full_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            all_ok = false;
            char line[256]{};
            std::snprintf(line, sizeof(line), "exec rva=0x%08x size=%zu FAILED to create %s\n",
                          rva, section.size, file_name);
            index += line;
            continue;
        }
        size_t written_total = 0;
        for (size_t offset = 0; offset < section.size; offset += kChunk) {
            const size_t count = (std::min)(kChunk, section.size - offset);
            buffer.assign(count, 0);
            const uintptr_t chunk_base = section.address + offset;
            for (const auto& region : regions_) {
                const uintptr_t region_end = region.base + region.size;
                const uintptr_t chunk_end = chunk_base + count;
                const uintptr_t from = (std::max)(chunk_base, region.base);
                const uintptr_t to = (std::min)(chunk_end, region_end);
                if (from >= to) continue;
                std::memcpy(buffer.data() + (from - chunk_base),
                            reinterpret_cast<const void*>(from), to - from);
            }
            DWORD written = 0;
            WriteFile(file, buffer.data(), static_cast<DWORD>(count), &written, nullptr);
            written_total += written;
        }
        CloseHandle(file);
        char line[256]{};
        std::snprintf(line, sizeof(line), "exec rva=0x%08x size=%zu written=%zu file=%s\n",
                      rva, section.size, written_total, file_name);
        index += line;
    }

    const std::wstring index_path = directory + L"\\index.txt";
    HANDLE index_file = CreateFileW(index_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (index_file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(index_file, index.data(), static_cast<DWORD>(index.size()), &written, nullptr);
        CloseHandle(index_file);
    }
    summary = index;
    return all_ok;
}

}  // namespace spbridge

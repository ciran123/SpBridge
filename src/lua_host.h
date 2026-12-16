#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "backlane/sdk/backlane_sdk.h"

namespace spbridge {

// One committed, readable range of the game image (page-aligned, merged).
struct Region {
    uintptr_t base = 0;
    size_t size = 0;
};

struct PeSection {
    std::string name;
    uintptr_t address = 0;
    size_t size = 0;
    uint32_t characteristics = 0;
    bool executable = false;
    bool readable = false;
};

struct LuaEntry {
    std::string name;
    uintptr_t func = 0;
};

// Addresses of the Lua 5.4.3 C API, resolved from the game image itself (no hardcoded
// patterns, no symbols): base_funcs gives us luaB_type / luaB_load / luaB_pcall, and the
// call instructions inside those small wrappers identify the API entry points they call.
struct LuaApi {
    uintptr_t lua_pushstring = 0;
    uintptr_t lua_tolstring = 0;
    uintptr_t lua_gettop = 0;
    uintptr_t lua_settop = 0;
    uintptr_t luaL_loadbufferx = 0;
    uintptr_t lua_pcallk = 0;

    bool ready() const {
        return lua_tolstring != 0 && lua_gettop != 0 && lua_settop != 0 &&
               luaL_loadbufferx != 0 && lua_pcallk != 0;
    }
};

enum class InjectStatus : int {
    kIdle = 0,
    kWaiting = 1,   // bridge_init returned "wait" (UnLua globals not ready yet), retrying
    kInjecting = 2,
    kInjected = 3,
    kFailed = 4,
};

// LuaHost finds the statically linked Lua 5.4.3 inside TARGET_PROCESS.exe
// without any hardcoded byte pattern: it locates the PUC-Rio luaL_Reg tables in the game's
// decrypted image by string/pointer structure, resolves the handful of C API functions needed
// to run a chunk, then hooks one base-library C function to capture the game's UnLua lua_State*
// and executes the Lua runtime scripts (bridge_init + main_runtime) on that state.
class LuaHost {
public:
    static constexpr const wchar_t* kModuleName = L"TARGET_PROCESS.exe";

    // module_name == nullptr scans the current process image (used by the offline probe).
    bool LocateModule(const wchar_t* module_name = kModuleName);
    bool LocateLua();
    bool ResolveLuaApi();
    bool InstallCaptureHook(const BacklaneHookServiceV2* hook);
    void ReleaseHook();

    // Absolute-jump inline hook used when the Backlane/MinHook allocator has no 64KB-aligned
    // free block within ±512MB of the target (MH_ERROR_MEMORY_ALLOC).
    bool InstallAbsoluteHook(int slot, uintptr_t target, void* detour);
    void RemoveAbsoluteHook(int slot);
    uintptr_t absolute_trampoline(int slot) const;

    // v0.1 diagnostic: write the in-memory (decrypted) executable sections to disk so Lua
    // API function signatures can be derived offline.
    bool DumpExecutableSections(const std::wstring& directory, std::string& summary) const;

    // The wrapper chunk factory returns the Lua source executed on the game's lua_State.
    // It is invoked on the Lua thread at injection time (may read files / snapshot settings).
    void SetWrapperFactory(std::function<std::string()> factory);

    // Executes `source` as a chunk on `state` (must be called on the state's Lua thread).
    // Returns false and fills `result` with the error text when compilation or execution fails;
    // on success `result` receives the chunk's string return value (if any).
    bool RunOnState(void* state, const char* source, size_t length, const char* chunk_name,
                    std::string& result, const char* log_tag = "[inject]",
                    bool log_success = true);

    // Queues a Lua chunk to run on the game's Lua thread at the next captured Lua call.
    // Used by the plugin to push live M.cfg changes into the running runtime.
    void QueueLuaUpdate(std::string source);

    // Called from the capture detour on the Lua thread (begin_callback lease already held).
    // `label` names the hooked base function (e.g. "luaB_type") for logging.
    void OnCapturedCall(void* L, const char* label = nullptr);

    uintptr_t base() const { return base_; }
    size_t image_size() const { return image_size_; }
    size_t section_count() const { return sections_.size(); }
    size_t region_count() const { return regions_.size(); }
    const std::vector<LuaEntry>& base_funcs() const { return base_funcs_; }
    const std::vector<LuaEntry>& loadedlibs() const { return loadedlibs_; }
    uintptr_t ResolveBaseFunc(const char* name) const;
    // True when every resolved capture target sits in an executable page (PAGE_EXECUTE*).
    // The game's packed code pages are sometimes parked as PAGE_NOACCESS until the game
    // actually executes Lua, so callers should retry until this returns true.
    bool CaptureTargetsExecutable() const;
    unsigned long CaptureTargetProtection() const;
    const std::string& hook_label() const { return hook_label_; }
    std::string last_effect() const {
        std::lock_guard<std::mutex> lock(effect_mutex_);
        return last_effect_;
    }
    bool hook_installed() const { return hooks_active_; }
    const LuaApi& api() const { return api_; }
    bool api_ready() const { return api_.ready(); }

    void* lua_state() const;
    unsigned capture_calls() const;
    unsigned long long capture_logged() const;
    InjectStatus inject_status() const;
    unsigned inject_attempts() const;
    bool tick_registered() const;
    unsigned long long runtime_ticks() const;

private:
    enum class InjectOutcome { kInjected, kWait, kError };

    bool ReadableRange(uintptr_t address, size_t length) const;
    bool ReadU64(uintptr_t address, uint64_t& out) const;
    bool ReadCString(uintptr_t address, std::string& out) const;
    bool ReadBytes(uintptr_t address, void* out, size_t length) const;
    bool IsExecutable(uintptr_t address) const;
    uintptr_t FollowThunks(uintptr_t address) const;
    bool MatchesBytes(uintptr_t address, const uint8_t* bytes, size_t count) const;
    bool MatchesMaskedBytes(uintptr_t address, const uint8_t* bytes, const uint8_t* mask,
                            size_t count) const;
    uintptr_t FindSignatureInFunction(uintptr_t function, size_t max_bytes, const uint8_t* bytes,
                                      const uint8_t* mask, size_t count) const;
    size_t ReadableSpan(uintptr_t address, size_t max_bytes) const;
    std::vector<uintptr_t> FindCallTargets(uintptr_t function, size_t max_bytes) const;
    bool FunctionCallsTarget(uintptr_t function, size_t max_bytes, uintptr_t target) const;

    std::vector<uintptr_t> FindStringAddresses(const char* text) const;
    std::vector<uintptr_t> FindPointerAddresses(uintptr_t value) const;
    bool ValidateBaseFuncs(uintptr_t entry_for_collectgarbage);
    bool ValidateLoadedLibs(uintptr_t entry_for_coroutine);

    void AttemptInject(void* L);
    InjectOutcome InjectOnState(void* L, std::string& detail);
    void ApplyPendingUpdate(void* L);
    void PollRuntimeTick(void* L);

    uintptr_t base_ = 0;
    size_t image_size_ = 0;
    std::vector<PeSection> sections_;
    std::vector<Region> regions_;
    std::vector<LuaEntry> base_funcs_;
    std::vector<LuaEntry> loadedlibs_;
    std::string hook_label_;
    LuaApi api_;
    std::function<std::string()> wrapper_factory_;

    const BacklaneHookServiceV2* hook_ = nullptr;
    BacklaneGenerationHandleV1 hook_handle_{};
    bool hooks_active_ = false;

    std::mutex update_mutex_;
    std::string pending_update_;
    std::atomic<bool> update_pending_{false};
    std::atomic<bool> tick_registered_{false};
    std::atomic<bool> tick_active_logged_{false};
    std::atomic<bool> tick_error_logged_{false};
    std::atomic<unsigned long long> runtime_ticks_{0};
    std::atomic<unsigned long long> last_tick_poll_ms_{0};
    mutable std::mutex effect_mutex_;
    std::string last_effect_;
};

}  // namespace spbridge

// SpBridgeCore.dll: owns the injection, the Lua runtime host and the shared cfg state for
// all category plugins. Loaded on demand by the category plugins (via the same full path so
// the process keeps a single core instance) and reference-counted by plugin id.
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "src/cfg_table.h"
#include "src/cfg_ui.h"
#include "src/core_api.h"
#include "src/log.h"
#include "src/lua_host.h"
#include "src/wrapper.h"

using namespace spbridge;

namespace {

constexpr int kSlotAllOff = SP_CORE_HOTKEY_ALL_OFF;
constexpr int kSlotMapTp = SP_CORE_HOTKEY_MAP_TP;
constexpr int kSlotForceDodge = SP_CORE_HOTKEY_FORCE_DODGE;
constexpr int kSlotAtk = SP_CORE_HOTKEY_ATK;
constexpr int kLegacyCfgHotkeySlots = 62;
constexpr int kHotkeySlots = SP_CORE_HOTKEY_SLOTS;

struct HostSlot {
    std::string plugin_id;
    const BacklaneCoreServiceV1* core{};
    const BacklaneHookServiceV2* hook{};
    std::wstring plugin_dir;
};

struct CoreState {
    // Protected by g_api_mutex.
    std::vector<HostSlot> hosts;

    // Provider (front of hosts). Written under lua_mutex, read under lua_mutex.
    const BacklaneHookServiceV2* provider_hook{};
    std::wstring provider_dir;

    LuaHost lua;
    std::mutex lua_mutex;
    std::atomic<bool> stop_retry{false};
    std::thread retry_thread;
    std::atomic<bool> retry_running{false};

    std::mutex cfg_mutex;
    double cfg[kCfgCount]{};
    std::atomic<bool> cfg_dirty{false};
    // B-tier "short time" tracking: when a B-tier bool was switched on (ms, 0 = off).
    unsigned long long b_on_since[kCfgCount]{};
    int b_auto_off_seconds{300};

    std::mutex hotkey_mutex;
    int hotkey_vk[kHotkeySlots]{};
    int hotkey_mods[kHotkeySlots]{};  // 1 = Ctrl, 2 = Shift, 4 = Alt
    std::atomic<int> hotkey_capture{-1};
    std::thread hotkey_thread;
    std::atomic<bool> stop_hotkey{false};

    std::mutex worker_mutex;
    std::thread worker;
    std::atomic<bool> worker_busy{false};

    std::mutex status_mutex;
    std::string status_text;

    std::atomic<bool> page_logged[static_cast<int>(CfgGroup::Count)]{};
};

std::mutex g_api_mutex;
CoreState* g_state = nullptr;

// ---------------------------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------------------------

int FindKeyIndex(const char* key) {
    for (int i = 0; i < kCfgCount; ++i) {
        if (std::strcmp(kCfgTable[i].key, key) == 0) return i;
    }
    return -1;
}

// B-tier items: local value changes that may deviate from normal gameplay data. They are
// clamped to modest ranges and auto-disabled after b_auto_off_seconds ("small + short" limit).
bool IsBKey(int index) {
    static const char* const kB[] = {
        "superArmor", "infiniteStamina", "infiniteEnergy", "infiniteUltimate",
        "infiniteWeaponEnergy", "unlimitedExec", "autoDefenseAssist", "autoOffenseAssist",
        "atkSpeedOn", "moveSpeedAttrOn", "bulletMagnetism", "selfSpeed", "superJump",
        "infiniteHorseFly", "horseRaceSpeedOn", "blockRandomEncounter", "disableMapFog",
        "skipInteractCheck", "autoLockpick", "autoUnlockTpPoints", "autoRemoteCollect",
        "forcePerfectDodge"};
    const char* const key = kCfgTable[index].key;
    for (const char* const b : kB) {
        if (std::strcmp(key, b) == 0) return true;
    }
    return false;
}

// Clamps risky numeric entries to modest ranges ("small" limit). Returns true when clamped.
bool ClampCfgValue(int index, double& value) {
    struct Range {
        const char* key;
        double lo;
        double hi;
    };
    static constexpr Range kRanges[] = {
        {"selfSpeedVal", 0.5, 2.0},
        {"atkSpeedVal", 1.0, 2.0},
        {"moveSpeedAttrVal", 1.0, 2.0},
        {"fovDelta", 0.0, 25.0},
        {"horseRaceSpeedVal", 1.0, 2.2},
        {"ultRecoverMult", 1.0, 10.0},
        {"charScaleVal", 0.3, 3.0},
        {"jumpVelocityVal", 600.0, 2500.0},
        {"remoteCollectRange", 10.0, 30.0},
    };
    const char* const key = kCfgTable[index].key;
    for (const Range& range : kRanges) {
        if (std::strcmp(key, range.key) != 0) continue;
        if (!std::isfinite(value)) return false;
        const double clamped = std::clamp(value, range.lo, range.hi);
        if (clamped != value) {
            value = clamped;
            return true;
        }
        return false;
    }
    return false;
}

std::wstring SettingsPath() {
    const std::wstring& dir = DataDirectory();
    if (dir.empty()) return {};
    return dir + L"\\cfg.txt";
}

std::wstring HotkeyPath() {
    const std::wstring& dir = DataDirectory();
    if (dir.empty()) return {};
    return dir + L"\\hotkeys.txt";
}

std::wstring SafetyPath() {
    const std::wstring& dir = DataDirectory();
    if (dir.empty()) return {};
    return dir + L"\\safety.txt";
}

void SetStatus(CoreState& s, const std::string& text) {
    std::lock_guard<std::mutex> lock(s.status_mutex);
    s.status_text = text;
}

// ---------------------------------------------------------------------------------------------
// Module visibility is intentionally left untouched. This public package does not contain
// any anti-detection or module-hiding code.
// ---------------------------------------------------------------------------------------------

int RefreshModuleState() { return 0; }

// ---------------------------------------------------------------------------------------------
// Settings persistence
// ---------------------------------------------------------------------------------------------

void LoadSettings(CoreState& s) {
    for (int i = 0; i < kCfgCount; ++i) s.cfg[i] = kCfgTable[i].default_value;
    const std::wstring path = SettingsPath();
    if (path.empty()) return;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || file == nullptr) return;
    char line[512]{};
    int applied = 0;
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char* equals = std::strchr(line, '=');
        if (equals == nullptr) continue;
        *equals = '\0';
        const char* key = line;
        const char* value = equals + 1;
        for (int i = 0; i < kCfgCount; ++i) {
            if (std::strcmp(kCfgTable[i].key, key) != 0) continue;
            if (kCfgTable[i].type == CfgType::Bool) {
                s.cfg[i] = (value[0] == '1' || value[0] == 't' || value[0] == 'T') ? 1.0 : 0.0;
            } else {
                double parsed = std::strtod(value, nullptr);
                const double original = parsed;
                if (ClampCfgValue(i, parsed) && parsed != original) {
                    LogLine("[cfg] clamped %s %.6g -> %.6g on load (small-limit range)",
                            kCfgTable[i].key, original, parsed);
                }
                s.cfg[i] = parsed;
            }
            ++applied;
            break;
        }
    }
    std::fclose(file);
    LogLine("[cfg] loaded %d values from %s", applied, WideToUtf8(path).c_str());
}

void SaveSettings(CoreState& s) {
    const std::wstring path = SettingsPath();
    if (path.empty()) return;
    std::lock_guard<std::mutex> lock(s.cfg_mutex);
    const std::wstring backup = path + L".bak";
    CopyFileW(path.c_str(), backup.c_str(), FALSE);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || file == nullptr) {
        LogLine("[cfg] failed to open %s for writing", WideToUtf8(path).c_str());
        return;
    }
    std::fprintf(file, "# SpBridge M.cfg values (generated; edit via the in-game menu)\n");
    for (int i = 0; i < kCfgCount; ++i) {
        const CfgEntry& entry = kCfgTable[i];
        if (entry.type == CfgType::Bool) {
            std::fprintf(file, "%s=%d\n", entry.key, s.cfg[i] != 0.0 ? 1 : 0);
        } else if (entry.type == CfgType::Int) {
            std::fprintf(file, "%s=%lld\n", entry.key, static_cast<long long>(s.cfg[i]));
        } else {
            std::fprintf(file, "%s=%.6g\n", entry.key, s.cfg[i]);
        }
    }
    std::fclose(file);
    s.cfg_dirty.store(false, std::memory_order_release);
    LogLine("[cfg] saved %d values to %s", kCfgCount, WideToUtf8(path).c_str());
}

void LoadHotkeys(CoreState& s) {
    std::lock_guard<std::mutex> lock(s.hotkey_mutex);
    for (int i = 0; i < kHotkeySlots; ++i) {
        s.hotkey_vk[i] = 0;
        s.hotkey_mods[i] = 0;
    }
    const std::wstring path = HotkeyPath();
    if (path.empty()) return;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || file == nullptr) return;
    char line[256]{};
    int loaded = 0;
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char* equals = std::strchr(line, '=');
        if (equals == nullptr) continue;
        *equals = '\0';
        const int slot = std::atoi(line);
        char* end = nullptr;
        const int vk = static_cast<int>(std::strtol(equals + 1, &end, 0));
        int mods = 0;
        if (end != nullptr && *end == ':') mods = static_cast<int>(std::strtol(end + 1, nullptr, 0)) & 7;
        if (slot >= 0 && slot < kHotkeySlots && vk >= 8 && vk < 256) {
            s.hotkey_vk[slot] = vk;
            s.hotkey_mods[slot] = mods;
            ++loaded;
        }
    }
    std::fclose(file);
    if (loaded > 0) LogLine("[hotkey] loaded %d bindings from %s", loaded, WideToUtf8(path).c_str());
}

void SaveHotkeys(CoreState& s) {
    const std::wstring path = HotkeyPath();
    if (path.empty()) return;
    std::lock_guard<std::mutex> lock(s.hotkey_mutex);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || file == nullptr) return;
    std::fprintf(file, "# SpBridge hotkey bindings: slot=vk[:mods] (hex; mods 1=Ctrl 2=Shift 4=Alt)\n");
    for (int i = 0; i < kHotkeySlots; ++i) {
        if (s.hotkey_vk[i] == 0) continue;
        if (s.hotkey_mods[i] != 0) {
            std::fprintf(file, "%d=0x%02x:0x%x\n", i, s.hotkey_vk[i], s.hotkey_mods[i]);
        } else {
            std::fprintf(file, "%d=0x%02x\n", i, s.hotkey_vk[i]);
        }
    }
    std::fclose(file);
}

void LoadSafety(CoreState& s) {
    s.b_auto_off_seconds = 300;
    const std::wstring path = SafetyPath();
    if (path.empty()) return;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || file == nullptr) {
        FILE* out = nullptr;
        if (_wfopen_s(&out, path.c_str(), L"wb") == 0 && out != nullptr) {
            std::fprintf(out,
                         "# SpBridge safety limits\n"
                         "# Seconds before an enabled B-tier feature is turned off automatically "
                         "(0 = disabled)\n"
                         "b_auto_off_seconds=%d\n",
                         s.b_auto_off_seconds);
            std::fclose(out);
        }
        LogLine("[safety] B-tier auto-off after %d s (default)", s.b_auto_off_seconds);
        return;
    }
    char line[256]{};
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char* equals = std::strchr(line, '=');
        if (equals == nullptr) continue;
        *equals = '\0';
        if (std::strcmp(line, "b_auto_off_seconds") == 0) {
            const int value = std::atoi(equals + 1);
            s.b_auto_off_seconds = value >= 0 ? value : 300;
        }
    }
    std::fclose(file);
    if (s.b_auto_off_seconds > 0) {
        LogLine("[safety] B-tier auto-off after %d s", s.b_auto_off_seconds);
    }
}

// ---------------------------------------------------------------------------------------------
// cfg helpers
// ---------------------------------------------------------------------------------------------

std::string BuildCfgOverridesLiteral(CoreState& s) {
    std::string overrides = "{";
    std::lock_guard<std::mutex> lock(s.cfg_mutex);
    char item[256]{};
    for (int i = 0; i < kCfgCount; ++i) {
        const CfgEntry& entry = kCfgTable[i];
        if (entry.type == CfgType::Bool) {
            std::snprintf(item, sizeof(item), "[%s]=%s,", LuaQuote(entry.key).c_str(),
                          s.cfg[i] != 0.0 ? "true" : "false");
        } else if (entry.type == CfgType::Int) {
            std::snprintf(item, sizeof(item), "[%s]=%lld,", LuaQuote(entry.key).c_str(),
                          static_cast<long long>(s.cfg[i]));
        } else {
            std::snprintf(item, sizeof(item), "[%s]=%.9g,", LuaQuote(entry.key).c_str(), s.cfg[i]);
        }
        overrides += item;
    }
    overrides += "}";
    return overrides;
}

std::string BuildCfgUpdateChunk(CoreState& s) {
    std::string chunk =
        "local M = rawget(_G, '__rt')\n"
        "if type(M) ~= 'table' or type(M.cfg) ~= 'table' then return 'no-runtime' end\n"
        "if not M._tickHandle and type(M.EnsureTick) == 'function' then pcall(M.EnsureTick) end\n"
        "local c = M.cfg\n";
    char item[256]{};
    std::lock_guard<std::mutex> lock(s.cfg_mutex);
    for (int i = 0; i < kCfgCount; ++i) {
        const CfgEntry& entry = kCfgTable[i];
        if (entry.type == CfgType::Bool) {
            std::snprintf(item, sizeof(item), "c[%s]=%s\n", LuaQuote(entry.key).c_str(),
                          s.cfg[i] != 0.0 ? "true" : "false");
        } else if (entry.type == CfgType::Int) {
            std::snprintf(item, sizeof(item), "c[%s]=%lld\n", LuaQuote(entry.key).c_str(),
                          static_cast<long long>(s.cfg[i]));
        } else {
            std::snprintf(item, sizeof(item), "c[%s]=%.9g\n", LuaQuote(entry.key).c_str(), s.cfg[i]);
        }
        chunk += item;
    }
    chunk += "return 'applied'\n";
    return chunk;
}

void ApplyCfgChange(CoreState& s) {
    s.cfg_dirty.store(true, std::memory_order_release);
    s.lua.QueueLuaUpdate(BuildCfgUpdateChunk(s));
    SaveSettings(s);
}

// Caller must NOT hold cfg_mutex.
int SetValueInternal(CoreState& s, int index, double value) {
    if (index < 0 || index >= kCfgCount) return -1;
    bool clamped = false;
    if (kCfgTable[index].type != CfgType::Bool) {
        clamped = ClampCfgValue(index, value);
    }
    bool toggled_on = false;
    bool toggled_off = false;
    {
        std::lock_guard<std::mutex> lock(s.cfg_mutex);
        const double old = s.cfg[index];
        s.cfg[index] = value;
        if (kCfgTable[index].type == CfgType::Bool) {
            toggled_on = old == 0.0 && value != 0.0;
            toggled_off = old != 0.0 && value == 0.0;
            if (IsBKey(index)) {
                if (toggled_on) s.b_on_since[index] = GetTickCount64();
                else if (toggled_off) s.b_on_since[index] = 0;
            }
        }
    }
    if (clamped) {
        LogLine("[cfg] clamped %s to %.6g (small-limit range)", kCfgTable[index].key, value);
    }
    if (toggled_on || toggled_off) {
        LogLine("[cfg] %s -> %s", kCfgTable[index].key, toggled_on ? "on" : "off");
    }
    ApplyCfgChange(s);
    return 0;
}

int ResetDefaultsInternal(CoreState& s, int group) {
    {
        std::lock_guard<std::mutex> lock(s.cfg_mutex);
        for (int i = 0; i < kCfgCount; ++i) {
            if (group >= 0 && static_cast<int>(kCfgUiTable[i].group) != group) continue;
            s.cfg[i] = kCfgTable[i].default_value;
            s.b_on_since[i] = 0;
        }
    }
    ApplyCfgChange(s);
    LogLine("[cfg] reset defaults group=%d", group);
    return 0;
}

int AllOffInternal(CoreState& s) {
    {
        std::lock_guard<std::mutex> lock(s.cfg_mutex);
        for (int i = 0; i < kCfgCount; ++i) {
            s.cfg[i] = kCfgTable[i].type == CfgType::Bool ? 0.0 : kCfgTable[i].default_value;
            s.b_on_since[i] = 0;
        }
    }
    ApplyCfgChange(s);
    LogLine("[cfg] all off (bools off, values back to defaults)");
    return 0;
}

int TriggerSlot(CoreState& s, int slot, const char* source) {
    if (slot < 0 || slot >= kHotkeySlots) return -1;
    auto toggle_cfg = [&s, source](int index) -> int {
        if (index < 0 || index >= kCfgCount || kCfgTable[index].type != CfgType::Bool) return -1;
        double current = 0.0;
        {
            std::lock_guard<std::mutex> lock(s.cfg_mutex);
            current = s.cfg[index];
        }
        const double next = current != 0.0 ? 0.0 : 1.0;
        LogLine("[hotkey] %s toggle %s -> %d", source, kCfgTable[index].key, next != 0.0 ? 1 : 0);
        return SetValueInternal(s, index, next);
    };
    if (slot < kLegacyCfgHotkeySlots) return toggle_cfg(slot);
    if (slot == kSlotAllOff) {
        LogLine("[hotkey] %s all-off", source);
        return AllOffInternal(s);
    }
    if (slot == kSlotMapTp) {
        LogLine("[hotkey] %s map teleport requested", source);
        static const char kMapTpChunk[] =
            "local M = rawget(_G, '__rt')\n"
            "if type(M) ~= 'table' or type(M.TpBigMapCenter) ~= 'function' then return 'no-rt' end\n"
            "local ok, res = pcall(M.TpBigMapCenter)\n"
            "return 'map-tp ' .. tostring(ok) .. ' ' .. tostring(res)\n";
        s.lua.QueueLuaUpdate(std::string(kMapTpChunk));
        return 0;
    }
    if (slot == kSlotForceDodge) return toggle_cfg(FindKeyIndex("forcePerfectDodge"));
    if (slot == kSlotAtk) {
        LogLine("[hotkey] %s target attack requested", source);
        static const char kAtkChunk[] =
            "local M = rawget(_G, '__rt')\n"
            "if type(M) ~= 'table' or type(M.ApplyAtk) ~= 'function' then return 'no-rt' end\n"
            "local ok, res = pcall(M.ApplyAtk)\n"
            "return 'atk ' .. tostring(ok) .. ' ' .. tostring(res)\n";
        s.lua.QueueLuaUpdate(std::string(kAtkChunk));
        return 0;
    }
    return -1;
}

// ---------------------------------------------------------------------------------------------
// Hotkey / safety background thread
// ---------------------------------------------------------------------------------------------

bool IsModifierOrMouse(const int vk) {
    if (vk >= 0x01 && vk <= 0x06) return true;              // mouse buttons
    if (vk >= 0x10 && vk <= 0x12) return true;              // shift / control / menu (generic)
    if (vk >= 0xA0 && vk <= 0xA5) return true;              // left/right modifiers
    if (vk == 0x5B || vk == 0x5C) return true;              // win keys
    return false;
}

// Modifier bitmask: 1 = Ctrl, 2 = Shift, 4 = Alt.
int ModsFromState(const unsigned char* state) {
    int mods = 0;
    if (state[0x11] != 0 || state[0xA2] != 0 || state[0xA3] != 0) mods |= 1;
    if (state[0x10] != 0 || state[0xA0] != 0 || state[0xA1] != 0) mods |= 2;
    if (state[0x12] != 0 || state[0xA4] != 0 || state[0xA5] != 0) mods |= 4;
    return mods;
}

// Completes a capture (or clears the binding on Esc). Called from the hotkey thread.
void FinishCapture(CoreState* s, int slot, int vk, int mods) {
    std::lock_guard<std::mutex> api_lock(g_api_mutex);
    if (g_state != s) return;
    if (vk == 0x1B && mods == 0) {
        {
            std::lock_guard<std::mutex> lock(s->hotkey_mutex);
            s->hotkey_vk[slot] = 0;
            s->hotkey_mods[slot] = 0;
        }
        s->hotkey_capture.store(-1, std::memory_order_release);
        SaveHotkeys(*s);
        LogLine("[hotkey] cleared slot=%d", slot);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(s->hotkey_mutex);
        s->hotkey_vk[slot] = vk;
        s->hotkey_mods[slot] = mods & 7;
    }
    s->hotkey_capture.store(-1, std::memory_order_release);
    SaveHotkeys(*s);
    LogLine("[hotkey] bound slot=%d vk=0x%02x mods=0x%x", slot, vk, mods & 7);
}

void HotkeyLoop(CoreState* s) {
    unsigned char prev[256]{};
    for (int vk = 8; vk < 256; ++vk) {
        prev[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0 ? 1 : 0;
    }
    unsigned long long last_safety = 0;
    int capture_active = -1;
    int cap_mod_candidate = 0;
    unsigned long long cap_mod_down_ms = 0;
    static const int kModifierKeys[] = {0x11, 0x10, 0x12};
    while (!s->stop_hotkey.load(std::memory_order_acquire)) {
        Sleep(25);
        unsigned char cur[256]{};
        for (int vk = 8; vk < 256; ++vk) {
            cur[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0 ? 1 : 0;
        }
        const unsigned long long now = GetTickCount64();
        const int capture = s->hotkey_capture.load(std::memory_order_acquire);
        if (capture != capture_active) {
            capture_active = capture;
            cap_mod_candidate = 0;
            cap_mod_down_ms = 0;
        }
        if (capture >= 0 && capture < kHotkeySlots) {
            int pressed = 0;
            for (int vk = 8; vk < 256; ++vk) {
                if (IsModifierOrMouse(vk)) continue;
                if (cur[vk] != 0 && prev[vk] == 0) {
                    pressed = vk;
                    break;
                }
            }
            if (pressed != 0) {
                FinishCapture(s, capture, pressed, ModsFromState(cur));
                cap_mod_candidate = 0;
            } else {
                int mod_down = 0;
                for (const int mod_vk : kModifierKeys) {
                    if (cur[mod_vk] != 0) {
                        mod_down = mod_vk;
                        break;
                    }
                }
                if (mod_down != 0) {
                    if (cap_mod_candidate != mod_down &&
                        (cap_mod_candidate == 0 && prev[mod_down] == 0)) {
                        cap_mod_candidate = mod_down;
                        cap_mod_down_ms = now;
                    }
                } else if (cap_mod_candidate != 0) {
                    // Modifier tapped and released on its own: bind it as a single-key
                    // hotkey (e.g. Ctrl alone for map teleport) when the tap was short.
                    const unsigned long long held = now - cap_mod_down_ms;
                    if (held >= 20 && held <= 1500) {
                        FinishCapture(s, capture, cap_mod_candidate, 0);
                    }
                    cap_mod_candidate = 0;
                }
            }
        } else if (capture < 0) {
            int triggered[kHotkeySlots]{};
            int count = 0;
            {
                std::lock_guard<std::mutex> lock(s->hotkey_mutex);
                const int held_mods = ModsFromState(cur);
                for (int slot = 0; slot < kHotkeySlots; ++slot) {
                    const int vk = s->hotkey_vk[slot];
                    if (vk < 8 || vk >= 256) continue;
                    if (!(cur[vk] != 0 && prev[vk] == 0)) continue;
                    const int mods = s->hotkey_mods[slot];
                    if (mods != 0 && (held_mods & mods) != mods) continue;
                    triggered[count++] = slot;
                }
            }
            if (count > 0) {
                std::lock_guard<std::mutex> api_lock(g_api_mutex);
                if (g_state == s) {
                    for (int i = 0; i < count; ++i) TriggerSlot(*s, triggered[i], "hotkey");
                }
            }
        }
        if (now - last_safety >= 250) {
            last_safety = now;
            const int limit = s->b_auto_off_seconds;
            if (limit > 0) {
                std::unique_lock<std::mutex> api_lock(g_api_mutex, std::try_to_lock);
                if (api_lock.owns_lock() && g_state == s) {
                    for (int i = 0; i < kCfgCount; ++i) {
                        if (kCfgTable[i].type != CfgType::Bool || !IsBKey(i)) continue;
                        double value = 0.0;
                        unsigned long long since = 0;
                        {
                            std::lock_guard<std::mutex> lock(s->cfg_mutex);
                            value = s->cfg[i];
                            since = s->b_on_since[i];
                        }
                        if (value != 0.0 && since != 0 &&
                            now - since >= static_cast<unsigned long long>(limit) * 1000ULL) {
                            LogLine("[safety] auto-off %s after %d s (B-tier short-time limit)",
                                    kCfgTable[i].key, limit);
                            SetValueInternal(*s, i, 0.0);
                        }
                    }
                }
            }
        }
        std::memcpy(prev, cur, sizeof(prev));
    }
}

void StartHotkeyThread(CoreState& s) {
    s.stop_hotkey.store(false, std::memory_order_release);
    if (s.hotkey_thread.joinable()) s.hotkey_thread.join();
    s.hotkey_thread = std::thread(HotkeyLoop, &s);
}

void StopHotkeyThread(CoreState& s) {
    s.stop_hotkey.store(true, std::memory_order_release);
    if (s.hotkey_thread.joinable()) s.hotkey_thread.join();
}

// ---------------------------------------------------------------------------------------------
// Lua host helpers
// ---------------------------------------------------------------------------------------------

bool ScanLuaLocked(CoreState& s, bool log_results) {
    s.lua.LocateModule();
    s.lua.LocateLua();
    const bool executable = !s.lua.base_funcs().empty() && s.lua.CaptureTargetsExecutable();
    if (executable) s.lua.ResolveLuaApi();
    if (log_results) {
        LogLine("[scan] module base=0x%llx size=0x%zx sections=%zu regions=%zu base_funcs=%zu "
                "loadedlibs=%zu api_ready=%d targets_executable=%d protect=0x%lx",
                static_cast<unsigned long long>(s.lua.base()), s.lua.image_size(),
                s.lua.section_count(), s.lua.region_count(), s.lua.base_funcs().size(),
                s.lua.loadedlibs().size(), s.lua.api_ready() ? 1 : 0, executable ? 1 : 0,
                s.lua.CaptureTargetProtection());
    }
    return executable;
}

bool InstallCaptureLocked(CoreState& s, bool log_wait) {
    if (s.lua.hook_installed()) return true;
    if (s.lua.base_funcs().empty()) return false;
    if (!s.lua.CaptureTargetsExecutable()) {
        if (log_wait) {
            LogLine("[lua] capture targets not executable yet (protect=0x%lx); waiting for the "
                    "game to unlock Lua code pages",
                    s.lua.CaptureTargetProtection());
        }
        return false;
    }
    if (!s.lua.api_ready() && !s.lua.ResolveLuaApi() && log_wait) {
        LogLine("[lua] lua api not resolved; capture will still record lua_State* but injection "
                "is disabled");
    }
    const std::wstring dir = s.provider_dir;
    const std::wstring lua_log = DataDirectory() + L"\\lua_console.log";
    RotateLogIfLarge(lua_log, 1024ULL * 1024ULL);
    s.lua.SetWrapperFactory([&s, dir, lua_log]() {
        return BuildWrapperSource(dir, lua_log, BuildCfgOverridesLiteral(s));
    });
    if (s.lua.InstallCaptureHook(s.provider_hook)) {
        SetStatus(s, s.lua.api_ready() ? "捕获钩子已安装，等待游戏调用 Lua"
                                       : "捕获钩子已安装，但 Lua API 解析失败（见日志）");
        return true;
    }
    SetStatus(s, "已定位 Lua，但捕获钩子安装失败");
    return false;
}

void RetryLoop(CoreState* s) {
    LogLine("[retry] background retry started; waiting for executable Lua code pages");
    unsigned attempts = 0;
    unsigned long long last_log = GetTickCount64();
    while (!s->stop_retry.load(std::memory_order_acquire)) {
        for (int i = 0; i < 30; ++i) {
            if (s->stop_retry.load(std::memory_order_acquire)) break;
            Sleep(100);
        }
        if (s->stop_retry.load(std::memory_order_acquire)) break;
        ++attempts;
        bool installed = false;
        {
            std::lock_guard<std::mutex> lock(s->lua_mutex);
            if (s->lua.hook_installed()) {
                installed = true;
            } else {
                if (s->lua.base_funcs().empty()) {
                    s->lua.LocateModule();
                    s->lua.LocateLua();
                }
                const bool ready = !s->lua.base_funcs().empty() && s->lua.CaptureTargetsExecutable();
                if (ready) {
                    LogLine("[retry] Lua code pages executable on attempt %u (protect=0x%lx); "
                            "installing capture hooks",
                            attempts, s->lua.CaptureTargetProtection());
                    installed = InstallCaptureLocked(*s, false);
                }
            }
        }
        if (installed) {
            LogLine("[retry] capture hooks installed after %u attempts", attempts);
            s->retry_running.store(false, std::memory_order_release);
            return;
        }
        const unsigned long long now = GetTickCount64();
        if (now - last_log >= 10000) {
            last_log = now;
            std::lock_guard<std::mutex> lock(s->lua_mutex);
            LogLine("[retry] attempt %u: base_funcs=%zu protect=0x%lx (still waiting)", attempts,
                    s->lua.base_funcs().size(), s->lua.CaptureTargetProtection());
        }
    }
    s->retry_running.store(false, std::memory_order_release);
}

void StopRetry(CoreState& s) {
    s.stop_retry.store(true, std::memory_order_release);
    if (s.retry_thread.joinable()) s.retry_thread.join();
    s.retry_running.store(false, std::memory_order_release);
}

void StartRetryLocked(CoreState& s) {
    if (s.retry_running.load(std::memory_order_acquire)) return;
    if (s.retry_thread.joinable()) s.retry_thread.join();
    s.stop_retry.store(false, std::memory_order_release);
    s.retry_thread = std::thread(RetryLoop, &s);
    s.retry_running.store(true, std::memory_order_release);
}

void StartWorker(CoreState& s, const char* label, std::function<void()> work) {
    std::lock_guard<std::mutex> lock(s.worker_mutex);
    if (s.worker.joinable()) s.worker.join();
    s.worker_busy.store(true, std::memory_order_release);
    s.worker = std::thread([&s, label, work = std::move(work)]() {
        LogLine("[worker] %s started", label);
        work();
        s.worker_busy.store(false, std::memory_order_release);
        LogLine("[worker] %s finished", label);
    });
}

void RequestRescan(CoreState& s) {
    StartWorker(s, "rescan", [&s]() {
        bool installed = false;
        bool skipped = false;
        {
            std::lock_guard<std::mutex> lock(s.lua_mutex);
            if (s.lua.hook_installed()) {
                LogLine("[scan] capture hook already installed; rescan skipped");
                skipped = true;
            } else {
                const bool executable = ScanLuaLocked(s, true);
                if (executable) {
                    installed = InstallCaptureLocked(s, true);
                } else if (!s.lua.base_funcs().empty()) {
                    LogLine("[scan] capture targets not executable yet (protect=0x%lx)",
                            s.lua.CaptureTargetProtection());
                }
            }
        }
        if (skipped) {
            SetStatus(s, "重新扫描完成（钩子已安装，已跳过）");
        } else if (installed) {
            SetStatus(s, "捕获钩子已安装，等待游戏调用 Lua");
        } else {
            SetStatus(s, "重新扫描完成（Lua 代码页尚不可执行）");
        }
    });
}

// First-time core initialization (refcount 0 -> 1). Caller holds g_api_mutex.
void InitializeCore(CoreState& s, const HostSlot& host) {
    LogInit(host.core);
    {
        std::lock_guard<std::mutex> lock(s.lua_mutex);
        s.provider_hook = host.hook;
        s.provider_dir = host.plugin_dir;
    }
    LoadSettings(s);
    LoadHotkeys(s);
    LoadSafety(s);
    {
        std::lock_guard<std::mutex> lock(s.cfg_mutex);
        const unsigned long long now = GetTickCount64();
        for (int i = 0; i < kCfgCount; ++i) {
            if (kCfgTable[i].type == CfgType::Bool && IsBKey(i) && s.cfg[i] != 0.0) {
                s.b_on_since[i] = now;
            }
        }
    }
    StartHotkeyThread(s);

    LogLine("[start] locating Lua in %s", WideToUtf8(LuaHost::kModuleName).c_str());
    bool executable = false;
    bool has_tables = false;
    unsigned long protect = 0;
    {
        std::lock_guard<std::mutex> lock(s.lua_mutex);
        executable = ScanLuaLocked(s, true);
        has_tables = !s.lua.base_funcs().empty();
        protect = s.lua.CaptureTargetProtection();
        if (has_tables) {
            for (const auto& entry : s.lua.base_funcs()) {
                LogLine("[lua] luaB_%-16s 0x%llx", entry.name.c_str(),
                        static_cast<unsigned long long>(entry.func));
            }
        }
        for (const auto& entry : s.lua.loadedlibs()) {
            LogLine("[lua] luaopen_%-12s 0x%llx", entry.name.c_str(),
                    static_cast<unsigned long long>(entry.func));
        }
    }

    bool installed = false;
    if (!has_tables) {
        SetStatus(s, "尚未找到 Lua 5.4.3 函数表（游戏镜像可能仍加密）");
        LogLine("[start] base_funcs not found; capture hook not installed");
    } else if (!executable) {
        LogLine("[start] Lua code pages are not executable yet (protect=0x%lx); waiting for the "
                "game to unlock them",
                protect);
        SetStatus(s, "已定位 Lua，等待代码页解锁为可执行");
    } else {
        std::lock_guard<std::mutex> lock(s.lua_mutex);
        installed = InstallCaptureLocked(s, true);
    }
    if (!installed) {
        std::lock_guard<std::mutex> lock(s.lua_mutex);
        StartRetryLocked(s);
    }
    RefreshModuleState();
}

// Hand a stopped provider's role to the next active plugin. Caller holds g_api_mutex.
void SwitchProviderLocked(CoreState& s) {
    const HostSlot& next = s.hosts.front();
    LogInit(next.core);
    std::lock_guard<std::mutex> lock(s.lua_mutex);
    s.provider_hook = next.hook;
    s.provider_dir = next.plugin_dir;
    if (!s.lua.hook_installed()) return;
    LogLine("[core] provider changed; reinstalling capture hooks with %s", next.plugin_id.c_str());
    s.lua.ReleaseHook();
    if (!InstallCaptureLocked(s, true)) StartRetryLocked(s);
}

void TeardownLocked(CoreState& s) {
    StopHotkeyThread(s);
    StopRetry(s);
    {
        std::lock_guard<std::mutex> lock(s.worker_mutex);
        if (s.worker.joinable()) s.worker.join();
    }
    {
        std::lock_guard<std::mutex> lock(s.lua_mutex);
        s.lua.ReleaseHook();
    }
    if (s.cfg_dirty.load(std::memory_order_acquire)) SaveSettings(s);
    LogShutdown();
}

}  // namespace

extern "C" {

int sp_core_acquire(const SpCoreHostV1* host) {
    if (host == nullptr || host->struct_size < sizeof(SpCoreHostV1) ||
        host->api_version != SP_CORE_API_VERSION || host->plugin_id == nullptr) {
        return -1;
    }
    std::lock_guard<std::mutex> lock(g_api_mutex);
    HostSlot slot;
    slot.plugin_id = host->plugin_id;
    slot.core = static_cast<const BacklaneCoreServiceV1*>(host->core_service);
    slot.hook = static_cast<const BacklaneHookServiceV2*>(host->hook_service);
    if (host->plugin_dir_utf8 != nullptr) slot.plugin_dir = Utf8ToWide(host->plugin_dir_utf8);
    if (g_state == nullptr) {
        auto* state = new (std::nothrow) CoreState();
        if (state == nullptr) return -2;
        g_state = state;
        state->hosts.push_back(slot);
        LogLine("[core] acquire by %s (refs=1) dir=%s", slot.plugin_id.c_str(),
                WideToUtf8(slot.plugin_dir).c_str());
        InitializeCore(*state, slot);
        return 0;
    }
    for (const auto& existing : g_state->hosts) {
        if (existing.plugin_id == slot.plugin_id) return 0;
    }
    g_state->hosts.push_back(slot);
    LogLine("[core] acquire by %s (refs=%zu)", slot.plugin_id.c_str(), g_state->hosts.size());
    // A new category plugin DLL was just loaded: refresh core state.
    RefreshModuleState();
    return 0;
}

int sp_core_release(const char* plugin_id) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return 0;
    if (plugin_id == nullptr) return -1;
    auto it = s->hosts.begin();
    while (it != s->hosts.end() && it->plugin_id != plugin_id) ++it;
    if (it == s->hosts.end()) return 0;
    const bool was_provider = it == s->hosts.begin();
    s->hosts.erase(it);
    if (s->hosts.empty()) {
        LogLine("[core] last release by %s; stopping", plugin_id);
        TeardownLocked(*s);
        delete s;
        g_state = nullptr;
        return 0;
    }
    LogLine("[core] release by %s (refs=%zu)", plugin_id, s->hosts.size());
    if (was_provider) SwitchProviderLocked(*s);
    return 0;
}

int sp_core_get_status(SpCoreStatusV1* out) {
    if (out == nullptr || out->struct_size < sizeof(SpCoreStatusV1)) return -1;
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    const uint32_t struct_size = out->struct_size;
    std::memset(out, 0, sizeof(*out));
    out->struct_size = struct_size;
    std::string effect;
    {
        std::lock_guard<std::mutex> lua_lock(s->lua_mutex);
        out->inject = static_cast<int32_t>(s->lua.inject_status());
        out->api_ready = s->lua.api_ready() ? 1 : 0;
        out->hooks_installed = s->lua.hook_installed() ? 1 : 0;
        out->tick_registered = s->lua.tick_registered() ? 1 : 0;
        out->inject_attempts = s->lua.inject_attempts();
        out->capture_calls = s->lua.capture_calls();
        out->runtime_ticks = s->lua.runtime_ticks();
        const std::string& label = s->lua.hook_label();
        std::snprintf(out->hook_label, sizeof(out->hook_label), "%s", label.c_str());
        effect = s->lua.last_effect();
    }
    out->worker_busy = s->worker_busy.load(std::memory_order_acquire) ? 1 : 0;
    std::lock_guard<std::mutex> status_lock(s->status_mutex);
    std::snprintf(out->status_text, sizeof(out->status_text), "%s", s->status_text.c_str());
    std::snprintf(out->effect_text, sizeof(out->effect_text), "%s", effect.c_str());
    return 0;
}

int sp_core_get_value(int index, double* out) {
    if (out == nullptr || index < 0 || index >= kCfgCount) return -1;
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    std::lock_guard<std::mutex> cfg_lock(s->cfg_mutex);
    *out = s->cfg[index];
    return 0;
}

int sp_core_set_value(int index, double value) {
    if (index < 0 || index >= kCfgCount) return -1;
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    return SetValueInternal(*s, index, value);
}

int sp_core_save(void) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    SaveSettings(*s);
    return 0;
}

int sp_core_rescan(void) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    if (s->worker_busy.load(std::memory_order_acquire)) return 0;
    RequestRescan(*s);
    return 1;
}

void sp_core_page_frame(int group, const void* ui) {
    if (group < 0 || group >= static_cast<int>(CfgGroup::Count)) return;
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return;
    if (s->page_logged[group].exchange(true, std::memory_order_acq_rel)) return;
    LogLine("[draw] first page frame group=%d (ui=%p)", group, ui);
}

int sp_core_reset_defaults(int group) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    if (group < -1 || group >= static_cast<int>(CfgGroup::Count)) return -1;
    return ResetDefaultsInternal(*s, group);
}

int sp_core_all_off(void) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    return AllOffInternal(*s);
}

int sp_core_get_hotkey(int slot) {
    if (slot < 0 || slot >= kHotkeySlots) return -1;
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    std::lock_guard<std::mutex> hotkey_lock(s->hotkey_mutex);
    return s->hotkey_vk[slot];
}

int sp_core_get_hotkey_mods(int slot) {
    if (slot < 0 || slot >= kHotkeySlots) return -1;
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    std::lock_guard<std::mutex> hotkey_lock(s->hotkey_mutex);
    return s->hotkey_mods[slot];
}

int sp_core_begin_hotkey_capture(int slot) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    if (slot < 0) {
        s->hotkey_capture.store(-1, std::memory_order_release);
        LogLine("[hotkey] capture cancelled");
        return 0;
    }
    if (slot >= kHotkeySlots) return -1;
    s->hotkey_capture.store(slot, std::memory_order_release);
    LogLine("[hotkey] capture begin slot=%d", slot);
    return 0;
}

int sp_core_get_hotkey_capture(void) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    return s->hotkey_capture.load(std::memory_order_acquire);
}

int sp_core_run_action(int slot) {
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    return TriggerSlot(*s, slot, "action");
}

int sp_core_clear_hotkey(int slot) {
    if (slot < 0 || slot >= kHotkeySlots) return -1;
    std::lock_guard<std::mutex> lock(g_api_mutex);
    CoreState* s = g_state;
    if (s == nullptr) return -1;
    {
        std::lock_guard<std::mutex> hotkey_lock(s->hotkey_mutex);
        s->hotkey_vk[slot] = 0;
        s->hotkey_mods[slot] = 0;
    }
    if (s->hotkey_capture.load(std::memory_order_acquire) == slot) {
        s->hotkey_capture.store(-1, std::memory_order_release);
    }
    SaveHotkeys(*s);
    LogLine("[hotkey] cleared slot=%d", slot);
    return 0;
}

}  // extern "C"

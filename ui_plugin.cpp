// Thin Backlane plugin DLL for one feature category (战斗/移动/世界/自动/显示).
// Compiled five times with SP_PLUGIN_GROUP = 0..4. Each instance loads the shared
// SpBridgeCore.dll (single instance per process, reference counted by plugin id) and only
// draws the switches of its own category inside the Backlane plugin detail view.
#include "backlane/sdk/cpp.hpp"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <new>
#include <string>
#include <string_view>

#include "src/cfg_table.h"
#include "src/cfg_ui.h"
#include "src/core_api.h"

#ifndef SP_PLUGIN_GROUP
#error "SP_PLUGIN_GROUP must be defined (0=Combat 1=Movement 2=World 3=Automation 4=Display)"
#endif

namespace {

using namespace spbridge;

struct CategoryDef {
    const char* id;
    const char* name;
    const char* description;
    CfgGroup group;
};

constexpr CategoryDef kCategories[] = {
    {"spbridge.combat", "战斗", "一击、无敌、资源、攻速与保命。", CfgGroup::Combat},
    {"spbridge.movement", "移动", "加速、飞行、穿墙、跳跃与坐骑。", CfgGroup::Movement},
    {"spbridge.world", "世界", "遭遇、迷雾、地图传送、雷达与收集。", CfgGroup::World},
    {"spbridge.automation", "自动", "收集、开箱、解锁、解谜与对话。", CfgGroup::Automation},
    {"spbridge.display", "显示", "视野、HUD 与人群显示。", CfgGroup::Display},
};

constexpr int kPluginGroup = SP_PLUGIN_GROUP;
static_assert(kPluginGroup >= 0 && kPluginGroup < static_cast<int>(CfgGroup::Count),
              "SP_PLUGIN_GROUP out of range");
constexpr const CategoryDef& Def() { return kCategories[kPluginGroup]; }

constexpr const char* kPluginAuthor = "AI";
constexpr const char* kPluginVersion = "1.0.2";
constexpr const char* kPageTitle = "功能开关";

struct CoreApi {
    HMODULE module{};
    SpCoreAcquireFn acquire{};
    SpCoreReleaseFn release{};
    SpCoreGetStatusFn get_status{};
    SpCoreGetValueFn get_value{};
    SpCoreSetValueFn set_value{};
    SpCoreSaveFn save{};
    SpCoreRescanFn rescan{};
    SpCorePageFrameFn page_frame{};
    SpCoreResetDefaultsFn reset_defaults{};
    SpCoreAllOffFn all_off{};
    SpCoreGetHotkeyFn get_hotkey{};
    SpCoreGetHotkeyModsFn get_hotkey_mods{};
    SpCoreBeginHotkeyCaptureFn begin_hotkey_capture{};
    SpCoreGetHotkeyCaptureFn get_hotkey_capture{};
    SpCoreRunActionFn run_action{};
    SpCoreClearHotkeyFn clear_hotkey{};
};

struct PluginContext {
    const BacklaneCoreServiceV1* core{};
    const BacklaneUiServiceV1* ui{};
    const BacklaneHookServiceV2* hook{};
    std::wstring plugin_dir;
    CoreApi api;
    std::atomic<bool> acquired{false};
    std::atomic<bool> page_logged{false};
};

PluginContext* g_plugin = nullptr;

BacklaneStringViewV1 View(const char* text) {
    return BacklaneStringViewV1{text, std::strlen(text)};
}

std::wstring QueryPluginDirectory(const BacklaneCoreServiceV1* core) {
    if (core == nullptr || core->plugin_directory == nullptr) return {};
    char buffer[1024]{};
    size_t size = sizeof(buffer);
    const BacklaneStatusV1 status = core->plugin_directory(core->user, buffer, &size);
    if (status.code != BACKLANE_STATUS_V1_OK || size <= 1) return {};
    const size_t length = (size < sizeof(buffer) && buffer[size - 1] == '\0') ? size - 1 : size;
    const int wide_length = MultiByteToWideChar(CP_UTF8, 0, buffer, static_cast<int>(length), nullptr, 0);
    if (wide_length <= 0) return {};
    std::wstring wide(static_cast<size_t>(wide_length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, buffer, static_cast<int>(length), wide.data(), wide_length);
    return wide;
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string utf8(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), length,
                        nullptr, nullptr);
    return utf8;
}

// Locates the single shared SpBridgeCore.dll: already loaded in this process, or beside the
// plugin package, or in the Backlane runtime root (two levels above the plugin package).
// Always takes its own module reference (LoadLibraryW) so the core stays loaded while any
// category plugin is active and unloads when the last one is released.
bool LoadCoreApi(CoreApi& api, const std::wstring& plugin_dir) {
    if (api.module != nullptr) return true;
    std::wstring core_path;
    if (HMODULE loaded = GetModuleHandleW(L"SpBridgeCore.dll")) {
        wchar_t loaded_path[MAX_PATH * 2]{};
        if (GetModuleFileNameW(loaded, loaded_path, static_cast<DWORD>(std::size(loaded_path))) > 0) {
            core_path = loaded_path;
        }
    }
    if (core_path.empty() && !plugin_dir.empty()) {
        const wchar_t* const relative[] = {L"\\SpBridgeCore.dll", L"\\..\\SpBridgeCore.dll",
                                           L"\\..\\..\\SpBridgeCore.dll",
                                           L"\\..\\core\\SpBridgeCore.dll"};
        for (const wchar_t* rel : relative) {
            const std::wstring candidate = plugin_dir + rel;
            wchar_t full[MAX_PATH * 2]{};
            if (GetFullPathNameW(candidate.c_str(), static_cast<DWORD>(std::size(full)), full,
                                 nullptr) == 0) {
                continue;
            }
            if (GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) continue;
            core_path = full;
            break;
        }
    }
    if (core_path.empty()) return false;
    HMODULE module = LoadLibraryW(core_path.c_str());
    if (module == nullptr) return false;
    api.module = module;
    api.acquire = reinterpret_cast<SpCoreAcquireFn>(GetProcAddress(module, "sp_core_acquire"));
    api.release = reinterpret_cast<SpCoreReleaseFn>(GetProcAddress(module, "sp_core_release"));
    api.get_status = reinterpret_cast<SpCoreGetStatusFn>(GetProcAddress(module, "sp_core_get_status"));
    api.get_value = reinterpret_cast<SpCoreGetValueFn>(GetProcAddress(module, "sp_core_get_value"));
    api.set_value = reinterpret_cast<SpCoreSetValueFn>(GetProcAddress(module, "sp_core_set_value"));
    api.save = reinterpret_cast<SpCoreSaveFn>(GetProcAddress(module, "sp_core_save"));
    api.rescan = reinterpret_cast<SpCoreRescanFn>(GetProcAddress(module, "sp_core_rescan"));
    api.page_frame = reinterpret_cast<SpCorePageFrameFn>(GetProcAddress(module, "sp_core_page_frame"));
    api.reset_defaults =
        reinterpret_cast<SpCoreResetDefaultsFn>(GetProcAddress(module, "sp_core_reset_defaults"));
    api.all_off = reinterpret_cast<SpCoreAllOffFn>(GetProcAddress(module, "sp_core_all_off"));
    api.get_hotkey =
        reinterpret_cast<SpCoreGetHotkeyFn>(GetProcAddress(module, "sp_core_get_hotkey"));
    api.get_hotkey_mods = reinterpret_cast<SpCoreGetHotkeyModsFn>(
        GetProcAddress(module, "sp_core_get_hotkey_mods"));
    api.begin_hotkey_capture = reinterpret_cast<SpCoreBeginHotkeyCaptureFn>(
        GetProcAddress(module, "sp_core_begin_hotkey_capture"));
    api.get_hotkey_capture = reinterpret_cast<SpCoreGetHotkeyCaptureFn>(
        GetProcAddress(module, "sp_core_get_hotkey_capture"));
    api.run_action =
        reinterpret_cast<SpCoreRunActionFn>(GetProcAddress(module, "sp_core_run_action"));
    api.clear_hotkey =
        reinterpret_cast<SpCoreClearHotkeyFn>(GetProcAddress(module, "sp_core_clear_hotkey"));
    if (api.acquire == nullptr || api.release == nullptr || api.get_status == nullptr ||
        api.get_value == nullptr || api.set_value == nullptr || api.save == nullptr ||
        api.rescan == nullptr || api.page_frame == nullptr || api.reset_defaults == nullptr ||
        api.all_off == nullptr || api.get_hotkey == nullptr || api.get_hotkey_mods == nullptr ||
        api.begin_hotkey_capture == nullptr ||
        api.get_hotkey_capture == nullptr || api.run_action == nullptr ||
        api.clear_hotkey == nullptr) {
        FreeLibrary(module);
        api = {};
        return false;
    }
    return true;
}

const char* InjectLabel(int inject) {
    switch (inject) {
        case 0: return "未开始";
        case 1: return "等待环境";
        case 2: return "注入中";
        case 3: return "已注入";
        case 4: return "失败（见日志）";
        default: return "未知";
    }
}

// ---------------------------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------------------------

BacklaneStatusV1 BACKLANE_CALL Load(const BacklaneHostApiV1* host, void** context) {
    if (host == nullptr || context == nullptr) {
        return {BACKLANE_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    }
    *context = nullptr;
    const backlane::sdk::Host view(host);
    const auto core = view.Query<BacklaneCoreServiceV1>(
        BACKLANE_CORE_SERVICE_V1_ID, BACKLANE_CORE_SERVICE_V1_VERSION);
    const auto ui = view.Query<BacklaneUiServiceV1>(
        BACKLANE_UI_SERVICE_V1_ID, BACKLANE_UI_SERVICE_V1_VERSION);
    if (!core) return {BACKLANE_STATUS_V1_UNAVAILABLE, 0, {}};

    auto* ctx = new (std::nothrow) PluginContext();
    if (ctx == nullptr) return {BACKLANE_STATUS_V1_FAILED, 0, {}};
    ctx->core = core.get();
    ctx->ui = ui.get();
    ctx->plugin_dir = QueryPluginDirectory(ctx->core);
    const auto hook = view.Query<BacklaneHookServiceV2>(
        BACKLANE_HOOK_SERVICE_V1_ID, BACKLANE_HOOK_SERVICE_V2_VERSION);
    ctx->hook = hook.get();
    g_plugin = ctx;
    *context = ctx;
    return backlane::sdk::Ok();
}

BacklaneStatusV1 BACKLANE_CALL Start(void* context) {
    auto* ctx = static_cast<PluginContext*>(context);
    if (ctx == nullptr) return {BACKLANE_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    if (ctx->acquired.load(std::memory_order_acquire)) return backlane::sdk::Ok();
    if (!LoadCoreApi(ctx->api, ctx->plugin_dir)) return {BACKLANE_STATUS_V1_FAILED, 0, {}};
    const std::string dir_utf8 = WideToUtf8(ctx->plugin_dir);
    SpCoreHostV1 host{};
    host.struct_size = sizeof(host);
    host.api_version = SP_CORE_API_VERSION;
    host.core_service = ctx->core;
    host.hook_service = ctx->hook;
    host.plugin_id = Def().id;
    host.plugin_dir_utf8 = dir_utf8.c_str();
    if (ctx->api.acquire(&host) != 0) return {BACKLANE_STATUS_V1_FAILED, 0, {}};
    ctx->acquired.store(true, std::memory_order_release);
    return backlane::sdk::Ok();
}

BacklaneStatusV1 BACKLANE_CALL Stop(void* context, std::uint32_t) {
    auto* ctx = static_cast<PluginContext*>(context);
    if (ctx == nullptr) return {BACKLANE_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    if (ctx->acquired.exchange(false, std::memory_order_acq_rel) && ctx->api.release != nullptr) {
        ctx->api.release(Def().id);
    }
    return backlane::sdk::Ok();
}

void BACKLANE_CALL Unload(void* context) {
    auto* ctx = static_cast<PluginContext*>(context);
    if (ctx == nullptr) return;
    if (ctx->acquired.exchange(false, std::memory_order_acq_rel) && ctx->api.release != nullptr) {
        ctx->api.release(Def().id);
    }
    if (ctx->api.module != nullptr) {
        FreeLibrary(ctx->api.module);
        ctx->api = {};
    }
    if (g_plugin == ctx) g_plugin = nullptr;
    delete ctx;
}

void BACKLANE_CALL Update(void*, double) {}

// ---------------------------------------------------------------------------------------------
// Hotkey helpers
// ---------------------------------------------------------------------------------------------

std::string VkName(int vk) {
    if (vk <= 0) return "未设置";
    switch (vk) {
        case 0x08: return "Backspace";
        case 0x09: return "Tab";
        case 0x0D: return "Enter";
        case 0x13: return "Pause";
        case 0x14: return "CapsLock";
        case 0x1B: return "Esc";
        case 0x20: return "空格";
        case 0x21: return "PageUp";
        case 0x22: return "PageDown";
        case 0x23: return "End";
        case 0x24: return "Home";
        case 0x25: return "←";
        case 0x26: return "↑";
        case 0x27: return "→";
        case 0x28: return "↓";
        case 0x2D: return "Insert";
        case 0x2E: return "Delete";
        case 0x90: return "NumLock";
        case 0x91: return "ScrollLock";
        case 0xBA: return ";";
        case 0xBB: return "=";
        case 0xBC: return ",";
        case 0xBD: return "-";
        case 0xBE: return ".";
        case 0xBF: return "/";
        case 0xC0: return "`";
        case 0xDB: return "[";
        case 0xDC: return "\\";
        case 0xDD: return "]";
        case 0xDE: return "'";
        default: break;
    }
    if (vk >= 0x70 && vk <= 0x87) {
        char buf[8]{};
        std::snprintf(buf, sizeof(buf), "F%d", vk - 0x70 + 1);
        return buf;
    }
    if (vk >= 0x30 && vk <= 0x39) return std::string(1, static_cast<char>('0' + (vk - 0x30)));
    if (vk >= 0x41 && vk <= 0x5A) return std::string(1, static_cast<char>('A' + (vk - 0x41)));
    if (vk >= 0x60 && vk <= 0x69) {
        char buf[8]{};
        std::snprintf(buf, sizeof(buf), "Num%d", vk - 0x60);
        return buf;
    }
    if (vk >= 0x6A && vk <= 0x6F) {
        static const char* const kOps[] = {"Num*", "Num+", "NumEnter", "Num-", "Num.", "Num/"};
        return kOps[vk - 0x6A];
    }
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "VK_0x%02X", vk);
    return buf;
}

// Display name for a bound key including modifiers ("Ctrl+F9", "Ctrl", "未设置").
std::string HotkeyName(const CoreApi& api, int slot) {
    const int vk = api.get_hotkey(slot);
    if (vk <= 0) return "--";
    const int mods = api.get_hotkey_mods != nullptr ? api.get_hotkey_mods(slot) : 0;
    std::string name;
    if ((mods & 1) != 0) name += "Ctrl+";
    if ((mods & 2) != 0) name += "Shift+";
    if ((mods & 4) != 0) name += "Alt+";
    name += VkName(vk);
    return name;
}

// Compact inline hotkey chip placed on the same row as a checkbox/action button.
// Every label carries a unique "##sp_hk_*" suffix: ImGui derives widget IDs from the label,
// so repeated "设置"/"清除" labels would otherwise collide and clicks would hit the wrong row.
void DrawHotkeyChip(const BacklaneUiServiceV1* ui, const CoreApi& api, int slot, int capture,
                    const char* uid) {
    char label[192]{};
    if (capture == slot) {
        std::snprintf(label, sizeof(label), "按键…##sp_hk_wait_%s_%d", uid, slot);
        if (ui->button(ui->user, View(label), 0, 0)) api.begin_hotkey_capture(-1);
        ui->same_line(ui->user, 0, 4);
        std::snprintf(label, sizeof(label), "取消##sp_hk_cancel_%s_%d", uid, slot);
        if (ui->button(ui->user, View(label), 0, 0)) api.begin_hotkey_capture(-1);
        return;
    }
    const std::string name = HotkeyName(api, slot);
    std::snprintf(label, sizeof(label), "键: %s##sp_hk_set_%s_%d", name.c_str(), uid, slot);
    if (ui->button(ui->user, View(label), 0, 0)) api.begin_hotkey_capture(slot);
    if (api.get_hotkey(slot) > 0) {
        ui->same_line(ui->user, 0, 4);
        std::snprintf(label, sizeof(label), "清##sp_hk_clr_%s_%d", uid, slot);
        if (ui->button(ui->user, View(label), 0, 0)) api.clear_hotkey(slot);
    }
}

// ---------------------------------------------------------------------------------------------
// Inline page rendered inside the Backlane plugin detail view (descriptor on_page).
// ---------------------------------------------------------------------------------------------

void BACKLANE_CALL DrawPage(void* context, const BacklaneUiServiceV1* ui) {
    auto* ctx = static_cast<PluginContext*>(context);
    if (ctx == nullptr || ui == nullptr) return;
    if (ui->text == nullptr || ui->separator == nullptr || ui->button == nullptr ||
        ui->same_line == nullptr || ui->checkbox == nullptr || ui->slider_float == nullptr ||
        ui->input_double == nullptr) {
        return;
    }
    const CoreApi& api = ctx->api;
    if (api.get_status == nullptr) return;
    if (!ctx->page_logged.exchange(true, std::memory_order_acq_rel)) {
        api.page_frame(kPluginGroup, static_cast<const void*>(ui));
    }

    SpCoreStatusV1 st{};
    st.struct_size = sizeof(st);
    if (api.get_status(&st) != 0) return;
    const bool busy = st.worker_busy != 0;
    const int capture = api.get_hotkey_capture();

    char buffer[320]{};
    const char* state = st.inject == 3 ? (st.tick_registered ? "运行中" : "已连接")
                                       : InjectLabel(st.inject);
    if (st.effect_text[0] != '\0') {
        std::snprintf(buffer, sizeof(buffer), "%s · OnTick %llu · 效果：%s", state,
                      static_cast<unsigned long long>(st.runtime_ticks), st.effect_text);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%s · OnTick %llu", state,
                      static_cast<unsigned long long>(st.runtime_ticks));
    }
    ui->text(ui->user, View(buffer));
    // "未开始" is already self-explanatory; only surface status text when scanning or failed.
    if (st.status_text[0] != '\0' && (busy || st.inject == 4)) {
        ui->text(ui->user, View(st.status_text));
    }

    // One compact action row: [全部关闭] [热键: …] [恢复默认] [地图传送] [热键: …]
    if (ui->button(ui->user, View("全部关闭##sp_act_alloff"), 0, 0)) api.all_off();
    ui->same_line(ui->user, 0, 8);
    DrawHotkeyChip(ui, api, SP_CORE_HOTKEY_ALL_OFF, capture, "actall");
    ui->same_line(ui->user, 0, 12);
    if (ui->button(ui->user, View("恢复默认##sp_act_reset"), 0, 0)) {
        api.reset_defaults(kPluginGroup);
    }
    if constexpr (kPluginGroup == static_cast<int>(CfgGroup::World)) {
        ui->same_line(ui->user, 0, 12);
        if (ui->button(ui->user, View("地图传送##sp_act_maptp"), 0, 0)) {
            api.run_action(SP_CORE_HOTKEY_MAP_TP);
        }
        ui->same_line(ui->user, 0, 8);
        DrawHotkeyChip(ui, api, SP_CORE_HOTKEY_MAP_TP, capture, "actmap");
    }
    if constexpr (kPluginGroup == static_cast<int>(CfgGroup::Combat)) {
        ui->same_line(ui->user, 0, 12);
        if (ui->button(ui->user, View("目标攻击力##sp_act_atk"), 0, 0)) {
            api.run_action(SP_CORE_HOTKEY_ATK);
        }
        ui->same_line(ui->user, 0, 8);
        DrawHotkeyChip(ui, api, SP_CORE_HOTKEY_ATK, capture, "actatk");
    }
    if (st.inject != 3) {
        ui->same_line(ui->user, 0, 12);
        if (ui->button(ui->user, View("重新扫描##sp_act_rescan"), 0, 0) && !busy) api.rescan();
    }
    if (capture >= 0) {
        ui->text(ui->user, View("按键中…（可加 Ctrl/Shift/Alt；Esc 清除）"));
    }
    if constexpr (kPluginGroup == static_cast<int>(CfgGroup::World)) {
        ui->text(ui->user, View("地图传送需先打开大地图"));
    }
    if constexpr (kPluginGroup == static_cast<int>(CfgGroup::Combat)) {
        ui->text(ui->user, View("目标攻击力：一次性将攻击力设为 999999，高风险，谨慎使用"));
    }
    ui->separator(ui->user);

    for (int i = 0; i < kCfgCount; ++i) {
        if (kCfgUiTable[i].group != Def().group) continue;
        double raw = 0.0;
        if (api.get_value(i, &raw) != 0) continue;
        const CfgEntry& entry = kCfgTable[i];
        const CfgUiEntry& item = kCfgUiTable[i];
        if (std::strcmp(entry.key, "collectFilter") == 0) {
            static const char* const kModes[3] = {"宝箱", "收集物", "全部"};
            int cur = static_cast<int>(std::llround(raw));
            if (cur < 0) cur = 0;
            if (cur > 2) cur = 2;
            ui->text(ui->user, View("收集挡位"));
            for (int m = 0; m < 3; ++m) {
                ui->same_line(ui->user, 0, 6);
                char label[64]{};
                if (ui->button_selected != nullptr) {
                    std::snprintf(label, sizeof(label), "%s##sp_cf_%d", kModes[m], m);
                    if (ui->button_selected(ui->user, View(label), 0, 0, cur == m ? 1 : 0, 1)) {
                        api.set_value(i, static_cast<double>(m));
                    }
                } else {
                    std::snprintf(label, sizeof(label), "%s%s##sp_cf_%d", cur == m ? "● " : "",
                                  kModes[m], m);
                    if (ui->button(ui->user, View(label), 0, 0)) {
                        api.set_value(i, static_cast<double>(m));
                    }
                }
            }
            continue;
        }
        if (entry.type == CfgType::Bool) {
            int value = raw != 0.0 ? 1 : 0;
            if (ui->checkbox(ui->user, View(item.label), &value)) {
                api.set_value(i, value != 0 ? 1.0 : 0.0);
            }
            // The map teleport switch and perfect dodge use dedicated action slots so the
            // original 0..61 cfg hotkey slots stay stable.
            int slot = i;
            if (std::strcmp(entry.key, "bigMapCtrlTp") == 0) {
                slot = SP_CORE_HOTKEY_MAP_TP;
            } else if (std::strcmp(entry.key, "forcePerfectDodge") == 0) {
                slot = SP_CORE_HOTKEY_FORCE_DODGE;
            }
            ui->same_line(ui->user, 0, 16);
            DrawHotkeyChip(ui, api, slot, capture, "row");
        } else if (entry.type == CfgType::Int) {
            // Clamped integer entries use a slider with the same range as core.cpp;
            // unbounded integer entries keep the compact numeric input.
            if (item.max_value > item.min_value) {
                float value = static_cast<float>(raw);
                if (ui->slider_float(ui->user, View(item.label), &value, item.min_value,
                                     item.max_value)) {
                    api.set_value(i, std::round(static_cast<double>(value)));
                }
            } else {
                double value = raw;
                if (ui->input_double(ui->user, View(item.label), &value, item.step, item.fast_step)) {
                    api.set_value(i, static_cast<double>(static_cast<long long>(value)));
                }
            }
        } else {
            float value = static_cast<float>(raw);
            if (ui->slider_float(ui->user, View(item.label), &value, item.min_value,
                                 item.max_value)) {
                api.set_value(i, std::round(static_cast<double>(value) * 1000.0) / 1000.0);
            }
        }
    }
    ui->text(ui->user, View(" "));
}

}  // namespace

BACKLANE_SDK_EXPORT BacklaneStatusV1 BACKLANE_CALL BacklanePluginEntryV1(
    BacklanePluginDescriptorV1* descriptor) {
    if (descriptor == nullptr || descriptor->struct_size < sizeof(*descriptor)) {
        return {BACKLANE_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    }
    *descriptor = {
        sizeof(*descriptor), BACKLANE_PLUGIN_API_V1_MAJOR, BACKLANE_PLUGIN_API_V1_MINOR,
        backlane::sdk::StringView(Def().id),
        backlane::sdk::StringView(Def().name),
        backlane::sdk::StringView(kPluginAuthor),
        backlane::sdk::StringView(kPluginVersion),
        Load, Start, Stop, Unload, Update, nullptr, nullptr,
        backlane::sdk::StringView(kPageTitle), DrawPage};
    return backlane::sdk::Ok();
}

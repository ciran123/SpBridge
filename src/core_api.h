// Shared C ABI between SpBridgeCore.dll (injection, Lua runtime, cfg state) and the
// per-category Backlane plugin DLLs (thin UI shells). Both sides are built from the same
// source tree, so the struct layouts are compiled from this header on both sides.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SP_CORE_API_VERSION 1u

#if defined(SP_CORE_BUILD)
#define SP_CORE_API __declspec(dllexport)
#else
#define SP_CORE_API
#endif

typedef struct SpCoreHostV1 {
    uint32_t struct_size;
    uint32_t api_version;
    const void* core_service;    /* const BacklaneCoreServiceV1* */
    const void* hook_service;    /* const BacklaneHookServiceV2* */
    const char* plugin_id;       /* UTF-8 id of the calling plugin */
    const char* plugin_dir_utf8; /* package directory of the calling plugin */
} SpCoreHostV1;

typedef struct SpCoreStatusV1 {
    uint32_t struct_size;
    int32_t inject; /* 0 idle, 1 waiting, 2 injecting, 3 injected, 4 failed */
    int32_t api_ready;
    int32_t hooks_installed;
    int32_t tick_registered;
    int32_t worker_busy;
    uint32_t inject_attempts;
    uint32_t capture_calls;
    uint64_t runtime_ticks;
    char hook_label[64];
    char status_text[512];
    char effect_text[128]; /* Last Lua effect summary, kept separate for compact UI. */
} SpCoreStatusV1;

/* All functions return 0 on success and a negative value on error unless noted. */
SP_CORE_API int sp_core_acquire(const SpCoreHostV1* host);
SP_CORE_API int sp_core_release(const char* plugin_id);
SP_CORE_API int sp_core_get_status(SpCoreStatusV1* out);
SP_CORE_API int sp_core_get_value(int index, double* out);
SP_CORE_API int sp_core_set_value(int index, double value);
SP_CORE_API int sp_core_save(void);
/* Returns 1 when a rescan worker was started, 0 when one is already running. */
SP_CORE_API int sp_core_rescan(void);
/* Logs the first page frame of a category (diagnostic). */
SP_CORE_API void sp_core_page_frame(int group, const void* ui);

/* Hotkey slots:
 *   0..61  original cfg bool entries (index == slot)
 *   62     all-off action
 *   63     map teleport action
 *   64     perfect dodge toggle (cfg index 62)
 *   65     target attack one-shot action
 * Appended cfg entries keep the legacy slots unchanged so existing hotkeys.txt stays valid. */
#define SP_CORE_HOTKEY_ALL_OFF 62
#define SP_CORE_HOTKEY_MAP_TP 63
#define SP_CORE_HOTKEY_FORCE_DODGE 64
#define SP_CORE_HOTKEY_ATK 65
#define SP_CORE_HOTKEY_SLOTS 66

/* group: -1 = all entries, otherwise a CfgGroup value (0..4). Resets values to defaults. */
SP_CORE_API int sp_core_reset_defaults(int group);
/* Turns every boolean off and resets every value entry to its default, then saves. */
SP_CORE_API int sp_core_all_off(void);
/* Returns the virtual-key code bound to `slot`, 0 when unbound, negative on error. */
SP_CORE_API int sp_core_get_hotkey(int slot);
/* Modifier bits for the key returned by sp_core_get_hotkey: 1 = Ctrl, 2 = Shift, 4 = Alt. */
SP_CORE_API int sp_core_get_hotkey_mods(int slot);
/* Starts capturing the next key press for `slot` (slot < 0 cancels). */
SP_CORE_API int sp_core_begin_hotkey_capture(int slot);
/* Returns the slot currently waiting for a key press, or -1. */
SP_CORE_API int sp_core_get_hotkey_capture(void);
/* Runs the action bound to `slot` immediately (same code path as the hotkey). */
SP_CORE_API int sp_core_run_action(int slot);
/* Removes the key bound to `slot`. */
SP_CORE_API int sp_core_clear_hotkey(int slot);

typedef int (*SpCoreAcquireFn)(const SpCoreHostV1*);
typedef int (*SpCoreReleaseFn)(const char*);
typedef int (*SpCoreGetStatusFn)(SpCoreStatusV1*);
typedef int (*SpCoreGetValueFn)(int, double*);
typedef int (*SpCoreSetValueFn)(int, double);
typedef int (*SpCoreSaveFn)(void);
typedef int (*SpCoreRescanFn)(void);
typedef void (*SpCorePageFrameFn)(int, const void*);
typedef int (*SpCoreResetDefaultsFn)(int);
typedef int (*SpCoreAllOffFn)(void);
typedef int (*SpCoreGetHotkeyFn)(int);
typedef int (*SpCoreGetHotkeyModsFn)(int);
typedef int (*SpCoreBeginHotkeyCaptureFn)(int);
typedef int (*SpCoreGetHotkeyCaptureFn)(void);
typedef int (*SpCoreRunActionFn)(int);
typedef int (*SpCoreClearHotkeyFn)(int);

#ifdef __cplusplus
}
#endif

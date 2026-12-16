# API 参考

核心导出 C ABI，函数均以 `sp_core_` 前缀命名。详细签名见 `src/core_api.h`。

## 生命周期

```c
int sp_core_acquire(const SpCoreHostV1* host);
int sp_core_release(const char* plugin_id);
```

按 plugin id 引用计数。最后一个 release 停止核心。

## 状态与配置

```c
int sp_core_get_status(SpCoreStatusV1* out);
int sp_core_get_value(int index, double* out);
int sp_core_set_value(int index, double value);
int sp_core_save(void);
int sp_core_rescan(void);
```

`SpCoreStatusV1` 包含注入状态、tick 数、状态文本与独立效果摘要 `effect_text`。

## 默认与总开关

```c
int sp_core_reset_defaults(int group);
int sp_core_all_off(void);
```

`group` 对应 0–4 五个分类；`all_off` 关闭所有布尔项并恢复数值默认。

## 热键

```c
int sp_core_get_hotkey(int slot);
int sp_core_get_hotkey_mods(int slot);
int sp_core_begin_hotkey_capture(int slot);
int sp_core_get_hotkey_capture(void);
int sp_core_clear_hotkey(int slot);
int sp_core_run_action(int slot);
```

槽位定义：

- `0..61`：配置布尔项
- `62`：`SP_CORE_HOTKEY_ALL_OFF`
- `63`：`SP_CORE_HOTKEY_MAP_TP`
- 总数：`SP_CORE_HOTKEY_SLOTS = 64`

修饰键位：`1=Ctrl`、`2=Shift`、`4=Alt`。

## 页面帧

```c
int sp_core_page_frame(int group, const void* ui);
```

每个分类首次绘制页面时调用一次，用于日志与诊断。

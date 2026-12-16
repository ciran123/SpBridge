# 架构说明

## 组件

- `SpBridgeCore.dll`：唯一共享核心，持有配置、热键线程、日志、Lua 宿主与状态结构。
- 分类插件：5 个薄壳 DLL，只负责绘制本分类 UI 并通过 C ABI 调用核心。
- Lua 模板：通用 tick/config 契约示例，不含游戏私有 API。
- 宿主插件平台：提供加载、UI 服务与 hook 服务。

## 生命周期

1. 宿主启用任一分类插件。
2. 插件 `LoadLibraryW` 加载 `SpBridgeCore.dll`，取得所有 `sp_core_*` 函数。
3. 插件调用 `sp_core_acquire`，按 plugin id 引用计数。
4. 首个引用初始化核心：读取配置、启动热键线程、安装 Lua 运行时桥接。
5. 最后一个引用释放时停止核心并保存配置。

## 数据流

```text
UI 开关/热键 -> sp_core_set_value -> cfg 状态 -> Lua chunk 推送 -> Lua runtime
                                      |
                                      +-> 日志 / 状态行 / 效果摘要
```

Lua 侧 `M.NoteEffect()` 写 `[eff]` 日志并更新 `M._effSummary`；核心轮询该摘要，UI 在状态行单独显示。

## 安全边界

- 配置键、默认值、UI 标签与安全范围分别定义，启动时做一致性检查。
- 热键槽位与配置索引解耦，动作槽独立于配置项。
- 公开版本不包含反检测或模块隐藏实现。

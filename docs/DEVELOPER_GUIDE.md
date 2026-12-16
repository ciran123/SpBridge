# 开发者指南

## 构建环境

- Windows x64
- Visual Studio 2022 C++ 工具链
- CMake 3.22+
- 外部兼容插件平台 SDK（通过 `BacklaneSDK_DIR` 指定）

本仓库不内置第三方 SDK，也不内置任何目标程序文件。

## 构建

```bat
set BacklaneSDK_DIR=<path-to-sdk>
tools\build.bat
```

产物位于 `build/package/`：

- `core/SpBridgeCore.dll`
- `SpBridge1Combat` … `SpBridge5Display` 五个插件包

`tools/deploy.bat` 可把产物复制到指定的运行时根目录；脚本不硬编码本机路径。

## 添加配置项

1. 在 `src/cfg_table.h` 增加键、类型与默认值。
2. 在 `src/cfg_ui.h` 增加中文标签、分组与滑条范围。
3. 在 `lua/main_runtime.lua` 的 `M.cfg` 中增加同名默认值。
4. 若配置有安全范围，在 `src/core.cpp` 的 `ClampCfgValue()` 中同步。
5. 确认 UI 范围与 core 钳制范围一致。

## 添加分类插件

分类由 `SP_PLUGIN_GROUP` 编译期常量区分，范围 0–4。需要同时更新：

- `ui_plugin.cpp` 的 `kCategories`
- `manifests/*.json`
- `CMakeLists.txt` 的 `sp_add_category_plugin`

## 验证清单

- `lua543.exe` 检查 3 个 Lua 文件语法。
- 插件校验工具检查 5 个 manifest。
- `backlane-test-host --reload 1` 验证加载/卸载。
- DX11 预览确认无 ImGui `conflicting ID`。
- mock 运行时端到端注入确认 `[rt] OnTick is running`。

所有验证产物应放在 `work/testlogs/` 之类的工作目录，不进入公开仓库。

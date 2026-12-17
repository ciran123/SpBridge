# SpBridge

一个 AI 独立生成的插件框架实验项目：把配置状态、热键、分类插件 UI 与 Lua 运行时桥接成一个共享核心，供宿主插件平台按需加载。

> **纯 AI 制作**：本仓库的源码、文档、构建脚本与示例 Lua 均由 AI 生成；人类仅提出需求与验收反馈，不参与源码编写。
>
> **参考来源**：插件分类、C ABI 与文档组织方式参考了 Backlane 与 Cabbird 的公开经验；本仓库不包含其源码、二进制或私有数据。

## 危险提示

**这是一个危险项目，容易封号；请短时限制性使用。**

- 高危项目没有完全测试，bug 较多，可能失效、崩溃或产生异常行为。
- 请仅在自己完全了解风险的环境中短时、限制性使用。
- 本仓库不包含反检测、模块隐藏或规避检测代码；不提供任何“免封”保证。
- 使用风险自负，并遵守所在地区法律法规与目标平台的用户协议。

详见 [docs/SAFETY.md](docs/SAFETY.md)。

## 功能

- 共享核心 `SpBridgeCore.dll`：配置持久化、热键轮询、状态查询、Lua 运行时桥接。
- 5 个分类插件：战斗、移动、世界、自动、显示；默认全部关闭。
- C ABI：`sp_core_*` 接口供分类插件调用，不依赖核心源码。
- 配置表：62 项配置，UI 标签、默认值与安全范围集中定义。
- 热键：64 个槽位，支持组合键与单独修饰键，写入 `hotkeys.txt`。
- 日志：1 MiB 轮转与短时间去重，便于定位“开关无效果”问题。
- 示例 Lua：AI 生成的通用 tick/config 模板，不包含任何游戏私有逻辑。

## 目录

```text
src/                 核心与插件源码
launcher/            一键启动器源码（main.cpp、app.rc、icon.ico）
GameHelper.ini       启动器配置模板（中性默认值；本地配置为 bin/GameHelper.ini）
bin/                 本地运行时（gitignored）：GameHelper.exe、GameHelper.ini、runtime-loader.exe、runtime/
lua/                 通用 Lua 模板
manifests/           5 个分类插件清单
tools/               构建与插件开关脚本
docs/                用户/开发者/API/安全文档
dist/                发布产物（gitignored）：发布目录、zip、SHA256SUMS.txt、在线插件源索引
build/               编译中间目录（gitignored，按需重建）
LICENSE              AGPL-3.0-only
NOTICE               第三方参考与致谢
```

## 快速开始

`bin\GameHelper.exe` 直接参照 CabbirdLauncher 1.2.1 主界面绘制：浅色圆角窗口、标题栏、启动/设置分段栏、自动/启动器/直启模式分段、版本胶囊、路径卡片、三个开关、游戏进程状态，以及右下角“启动并附加”主按钮。点击主按钮后按官方启动链启动游戏、自动查找进程与运行时目录、注入并在进入游戏后打开插件页面；设置页提供等待时间、热键、编辑配置、一键注入与恢复默认。程序无 cmd 窗口，默认不写日志（`EnableLog=1` 时写入同目录 `GameHelper.log`）。详见 [docs/LAUNCHER.md](docs/LAUNCHER.md)。

发布分发使用 `tools\package_release.py`（或 `tools\package_release.bat <Backlane 运行时目录> [repo-base-url] [plugin-build-dir]`）：生成 `dist\SpBridge-<版本>-windows-x64.zip`（`GameHelper.exe` + `runtime\` 运行时 + SpBridgeCore.dll + 5 个分类插件 + `runtime-loader.exe`）、`SHA256SUMS.txt`，以及在线插件源 `dist\repo\pluginmaster.json` 与单插件 ZIP。发布包内使用中性命名（`GameHelper.exe`、`runtime\`、`runtime-loader.exe`、`combat` 等插件目录）。插件版本以各自 `manifest.json` 为准（与发布包版本相互独立），zip 名为 `<plugin-id>-<plugin-version>.zip`。`plugin-build-dir` 必须指向含真实运行时脚本的插件构建；仓库内 `build\package` 仅为脱敏示例（打包后游戏内 Lua 注入会失败）。

普通用户也可以在兼容的插件平台中手动启用插件包；所有分类插件默认关闭。

开发者构建需要 Windows x64、Visual Studio 2022 C++ 工具链、CMake 3.22+，以及外部提供的兼容插件平台 SDK。

```bat
set BacklaneSDK_DIR=<path-to-sdk>
tools\build.bat
tools\build_launcher.bat
tools\package_release.bat <backlane-stage-dir> [repo-base-url] [plugin-build-dir]
```

详见 [docs/USER_GUIDE.md](docs/USER_GUIDE.md) 与 [docs/DEVELOPER_GUIDE.md](docs/DEVELOPER_GUIDE.md)。

## 文档

- [用户指南](docs/USER_GUIDE.md)
- [一键启动器](docs/LAUNCHER.md)
- [开发者指南](docs/DEVELOPER_GUIDE.md)
- [架构说明](docs/ARCHITECTURE.md)
- [API 参考](docs/API_REFERENCE.md)
- [安全与风险](docs/SAFETY.md)

## 许可证

本项目以 [GNU Affero General Public License v3.0 only](LICENSE) 分发。第三方参考、Cabbird 主界面设计来源与致谢见 [NOTICE](NOTICE)。

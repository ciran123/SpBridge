# SpBridge

**《白银之城》Lua 桥接与分类插件实验项目：共享核心 + 战斗/移动/世界/自动/显示 5 类插件 + 一键启动器。**

本项目完全由 AI 创作，参考 Backlane 与 Cabbird 的公开经验；危险项目容易封号，请短时限制性使用，高危功能未完全测试、bug 较多。

5 个分类插件共 64 项开关：**战斗**（一击必杀、无敌、霸体、无限资源、攻速/移速、保命、完美闪避、目标攻击力、聚怪）、**移动**（加速、飞行、超级跳跃、穿墙、坐骑飞行）、**世界**（屏蔽遭遇、关闭迷雾、地图传送、雷达增强）、**自动**（收集挡位、远程收集/范围、传送开箱、刷追踪怪、解锁传送点、自动对话/QTE）、**显示**（视野增强、隐藏 HUD/底栏/人群）。

[用户指南](docs/USER_GUIDE.md) · [一键启动器](docs/LAUNCHER.md) · [开发者指南](docs/DEVELOPER_GUIDE.md) · [架构说明](docs/ARCHITECTURE.md) · [API 参考](docs/API_REFERENCE.md) · [安全与风险](docs/SAFETY.md)

> [!WARNING]
> **这是一个危险项目，容易封号；请短时限制性使用。**
>
> 本项目非游戏官方产品，高危功能未完成充分实机验证，bug 较多，可能失效、崩溃或产生异常行为。使用风险自负，并遵守所在地区法律法规与目标平台的用户协议。详见 [docs/SAFETY.md](docs/SAFETY.md)。

## 🤖 AI 创作声明

**本项目完全由 AI 创作。** 仓库内全部源码、文档、构建脚本、发布脚本与示例 Lua 均由 AI 生成；人类仅提出需求、提供运行环境与验收反馈，不参与任何源码或文档编写。

## 📎 参考项目

- **[Backlane](https://github.com/CarolBcsi/Backlane)**（《白银之城》插件框架，AGPL-3.0）——本项目参考了 Backlane 的插件平台架构、纯 C ABI 风格、注入与启动链路、插件目录组织与打包分发思路；运行时作为其插件平台上的共享核心与分类插件加载。
- **[Cabbird](https://github.com/CabbirdAP/Cabbird)**（《蓝色星原：旅谣》插件平台，AGPL-3.0-only）——启动器主界面的视觉与交互参考了 CabbirdLauncher 1.2.1。

本仓库不包含上述项目的源码、二进制或私有数据；参考与致谢详见 [NOTICE](NOTICE)。

## 危险提示

- 本仓库不包含反检测、模块隐藏或规避检测代码；不提供任何“免封”保证。
- 请仅在自己完全了解风险的环境中短时、限制性使用。
- 出现闪退、功能异常或日志报错时，应立即停用并保留日志。

## 📦 下载与发布

普通用户无需构建源码，直接到 [Releases](https://github.com/ciran123/SpBridge/releases) 下载：

- `SpBridge-1.0.3-windows-x64.zip`：完整运行包（`GameHelper.exe`、`runtime-loader.exe`、`GameHelper.ini`、`runtime\`、5 个分类插件与文档），解压后运行 `GameHelper.exe`。
- `SHA256SUMS.txt`：运行包与 5 个单插件包的 SHA-256 校验和。
- `ciran.sp-{combat,movement,world,automation,display}-0.8.0.zip`：5 个分类插件的单独压缩包。

在线插件源索引：`https://raw.githubusercontent.com/ciran123/SpBridge/main/pluginmaster.json`（配合 Release 中的单插件包使用）。

## 🧩 插件与效果

5 个分类插件共用 `SpBridgeCore.dll`，**默认全部关闭**，在宿主插件管理的「已安装」中按需启用；首次启用任一分类时核心加载并安装 Lua 运行时桥接，停用全部分类后核心自动停止。每个分类页顶部有 5 个分类跳转按钮，状态行显示 `OnTick` 次数与最近效果摘要。

| 插件 | ID（发布包） | 作用与效果（共 64 项） |
| --- | --- | --- |
| **战斗** | `ciran.sp-combat` | **秒杀与生存**：一击必杀、维持一击、一击档位、无敌、霸体、无限体力/能量/大招/武器能量、无限处决、自动保命、自动防御、自动攻击、完美闪避、目标攻击力（一次性动作）<br>**输出与节奏**：攻速加成/倍率、移速属性加成/倍率、无视防御、子弹磁吸、隐藏伤害数字、大招回能倍率<br>**清场**：击杀光环（模式/间隔）、聚怪（距离）、冻结怪物 |
| **移动** | `ciran.sp-movement` | 自身加速/速度、飞行（飞行/步行速度）、超级跳跃/跳跃速度、落地无硬直、穿墙、坐骑飞行、坐骑竞速/倍率、角色缩放/比例 |
| **世界** | `ciran.sp-world` | 屏蔽遭遇、关闭迷雾、跳过交互、地图传送（需先打开大地图）、雷达增强/倍率 |
| **自动** | `ciran.sp-automation` | 收集挡位（宝箱/收集物/全部）、远程收集、远程收集范围（10–30 米）、传送开箱/开箱间隔、刷追踪怪、解锁传送点、自动开锁、自动对话、跳过剧情、自动 QTE、自动识破 |
| **显示** | `ciran.sp-display` | 视野增强/增量、隐藏 HUD、隐藏底栏、隐藏人群 |

通用机制：

- **一次性动作**：不占热键槽的按钮（通过 `sp_core_run_named_action` 排队到 Lua，`[eff] act:<name>` 记录结果）。**世界页**：打开界面（商店/悬赏商店/合成/分解/抽卡/大月卡/悬赏手册/深渊/体力兑换/世界副本，仅开 UI 不领奖）、管家扫荡、传送宝箱、传送解谜并解谜；**自动页**：跳过任务步骤、强制跳过演出、秒开（开锁/保险箱）、秒过（解谜/提灯/拍照/书籍/证据/勘察/试用/咖啡/投影/小丑牌/案件板/曝光）、悬赏（接取全部/恢复/复活/自动宝石/批量宝石）、领奖系统（26 个开关 + 一键领奖 + 每日一条龙）；**战斗页**：暴击拉满。这些按钮大多依赖游戏内 UI/场景，未逐项实机验证，风险自负。
- **远程收集**：每 0.9 秒扫描自身周围「远程收集范围」内可用的宝箱/收集物（可在自动页调整，10–30 米，默认 22 米），直接发送收集请求，不移动角色；受战斗中禁用、体力消耗类物品排除与服务器校验限制。自动页的「收集挡位」用三个按钮切换：宝箱 / 收集物 / 全部。它不等同于全图远程开箱。
- **目标攻击力**：战斗页的一次性动作按钮（可绑热键），调用后直接把玩家攻击力设为 999999；没有恢复函数，风险高。
- **视野增强**：调整相机 FOV（`fovDelta` 0–25，默认 18），关闭时恢复；只改变镜头视野，不是雷达或探测范围。
- **热键**：每个布尔项可绑定独立热键；槽位 0–61 为原始配置项，62「全部关闭」、63「地图传送」、64「完美闪避」、65「目标攻击力」；支持 Ctrl/Shift/Alt 组合与单独修饰键，捕获中按 Esc 清除。
- **安全阀**：每页提供「全部关闭」「恢复本页默认」；B 级功能开启约 5 分钟后自动关闭（`safety.txt`，可调）；数值超范围自动钳制（`[cfg] clamped`）。
- **自动暂停**：不在大世界（加载/切图/结算）时自动跳过战斗、移动、传送等逻辑，日志 `[rt] paused` / `[rt] resumed`。
- **可观测**：`[eff]` 效果摘要、`[cfg]` 配置推送、`[hotkey]` 热键、`[safety]` 自动关闭；`sp_bridge.log` 与 `lua_console.log` 达 1 MiB 自动轮转。
- **持久化**：配置写入 `cfg.txt`（保存前备份 `cfg.txt.bak`），热键写入 `hotkeys.txt`。

> **游戏内查看**：进入大世界后按 `Insert`（可在 `GameHelper.ini` 的 `ToggleKey` 修改），左侧进入「插件 → 已安装」，再选 战斗/移动/世界/自动/显示。每个分类页顶部有分类跳转按钮，状态行显示 `OnTick` 次数与最近效果摘要。详细步骤与微调流程见 [docs/IN_GAME_UI.md](docs/IN_GAME_UI.md)。
>
> 说明：发布包使用 `ciran.sp-*` 插件 ID（见 `pluginmaster.json`）；仓库源码构建默认使用通用 ID `spbridge.*`（`manifests/` 与 `ui_plugin.cpp`），目标进程名以占位符表示，且不包含模块隐藏实现。

## 功能

- 共享核心 `SpBridgeCore.dll`：配置持久化、热键轮询、状态查询、效果摘要、Lua 运行时桥接。
- 5 个分类插件：战斗、移动、世界、自动、显示；默认全部关闭。
- C ABI：`sp_core_*` 接口供分类插件调用，不依赖核心源码。
- 配置表：64 项配置，UI 标签、默认值与安全范围集中定义。
- 热键：66 个槽位（0–61 配置项 + 62 全部关闭 + 63 地图传送 + 64 完美闪避 + 65 目标攻击力），支持组合键与单独修饰键，写入 `hotkeys.txt`。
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
pluginmaster.json    在线插件源索引（指向 GitHub Releases 中的单插件包）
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
- [游戏内插件界面与微调流程](docs/IN_GAME_UI.md)
- [归档功能盘点与复用建议](docs/ARCHIVED_FEATURES.md)
- [一键启动器](docs/LAUNCHER.md)
- [开发者指南](docs/DEVELOPER_GUIDE.md)
- [架构说明](docs/ARCHITECTURE.md)
- [API 参考](docs/API_REFERENCE.md)
- [安全与风险](docs/SAFETY.md)

## 许可证

本项目以 [GNU Affero General Public License v3.0 only](LICENSE) 分发。第三方参考、Cabbird 主界面设计来源与致谢见 [NOTICE](NOTICE)。

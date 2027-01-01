# 游戏内插件界面与微调流程

本文说明如何查看 SpBridge 的游戏内界面、确认功能是否生效，以及做小改动后如何重新构建和验证。

> 危险项目，容易封号；请短时限制性使用。高危功能未完全测试，bug 较多。

## 1. 启动并进入游戏

1. 解压发布包，运行 `GameHelper.exe`。
2. 在“启动”页确认“启动器路径”和“游戏目录”，或直接使用自动探测。
3. 点击右下角“启动并附加”（或已运行游戏时点击“一键注入”）。
4. 等待进入大世界，不要停留在登录页、加载页或结算页。

启动器默认在注入后等待 8 秒，再向游戏进程内的界面宿主窗口发送打开热键；热键默认是 `Insert`（`GameHelper.ini` 中 `ToggleKey=0x2D`，`OpenPluginUI=1`）。

## 2. 打开插件界面

- 进入大世界后按 `Insert`。如果启动器自动发送成功，界面应直接出现。
- 如果没有出现，先在游戏窗口聚焦状态下再按一次 `Insert`。
- 仍然没有出现时，检查：
  - `GameHelper.ini` 的 `ToggleKey` 是否仍为 `0x2D`；
  - `OpenPluginUI` 是否为 `1`；
  - `PostInjectSeconds` 是否太短（建议 8 秒）；
  - 是否已成功注入（启动器状态行应显示“已附加”，`runtime\logs\backlane-runtime.log` 应有注入成功记录）。
- 修改 `GameHelper.ini` 后建议重启启动器再试。

## 3. 界面结构

打开后是兼容插件平台的管理壳，不是独立悬浮窗。按以下路径查看：

1. 左侧进入 **插件** → **已安装**。
2. 列表中有 5 个中文分类插件，默认全部关闭：
   - **战斗**：一击、无敌、资源、攻速、保命、完美闪避、目标攻击力、清场。
   - **移动**：自身加速、飞行/穿墙、超级跳跃、坐骑、角色缩放。
   - **世界**：屏蔽遭遇、迷雾、跳过交互、地图传送、雷达。
   - **自动**：收集挡位（宝箱/收集物/全部按钮）、远程收集、远程收集范围（10–30 米）、传送开箱、刷追踪怪、解锁传送点、开锁、对话/剧情/QTE/识破。
   - **显示**：视野增强、隐藏 HUD、隐藏底栏、隐藏人群。
3. 点击任一分类进入详情页：
   - 顶部有 5 个分类跳转按钮（战斗 / 移动 / 世界 / 自动 / 显示）。
   - 状态行显示运行状态、`OnTick` 次数和最近一次效果摘要（`效果：...`）。
   - 动作行提供“全部关闭”“恢复本页默认”“地图传送”（世界页）、“目标攻击力”“暴击拉满”（战斗页）等按钮。
   - 一次性动作按钮（不占热键槽）：世界页「打开界面（仅开 UI，不领奖）」10 个界面按钮 + 管家扫荡 + 传送宝箱 / 传送解谜并解谜；自动页「跳过任务步骤」「强制跳过演出」、秒开（开锁/保险箱）、秒过（解谜/提灯/拍照/书籍/证据/勘察/试用/咖啡/投影/小丑牌/案件板/曝光）、悬赏（接取全部/恢复/复活/自动宝石/批量宝石）、领奖系统（26 个可关闭的系统开关 + 一键领奖 + 每日一条龙）。每个按钮的结果写入 `[eff] act:<name> ok|fail: <detail>`，同时 `sp_bridge.log` 有 `[action] <name> arg=<n>`。
   - 每个布尔项右侧有同行热键小按钮，可设置/清除独立热键。

## 4. 如何确认功能真的生效

不要只看开关是否点亮，按以下顺序确认：

1. **看状态行**：`OnTick` 次数是否持续增长；最近效果摘要是否出现对应 key。
2. **看日志**：
   - `sp_bridge.log`：`[cfg] live update applied`、`[cfg] saved`、`[hotkey]`、`[safety] auto-off`、`[eff]`。
   - `lua_console.log`：`[rt] OnTick is running`、`[rt] paused: not-in-world`、`[eff] ... ok/fail`、`[rt] OnTick error`。
   - 位置：`%LOCALAPPDATA%\SpLuaBridge\`；发布包运行时日志在 `runtime\logs\backlane-runtime.log`；启动器日志需在 `GameHelper.ini` 设置 `EnableLog=1` 后才写入 `GameHelper.log`。
3. **看游戏内表现**：例如 `fovBoostOn` 应改变视野，`hideUidBar` 应隐藏底部信息栏，`bigMapCtrlTp` 需要先打开大地图再触发。
4. **注意安全阀**：B 级功能开启约 5 分钟后自动关闭（`safety.txt` 可调），日志会写 `[safety] auto-off`；不在大世界时逻辑自动暂停，日志写 `[rt] paused: not-in-world`。

## 5. 做微小优化更新

先判断改动属于哪一层，不要一上来改 Lua：

| 改动类型 | 文件 | 说明 |
| --- | --- | --- |
| 中文标签、滑条范围、顺序 | `src/cfg_ui.h` | 与 `src/cfg_table.h` 保持同序 |
| 配置键、类型、默认值 | `src/cfg_table.h` | 改动后同步 `M.cfg` 与 UI |
| 数值安全范围 | `src/core.cpp` 的 `ClampCfgValue()` | 与 UI 范围保持一致 |
| Lua 功能逻辑 | `deliverables/src/sp-lua-bridge/lua/main_runtime.lua` | 工作区真实运行时；仓库 `lua/` 是脱敏模板 |
| 启动器界面/启动链 | `launcher/main.cpp`、`GameHelper.ini` | 改后重新编译启动器 |
| 发布包/索引 | `tools/package_release.py`、`pluginmaster.json` | 改后重新生成并校验 |

推荐流程：

1. 先记录问题：截图 + `sp_bridge.log` / `lua_console.log` 中相关行。
2. 做最小改动；如果改了 Lua，递增 `main_runtime.lua` 顶部的 `_ver`，避免旧运行时缓存。
3. 重新构建并部署：
   ```bat
   work\build_plugin.bat
   ```
   该脚本会重建 `SpBridgeCore.dll` 与 5 个分类插件，并把真实 Lua 脚本复制到 `work\plugin-build\package` 和 `work\backlane\stage`。
4. 若改了启动器：
   ```bat
   tools\build_launcher.bat
   ```
5. 重新打包发布：
   ```bat
   python tools\package_release.py --version 1.0.3 ^
     --runtime work\backlane\stage ^
     --plugin-build work\plugin-build\package ^
     --repo-base https://github.com/ciran123/SpBridge/releases/download/v1.0.3 ^
     --repo-url https://github.com/ciran123/SpBridge
   ```
6. 验证：重新注入，按 `Insert` 打开界面；确认 `[rt] OnTick is running`、`[draw] first page frame group=N`、`[eff]` 对应项；最后恢复插件全关并关闭测试进程。

## 6. 常见问题

| 现象 | 优先检查 |
| --- | --- |
| 按 Insert 没界面 | 是否已注入、游戏窗口是否聚焦、`ToggleKey`/`OpenPluginUI`、`runtime\logs\backlane-runtime.log` |
| 插件页空白/无中文 | 是否使用真实运行时目录（含 `assets/fonts`），是否误用仓库脱敏模板 |
| 开关点了没效果 | 是否在大世界、是否被 `safety.txt` 自动关闭、`[eff]`/`[rt]` 是否报错、该功能是否依赖特定场景 |
| 功能 5 分钟后自动关 | 正常安全阀：B 级功能默认 300 秒自动关闭，可改 `safety.txt` |
| 启动器提示 access-denied | 游戏刚启动时 ACE 可能拒绝打开进程；等待 `LoadWaitSeconds` 后再注入 |
| 日志出现 `???` | 检查是否缺少 CJK 字体或运行时目录不完整；使用完整发布包 |

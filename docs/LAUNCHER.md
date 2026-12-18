# 一键启动器

`GameHelper.exe` 是带主窗口的 GUI 启动器。主界面直接参照 CabbirdLauncher 1.2.1 运行时主页面绘制：浅色主题、圆角标题栏、分段模式栏、路径卡片、开关、进程状态与右下角“启动并附加”按钮。设计来源为 CabbirdAP/Cabbird（AGPL-3.0-only，基线提交 `5c2ba567dcec10229d65e5d1e0348dda387e5c87`）；本项目不包含其源码或二进制，并以 AGPL-3.0-only 分发。

双击 exe 后直接显示主页面（1266×846），不会弹出 cmd 窗口。

## 主界面

### 顶部栏

- 左侧为程序图标与标题 `GameHelper`，右侧为最小化与关闭按钮（可拖动标题栏移动窗口，双击标题栏最大化/还原）。
- 第一段分段栏：**启动 / 设置**。
- 第二段分段栏：**自动 / 启动器 / 直启**，对应 `LaunchMode=auto|launcher|direct`：
  - **自动**：先附加已运行的进程；未找到时按配置启动启动器或游戏。
  - **启动器**：走官方启动链，先启动 `LauncherPath`（官方 `Launcher.exe`），找到“白银之城”启动器窗口后自动点击“开始游戏”，再等待目标进程。
  - **直启**：直接启动 `GamePath`。
- 右侧橙色胶囊显示当前启动器版本（如 `v1.0.1`）。

### 启动页

- **启动器路径**：可选。点击右侧文件夹按钮指定官方启动器 exe。配置了 `LauncherPath` 后，“启动并附加”会先启动官方启动器（若启动器窗口已在运行则直接复用），再按 `LauncherClickRatioX/Y` 点击其开始按钮。
- **游戏目录**：可选。点击右侧文件夹按钮指定游戏目录（也可直接选 exe）；配置为目录时会自动在目录内查找最可能的游戏可执行文件（优先 `*-Win64-Shipping.exe`）。
- **自动探测游戏进程**：开启后按 `UnrealWindow` 窗口和 `ProcessKeywords` 打分识别目标进程。
- **注入后自动打开插件界面**：默认开启；注入成功后把游戏窗口置前，并向游戏进程内的界面宿主窗口 `PostMessage(WM_KEYDOWN/WM_KEYUP)` 发送热键（默认 Insert），不产生系统级合成按键。
- **完成后关闭启动器**：默认开启；仅在**附加成功并发送热键后**自动退出，注入失败时保留窗口显示错误。
- **游戏进程**：未附加时每秒检测一次，仅在进程状态变化时重绘界面（界面双缓冲，不会闪烁）；附加成功后停止自动轮询，状态显示“已附加 xxx（PID）”，不再周期性打开游戏进程句柄；需要时点击右侧刷新图标可手动重新探测。
- **启动并附加**：启动官方启动器/游戏、等待目标进程、注入并打开插件页面；若进程已存在则直接注入。未配置路径且没有运行中的游戏时会立即在状态行给出红色提示；启动/等待超时也会给出明确原因。
- **管理员权限**：首次点击“启动并附加”或“一键注入”时，若启动器不是管理员权限，会弹出 UAC 并以管理员身份重新打开自身，新实例会**自动继续执行刚才的操作**，旧窗口随即关闭，无需再次点击。
- 日志默认关闭；设置 `EnableLog=1` 后写入 exe 同目录 `GameHelper.log`。

### 设置页

- 三个开关同样可以在设置页修改。
- **等待游戏加载（秒）**：目标进程出现后等待多少秒再注入（默认 30，范围 5–180）。游戏刚启动时 ACE 会拒绝外部打开进程（`access-denied win32=31`），必须等其加载约 30 秒后再注入。
- **注入后等待（秒）**：注入成功到发送打开界面热键之间的等待，范围 0–60（默认 8）。
- **插件界面热键**：点击后按任意键绑定；Esc 取消。显示为 `Insert`、`F9`、`Ctrl` 等。
- **编辑配置文件**：用记事本打开 `GameHelper.ini`；外部修改建议重启启动器。
- **恢复默认设置**：恢复开关、启动模式、等待时间和热键，保留已选择的路径。
- **一键注入**：不启动任何程序，直接查找已运行进程、注入 DLL 并尝试打开插件页面。
- 底部常驻风险提示：危险项目容易封号，请短时限制性使用；高危功能未完全测试，bug 较多。

## 自动探测与启动链

1. `AutoDetect=1` 时枚举带 `UnrealWindow` 类名的可见窗口，按 `ProcessKeywords` 对进程名/路径打分，选出目标进程。
2. 自动从 exe 目录、父目录及其子目录搜索 `Backlane.Core.dll`（优先 `runtime\` 子目录），深度由 `RuntimeSearchDepth` 控制。
3. 若未发现窗口，按 `TargetProcess` 等待进程出现。
4. `LaunchMode=launcher` 时先启动 `LauncherPath`，并最多等待 90 秒查找标题含“白银之城”、类名以 `Qt` 开头的可见启动器窗口（官方 `Launcher.exe` 可能只是引导进程，真实窗口属于子进程，因此按窗口标题全局查找而非按 pid）。找到后置前、等待 1.2 秒，按窗口矩形比例 `LauncherClickRatioX/Y`（默认 `0.8657 / 0.7989`）点击“开始游戏”；若配置了像素坐标 `LauncherClickX/Y` 则按客户区坐标点击。随后最多等待 `StartTimeoutSeconds`（默认 180）秒让游戏进程出现。
5. 注入通过随包提供的 `runtime-loader.exe` 以手动映射方式完成，命令行保持最短：`--pid <pid> --delivery hijack --timeout 60`。注入器默认相对自身解析 `runtime\Backlane.Core.dll`、runtime-root 与 `logs`，不会在子进程命令行里暴露路径；只有 `RuntimeRoot` 指向其他位置时才追加 `--core/--runtime-root/--logs`。注入器日志写入 `runtime\logs\backlane-runtime.log`，结果（`error=none ... message=Backlane core attached`）同步显示在启动器状态行。找不到 `runtime-loader.exe` 时才回退到旧的 `VirtualAllocEx + LoadLibraryW` 方式（通常会被反作弊拦截并报 `VirtualAllocEx failed`）。
6. 注入后若 `OpenPluginUI=1`，把游戏窗口置前，在游戏进程内查找界面宿主窗口（窗口类名以 `PluginPlatformWindow` 结尾），向其 `PostMessage(WM_KEYDOWN/WM_KEYUP)` 发送 `ToggleKey`（默认 Insert）。界面宿主窗口在自身 `WndProc` 中记录按键边沿，因此无需 `SendInput`/`keybd_event` 等系统级合成输入。配套修改了 Backlane 核心的 `PlatformMenuHotkey::Consume`（`platform_ui_input_policy.hpp`），使窗口消息记录的按键边沿在游戏窗口聚焦时也会被消费（原实现仅在宿主窗口自身聚焦时消费），并重新编译了 `Backlane.Core.dll`。

## 配置

同目录 `GameHelper.ini`：

```ini
[General]
EnableLog=0
AutoDetect=1
ProcessKeywords=Client,Shipping,Win64
TargetProcess=TARGET_PROCESS.exe
RuntimeRoot=.
RuntimeDll=Backlane.Core.dll
LaunchMode=launcher
GamePath=
LauncherPath=
LauncherArgs=
LauncherClickX=-1
LauncherClickY=-1
LauncherClickRatioX=0.8657
LauncherClickRatioY=0.7989
RuntimeSearchDepth=2
StartTimeoutSeconds=180
LoadWaitSeconds=30
PostInjectSeconds=8
ToggleKey=0x2D
OpenPluginUI=1
CloseAfterAttach=1
```

- `EnableLog`：`1` 写入启动器同目录 `GameHelper.log`；`0`（默认）不生成启动器日志（注入器与运行时日志仍在 `runtime\logs\`）。
- `TargetProcess`：要等待的进程名；`TARGET_PROCESS.exe` 表示优先自动探测。
- `ProcessKeywords`：自动探测时的关键词，逗号分隔。
- `RuntimeRoot` / `RuntimeDll`：注入 DLL 所在目录与文件名；找不到时按以下顺序自动搜索 `Backlane.Core.dll`：`RuntimeRoot` → 启动器同目录（含 `runtime\` 子目录）→ 启动器上级目录 → 游戏目录/启动器所在目录，深度由 `RuntimeSearchDepth` 控制。
- `LaunchMode`：`auto` / `launcher` / `direct`，对应顶部第二段分段栏。
- `GamePath`：直接启动的游戏路径；可填游戏 exe 或游戏目录（目录时自动解析 exe）；留空则跳过。
- `LauncherPath` / `LauncherArgs`：先启动的官方启动器及其参数；启动进程的工作目录设为该 exe 所在目录。
- `LauncherClickX/Y`：启动器窗口中开始按钮的客户区像素坐标；`-1` 禁用。
- `LauncherClickRatioX/Y`：按启动器窗口矩形宽高的比例点击开始按钮；两者都大于 0 时优先于 `LauncherClickX/Y`。官方启动器实测比例约为 `0.8657 / 0.7989`。
- `StartTimeoutSeconds`：启动后等待目标游戏进程出现的超时秒数（默认 180）。
- `LoadWaitSeconds` / `PostInjectSeconds`：`LoadWaitSeconds` 为目标进程出现后注入前的等待秒数（默认 30）；`PostInjectSeconds` 为注入成功到发送热键之间的等待秒数（默认 8）。
- `ToggleKey`：打开插件界面的虚拟键，默认 `0x2D`（Insert）。
- `OpenPluginUI` / `CloseAfterAttach`：对应启动页两个开关。

所有相对路径都按 exe 所在目录解析。

命令行参数（一般无需手动使用）：`--no-elevate` 跳过提权检查（测试用），`--action=start|inject` 启动后自动执行对应操作，`--elevated` 标记自身由提权重启而来，`--show-error` 注入失败时弹出错误框。

## 痕迹与隐蔽性

当前流程留下的可观察特征，以及已实施的降低方式：

- **中性命名**：发布包与 `bin\` 中启动器为 `GameHelper.exe`（窗口标题 `GameHelper`、窗口类 `GameHelperWindow`），注入器为 `runtime-loader.exe`，运行时目录为 `runtime\`，分类插件目录为 `combat/movement/world/automation/display`，配置与日志为 `GameHelper.ini` / `GameHelper.log`；启动器二进制内不再包含 `SpBridge`、`SpBridgeLauncher`、`backlane-inject` 或 `Backlane\` 字样（仅保留被注入 DLL 文件名 `Backlane.Core.dll`）。
- **子进程命令行**：注入器命令行最小化为 `--pid <pid> --delivery hijack --timeout 60`，不出现任何路径；注入器与 `runtime\` 同目录即可自动解析默认核心路径。
- **启动器轮询**：附加成功后停止每秒 `EnumWindows`/`OpenProcess` 轮询，不再周期性打开游戏进程句柄；状态显示“已附加”。
- **启动器常驻与日志**：默认 `CloseAfterAttach=1`（附加成功并发送热键后自动退出）和 `EnableLog=0`（不创建 `GameHelper.log`），减少常驻进程与磁盘痕迹；注入失败时窗口保持打开以便排错。
- **启动链**：`LaunchMode=launcher` 通过官方 `Launcher.exe` 启动游戏并自动点击“开始游戏”，游戏保持官方启动链，而不是由启动器直接拉起游戏 exe。
- **输入注入**：打开界面不再使用 `SendInput`/`keybd_event`，改为向游戏进程内的界面宿主窗口 `PostMessage(WM_KEYDOWN/WM_KEYUP)`，不产生带 injected 标志的系统输入事件；Backlane 核心侧同步调整了热键消息边沿的消费条件并重编 `Backlane.Core.dll`。
- **注入器权限请求**：已修改 ABCFramework 源码（`manual_map.cpp` 中 `InspectAttachableProcess` 改用 `kInspectProcessAccess`）并重新编译 `runtime-loader.exe`：探测阶段只请求 `PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE`，不再请求 `PROCESS_CREATE_THREAD`；`--delivery hijack` 的正式附加路径同样不请求该权限。
- **提权**：首次点击才弹 UAC，会形成“提权后立刻启动游戏/注入”的时间关联；若游戏能以普通权限运行，可考虑不提权直接启动并注入（待实机验证）。
- **游戏内运行时痕迹**（Backlane 侧，非启动器）：手动映射已不进入模块列表、线程劫持不创建远程线程；但游戏进程内仍存在私有可执行内存页、D3D12/输入 hook、命名管道 `\\.\pipe\LOCAL\Backlane-<pid>`、本地监听端口 `127.0.0.1:14514`（被占用时顺延到 14530，当前版本未提供关闭配置），以及 `runtime\logs\`、`runtime\state\` 下的日志/状态文件（不写入游戏目录）。

## 构建

```bat
tools\build_launcher.bat
```

产物：

```text
bin\GameHelper.exe
bin\GameHelper.ini
```

构建脚本使用 MSVC x64、Windows SDK 资源编译器和 GDI+，把 `launcher/icon.ico` 编入 exe。若本机 VS/SDK 路径不同，请修改脚本中的路径。

## 封装发布包

`tools\package_release.py`（或 `tools\package_release.bat <Backlane 运行时目录> [repo-base-url] [plugin-build-dir]`）把启动器、Backlane 运行时、`SpBridgeCore.dll` 与 5 个分类插件打成一个可分发压缩包，并生成在线插件源所需的索引。**`--plugin-build` 必须指向实机可用的插件构建目录**（本工作区为 `work\plugin-build\package`，含游戏专用 Lua 脚本）；仓库内 `build\package` 是脱敏示例构建，仅含通用模板脚本，打包后游戏内 Lua 注入会失败（`bridge_init.lua:6: global 'xprint' is not callable`）。插件版本以各自 `manifest.json` 为准（如 `0.6.0`，插件 ID 为 `ciran.sp-*`），与发布包版本（如 `1.0.1`）相互独立：

```text
dist/
  SpBridge-1.0.1-windows-x64/          解压后的发布目录
    GameHelper.exe                     启动器
    runtime-loader.exe                 手动映射注入器（ACE 环境下实际执行注入）
    GameHelper.ini
    runtime/                           运行时 + SpBridgeCore.dll + 5 个分类插件
      plugins/{combat,movement,world,automation,display}/
    docs/  README.md  LICENSE  NOTICE
  SpBridge-1.0.1-windows-x64.zip      便携压缩包
  SHA256SUMS.txt                      压缩包与插件 ZIP 的 SHA-256
  repo/pluginmaster.json              Backlane 在线插件索引（5 个分类插件）
  repo/zips/<id>-<插件版本>.zip       单插件 ZIP（根目录直接是 manifest.json）
```

打包前需先完成：

1. 实机插件构建目录（`--plugin-build`）：`work\plugin-build\package\{core,SpBridge1Combat..5Display}`（含游戏专用 Lua 脚本，不要用仓库内脱敏的 `build\package`）。
   运行时目录需包含 `Backlane\` 与 `backlane-inject.exe`（`work\backlane\stage\` 即为此结构；源目录名保持不变，打包时自动映射为中性名称）。
2. `tools\build_launcher.bat`。
3. 准备一个包含 `Backlane\Backlane.Core.dll` 的 Backlane 运行时目录（`--runtime`）。

`pluginmaster.json` 中的下载地址由 `--repo-base` 决定，例如：

```bat
python tools\package_release.py --version 1.0.1 --runtime E:\path\to\backlane-stage ^
  --plugin-build E:\path\to\work\plugin-build\package ^
  --repo-base https://github.com/<owner>/<repo>/releases/download/v1.0.1 ^
  --repo-url https://github.com/<owner>/<repo>
```

不传 `--repo-base` 时使用 `https://github.com/OWNER/REPO/releases/download/v1.0.1/...` 占位；`--repo-url` 省略时会从 `--repo-base` 自动推导仓库地址。打包脚本只复制干净的运行时文件（不含日志、缓存、崩溃转储与本地状态），并重新生成 `config/plugin-enablement.json`（5 个分类插件默认关闭）。

## 调试

- 双击 exe 即可打开主界面；不需要命令行参数。
- 运行时目录：发布包（`dist\SpBridge-<版本>-windows-x64\`）已把 `runtime\` 放在启动器旁边，可直接运行。若单独运行 `bin\GameHelper.exe`，需要把 `runtime\` 目录（含 `Backlane.Core.dll`、`SpBridgeCore.dll` 与 5 个分类插件）复制到 `bin\` 下，或在 `GameHelper.ini` 里把 `RuntimeRoot` 指向运行时目录；设置 `EnableLog=1` 后启动日志会记录 `运行时 DLL: ... (已找到/未找到)`。
- 默认不在启动时提权，点击功能按钮时才请求管理员权限；提权重启后的新实例会自动继续执行刚才的操作。
- 调试可用：`GameHelper.exe --no-elevate`（跳过提权）、`--action=start|inject`（启动后自动执行操作）、`--show-error`（错误弹 MessageBox）。
- 排查时设置 `EnableLog=1` 查看 `GameHelper.log`：会记录候选进程、自动发现的运行时路径、注入器路径、注入结果与按键发送情况；注入器自身的详细日志在 `runtime\logs\backlane-runtime.log`。

## 风险提醒

该启动器会向目标进程注入 DLL，属于高风险操作。请短时限制性使用；高危功能未完全测试，bug 较多，可能导致封号或异常行为。

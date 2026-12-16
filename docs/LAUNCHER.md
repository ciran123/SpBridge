# 一键启动器

`SpBridgeLauncher.exe` 是带主窗口的 GUI 启动器：双击后常驻显示，不会弹出 cmd 窗口。界面提供“开始游戏”“一键注入”“退出”三个按钮和状态日志区。

## 主界面

- **开始游戏**：按配置启动启动器/游戏，等待目标进程出现后自动注入，并在进入游戏后打开插件页面。
- **一键注入**：不启动任何程序，直接查找已运行的目标进程，注入并打开插件页面。
- **退出**：关闭启动器窗口。
- 状态区实时显示自动识别结果、注入状态与错误信息；完整记录同时写入 exe 同目录 `SpBridgeLauncher.log`。

## 自动探测

1. `AutoDetect=1` 时，扫描带 `UnrealWindow` 的窗口，并按 `ProcessKeywords` 对进程名/路径打分，选出目标进程。
2. 自动从 exe 目录、父目录及其子目录搜索 `Backlane.Core.dll`，深度由 `RuntimeSearchDepth` 控制。
3. 若未发现窗口，按 `TargetProcess` 等待进程出现。
4. 注入后把游戏窗口置前并发送 `ToggleKey`（默认 Insert）。

## 配置

同目录 `SpBridgeLauncher.ini`：

```ini
[General]
AutoDetect=1
ProcessKeywords=Client,Shipping,Win64
TargetProcess=TARGET_PROCESS.exe
RuntimeRoot=.
RuntimeDll=Backlane.Core.dll
RuntimeSearchDepth=2
GamePath=
LauncherPath=
LauncherArgs=
LauncherClickX=-1
LauncherClickY=-1
LoadWaitSeconds=30
PostInjectSeconds=8
ToggleKey=0x2D
```

- `TargetProcess`：要等待的进程名；`TARGET_PROCESS.exe` 表示优先自动探测。
- `ProcessKeywords`：自动探测时的关键词，逗号分隔。
- `RuntimeRoot` / `RuntimeDll`：注入 DLL 所在目录与文件名；找不到时自动搜索。
- `RuntimeSearchDepth`：自动搜索运行时目录的子目录深度。
- `GamePath`：直接启动的游戏路径；留空则跳过。
- `LauncherPath` / `LauncherArgs`：先启动第三方启动器。
- `LauncherClickX/Y`：启动器窗口中“开始游戏”按钮的客户区坐标；`-1` 禁用。
- `ToggleKey`：打开界面的虚拟键，默认 `0x2D`（Insert）。

所有相对路径都按 exe 所在目录解析。

## 构建

```bat
tools\build_launcher.bat
```

产物：

```text
bin\SpBridgeLauncher.exe
bin\SpBridgeLauncher.ini
```

构建脚本使用 MSVC x64 与 Windows SDK 资源编译器，把 `launcher/icon.ico` 编入 exe。若本机 VS/SDK 路径不同，请修改脚本中的路径。

## 调试

- 双击 exe 即可打开主界面；不需要命令行参数。
- 默认不在启动时提权，点击功能按钮时才请求管理员权限。
- 调试可用：`SpBridgeLauncher.exe --no-elevate`（跳过提权）、`--show-error`（错误弹 MessageBox）。
- 排查时查看 `SpBridgeLauncher.log`：会记录候选进程、自动发现的运行时路径、注入结果与按键发送情况。

## 风险提醒

该启动器会向目标进程注入 DLL，属于高风险操作。请短时限制性使用；高危功能未完全测试，bug 较多，可能导致封号或异常行为。

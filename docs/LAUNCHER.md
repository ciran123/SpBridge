# 一键启动器

`SpBridgeLauncher.exe` 是带主窗口的 GUI 启动器。界面布局参考了 Cabbird 启动器的公开设计语言（标题栏、分段模式栏、路径卡片、进程状态、底部主操作按钮），但不包含其源码或二进制；本仓库仍为 Apache-2.0。

双击 exe 后直接显示主页面，不会弹出 cmd 窗口。

## 主界面

### 启动页

- **启动器目录**：可选。点击“选择”指定官方启动器 exe。若配置了 `LauncherPath` 与 `LauncherClickX/Y`，“开始游戏并附加”会先启动启动器并点击其开始按钮。
- **游戏目录**：可选。点击“选择”指定游戏安装目录；配置后可直接启动游戏 exe。
- **自动探测游戏进程**：开启后按 `UnrealWindow` 窗口和 `ProcessKeywords` 打分识别目标进程。
- **注入后自动打开插件界面**：默认开启；注入成功后把游戏窗口置前并发送热键（默认 Insert）。
- **完成后关闭启动器**：默认关闭；若开启，附加成功后启动器自动退出。
- **进程状态**：每 1 秒刷新；显示是否发现游戏进程、PID、运行时 DLL 路径。点击“刷新”可立即重新探测。
- **事件日志区**：显示最近的状态变化；完整日志写入 exe 同目录 `SpBridgeLauncher.log`。
- **一键注入**：不启动任何程序，直接查找已运行进程、注入 DLL 并尝试打开插件页面。
- **开始游戏并附加**：启动启动器/游戏、等待目标进程、注入并打开插件页面。

### 设置页

- 三个开关同样可以在设置页修改。
- **等待游戏加载（秒）**：等待目标进程出现的最长时间，范围 5–180。
- **注入后等待（秒）**：注入后到发送打开界面热键之间的等待，范围 0–60。
- **插件界面热键**：点击后按任意键绑定；Esc 取消。显示为 `Insert`、`F9`、`Ctrl` 等。
- **编辑配置文件**：用记事本打开 `SpBridgeLauncher.ini`；外部修改建议重启启动器。
- **恢复默认设置**：恢复开关、等待时间和热键，保留已选择的路径。
- 底部常驻风险提示：危险项目容易封号，请短时限制性使用；高危功能未完全测试，bug 较多。

## 自动探测

1. `AutoDetect=1` 时枚举带 `UnrealWindow` 类名的可见窗口，按 `ProcessKeywords` 对进程名/路径打分，选出目标进程。
2. 自动从 exe 目录、父目录及其子目录搜索 `Backlane.Core.dll`，深度由 `RuntimeSearchDepth` 控制。
3. 若未发现窗口，按 `TargetProcess` 等待进程出现。
4. 注入后若 `OpenPluginUI=1`，把游戏窗口置前并发送 `ToggleKey`（默认 Insert）。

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
OpenPluginUI=1
CloseAfterAttach=0
```

- `TargetProcess`：要等待的进程名；`TARGET_PROCESS.exe` 表示优先自动探测。
- `ProcessKeywords`：自动探测时的关键词，逗号分隔。
- `RuntimeRoot` / `RuntimeDll`：注入 DLL 所在目录与文件名；找不到时自动搜索。
- `GamePath`：直接启动的游戏路径；留空则跳过。
- `LauncherPath` / `LauncherArgs`：先启动第三方启动器。
- `LauncherClickX/Y`：启动器窗口中开始按钮的客户区坐标；`-1` 禁用。
- `LoadWaitSeconds` / `PostInjectSeconds`：等待目标进程与注入后等待秒数。
- `ToggleKey`：打开插件界面的虚拟键，默认 `0x2D`（Insert）。
- `OpenPluginUI` / `CloseAfterAttach`：对应启动页两个开关。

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

构建脚本使用 MSVC x64、Windows SDK 资源编译器和 GDI+，把 `launcher/icon.ico` 编入 exe。若本机 VS/SDK 路径不同，请修改脚本中的路径。

## 调试

- 双击 exe 即可打开主界面；不需要命令行参数。
- 默认不在启动时提权，点击功能按钮时才请求管理员权限。
- 调试可用：`SpBridgeLauncher.exe --no-elevate`（跳过提权）、`--show-error`（错误弹 MessageBox）。
- 排查时查看 `SpBridgeLauncher.log`：会记录候选进程、自动发现的运行时路径、注入结果与按键发送情况。

## 风险提醒

该启动器会向目标进程注入 DLL，属于高风险操作。请短时限制性使用；高危功能未完全测试，bug 较多，可能导致封号或异常行为。

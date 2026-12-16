# 一键启动器

`SpBridgeLauncher.exe` 把启动、等待、注入和打开界面合并为一个可执行文件。

## 行为

1. 检测管理员权限；非管理员时通过 `runas` 自动重启。
2. 读取同目录 `SpBridgeLauncher.ini`。
3. `AutoDetect=1` 时，自动查找带 `UnrealWindow` 的进程，并按进程名/路径中的关键词打分选出目标；同时从 exe 目录及父目录自动搜索 `Backlane.Core.dll`。
4. 按顺序尝试：
   - 若目标进程已运行，直接复用；
   - 否则启动 `LauncherPath` 指向的启动器，可在其窗口中点击“开始游戏”；
   - 否则启动 `GamePath` 指向的游戏；
   - 否则纯等待目标进程出现。
4. 等待 `LoadWaitSeconds` 后，用远程线程调用 `LoadLibraryW` 注入 `RuntimeDll`。
5. 等待 `PostInjectSeconds` 后，把游戏窗口置前并发送 `ToggleKey`（默认 Insert）打开界面。
6. 全过程写入 `SpBridgeLauncher.log`。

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

- `TargetProcess`：要等待的进程名。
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

产物：`bin\SpBridgeLauncher.exe`。

构建脚本使用 MSVC x64；若本机 VS 路径不同，请修改脚本中的编译器与 SDK 路径。

## 风险提醒

该启动器会向目标进程注入 DLL，属于高风险操作。请短时限制性使用；高危功能未完全测试，bug 较多，可能导致封号或异常行为。

## 调试

启动器使用 Windows GUI 子系统，运行时**不弹出 cmd 窗口**。所有信息写入 exe 同目录 `SpBridgeLauncher.log`。

命令行开关：

- `--dry-run`：只做自动探测并写日志，不注入、不发送按键。
- `--no-elevate`：跳过 UAC 提权，便于调试。
- `--verbose`：记录候选进程、探测路径等详细信息。
- `--list-processes`：把所有进程名与路径写入日志后退出。
- `--show-error`：出错时弹出 MessageBox（默认完全静默）。

示例：

```bat
SpBridgeLauncher.exe --dry-run --no-elevate --verbose
SpBridgeLauncher.exe --list-processes --no-elevate
```

排查自动探测失败时，先看 `--list-processes` 日志，确认目标进程名与路径；再把关键词加入 `ProcessKeywords`，或关闭 `AutoDetect` 并显式填写 `TargetProcess`。

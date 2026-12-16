# 一键启动器

`SpBridgeLauncher.exe` 把启动、等待、注入和打开界面合并为一个可执行文件。

## 行为

1. 检测管理员权限；非管理员时通过 `runas` 自动重启。
2. 读取同目录 `SpBridgeLauncher.ini`。
3. 按顺序尝试：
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
TargetProcess=TARGET_PROCESS.exe
RuntimeRoot=.
RuntimeDll=Backlane.Core.dll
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
- `RuntimeRoot` / `RuntimeDll`：注入 DLL 所在目录与文件名。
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

@echo off
setlocal
rem Builds SpBridgeLauncher.exe with MSVC x64.
rem The output is bin\SpBridgeLauncher.exe.

call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1

rem Set SDK paths explicitly so the build also works when vcvars is restricted.
set "SDKROOT=C:\Program Files (x86)\Windows Kits\10"
set "SDKVER=10.0.26100.0"
set "INCLUDE=%INCLUDE%;%SDKROOT%\Include\%SDKVER%\ucrt;%SDKROOT%\Include\%SDKVER%\shared;%SDKROOT%\Include\%SDKVER%\um;%SDKROOT%\Include\%SDKVER%\winrt"
set "LIB=%LIB%;%SDKROOT%\Lib\%SDKVER%\ucrt\x64;%SDKROOT%\Lib\%SDKVER%\um\x64"
set "PATH=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64;%SDKROOT%\bin\%SDKVER%\x64;%PATH%"

set "ROOT=%~dp0.."
if not exist "%ROOT%\bin" mkdir "%ROOT%\bin"
if not exist "%ROOT%\build\launcher" mkdir "%ROOT%\build\launcher"

rc /nologo /fo "%ROOT%\build\launcher\app.res" "%ROOT%\launcher\app.rc"
if errorlevel 1 exit /b 1

if not exist "%ROOT%\bin\SpBridgeLauncher.ini" copy /y "%ROOT%\SpBridgeLauncher.ini" "%ROOT%\bin\SpBridgeLauncher.ini" >nul

cl /nologo /utf-8 /EHsc /O2 /W4 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
  /Fo:"%ROOT%\build\launcher\\" /Fe:"%ROOT%\bin\SpBridgeLauncher.exe" ^
  "%ROOT%\launcher\main.cpp" ^
  "%ROOT%\build\launcher\app.res" ^
  /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib advapi32.lib ole32.lib uuid.lib gdiplus.lib

if errorlevel 1 exit /b 1
echo built %ROOT%\bin\SpBridgeLauncher.exe

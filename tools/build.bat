@echo off
setlocal
rem Builds SpBridge with an externally supplied compatible plugin SDK.
rem Usage: set BacklaneSDK_DIR=<path-to-sdk> && tools\build.bat

set "ROOT=%~dp0.."
set "BUILD=%ROOT%\build"
set "SRC=%ROOT%"
set "SDK=%BacklaneSDK_DIR%"

if "%SDK%"=="" (
  echo BacklaneSDK_DIR is not set.
  exit /b 2
)

cmake -S "%SRC%" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBacklaneSDK_DIR="%SDK%"
if errorlevel 1 exit /b 1

cmake --build "%BUILD%" --parallel
exit /b %ERRORLEVEL%

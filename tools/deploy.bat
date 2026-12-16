@echo off
setlocal
rem Copies build output into a target runtime root.
rem Usage: tools\deploy.bat <runtime-root>

set "ROOT=%~dp0.."
set "RUNTIME=%~1"
if "%RUNTIME%"=="" (
  echo Usage: deploy.bat ^<runtime-root^>
  exit /b 2
)

copy /y "%ROOT%\build\package\core\SpBridgeCore.dll" "%RUNTIME%\" >nul
for %%P in (SpBridge1Combat SpBridge2Movement SpBridge3World SpBridge4Automation SpBridge5Display) do (
  if not exist "%RUNTIME%\plugins\%%P" mkdir "%RUNTIME%\plugins\%%P"
  copy /y "%ROOT%\build\package\%%P\manifest.json" "%RUNTIME%\plugins\%%P\" >nul
  copy /y "%ROOT%\build\package\%%P\plugin.dll" "%RUNTIME%\plugins\%%P\" >nul
  xcopy /e /i /y /q "%ROOT%\build\package\%%P\lua" "%RUNTIME%\plugins\%%P\lua" >nul
)
echo deployed to %RUNTIME%

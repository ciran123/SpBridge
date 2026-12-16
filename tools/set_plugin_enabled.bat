@echo off
setlocal
rem Writes a plugin-enablement.json with all SpBridge plugins off by default.
rem Usage: tools\set_plugin_enabled.bat <runtime-config-dir> [on|off]

set "CFG_DIR=%~1"
set "MODE=%~2"
if "%CFG_DIR%"=="" (
  echo Usage: set_plugin_enabled.bat ^<runtime-config-dir^> [on^|off]
  exit /b 2
)
if /I "%MODE%"=="" set "MODE=off"
set "VALUE=false"
if /I "%MODE%"=="on" set "VALUE=true"

if not exist "%CFG_DIR%" mkdir "%CFG_DIR%"
(
echo {
echo   "defaultEnabled": false,
echo   "plugins": {
echo     "spbridge.automation": %VALUE%,
echo     "spbridge.combat": %VALUE%,
echo     "spbridge.display": %VALUE%,
echo     "spbridge.movement": %VALUE%,
echo     "spbridge.world": %VALUE%
echo   },
echo   "schemaVersion": 1
echo }
) > "%CFG_DIR%\plugin-enablement.json"
echo plugin-enablement.json -^> SpBridge=%VALUE%

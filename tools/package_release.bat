@echo off
setlocal
rem Builds the release folder, portable zip and online plugin repository artifacts.
rem Usage: tools\package_release.bat <backlane-stage-dir> [repo-base-url] [plugin-build-dir]
rem   <backlane-stage-dir>  directory that contains Backlane\Backlane.Core.dll
rem   [repo-base-url]       HTTPS base URL for per-plugin zips in pluginmaster.json
rem   [plugin-build-dir]    game-ready plugin build (core/ + SpBridge1Combat..5Display);
rem                         defaults to <repo>\build\package

set "ROOT=%~dp0.."
set "RUNTIME=%~1"
set "REPO_BASE=%~2"
set "PLUGIN_BUILD=%~3"

if "%RUNTIME%"=="" (
  echo Usage: package_release.bat ^<backlane-stage-dir^> [repo-base-url] [plugin-build-dir]
  exit /b 2
)
if "%PLUGIN_BUILD%"=="" set "PLUGIN_BUILD=%ROOT%\build\package"

if "%REPO_BASE%"=="" (
  python "%ROOT%\tools\package_release.py" --repo "%ROOT%" --runtime "%RUNTIME%" --plugin-build "%PLUGIN_BUILD%"
) else (
  python "%ROOT%\tools\package_release.py" --repo "%ROOT%" --runtime "%RUNTIME%" --plugin-build "%PLUGIN_BUILD%" --repo-base "%REPO_BASE%"
)
exit /b %ERRORLEVEL%

@echo off
setlocal
rem Builds the release folder, portable zip and online plugin repository artifacts.
rem Usage: tools\package_release.bat <backlane-stage-dir> [repo-base-url]
rem   <backlane-stage-dir>  directory that contains Backlane\Backlane.Core.dll
rem   [repo-base-url]       HTTPS base URL for per-plugin zips in pluginmaster.json

set "ROOT=%~dp0.."
set "RUNTIME=%~1"
set "REPO_BASE=%~2"

if "%RUNTIME%"=="" (
  echo Usage: package_release.bat ^<backlane-stage-dir^> [repo-base-url]
  exit /b 2
)

set "EXTRA="
if not "%REPO_BASE%"=="" set "EXTRA=--repo-base %REPO_BASE%"

python "%ROOT%\tools\package_release.py" --repo "%ROOT%" --runtime "%RUNTIME%" %EXTRA%
exit /b %ERRORLEVEL%

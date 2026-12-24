@echo off
rem Check the setup and the note rules first, so each failure can say which one it is.
rem Keep the messages in step with run-editor.
setlocal
call "%~dp0find-msvc.cmd"
if errorlevel 1 exit /b 1
cd /d "%~dp0.." || exit /b 1

set "version="
for /f "tokens=3" %%v in ('cmake --version 2^>nul ^| findstr /b /c:"cmake version"') do set "version=%%v"
if not defined version goto old_cmake
for /f "tokens=1,2 delims=." %%a in ("%version%") do set /a "number=%%a*100+%%b"
if %number% LSS 325 goto old_cmake
call "%~dp0check-edits.cmd"
if errorlevel 1 exit /b 1

echo.
echo Preparing the editor. The first time downloads and builds everything, so it can take half an hour.
cmake --preset editor
if errorlevel 1 goto configure_failed
cmake --build --preset editor
if errorlevel 1 goto build_failed
cmake --build --preset run-editor
exit /b %errorlevel%

:old_cmake
if not defined version set "version=none"
echo Setup problem, not your code. Install CMake 3.25 or newer (found: %version%). 1>&2
echo Choose "Add CMake to the PATH" in its installer, then restart VS Code. 1>&2
echo https://cmake.org/download/ 1>&2
exit /b 1

:configure_failed
echo. 1>&2
echo Setup problem, not your code. See docs\building\windows.md for what to install. 1>&2
exit /b 1

:build_failed
echo. 1>&2
echo The editor didn't build. The first "error" above names the file and line. 1>&2
exit /b 1

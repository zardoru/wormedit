@echo off
rem Put the Visual Studio compiler on PATH. VS Code normally starts outside its developer prompt.
where cl.exe >nul 2>&1
if not errorlevel 1 exit /b 0
set "vsroot="
if not exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" goto missing
pushd "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer" || goto missing
for /f "delims=" %%i in ('vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do set "vsroot=%%i"
popd
if not defined vsroot goto missing
call "%vsroot%\VC\Auxiliary\Build\vcvars64.bat" >nul
where cl.exe >nul 2>&1
if not errorlevel 1 exit /b 0

:missing
echo Setup problem, not your code. Install Visual Studio Build Tools with 1>&2
echo "Desktop development with C++" and a Windows SDK, then run this again. 1>&2
echo https://visualstudio.microsoft.com/visual-cpp-build-tools/ 1>&2
exit /b 1

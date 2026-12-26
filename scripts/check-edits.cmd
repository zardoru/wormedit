@echo off
rem Keep the messages in step with check-edits. tests/scripts/check_edits_tests.py runs both.
setlocal
call "%~dp0find-msvc.cmd"
if errorlevel 1 exit /b 1

cd /d "%~dp0.." || exit /b 1
set "tries=0"
:claim
rem Checks that start in the same second draw the same numbers, so draw again.
set "work=%TEMP%\wormedit-edits-%RANDOM%-%RANDOM%"
mkdir "%work%" 2>nul && goto claimed
set /a tries+=1
if %tries% lss 50 goto claim
echo Setup problem, not your code. Couldn't create a folder in %TEMP%. 1>&2
exit /b 1
:claimed
set "result=1"
set "flags=/nologo /EHsc /std:c++latest /permissive- /utf-8"
echo Checking the compiler before reading any editor code...
cl.exe %flags% /Fo"%work%\setup.obj" /Fe"%work%\setup.exe" cmake\check_cxx23.cpp
if errorlevel 1 goto setup_failed
"%work%\setup.exe"
rem A crash is negative, which "if errorlevel 1" would miss.
if not "%errorlevel%"=="0" goto setup_failed
echo Your setup works for note edits.
if not "%~1"=="--setup" goto build
set "result=0"
goto cleanup

:build
rem Refuse mistakes that C++ would otherwise let through: = for ==, a missing
rem return, a value that goes nowhere, a stray semicolon, an unset variable.
set "traps=/we4706 /we4715 /we4552 /we4553 /we4555 /we4390 /we4700"
echo Building the note rules and tests...
cl.exe %flags% %traps% /Iinclude /Isrc ^
    /Fo"%work%\\" /Fe"%work%\check-edits.exe" @scripts\edit-sources.rsp
if errorlevel 1 goto build_failed
"%work%\check-edits.exe"
set "result=%errorlevel%"
if "%result%"=="0" goto cleanup
if "%result%"=="1" goto cleanup
rem Windows reports a crash as a large negative number.
echo. 1>&2
echo Your change built, then crashed during the last check named above. 1>&2
echo Look for a division by zero, or a list index that is too big or below zero. 1>&2
set "result=1"
goto cleanup

:setup_failed
echo Setup problem, not your code. Update Visual Studio Build Tools and its Windows SDK. 1>&2
goto cleanup

:build_failed
echo. 1>&2
echo Your change didn't build. The first "error" above names the file and line. 1>&2
echo The mistake is on that line or just before it. Fix it, save, and run this again. 1>&2

:cleanup
rmdir /s /q "%work%"
exit /b %result%

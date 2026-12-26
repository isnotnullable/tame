@echo off
rem Runs the tests in the folder beside this file. They use a stand-in for
rem ARK's server and change nothing outside that folder.
cd /d "%~dp0"
if not exist ark-launcher-tests\tests.exe (
    echo Run build-tests.bat first.
    pause
    exit /b 1
)
copy /y ..\TAME.exe ark-launcher-tests\ >nul
ark-launcher-tests\tests.exe %* > test-log.txt
type test-log.txt
echo.
echo The same text is in test-log.txt.
pause

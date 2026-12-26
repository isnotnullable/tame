@echo off
rem Builds the tests with gcc from the PATH, or else with Visual C++. For that
rem one, run this from a "x64 Native Tools Command Prompt".
cd /d "%~dp0"
set "WIN64=ark-launcher-tests\server\ShooterGame\Binaries\Win64"
set "SOURCES=tests.c measure.c ..\src\core.c ..\src\options.c ..\src\share.c ..\src\rcon.c ..\src\console.c ..\src\backup.c ..\src\schedule.c"
if not exist %WIN64% mkdir %WIN64%
if not exist ark-launcher-tests\steamcmd mkdir ark-launcher-tests\steamcmd
where gcc >nul 2>&1
if errorlevel 1 goto msvc
gcc -O1 -g -std=c11 -Wall -fstack-protector-all fake_server.c -o %WIN64%\ArkAscendedServer.exe -mwindows -static -lws2_32
gcc -O1 -g -std=c11 -Wall -fstack-protector-all fake_steamcmd.c -o ark-launcher-tests\steamcmd\steamcmd.exe -static
gcc -O1 -g -std=c11 -Wall -fstack-protector-all -I..\src %SOURCES% -o ark-launcher-tests\tests.exe -static -lws2_32 -lshell32 -lpdh
goto done
:msvc
if not exist obj mkdir obj
cl /nologo /O1 /MT /GS /D_CRT_SECURE_NO_WARNINGS fake_server.c /Foobj\ /Fe%WIN64%\ArkAscendedServer.exe /link /SUBSYSTEM:WINDOWS user32.lib ws2_32.lib
cl /nologo /O1 /MT /GS /D_CRT_SECURE_NO_WARNINGS fake_steamcmd.c /Foobj\ /Feark-launcher-tests\steamcmd\steamcmd.exe
cl /nologo /O1 /MT /GS /D_CRT_SECURE_NO_WARNINGS /I..\src %SOURCES% /Foobj\ /Feark-launcher-tests\tests.exe /link user32.lib shell32.lib ws2_32.lib pdh.lib
:done
pause

@echo off
rem Builds compare.exe and the stand-in server with gcc from the PATH.
rem What to measure goes into targets.txt beside them. See targets-example.txt.
cd /d "%~dp0"
set "FLAGS=-std=c99 -Wall -Wextra -O2 -s -static -D_WIN32_WINNT=0x0A00 -DPSAPI_VERSION=2"
gcc %FLAGS% compare.c ..\measure.c -o compare.exe -lpdh -lgdi32
if errorlevel 1 exit /b 1
gcc %FLAGS% -mwindows standin.c -o ArkAscendedServer.exe
if errorlevel 1 exit /b 1

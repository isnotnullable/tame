@echo off
setlocal EnableDelayedExpansion
title Build TAME

rem ------------------------------------------------------------------
rem  Builds TAME.exe in this folder.
rem  Uses Visual C++ when it is installed, and otherwise gcc or clang
rem  from the PATH. What the compiler says is kept in build-log.txt.
rem ------------------------------------------------------------------

cd /d "%~dp0"
set "HERE=%CD%"
set "OUT=TAME.exe"
set "LOG=build-log.txt"
set "DEFINES=IMGUI_IMPL_WIN32_DISABLE_GAMEPAD"
set "C_FILES=src\main.c src\core.c src\options.c src\share.c src\rcon.c src\console.c src\backup.c src\schedule.c src\gpu.c"
set "CPP_FILES=src\ui.cpp src\ui_log.cpp src\ui_soft.cpp src\ui_win32.cpp src\theme.cpp third_party\imgui\imgui.cpp third_party\imgui\imgui_draw.cpp third_party\imgui\imgui_tables.cpp third_party\imgui\imgui_widgets.cpp third_party\imgui\imgui_impl_win32.cpp third_party\imgui\imgui_impl_dx11.cpp"
set "RESULT=1"

if not exist build mkdir build
> "%LOG%" echo Build started %DATE% %TIME%

rem ---- Visual C++ ---------------------------------------------------
where cl >nul 2>&1
if not errorlevel 1 goto msvc

set "VSINSTALLER=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
if not exist "%VSINSTALLER%\vswhere.exe" goto try_gnu
set "VSDIR="
pushd "%VSINSTALLER%"
for /f "usebackq tokens=*" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
popd
if not defined VSDIR goto try_gnu
if not exist "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" goto try_gnu
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%HERE%"
where cl >nul 2>&1
if errorlevel 1 goto try_gnu

:msvc
echo Building with Visual C++...
>> "%LOG%" echo Compiler: Visual C++
rc /nologo /Isrc /fobuild\launcher.res src\launcher.rc >> "%LOG%" 2>&1
if errorlevel 1 goto finish
cl /nologo /O2 /MT /W3 /GR- /D_CRT_SECURE_NO_WARNINGS /D_HAS_EXCEPTIONS=0 /D%DEFINES% /DIMGUI_ENABLE_TEST_ENGINE /Isrc /Ithird_party\imgui %C_FILES% %CPP_FILES% build\launcher.res /Fobuild\ /Fe%OUT% /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib dwmapi.lib imm32.lib ws2_32.lib >> "%LOG%" 2>&1
set "RESULT=!errorlevel!"
goto finish

rem ---- gcc or clang --------------------------------------------------
:try_gnu
set "CC="
set "CXX="
where gcc >nul 2>&1
if not errorlevel 1 (
    set "CC=gcc"
    set "CXX=g++"
)
if defined CC goto gnu
where clang >nul 2>&1
if not errorlevel 1 (
    set "CC=clang"
    set "CXX=clang++"
)
if defined CC goto gnu

>> "%LOG%" echo No C and C++ compiler was found.
>> "%LOG%" echo Install the Visual Studio Build Tools with "Desktop development with C++",
>> "%LOG%" echo or put gcc or clang on the PATH, and run build.bat again.
goto finish

:gnu
echo Building with %CC%...
>> "%LOG%" echo Compiler: %CC%
set "RESULT=0"
set "OBJECTS="
for %%f in (%C_FILES%) do (
    %CC% -c -O2 -std=c11 -Wall -D%DEFINES% -DIMGUI_ENABLE_TEST_ENGINE -Isrc -Ithird_party\imgui "%%f" -o "build\%%~nf.o" >> "%LOG%" 2>&1
    if errorlevel 1 set "RESULT=1"
    set "OBJECTS=!OBJECTS! build\%%~nf.o"
)
for %%f in (%CPP_FILES%) do (
    %CXX% -c -O2 -std=c++11 -Wall -fno-exceptions -fno-rtti -D%DEFINES% -DIMGUI_ENABLE_TEST_ENGINE -Isrc -Ithird_party\imgui "%%f" -o "build\%%~nf.o" >> "%LOG%" 2>&1
    if errorlevel 1 set "RESULT=1"
    set "OBJECTS=!OBJECTS! build\%%~nf.o"
)
if not "!RESULT!"=="0" goto finish
rem The icon. gcc comes with windres, clang may not, and the launcher does without.
where windres >nul 2>&1
if errorlevel 1 (
    >> "%LOG%" echo windres was not found, so TAME.exe gets no icon of its own.
) else (
    windres -Isrc src\launcher.rc -o build\launcher-res.o >> "%LOG%" 2>&1
    if errorlevel 1 (
        set "RESULT=1"
        goto finish
    )
    set "OBJECTS=!OBJECTS! build\launcher-res.o"
)
%CXX% !OBJECTS! -o "%OUT%" -mwindows -static -ldwmapi -limm32 -lws2_32 -lgdi32 -lshell32 -luser32 >> "%LOG%" 2>&1
set "RESULT=!errorlevel!"

:finish
if "!RESULT!"=="0" (
    >> "%LOG%" echo BUILD OK
) else (
    >> "%LOG%" echo BUILD FAILED
)
type "%LOG%"
echo.
if "!RESULT!"=="0" (
    echo Done. TAME.exe is in this folder.
) else (
    echo The build did not finish. The messages above are also in build-log.txt.
)
echo.
pause
exit /b !RESULT!

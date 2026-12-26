@echo off
setlocal
title ARK Ascended Server - Install or Update

rem ------------------------------------------------------------------
rem  Downloads SteamCMD from Valve, then installs or updates the
rem  ARK: Survival Ascended dedicated server (Steam app 2430930).
rem  Everything is kept in the same folder as this script.
rem  Run it again any time to update the server.
rem ------------------------------------------------------------------

set "ROOT=%~dp0"
set "STEAMCMD_DIR=%ROOT%steamcmd"
set "SERVER_DIR=%ROOT%server"
set "SERVER_EXE=%SERVER_DIR%\ShooterGame\Binaries\Win64\ArkAscendedServer.exe"

if exist "%STEAMCMD_DIR%\steamcmd.exe" goto install

echo Downloading SteamCMD from Valve...
if not exist "%STEAMCMD_DIR%" mkdir "%STEAMCMD_DIR%"
curl.exe -L --fail -o "%STEAMCMD_DIR%\steamcmd.zip" "https://steamcdn-a.akamaihd.net/client/installer/steamcmd.zip"
if errorlevel 1 goto download_failed
tar.exe -xf "%STEAMCMD_DIR%\steamcmd.zip" -C "%STEAMCMD_DIR%"
if not exist "%STEAMCMD_DIR%\steamcmd.exe" goto download_failed
del "%STEAMCMD_DIR%\steamcmd.zip" >nul 2>&1

:install
echo.
echo Installing or updating the ARK: Survival Ascended dedicated server.
echo This is a big download, roughly 11 GB or more, so it can take a while.
echo Leave this window open until it says it is finished.
echo.
"%STEAMCMD_DIR%\steamcmd.exe" +force_install_dir "%SERVER_DIR%" +login anonymous +app_update 2430930 validate +quit

echo.
if exist "%SERVER_EXE%" goto done
echo The server files are not all there yet.
echo Run this script again. SteamCMD often needs a second pass
echo the first time, after it has updated itself.
echo.
pause
exit /b 1

:done
echo Finished. The server is installed and up to date.
echo Next: open TAME.exe and press Start server.
echo.
pause
exit /b 0

:download_failed
echo.
echo Could not download SteamCMD. Check your internet connection and try again.
echo.
pause
exit /b 1

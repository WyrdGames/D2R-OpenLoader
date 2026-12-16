@echo off
rem SPDX-License-Identifier: LGPL-3.0-or-later
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1

set "SELF_DIR=%~dp0"
set "NO_DIALOGS="
if "%OPENLOADER_NO_DIALOGS%"=="1" set "NO_DIALOGS=1"
for %%I in ("%SELF_DIR%..") do set "GAME_DIR=%%~fI"
rem A trailing backslash would escape the closing quote of --game-dir.
if "%GAME_DIR:~-1%"=="\" set "GAME_DIR=%GAME_DIR%."

rem shift /1 leaves %* untouched, so every argument is still forwarded.
:scan
if "%~1"=="" goto scanned
if /i "%~1"=="--no-dialogs" set "NO_DIALOGS=1"
shift /1
goto scan

:scanned
if not exist "%SELF_DIR%ol_mapper_launch.exe" goto no_launcher
if not exist "%GAME_DIR%\D2R.exe" goto no_game

"%SELF_DIR%ol_mapper_launch.exe" --image "%GAME_DIR%\D2R.exe" --game-dir "%GAME_DIR%" %*
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" exit /b 0

echo.
echo OpenLoader did not start the game, or the game ended with an error. Exit code %RC%.
echo The messages above say why. See the Troubleshooting section of "%SELF_DIR%README.md".
echo Add --log openloader.log to keep the messages in a file.
if not defined NO_DIALOGS pause
exit /b %RC%

:no_launcher
echo ERROR: "%SELF_DIR%ol_mapper_launch.exe" is missing. Run install_openloader.bat again.
if not defined NO_DIALOGS pause
exit /b 3

:no_game
echo ERROR: "%GAME_DIR%\D2R.exe" was not found.
echo This script belongs in the OpenLoader folder inside your game folder; install_openloader.bat puts it there.
if not defined NO_DIALOGS pause
exit /b 3

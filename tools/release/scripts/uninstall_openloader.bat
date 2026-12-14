@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1

rem Captured before any shift /1, which would also move %0.
set "SELF_DIR=%~dp0"
set "GAME_DIR="
set "ASSUME_YES="
set "NO_PAUSE="
if "%OPENLOADER_NO_DIALOGS%"=="1" set "NO_PAUSE=1"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="--yes" goto opt_yes
if /i "%~1"=="-y" goto opt_yes
if /i "%~1"=="--no-pause" goto opt_no_pause
if /i "%~1"=="--game-dir" goto opt_game_dir
if /i "%~1"=="--help" goto usage
set "ARG=%~1"
if "%ARG:~0,1%"=="-" goto bad_argument
if defined GAME_DIR goto bad_argument
set "GAME_DIR=%~f1"
shift /1
goto parse

:opt_yes
set "ASSUME_YES=1"
shift /1
goto parse

:opt_no_pause
set "NO_PAUSE=1"
shift /1
goto parse

:opt_game_dir
if "%~2"=="" goto usage
set "GAME_DIR=%~f2"
shift /1
shift /1
goto parse

:parsed
if defined GAME_DIR goto have_game_dir
for %%I in ("%SELF_DIR%.") do set "SELF_NAME=%%~nxI"
if /i not "%SELF_NAME%"=="OpenLoader" goto usage
for %%I in ("%SELF_DIR%..") do set "GAME_DIR=%%~fI"

:have_game_dir
if "%GAME_DIR:~-1%"=="\" set "GAME_DIR=%GAME_DIR:~0,-1%"
set "TARGET=%GAME_DIR%\OpenLoader"

rem Only a folder holding OpenLoader's own binaries, and no game or D2RLoader files, is ever removed.
if not exist "%TARGET%\" goto not_install
if not exist "%TARGET%\ol_mapper_launch.exe" if not exist "%TARGET%\OpenLoaderCore.dll" goto not_install
set "PROTECTED="
if exist "%TARGET%\D2R.exe" set "PROTECTED=D2R.exe"
if exist "%TARGET%\.build.info" set "PROTECTED=.build.info"
if exist "%TARGET%\D2RLoader.exe" set "PROTECTED=D2RLoader.exe"
if exist "%TARGET%\d2rloader\" set "PROTECTED=d2rloader"
if exist "%TARGET%\Data\" (
    for /r "%TARGET%\Data" %%I in (*) do if /i not "%%~dpI"=="%TARGET%\Data\stash\" set "PROTECTED=Data\%%~nxI"
    for /d /r "%TARGET%\Data" %%I in (*) do if /i not "%%~fI"=="%TARGET%\Data\stash" set "PROTECTED=Data\%%~nxI"
)
for /r "%TARGET%" %%I in (D2R.exe .build.info D2RLoader.exe) do if exist "%%~fI" set "PROTECTED=%%~nxI"
for /d /r "%TARGET%" %%I in (d2rloader) do if exist "%%~fI\" set "PROTECTED=%%~nxI"
if defined PROTECTED goto not_install

if defined ASSUME_YES goto remove
if defined NO_PAUSE goto need_yes
echo This deletes "%TARGET%" including OpenLoader.toml, logs and any plugins or scripts you added there.
set "ANSWER="
set /p "ANSWER=Type y to uninstall: "
setlocal EnableDelayedExpansion
set "CONFIRMED="
if /i "!ANSWER!"=="y" set "CONFIRMED=1"
if /i "!ANSWER!"=="yes" set "CONFIRMED=1"
endlocal & set "CONFIRMED=%CONFIRMED%"
if not defined CONFIRMED goto cancelled

:remove
set "HAD_EXE="
set "HAD_DATA="
set "HAD_BUILD_INFO="
set "HAD_LOADER_EXE="
set "HAD_LOADER_DIR="
if exist "%GAME_DIR%\D2R.exe" set "HAD_EXE=1"
if exist "%GAME_DIR%\Data\" set "HAD_DATA=1"
if exist "%GAME_DIR%\.build.info" set "HAD_BUILD_INFO=1"
if exist "%GAME_DIR%\D2RLoader.exe" set "HAD_LOADER_EXE=1"
if exist "%GAME_DIR%\d2rloader\" set "HAD_LOADER_DIR=1"

rem The current folder cannot be removed, so leave it first.
cd /d "%GAME_DIR%\"
rem This script may delete itself here, so everything left to do sits in one block that cmd has already read.
(
    rd /s /q "%TARGET%"
    set "LEFT="
    if exist "%TARGET%\" for /r "%TARGET%" %%F in (*) do if /i not "%%~nxF"=="uninstall_openloader.bat" set "LEFT=1"
    if defined LEFT (
        echo ERROR: could not remove all of "%TARGET%". Close the game and try again.
        if not defined NO_PAUSE pause
        exit /b 5
    )
    echo Removed "%TARGET%"
    if exist "%TARGET%\" echo NOTE: "%TARGET%" is still there because something has it open. It holds no OpenLoader files; delete it by hand.
    set "LOST="
    if defined HAD_EXE (if exist "%GAME_DIR%\D2R.exe" (echo Kept: D2R.exe) else set "LOST=1")
    if defined HAD_DATA (if exist "%GAME_DIR%\Data\" (echo Kept: Data) else set "LOST=1")
    if defined HAD_BUILD_INFO (if exist "%GAME_DIR%\.build.info" (echo Kept: .build.info) else set "LOST=1")
    if defined HAD_LOADER_EXE (if exist "%GAME_DIR%\D2RLoader.exe" (echo Kept: D2RLoader.exe) else set "LOST=1")
    if defined HAD_LOADER_DIR (if exist "%GAME_DIR%\d2rloader\" (echo Kept: d2rloader) else set "LOST=1")
    if defined LOST (
        echo ERROR: a game or D2RLoader file that existed before is now missing from "%GAME_DIR%".
        if not defined NO_PAUSE pause
        exit /b 5
    )
    echo Game files and D2RLoader files were not modified or deleted.
    if not defined NO_PAUSE pause
    exit /b 0
)

:usage
echo Usage: uninstall_openloader.bat "C:\path\to\Diablo II Resurrected" [--yes] [--no-pause]
echo        uninstall_openloader.bat --game-dir "C:\path\to\Diablo II Resurrected" [--yes] [--no-pause]
echo Run from inside the installed OpenLoader folder, the game folder is detected.
if not defined NO_PAUSE pause
exit /b 2

:bad_argument
echo ERROR: unrecognised argument "%~1"
goto usage

:not_install
echo ERROR: "%TARGET%" is not an OpenLoader install folder. Nothing was deleted.
if not defined NO_PAUSE pause
exit /b 3

:need_yes
echo ERROR: confirmation is needed. Pass --yes to uninstall without a prompt. Nothing was deleted.
exit /b 1

:cancelled
echo Cancelled. Nothing was deleted.
if not defined NO_PAUSE pause
exit /b 1

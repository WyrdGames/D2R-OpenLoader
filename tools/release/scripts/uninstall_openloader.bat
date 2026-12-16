@echo off
rem SPDX-License-Identifier: LGPL-3.0-or-later
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1

rem Captured before any shift /1, which would also move %0.
set "SELF_DIR=%~dp0"
set "SELF_FILE=%~f0"
set "SELF_BASENAME=%~nx0"
set "GAME_DIR="
set "ASSUME_YES="
set "NO_PAUSE="
set "SELF_TEMP="
if "%OPENLOADER_NO_DIALOGS%"=="1" set "NO_PAUSE=1"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="--yes" goto opt_yes
if /i "%~1"=="-y" goto opt_yes
if /i "%~1"=="--no-pause" goto opt_no_pause
if /i "%~1"=="--game-dir" goto opt_game_dir
if /i "%~1"=="--_self-temp" goto opt_self_temp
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

:opt_self_temp
if /i "%SELF_BASENAME:~0,13%"=="ol_uninstall_" set "SELF_TEMP=1"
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
set "SCAN_ERROR="
if exist "%TARGET%\Data\" call :enter_scan_data
if not defined PROTECTED if not defined SCAN_ERROR call :enter_scan_protected
if defined SCAN_ERROR goto scan_failed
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
if defined SELF_TEMP goto do_remove
set "CHECK_DIR=%SELF_DIR%"
call :is_inside_target
if not defined IS_INSIDE goto do_remove

:relocate
rem Run from an absolute temp copy outside TARGET so cmd.exe never re-reads a deleted batch file.
set "COPY="
set "CAND_TMP=%TEMP%"
if defined CAND_TMP call :try_stage_temp
if defined COPY goto have_copy
set "CAND_TMP=%TMP%"
if defined CAND_TMP call :try_stage_temp
if not defined COPY goto relocate_failed

:have_copy
cd /d "%GAME_DIR%\"
if defined NO_PAUSE goto handoff_no_pause
"%COPY%" --_self-temp --yes --game-dir "%GAME_DIR%"

:handoff_no_pause
"%COPY%" --_self-temp --yes --no-pause --game-dir "%GAME_DIR%"

:relocate_failed
echo ERROR: could not stage temporary uninstaller outside "%TARGET%". Run uninstall_openloader.bat from outside "%TARGET%".
if not defined NO_PAUSE pause
exit /b 5

:do_remove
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
rd /s /q "%TARGET%" >nul 2>&1
set "LEFT="
if exist "%TARGET%\" for /r "%TARGET%" %%I in (*) do if /i not "%%~nxI"=="uninstall_openloader.bat" set "LEFT=1"
if defined LEFT goto remove_failed
echo Removed "%TARGET%"
if exist "%TARGET%\" echo NOTE: "%TARGET%" is still there because something has it open. It holds no OpenLoader files; delete it by hand.
set "LOST="
if defined HAD_EXE (if exist "%GAME_DIR%\D2R.exe" (echo Kept: D2R.exe) else set "LOST=1")
if defined HAD_DATA (if exist "%GAME_DIR%\Data\" (echo Kept: Data) else set "LOST=1")
if defined HAD_BUILD_INFO (if exist "%GAME_DIR%\.build.info" (echo Kept: .build.info) else set "LOST=1")
if defined HAD_LOADER_EXE (if exist "%GAME_DIR%\D2RLoader.exe" (echo Kept: D2RLoader.exe) else set "LOST=1")
if defined HAD_LOADER_DIR (if exist "%GAME_DIR%\d2rloader\" (echo Kept: d2rloader) else set "LOST=1")
if defined LOST goto lost_retail
echo Game files and D2RLoader files were not modified or deleted.
if not defined NO_PAUSE pause
set "RC=0"
goto finish

:remove_failed
echo ERROR: could not remove all of "%TARGET%". Close the game and try again.
if not defined NO_PAUSE pause
set "RC=5"
goto finish

:lost_retail
echo ERROR: a game or D2RLoader file that existed before is now missing from "%GAME_DIR%".
if not defined NO_PAUSE pause
set "RC=5"
goto finish

:finish
if not defined SELF_TEMP exit /b %RC%
if exist "%SystemRoot%\system32\wineboot.exe" goto finish_wine
set "SELF_ESC=%~f0"
set "SELF_ESC=%SELF_ESC:^=^^%"
set "SELF_ESC=%SELF_ESC:!=^!%"
(goto) 2>nul & del /f /q "%~f0" >nul 2>&1 & del /f /q "%SELF_ESC%" >nul 2>&1 & cmd /d /c exit %RC%

:finish_wine
del /f /q "%~f0" >nul 2>&1 & exit /b %RC%

:is_inside_target
set "IS_INSIDE="
:is_inside_loop
if "%CHECK_DIR:~-1%"=="\" set "CHECK_DIR=%CHECK_DIR:~0,-1%"
if /i "%CHECK_DIR%"=="%TARGET%" set "IS_INSIDE=1"
if defined IS_INSIDE exit /b 0
for %%I in ("%CHECK_DIR%\..") do set "PARENT_DIR=%%~fI"
if "%PARENT_DIR:~-1%"=="\" set "PARENT_DIR=%PARENT_DIR:~0,-1%"
if /i "%PARENT_DIR%"=="%CHECK_DIR%" exit /b 0
set "CHECK_DIR=%PARENT_DIR%"
goto is_inside_loop

:try_stage_temp
set "CAND_ABS="
for %%I in ("%CAND_TMP%") do set "CAND_ABS=%%~fI"
if not defined CAND_ABS exit /b 0
if not exist "%CAND_ABS%\" exit /b 0
set "CHECK_DIR=%CAND_ABS%"
call :is_inside_target
if defined IS_INSIDE exit /b 0
if "%CAND_ABS:~-1%"=="\" set "CAND_ABS=%CAND_ABS:~0,-1%"
:pick_temp_cand
set "CAND_COPY=%CAND_ABS%\ol_uninstall_%RANDOM%_%RANDOM%.bat"
if exist "%CAND_COPY%" goto pick_temp_cand
copy /y /b "%SELF_FILE%" "%CAND_COPY%" >nul 2>&1
if errorlevel 1 exit /b 0
if not exist "%CAND_COPY%" exit /b 0
set "COPY=%CAND_COPY%"
exit /b 0

:check_attr_reparse
if not defined ATTR set "SCAN_ERROR=1"
if defined SCAN_ERROR exit /b 0
if /i "%ATTR:~8,1%"=="l" set "PROTECTED=reparse"
exit /b 0

:enter_scan_data
set "ATTR="
for %%I in ("%TARGET%\Data") do set "ATTR=%%~aI"
call :check_attr_reparse
if defined PROTECTED exit /b 0
if defined SCAN_ERROR exit /b 0
pushd "%TARGET%\Data" 2>nul
if errorlevel 1 (
    set "SCAN_ERROR=1"
    exit /b 0
)
call :scan_data_here
popd
exit /b 0

:scan_data_here
for /f "eol=/ delims=" %%I in ('dir /b /a-d 2^>nul') do set "PROTECTED=Data"
if defined PROTECTED exit /b 0
for /f "eol=/ delims=" %%I in ('dir /b /ad 2^>nul') do (
    if /i not "%%I"=="stash" set "PROTECTED=Data"
    set "ATTR=%%~aI"
    call :check_attr_reparse
)
if defined PROTECTED exit /b 0
if defined SCAN_ERROR exit /b 0
if not exist "stash\" exit /b 0
pushd "stash" 2>nul
if errorlevel 1 (
    set "SCAN_ERROR=1"
    exit /b 0
)
for /f "eol=/ delims=" %%I in ('dir /b /ad 2^>nul') do set "PROTECTED=Data\stash"
popd
exit /b 0

:enter_scan_protected
set "ATTR="
for %%I in ("%TARGET%") do set "ATTR=%%~aI"
call :check_attr_reparse
if defined PROTECTED exit /b 0
if defined SCAN_ERROR exit /b 0
pushd "%TARGET%" 2>nul
if errorlevel 1 (
    set "SCAN_ERROR=1"
    exit /b 0
)
call :scan_protected_here
popd
exit /b 0

:scan_protected_here
if defined PROTECTED exit /b 0
if defined SCAN_ERROR exit /b 0
if exist "D2R.exe" set "PROTECTED=D2R.exe"
if exist ".build.info" set "PROTECTED=.build.info"
if exist "D2RLoader.exe" set "PROTECTED=D2RLoader.exe"
if exist "d2rloader\" set "PROTECTED=d2rloader"
if defined PROTECTED exit /b 0
for /f "eol=/ delims=" %%I in ('dir /b /ad 2^>nul') do (
    set "ATTR=%%~aI"
    call :check_attr_reparse
    if not defined PROTECTED if not defined SCAN_ERROR (
        pushd "%%I" 2>nul
        if errorlevel 1 (
            set "SCAN_ERROR=1"
        ) else (
            call :scan_protected_here
            popd
        )
    )
)
exit /b 0

:usage
echo Usage: uninstall_openloader.bat "C:\path\to\Diablo II Resurrected" [--yes] [--no-pause]
echo        uninstall_openloader.bat --game-dir "C:\path\to\Diablo II Resurrected" [--yes] [--no-pause]
echo Run from inside the installed OpenLoader folder, the game folder is detected.
if not defined NO_PAUSE pause
set "RC=2"
goto finish

:bad_argument
echo ERROR: unrecognised argument "%~1"
goto usage

:not_install
echo ERROR: "%TARGET%" is not an OpenLoader install folder. Nothing was deleted.
if not defined NO_PAUSE pause
set "RC=3"
goto finish

:scan_failed
echo ERROR: could not inspect all folders inside "%TARGET%". Nothing was deleted.
if not defined NO_PAUSE pause
set "RC=3"
goto finish

:need_yes
echo ERROR: confirmation is needed. Pass --yes to uninstall without a prompt. Nothing was deleted.
set "RC=1"
goto finish

:cancelled
echo Cancelled. Nothing was deleted.
if not defined NO_PAUSE pause
set "RC=1"
goto finish

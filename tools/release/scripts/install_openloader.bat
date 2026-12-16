@echo off
rem SPDX-License-Identifier: LGPL-3.0-or-later
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1

rem Captured before any shift /1, which would also move %0.
set "SRC=%~dp0"
set "GAME_DIR="
set "NO_PAUSE="
if "%OPENLOADER_NO_DIALOGS%"=="1" set "NO_PAUSE=1"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="--no-pause" goto opt_no_pause
if /i "%~1"=="--game-dir" goto opt_game_dir
if /i "%~1"=="--help" goto usage
set "ARG=%~1"
if "%ARG:~0,1%"=="-" goto bad_argument
if defined GAME_DIR goto bad_argument
set "GAME_DIR=%~f1"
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
if not defined GAME_DIR goto usage
if "%GAME_DIR:~-1%"=="\" set "GAME_DIR=%GAME_DIR:~0,-1%"
set "DEST=%GAME_DIR%\OpenLoader"

rem Every check runs before the first write.
if not exist "%GAME_DIR%\D2R.exe" goto no_exe
if not exist "%GAME_DIR%\Data\" goto no_data
if exist "%SRC%D2R.exe" goto source_is_game
set "REQUIRED=ol_mapper_launch.exe ol_tls_host.dll OpenLoaderCore.dll openloader-dump.exe plugins\openloader-lua.dll"
set "REQUIRED=%REQUIRED% launch_openloader.bat uninstall_openloader.bat OpenLoader.toml.example README.md"
set "MISSING="
for %%F in (%REQUIRED%) do if not exist "%SRC%%%F" set "MISSING=%%F"
if defined MISSING goto incomplete

echo Installing OpenLoader into "%DEST%"
if /i "%SRC%"=="%DEST%\" goto seed_config
if not exist "%DEST%\" mkdir "%DEST%"
if not exist "%DEST%\" goto copy_failed
if not exist "%DEST%\plugins\" mkdir "%DEST%\plugins"
if not exist "%DEST%\plugins\" goto copy_failed

set "FAILED="
for %%F in (%REQUIRED%) do call :copy_file "%%F"
for %%F in (OpenLoaderCompatCore.dll install_openloader.bat LICENSE THIRD_PARTY_NOTICES.md COPYING) do call :copy_file "%%F"
for %%D in (data docs) do call :copy_tree_root "%%D"
if defined FAILED goto copy_failed

:seed_config
if exist "%DEST%\OpenLoader.toml" goto keep_config
copy /y /b "%SRC%OpenLoader.toml.example" "%DEST%\OpenLoader.toml" >nul
if not exist "%DEST%\OpenLoader.toml" goto copy_failed
echo [install] Created OpenLoader.toml from OpenLoader.toml.example
goto report

:keep_config
echo [upgrade] Preserving existing OpenLoader.toml

:report
if exist "%GAME_DIR%\d2rloader\config\d2rloader.toml" echo Found d2rloader\config\d2rloader.toml: OpenLoader reads its settings and never writes it. D2RLoader is not modified.
echo.
echo OpenLoader is installed. Start the game with:
echo   "%DEST%\launch_openloader.bat"
echo Read "%DEST%\README.md" first: a build manifest is needed before the game will start.
if not defined NO_PAUSE pause
exit /b 0

:usage
echo Usage: install_openloader.bat "C:\path\to\Diablo II Resurrected" [--no-pause]
echo        install_openloader.bat --game-dir "C:\path\to\Diablo II Resurrected" [--no-pause]
echo You can also drag the game folder onto this file.
if not defined NO_PAUSE pause
exit /b 2

:bad_argument
echo ERROR: unrecognised argument "%~1"
goto usage

:no_exe
echo ERROR: "%GAME_DIR%\D2R.exe" was not found.
echo Pass the folder that contains D2R.exe. Nothing was changed.
if not defined NO_PAUSE pause
exit /b 3

:no_data
echo ERROR: the folder "%GAME_DIR%\Data" was not found.
echo Pass a complete game install. Nothing was changed.
if not defined NO_PAUSE pause
exit /b 3

:source_is_game
echo ERROR: this package was extracted into a game folder: "%SRC%"
echo Extract OpenLoader.zip into its own folder and run the installer from there. Nothing was changed.
if not defined NO_PAUSE pause
exit /b 3

:incomplete
echo ERROR: the package is incomplete, "%MISSING%" is missing next to this script.
echo Extract the whole OpenLoader.zip first, then run the installer from that folder. Nothing was changed.
if not defined NO_PAUSE pause
exit /b 4

:copy_failed
echo ERROR: could not copy every file into "%DEST%".
echo Close the game and any OpenLoader window, then run the installer again.
if not defined NO_PAUSE pause
exit /b 4

:copy_file
if not exist "%SRC%%~1" exit /b 0
rem errorlevel, not the or-operator: Wine's cmd fires that one after successful copies too.
copy /y /b "%SRC%%~1" "%DEST%\%~1" >nul
if errorlevel 1 set "FAILED=%~1"
exit /b 0

:copy_tree_root
if not exist "%SRC%%~1\" exit /b 0
set "ATTR="
for %%I in ("%SRC%%~1") do set "ATTR=%%~aI"
call :check_copy_attr
if errorlevel 1 goto copy_tree_failed
set "TREE_DST=%DEST%\%~1"
pushd "%SRC%%~1" 2>nul
if errorlevel 1 goto copy_tree_failed
call :copy_tree_here
if errorlevel 1 set "FAILED=%~1"
popd
exit /b 0

:copy_tree_here
if not exist "%TREE_DST%\" mkdir "%TREE_DST%"
if not exist "%TREE_DST%\" exit /b 1
set "TREE_ERR="
for %%I in (*) do (
    copy /y /b "%%I" "%TREE_DST%\%%I" >nul
    if errorlevel 1 set "TREE_ERR=1"
)
if defined TREE_ERR exit /b 1
for /d %%I in (*) do (
    set "ATTR=%%~aI"
    call :check_copy_attr
    if errorlevel 1 set "TREE_ERR=1"
    if not defined TREE_ERR (
        pushd "%%I" 2>nul
        if errorlevel 1 (
            set "TREE_ERR=1"
        ) else (
            setlocal
            set "TREE_DST=%TREE_DST%\%%I"
            call :copy_tree_here
            if errorlevel 1 (
                endlocal
                set "TREE_ERR=1"
            ) else (
                endlocal
            )
            popd
        )
    )
)
if defined TREE_ERR exit /b 1
exit /b 0

:check_copy_attr
if not defined ATTR exit /b 1
if /i "%ATTR:~8,1%"=="l" exit /b 1
exit /b 0

:copy_tree_failed
set "FAILED=%~1"
exit /b 0

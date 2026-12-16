@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "OLD_CP="
for /f "tokens=2 delims=:" %%C in ('chcp 2^>nul') do for /f "tokens=1 delims=. " %%D in ("%%C") do set "OLD_CP=%%D"
chcp 65001 >nul 2>&1

rem Captured before any shift /1 so script location stays immutable.
set "OL=%~dp0"
if "%OL:~-1%"=="\" set "OL=%OL:~0,-1%"
for %%I in ("%OL%") do set "OL=%%~fI"
if "%OL:~-1%"=="\" set "OL=%OL:~0,-1%"
for %%I in ("%OL%\..") do set "D2R=%%~fI"
if "%D2R:~-1%"=="\" set "D2R=%D2R:~0,-1%"

set "DRY_RUN=0"
set "STOP=0"
set "NO_DIALOGS=0"
if "%OPENLOADER_NO_DIALOGS%"=="1" set "NO_DIALOGS=1"
set "OPT_FLAGS="
set "MOD_NAME="
set "DC3_MARKER="
set "PATCH_TABLE="
set "GAME_ARGS_OPT="
set "GAME_ARGS="
set "RC=0"

:args
set "_arg=%~1"
if not defined _arg goto args_maybe_end
if /i "%~1"=="-h" goto usage
if /i "%~1"=="--help" goto usage
if "%~1"=="/?" goto usage
if "%~1"=="--" goto rest_args
if /i "%~1"=="--dry-run" goto opt_dry_run
if /i "%~1"=="--stop-before-entry" goto opt_stop
if /i "%~1"=="--no-dialogs" goto opt_no_dialogs
if /i "%~1"=="--dc3-marker" goto opt_dc3
if /i "%~1"=="--patch-table" goto opt_patch_table
if /i "%~1"=="-mod" goto opt_mod
if /i "%~1"=="--mod" goto opt_mod
if /i "%~1"=="--game-args" goto opt_game_args
:args_append
set GAME_ARGS=%GAME_ARGS% %1
shift /1
goto args

:args_maybe_end
if [%1]==[] goto run
goto args_append

:opt_dry_run
set "DRY_RUN=1"
set "OPT_FLAGS=%OPT_FLAGS% --dry-run"
shift /1
goto args

:opt_stop
set "STOP=1"
set "OPT_FLAGS=%OPT_FLAGS% --stop-before-entry"
shift /1
goto args

:opt_no_dialogs
set "NO_DIALOGS=1"
shift /1
goto args

:opt_mod
if "%~2"=="" goto err_mod
set "MOD_NAME=%~2"
shift /1
shift /1
goto args

:opt_dc3
if "%~2"=="" goto err_dc3
for %%I in ("%~2") do set "DC3_MARKER=%%~fI"
shift /1
shift /1
goto args

:opt_patch_table
if "%~2"=="" goto err_patch_table
for %%I in ("%~2") do set "PATCH_TABLE=%%~fI"
shift /1
shift /1
goto args

:opt_game_args
if "%~2"=="" goto err_game_args
if defined GAME_ARGS_OPT goto opt_game_args_append
set "GAME_ARGS_OPT=%~2"
shift /1
shift /1
goto args

:opt_game_args_append
set "GAME_ARGS_OPT=%GAME_ARGS_OPT% %~2"
shift /1
shift /1
goto args

:rest_args
shift /1
:rest_loop
set "_arg=%~1"
if not defined _arg goto rest_maybe_end
:rest_append
set GAME_ARGS=%GAME_ARGS% %1
shift /1
goto rest_loop

:rest_maybe_end
if [%1]==[] goto run
goto rest_append

:run
set "LAUNCH_EXE=%OL%\ol_private_launch.exe"
if not exist "%LAUNCH_EXE%" (
  if exist "%OL%\OpenLoader\ol_private_launch.exe" goto err_run_installer_first
  goto err_no_launcher
)
if not exist "%OL%\OpenLoaderCore.dll" goto err_no_core
if not defined PATCH_TABLE set "PATCH_TABLE=%OL%\clean91923.olpatch"
if not exist "%PATCH_TABLE%" goto err_no_patch_table
set "_CHECK_PATH=%PATCH_TABLE%"
call :inspect_path
if "%_IS_DIR%"=="1" goto err_no_patch_table

set "REPARSE_PATH="
set "_CHECK_PATH=%OL%\logs"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
if defined REPARSE_PATH goto err_reparse
if exist "%OL%\logs" if not "%_IS_DIR%"=="1" goto err_bad_logs
set "_CHECK_PATH=%OL%\logs\ol-launch.log"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
if defined REPARSE_PATH goto err_reparse
if "%_IS_DIR%"=="1" goto err_bad_logs

if "%DRY_RUN%"=="1" goto after_dc3
if defined DC3_MARKER goto check_dc3_exists
if exist "%OL%\dc3-verified.marker" set "DC3_MARKER=%OL%\dc3-verified.marker"
if not defined DC3_MARKER goto err_no_dc3

:check_dc3_exists
if not exist "%DC3_MARKER%" goto err_no_dc3

:after_dc3
set "CMD_DATA_POLICY="
if exist "%OL%\data-builds.toml" set CMD_DATA_POLICY=--data-policy "%OL%\data-builds.toml"
set "CMD_MOD="
if defined MOD_NAME set CMD_MOD=--mod "%MOD_NAME%"
set "CMD_DC3="
if defined DC3_MARKER set CMD_DC3=--dc3-marker "%DC3_MARKER%"
set "CMD_GAME_ARGS="
if defined GAME_ARGS_OPT set CMD_GAME_ARGS=--game-args "%GAME_ARGS_OPT%"
set "CMD_NO_DIALOGS="
if "%NO_DIALOGS%"=="1" set "CMD_NO_DIALOGS= --no-dialogs"

set "_CHECK_PATH=%OL%"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
if defined REPARSE_PATH goto err_reparse
set "_CHECK_PATH=%OL%\logs"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
if defined REPARSE_PATH goto err_reparse
if not "%_IS_DIR%"=="1" mkdir "%OL%\logs" >nul 2>&1
set "_CHECK_PATH=%OL%\logs"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
if defined REPARSE_PATH goto err_reparse
if not "%_IS_DIR%"=="1" goto err_bad_logs
set "_CHECK_PATH=%OL%\logs\ol-launch.log"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
if defined REPARSE_PATH goto err_reparse
if "%_IS_DIR%"=="1" goto err_bad_logs
if exist "%OL%\logs\ol-launch.log" del /f /q "%OL%\logs\ol-launch.log" >nul 2>&1
if exist "%OL%\logs\ol-launch.log" goto err_bad_logs

pushd "%D2R%"
if errorlevel 1 goto err_pushd
"%LAUNCH_EXE%" --profile d2r-91923-clean --image "%OL%\image\d2r-91923-clean.exe" --manifest "%OL%\manifests\d2r-91923-clean" --bindings "%OL%\bindings\d2r-91923-clean.toml" --patch-table "%PATCH_TABLE%" --config "%OL%\OpenLoader.toml" --host "%OL%\ol_private_host.dll" --game-dir "%D2R%" --log "%OL%\logs\ol-launch.log"%CMD_NO_DIALOGS%%OPT_FLAGS% %CMD_DATA_POLICY% %CMD_MOD% %CMD_DC3% %CMD_GAME_ARGS% --%GAME_ARGS%
set "RC=%ERRORLEVEL%"
popd
echo ol_private_launch exit code %RC% (log: OpenLoader\logs\ol-launch.log)
goto finish

:inspect_path
set "_IS_DIR=0"
set "_IS_REPARSE=0"
if not defined _CHECK_PATH exit /b 0
set "_ATTR="
for %%A in ("%_CHECK_PATH%") do set "_ATTR=%%~aA"
if not defined _ATTR exit /b 0
if /i not "%_ATTR:d=%"=="%_ATTR%" set "_IS_DIR=1"
if /i not "%_ATTR:l=%"=="%_ATTR%" set "_IS_REPARSE=1"
exit /b 0

:usage
echo Usage: OpenLoader\launch_openloader_clean91923.bat [options] [--] [game args...]
echo.
echo Options:
echo   -h, --help, /?         Show this help and exit 0
echo   --dry-run              Verify image, manifests and bindings without mapping (no DC-3 marker needed)
echo   --stop-before-entry    Map image and verify bindings, stop before game entry point
echo   -mod, --mod NAME       Activate mod NAME (^<D2R^>\mods\NAME) and forward -mod NAME to the game
echo   --game-args "..."      Additional game argument string forwarded to D2R
echo   --dc3-marker FILE      Path to DC-3 offline verification marker file
echo   --patch-table FILE     Path to runtime patch table file (default: ^<D2R^>\OpenLoader\clean91923.olpatch)
echo   --no-dialogs           Never show error dialogs or wait for a key (also: set OPENLOADER_NO_DIALOGS=1)
echo.
echo DC-3 offline requirement:
echo   Before --stop-before-entry or live launch, add Windows Defender Firewall outbound block rules
echo   for ^<D2R^>\OpenLoader\ol_private_launch.exe and ^<D2R^>\BlizzardError.exe, then create
echo   OpenLoader\dc3-verified.marker with "DC-3 block verified" on line 1 (or pass --dc3-marker FILE).
set "RC=0"
goto restore_cp

:err_mod
echo error: -mod / --mod requires a mod name 1>&2
set "RC=2"
goto finish

:err_dc3
echo error: --dc3-marker requires a file path 1>&2
set "RC=2"
goto finish

:err_patch_table
echo error: --patch-table requires a file path 1>&2
set "RC=2"
goto finish

:err_game_args
echo error: --game-args requires an argument string 1>&2
set "RC=2"
goto finish

:err_run_installer_first
echo error: this script is inside the extracted archive folder ("%OL%"). 1>&2
echo fix: run install_openloader_clean91923.bat first, then launch from ^<D2R^>\OpenLoader\launch_openloader_clean91923.bat 1>&2
set "RC=2"
goto finish

:err_no_launcher
echo error: "%OL%\ol_private_launch.exe" was not found 1>&2
echo fix: run install_openloader_clean91923.bat to install OpenLoader Clean-91923 into "%OL%" 1>&2
set "RC=2"
goto finish

:err_no_core
echo error: "%OL%\OpenLoaderCore.dll" was not found 1>&2
echo fix: run install_openloader_clean91923.bat to reinstall OpenLoader Clean-91923 into "%OL%" 1>&2
set "RC=2"
goto finish

:err_no_patch_table
echo error: patch table "%PATCH_TABLE%" was not found 1>&2
echo fix: run install_openloader_clean91923.bat to reinstall into "%OL%", or pass --patch-table FILE 1>&2
set "RC=2"
goto finish

:err_reparse
echo error: refusing to use symlink or junction for log path: "%REPARSE_PATH%" 1>&2
set "RC=2"
goto finish

:err_bad_logs
echo error: log path "%OL%\logs\ol-launch.log" is obstructed or could not be prepared 1>&2
set "RC=2"
goto finish

:err_pushd
echo error: could not enter D2R directory "%D2R%" 1>&2
set "RC=2"
goto finish

:err_no_dc3
echo error: DC-3 offline marker not found. 1>&2
echo Outbound network egress must be blocked before mapping or launching the game. 1>&2
echo Add Windows Defender Firewall outbound block rules for: 1>&2
echo   "%OL%\ol_private_launch.exe" 1>&2
echo   "%D2R%\BlizzardError.exe" 1>&2
echo Then create "%OL%\dc3-verified.marker" containing "DC-3 block verified" on line 1 1>&2
echo (or pass --dc3-marker ^<file^>). 1>&2
set "RC=42"
goto finish

:finish
if "%RC%"=="0" goto restore_cp
if "%NO_DIALOGS%"=="1" goto restore_cp
if "%DRY_RUN%"=="1" goto restore_cp
if "%STOP%"=="1" goto restore_cp
echo.
echo OpenLoader Clean-91923 did not start (exit code %RC%). Read the message above; log: OpenLoader\logs\ol-launch.log.
pause

:restore_cp
if defined OLD_CP chcp %OLD_CP% >nul 2>&1
exit /b %RC%

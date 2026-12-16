@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "OLD_CP="
for /f "tokens=2 delims=:" %%C in ('chcp 2^>nul') do for /f "tokens=1 delims=. " %%D in ("%%C") do set "OLD_CP=%%D"
chcp 65001 >nul 2>&1

rem Captured before any shift /1 so script location remains immutable.
set "SRC=%~dp0"
if "%SRC:~-1%"=="\" set "SRC=%SRC:~0,-1%"
for %%I in ("%SRC%") do set "SRC=%%~fI"
if "%SRC:~-1%"=="\" set "SRC=%SRC:~0,-1%"

set "GAME_DIR="
set "NO_PAUSE="
if "%OPENLOADER_NO_DIALOGS%"=="1" set "NO_PAUSE=1"
set "RC=0"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="-h" goto usage
if /i "%~1"=="--help" goto usage
if "%~1"=="/?" goto usage
if /i "%~1"=="--no-pause" goto opt_no_pause
if /i "%~1"=="--game-dir" goto opt_game_dir
set "ARG=%~1"
if "%ARG:~0,1%"=="-" goto bad_arg
if defined GAME_DIR goto bad_arg
set "GAME_DIR=%~1"
shift /1
goto parse

:opt_no_pause
set "NO_PAUSE=1"
shift /1
goto parse

:opt_game_dir
if "%~2"=="" goto err_game_dir_val
set "GAME_DIR=%~2"
shift /1
shift /1
goto parse

:parsed
if defined GAME_DIR goto have_game_dir
call :detect_game_dir
if not defined GAME_DIR goto err_not_detected

:have_game_dir
for %%I in ("%GAME_DIR%") do set "GAME_DIR=%%~fI"
if "%GAME_DIR:~-1%"=="\" set "GAME_DIR=%GAME_DIR:~0,-1%"
set "DEST=%GAME_DIR%\OpenLoader"

rem Run all preflight checks before writing any files.
if exist "%SRC%\D2R.exe" goto err_source_is_game
if not exist "%GAME_DIR%\D2R.exe" goto err_no_exe
if not exist "%GAME_DIR%\.build.info" goto err_no_build_info
if not exist "%GAME_DIR%\Data\" goto err_no_data

set "PAYLOAD_SRC=%SRC%\OpenLoader"
if exist "%SRC%\OpenLoaderCore.dll" set "PAYLOAD_SRC=%SRC%"

set "REPARSE_PATH="
set "_CHECK_PATH=%DEST%"
call :reject_reparse
if defined REPARSE_PATH goto err_reparse

set "PUB_FILES=COPYING LICENSE OpenLoader.toml.example OpenLoaderCore.dll THIRD_PARTY_NOTICES.md"
set "PUB_FILES=%PUB_FILES% data\stash\openloader_stash_tab_body.json"
set "PUB_FILES=%PUB_FILES% docs\d2rgs\README.md"
set "PUB_FILES=%PUB_FILES% docs\integration\combat-host.md docs\integration\compat-record-mode.md"
set "PUB_FILES=%PUB_FILES% docs\integration\host-attach.md docs\integration\log-lines.md docs\integration\settings-host.md"
set "PUB_FILES=%PUB_FILES% docs\user\compat\compat-matrix.md"
set "PUB_FILES=%PUB_FILES% docs\user\guide\getting-started.md docs\user\guide\joining-d2rgs.md"
set "PUB_FILES=%PUB_FILES% docs\user\guide\log-lines.md docs\user\guide\retail-data.md"
set "PUB_FILES=%PUB_FILES% ol_mapper_launch.exe ol_tls_host.dll openloader-dump.exe plugins\openloader-lua.dll"

set "CLEAN_FILES=ol_private_launch.exe ol_private_host.dll OpenLoaderCompatCore.dll"
set "CLEAN_FILES=%CLEAN_FILES% image\d2r-91923-clean.exe bindings\d2r-91923-clean.toml clean91923.olpatch data-builds.toml"

set "TOP_FILES=README.md"
set "TOP_FILES=%TOP_FILES% install_openloader_clean91923.bat install_openloader_clean91923.sh"
set "TOP_FILES=%TOP_FILES% launch_openloader_clean91923.bat launch_openloader_clean91923.sh"
set "TOP_FILES=%TOP_FILES% uninstall_openloader_clean91923.bat uninstall_openloader_clean91923.sh"

set "MANIFESTS=automap.toml bindings.toml boot.toml chat.toml combat.toml"
set "MANIFESTS=%MANIFESTS% console.toml controller.toml gamedata.toml guards.toml lifecycle.toml"
set "MANIFESTS=%MANIFESTS% net.toml netguard.toml other.toml render_audio.toml saves.toml"
set "MANIFESTS=%MANIFESTS% stash_ui.toml strings_ui.toml ui.toml units.toml world.toml"

set "SUBDIRS=image bindings manifests manifests\d2r-91923-clean plugins data data\stash docs docs\d2rgs docs\integration docs\user docs\user\compat docs\user\guide"

set "MISSING="
for %%F in (%PUB_FILES%) do (
  set "_SRC_BASE=%PAYLOAD_SRC%"
  set "_REL=%%F"
  call :check_src_file
)
for %%F in (%CLEAN_FILES%) do (
  set "_SRC_BASE=%PAYLOAD_SRC%"
  set "_REL=%%F"
  call :check_src_file
)
for %%M in (%MANIFESTS%) do (
  set "_SRC_BASE=%PAYLOAD_SRC%"
  set "_REL=manifests\d2r-91923-clean\%%M"
  call :check_src_file
)
for %%F in (%TOP_FILES%) do (
  set "_SRC_BASE=%SRC%"
  set "_REL=%%F"
  call :check_src_file
)
if defined MISSING goto err_incomplete

for %%D in (%SUBDIRS%) do (
  set "_CHECK_PATH=%DEST%\%%D"
  call :reject_reparse
)
for %%F in (%PUB_FILES%) do (
  set "_REL=%%F"
  call :reject_dest_rel
)
for %%F in (%CLEAN_FILES%) do (
  set "_REL=%%F"
  call :reject_dest_rel
)
for %%M in (%MANIFESTS%) do (
  set "_REL=manifests\d2r-91923-clean\%%M"
  call :reject_dest_rel
)
for %%F in (%TOP_FILES%) do (
  set "_REL=%%F"
  call :reject_dest_rel
)
set "_REL=OpenLoader.toml"
call :reject_dest_rel
if defined REPARSE_PATH goto err_reparse

if /i "%SRC%"=="%DEST%" goto in_place_ok

echo Installing OpenLoader Clean-91923 (Full Portable) into "%DEST%"
set "FAILED="
set "_SUB="
call :ensure_dir
for %%D in (%SUBDIRS%) do (
  set "_SUB=%%D"
  call :ensure_dir
)
if defined REPARSE_PATH goto err_reparse
if defined FAILED goto err_copy

for %%F in (%PUB_FILES%) do (
  set "_SRC_BASE=%PAYLOAD_SRC%"
  set "_REL=%%F"
  call :copy_one
)
for %%F in (%CLEAN_FILES%) do (
  set "_SRC_BASE=%PAYLOAD_SRC%"
  set "_REL=%%F"
  call :copy_one
)
for %%M in (%MANIFESTS%) do (
  set "_SRC_BASE=%PAYLOAD_SRC%"
  set "_REL=manifests\d2r-91923-clean\%%M"
  call :copy_one
)
for %%F in (%TOP_FILES%) do (
  set "_SRC_BASE=%SRC%"
  set "_REL=%%F"
  call :copy_one
)
if defined REPARSE_PATH goto err_reparse
if defined FAILED goto err_copy

goto seed_config

:in_place_ok
echo OpenLoader Clean-91923 is already in place at "%DEST%" (all files verified).

:seed_config
set "_CHECK_PATH=%DEST%\OpenLoader.toml"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%DEST%\OpenLoader.toml"
if defined REPARSE_PATH goto err_reparse
if "%_IS_DIR%"=="1" set "FAILED=OpenLoader.toml"
if defined FAILED goto err_copy
if exist "%DEST%\OpenLoader.toml" goto keep_config
copy /y /b "%DEST%\OpenLoader.toml.example" "%DEST%\OpenLoader.toml" >nul
if errorlevel 1 set "FAILED=OpenLoader.toml"
if not exist "%DEST%\OpenLoader.toml" set "FAILED=OpenLoader.toml"
if defined FAILED goto err_copy
echo [install] Created OpenLoader.toml from OpenLoader.toml.example
goto report

:keep_config
echo [upgrade] Preserving existing OpenLoader.toml

:report
echo.
echo OpenLoader Clean-91923 installed into "%DEST%" (20 manifest files).
echo Retail D2R, mods, saves, and third-party folders were not modified.
echo Launch example:
echo   "%DEST%\launch_openloader_clean91923.bat" --mod mymod -txt
set "RC=0"
goto finish

:detect_game_dir
for %%I in ("%SRC%\..") do set "_CAND=%%~fI"
call :try_game_dir
if defined GAME_DIR exit /b 0
set "_REG_KEY=HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Diablo II Resurrected"
call :try_reg
if defined GAME_DIR exit /b 0
set "_REG_KEY=HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Diablo II Resurrected"
call :try_reg
if defined GAME_DIR exit /b 0
if defined ProgramFiles(x86) set "_CAND=%ProgramFiles(x86)%\Diablo II Resurrected"
if defined ProgramFiles(x86) call :try_game_dir
if defined ProgramFiles set "_CAND=%ProgramFiles%\Diablo II Resurrected"
if defined ProgramFiles call :try_game_dir
if defined ProgramFiles(x86) set "_CAND=%ProgramFiles(x86)%\Steam\steamapps\common\Diablo II Resurrected"
if defined ProgramFiles(x86) call :try_game_dir
set "_CAND=C:\Program Files (x86)\Steam\steamapps\common\Diablo II Resurrected"
call :try_game_dir
set "_CAND=C:\SteamLibrary\steamapps\common\Diablo II Resurrected"
call :try_game_dir
set "_CAND=C:\Diablo II Resurrected"
call :try_game_dir
set "_CAND=D:\SteamLibrary\steamapps\common\Diablo II Resurrected"
call :try_game_dir
set "_CAND=D:\Steam\steamapps\common\Diablo II Resurrected"
call :try_game_dir
set "_CAND=D:\Diablo II Resurrected"
call :try_game_dir
set "_CAND=E:\SteamLibrary\steamapps\common\Diablo II Resurrected"
call :try_game_dir
set "_CAND=E:\Steam\steamapps\common\Diablo II Resurrected"
call :try_game_dir
set "_CAND=E:\Diablo II Resurrected"
call :try_game_dir
exit /b 0

:try_reg
if defined GAME_DIR exit /b 0
for /f "tokens=2,*" %%A in ('reg query "%_REG_KEY%" /v InstallLocation 2^>nul ^| findstr /i "InstallLocation"') do (
  set "_CAND=%%B"
  call :try_game_dir
)
exit /b 0

:try_game_dir
if defined GAME_DIR exit /b 0
if not defined _CAND exit /b 0
if "%_CAND:~-1%"=="\" set "_CAND=%_CAND:~0,-1%"
if not exist "%_CAND%\D2R.exe" exit /b 0
if not exist "%_CAND%\.build.info" exit /b 0
if not exist "%_CAND%\Data\" exit /b 0
set "GAME_DIR=%_CAND%"
exit /b 0

:check_src_file
if defined MISSING exit /b 0
if not exist "%_SRC_BASE%\%_REL%" set "MISSING=%_REL%"
if defined MISSING exit /b 0
set "_CHECK_PATH=%_SRC_BASE%\%_REL%"
call :inspect_path
if "%_IS_DIR%"=="1" set "MISSING=%_REL%"
exit /b 0

:reject_dest_rel
if defined REPARSE_PATH exit /b 0
set "_CHECK_PATH=%DEST%\%_REL%"
goto reject_reparse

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

:reject_reparse
if defined REPARSE_PATH exit /b 0
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
exit /b 0

:ensure_dir
if defined FAILED exit /b 0
if defined REPARSE_PATH exit /b 0
set "_DIR=%DEST%"
if defined _SUB set "_DIR=%DEST%\%_SUB%"
set "_CHECK_PATH=%_DIR%"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_DIR%"
if defined REPARSE_PATH exit /b 0
if "%_IS_DIR%"=="1" exit /b 0
if exist "%_DIR%" set "FAILED=%_DIR%"
if defined FAILED exit /b 0
mkdir "%_DIR%" >nul 2>&1
set "_CHECK_PATH=%_DIR%"
call :inspect_path
if not "%_IS_DIR%"=="1" set "FAILED=%_DIR%"
exit /b 0

:copy_one
if defined FAILED exit /b 0
if defined REPARSE_PATH exit /b 0
set "_DST_FILE=%DEST%\%_REL%"
set "_CHECK_PATH=%_DST_FILE%"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_DST_FILE%"
if defined REPARSE_PATH exit /b 0
if "%_IS_DIR%"=="1" goto copy_one_fail
if exist "%_DST_FILE%" del /f /q "%_DST_FILE%" >nul 2>&1
if exist "%_DST_FILE%" goto copy_one_fail
rem Check errorlevel and destination explicitly because Wine cmd can trigger || after successful copies.
copy /y /b "%_SRC_BASE%\%_REL%" "%_DST_FILE%" >nul
if errorlevel 1 goto copy_one_fail
if not exist "%_DST_FILE%" goto copy_one_fail
exit /b 0

:copy_one_fail
set "FAILED=%_REL%"
exit /b 0

:usage
echo Usage: install_openloader_clean91923.bat [D2R_DIR] [--no-pause]
echo        install_openloader_clean91923.bat --game-dir "C:\path\to\Diablo II Resurrected" [--no-pause]
echo.
echo Installs the full all-in-one OpenLoader Clean-91923 package strictly into ^<D2R^>\OpenLoader\.
echo Zero files are written to ^<D2R^>\ root. Existing OpenLoader.toml is preserved on upgrade.
echo If D2R_DIR is omitted, standard Battle.net and Steam install locations are auto-detected.
set "RC=0"
goto restore_cp

:bad_arg
echo ERROR: unrecognised argument: %1 1>&2
echo Run install_openloader_clean91923.bat --help for usage. 1>&2
set "RC=2"
goto finish

:err_game_dir_val
echo ERROR: --game-dir requires a folder path. 1>&2
set "RC=2"
goto finish

:err_not_detected
echo ERROR: could not auto-detect your Diablo II Resurrected folder. 1>&2
echo Pass the path explicitly: install_openloader_clean91923.bat "C:\path\to\Diablo II Resurrected" 1>&2
set "RC=3"
goto finish

:err_source_is_game
echo ERROR: this package was extracted flat into a game folder ("%SRC%"). 1>&2
echo Extract the archive into its own temporary folder and re-run from there. Nothing was changed. 1>&2
set "RC=3"
goto finish

:err_no_exe
echo ERROR: "%GAME_DIR%\D2R.exe" was not found. Nothing was changed. 1>&2
set "RC=3"
goto finish

:err_no_build_info
echo ERROR: "%GAME_DIR%\.build.info" was not found. Nothing was changed. 1>&2
set "RC=3"
goto finish

:err_no_data
echo ERROR: "%GAME_DIR%\Data" folder was not found. Nothing was changed. 1>&2
set "RC=3"
goto finish

:err_reparse
echo ERROR: refusing to write through symlink or junction: "%REPARSE_PATH%" 1>&2
echo Replace the link with a normal folder or file and re-run the installer. Nothing was changed. 1>&2
set "RC=2"
goto finish

:err_incomplete
echo ERROR: package payload is incomplete; missing "%MISSING%". 1>&2
echo Extract the complete archive first. Nothing was changed. 1>&2
set "RC=4"
goto finish

:err_copy
echo ERROR: failed to copy "%FAILED%" into "%DEST%". 1>&2
echo Close Diablo II Resurrected and any OpenLoader window, then run the installer again. 1>&2
set "RC=4"
goto finish

:finish
if not defined NO_PAUSE pause

:restore_cp
if defined OLD_CP chcp %OLD_CP% >nul 2>&1
exit /b %RC%

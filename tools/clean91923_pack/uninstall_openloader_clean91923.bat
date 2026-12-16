@echo off
setlocal EnableExtensions DisableDelayedExpansion
if not defined OL_SAVED_CP for /f "tokens=2 delims=:" %%C in ('chcp 2^>nul') do for /f "tokens=1 delims=. " %%D in ("%%C") do set "OL_SAVED_CP=%%D"
chcp 65001 >nul 2>&1

rem Captured before any shift /1 so script identity stays immutable.
set "SELF_FILE=%~f0"
set "SELF_DIR=%~dp0"
if "%SELF_DIR:~-1%"=="\" set "SELF_DIR=%SELF_DIR:~0,-1%"
for %%I in ("%SELF_DIR%") do set "SELF_DIR=%%~fI"
if "%SELF_DIR:~-1%"=="\" set "SELF_DIR=%SELF_DIR:~0,-1%"
set "SELF_NAME=%~nx0"

set "GAME_DIR="
set "NO_PAUSE="
if "%OPENLOADER_NO_DIALOGS%"=="1" set "NO_PAUSE=1"
set "PURGE_CONFIG=0"
set "RELOCATED=0"
set "_TMP_CREATED="
set "RC=0"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="-h" goto usage
if /i "%~1"=="--help" goto usage
if "%~1"=="/?" goto usage
if /i "%~1"=="--no-pause" goto opt_no_pause
if /i "%~1"=="--yes" goto opt_noop
if /i "%~1"=="-y" goto opt_noop
if /i "%~1"=="--purge-config" goto opt_purge_config
if /i "%~1"=="--relocated" goto opt_relocated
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

:opt_noop
shift /1
goto parse

:opt_purge_config
set "PURGE_CONFIG=1"
shift /1
goto parse

:opt_relocated
set "RELOCATED=1"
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
if "%GAME_DIR:~1%"==":" goto err_drive_root
if not exist "%GAME_DIR%\" goto err_no_dir

set "TARGET=%GAME_DIR%\OpenLoader"

set "REPARSE_PATH="
set "_CHECK_PATH=%TARGET%"
call :reject_reparse
if defined REPARSE_PATH goto err_reparse
if not exist "%TARGET%\" goto err_no_ol_dir

set "SUBDIRS=image bindings manifests manifests\d2r-91923-clean cache plugins data data\stash docs docs\d2rgs docs\integration docs\user docs\user\compat docs\user\guide"
for %%D in (%SUBDIRS%) do (
  set "_CHECK_PATH=%TARGET%\%%D"
  call :reject_reparse
)
if "%PURGE_CONFIG%"=="1" (
  set "_CHECK_PATH=%TARGET%\logs"
  call :reject_reparse
)
if defined REPARSE_PATH goto err_reparse

rem Refuse if OpenLoader\ contains retail D2R files (allowing OpenLoader's data\stash\).
set "PROTECTED="
if exist "%TARGET%\D2R.exe" set "PROTECTED=D2R.exe"
if exist "%TARGET%\.build.info" set "PROTECTED=.build.info"
if exist "%TARGET%\Data\" call :check_data_dir
if not defined PROTECTED for /r "%TARGET%" %%I in (D2R.exe .build.info) do if exist "%%~fI" set "PROTECTED=%%~nxI"
if defined PROTECTED goto err_protected

set "OWNED_OTHER=COPYING LICENSE OpenLoader.toml.example OpenLoaderCore.dll THIRD_PARTY_NOTICES.md"
set "OWNED_OTHER=%OWNED_OTHER% data\stash\openloader_stash_tab_body.json"
set "OWNED_OTHER=%OWNED_OTHER% docs\d2rgs\README.md"
set "OWNED_OTHER=%OWNED_OTHER% docs\integration\combat-host.md docs\integration\compat-record-mode.md"
set "OWNED_OTHER=%OWNED_OTHER% docs\integration\host-attach.md docs\integration\log-lines.md docs\integration\settings-host.md"
set "OWNED_OTHER=%OWNED_OTHER% docs\user\compat\compat-matrix.md"
set "OWNED_OTHER=%OWNED_OTHER% docs\user\guide\getting-started.md docs\user\guide\joining-d2rgs.md"
set "OWNED_OTHER=%OWNED_OTHER% docs\user\guide\log-lines.md docs\user\guide\retail-data.md"
set "OWNED_OTHER=%OWNED_OTHER% ol_mapper_launch.exe ol_tls_host.dll openloader-dump.exe plugins\openloader-lua.dll"
set "OWNED_OTHER=%OWNED_OTHER% ol_private_launch.exe ol_private_host.dll OpenLoaderCompatCore.dll"
set "OWNED_OTHER=%OWNED_OTHER% image\d2r-91923-clean.exe bindings\d2r-91923-clean.toml clean91923.olpatch data-builds.toml"
set "OWNED_OTHER=%OWNED_OTHER% README.md"
set "OWNED_OTHER=%OWNED_OTHER% install_openloader_clean91923.bat install_openloader_clean91923.sh"
set "OWNED_OTHER=%OWNED_OTHER% launch_openloader_clean91923.bat launch_openloader_clean91923.sh"
set "OWNED_OTHER=%OWNED_OTHER% uninstall_openloader_clean91923.sh"

set "MANIFESTS=automap.toml bindings.toml boot.toml chat.toml combat.toml"
set "MANIFESTS=%MANIFESTS% console.toml controller.toml gamedata.toml guards.toml lifecycle.toml"
set "MANIFESTS=%MANIFESTS% net.toml netguard.toml other.toml render_audio.toml saves.toml"
set "MANIFESTS=%MANIFESTS% stash_ui.toml strings_ui.toml ui.toml units.toml world.toml"

set "BAD_TARGET="
for %%F in (%OWNED_OTHER%) do (
  set "_REL=%%F"
  call :check_target_file
)
set "_REL=uninstall_openloader_clean91923.bat"
call :check_target_file
for %%M in (%MANIFESTS%) do (
  set "_REL=manifests\d2r-91923-clean\%%M"
  call :check_target_file
)
call :check_owned_dir cache
if "%PURGE_CONFIG%"=="1" (
  set "_REL=OpenLoader.toml"
  call :check_target_file
  call :check_owned_dir logs
)
if defined REPARSE_PATH goto err_reparse
if defined BAD_TARGET goto err_bad_target

if "%RELOCATED%"=="1" goto remove
if /i not "%SELF_DIR%"=="%TARGET%" goto remove

rem Hand off to a %TEMP% copy so uninstall_openloader_clean91923.bat can delete its installed copy; :restore_cp deletes the temp copy on exit.
set "HANDOFF_TEMP=%TEMP%"
if not defined HANDOFF_TEMP set "HANDOFF_TEMP=%TMP%"
if not defined HANDOFF_TEMP goto err_copy
if not exist "%HANDOFF_TEMP%\" goto err_copy
for %%I in ("%HANDOFF_TEMP%") do set "NORM_TEMP=%%~fI"
if "%NORM_TEMP:~-1%"=="\" set "NORM_TEMP=%NORM_TEMP:~0,-1%"
set "TMP_BAT=%NORM_TEMP%\openloader-full-uninstall-%RANDOM%%RANDOM%.bat"
set "_TMP_CREATED=1"
copy /y /b "%SELF_FILE%" "%TMP_BAT%" >nul
if errorlevel 1 goto err_copy
cd /d "%NORM_TEMP%"
set "HANDOFF_FLAGS=--relocated"
if defined NO_PAUSE set "HANDOFF_FLAGS=%HANDOFF_FLAGS% --no-pause"
if "%PURGE_CONFIG%"=="1" set "HANDOFF_FLAGS=%HANDOFF_FLAGS% --purge-config"
"%TMP_BAT%" %HANDOFF_FLAGS% --game-dir "%GAME_DIR%"
del /f /q "%TMP_BAT%" >nul 2>&1
goto err_copy

:remove
cd /d "%GAME_DIR%"
set "LEFT="
for %%F in (%OWNED_OTHER%) do (
  set "_REL=%%F"
  call :del_one
)
if exist "%TARGET%\uninstall_openloader_clean91923.bat" call :del_self_copy
for %%M in (%MANIFESTS%) do (
  set "_REL=manifests\d2r-91923-clean\%%M"
  call :del_one
)
if exist "%TARGET%\cache\" rd /s /q "%TARGET%\cache" >nul 2>&1
if "%PURGE_CONFIG%"=="1" (
  set "_REL=OpenLoader.toml"
  call :del_one
  if exist "%TARGET%\logs\" rd /s /q "%TARGET%\logs" >nul 2>&1
)

for %%D in (image bindings manifests\d2r-91923-clean manifests plugins data\stash data docs\d2rgs docs\integration docs\user\compat docs\user\guide docs\user docs) do (
  if exist "%TARGET%\%%D\" rmdir "%TARGET%\%%D" >nul 2>&1
)
rmdir "%TARGET%" >nul 2>&1

for %%F in (%OWNED_OTHER%) do if not defined LEFT if exist "%TARGET%\%%F" set "LEFT=%%F"
if not defined LEFT if not "%RELOCATED%"=="1" if exist "%TARGET%\uninstall_openloader_clean91923.bat" set "LEFT=uninstall_openloader_clean91923.bat"
for %%M in (%MANIFESTS%) do if not defined LEFT if exist "%TARGET%\manifests\d2r-91923-clean\%%M" set "LEFT=manifests\d2r-91923-clean\%%M"
if not defined LEFT if exist "%TARGET%\cache" set "LEFT=cache"
if "%PURGE_CONFIG%"=="1" (
  if not defined LEFT if exist "%TARGET%\OpenLoader.toml" set "LEFT=OpenLoader.toml"
  if not defined LEFT if exist "%TARGET%\logs" set "LEFT=logs"
)
if defined LEFT goto err_left

echo Removed OpenLoader Clean-91923 and cache from "%TARGET%".
if "%PURGE_CONFIG%"=="1" echo OpenLoader.toml and logs were also removed via --purge-config.
if not "%PURGE_CONFIG%"=="1" echo Existing OpenLoader.toml and any user-added files were preserved.
echo Retail D2R, mods, saves, and third-party folders were not touched.
set "RC=0"
goto done

:check_owned_dir
if not exist "%TARGET%\%~1" exit /b 0
set "_CHECK_PATH=%TARGET%\%~1"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%TARGET%\%~1"
if defined REPARSE_PATH exit /b 0
if not "%_IS_DIR%"=="1" set "BAD_TARGET=%TARGET%\%~1"
if defined BAD_TARGET exit /b 0
for /r "%TARGET%\%~1" %%I in (*) do (
  set "_CHECK_PATH=%%~fI"
  call :reject_reparse
)
for /d /r "%TARGET%\%~1" %%I in (*) do (
  set "_CHECK_PATH=%%~fI"
  call :reject_reparse
)
exit /b 0

:check_target_file
if defined REPARSE_PATH exit /b 0
if defined BAD_TARGET exit /b 0
set "_CHECK_PATH=%TARGET%\%_REL%"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%_CHECK_PATH%"
if defined REPARSE_PATH exit /b 0
if "%_IS_DIR%"=="1" set "BAD_TARGET=%_CHECK_PATH%"
exit /b 0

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

:del_one
set "_TGT_FILE=%TARGET%\%_REL%"
if not exist "%_TGT_FILE%" exit /b 0
set "_CHECK_PATH=%_TGT_FILE%"
call :inspect_path
if "%_IS_DIR%"=="1" goto del_one_dir
del /f /q "%_TGT_FILE%" >nul 2>&1
exit /b 0

:del_one_dir
if not defined LEFT set "LEFT=%_REL%"
exit /b 0

:del_self_copy
set "_CHECK_PATH=%TARGET%\uninstall_openloader_clean91923.bat"
call :inspect_path
if "%_IS_DIR%"=="1" set "LEFT=uninstall_openloader_clean91923.bat"
if defined LEFT exit /b 0
del /f /q "%TARGET%\uninstall_openloader_clean91923.bat" >nul 2>&1
if errorlevel 1 set "LEFT=uninstall_openloader_clean91923.bat"
exit /b 0

:check_data_dir
if not exist "%TARGET%\Data\stash\" set "PROTECTED=Data"
if defined PROTECTED exit /b 0
for /r "%TARGET%\Data" %%I in (*) do if /i not "%%~dpI"=="%TARGET%\Data\stash\" set "PROTECTED=Data\%%~nxI"
if defined PROTECTED exit /b 0
for /d /r "%TARGET%\Data" %%I in (*) do if /i not "%%~fI"=="%TARGET%\Data\stash" set "PROTECTED=Data\%%~nxI"
exit /b 0

:detect_game_dir
for %%I in ("%SELF_DIR%") do set "SELF_BASE=%%~nxI"
if /i not "%SELF_BASE%"=="OpenLoader" goto detect_try_parent_game
for %%I in ("%SELF_DIR%\..") do set "_CAND=%%~fI"
call :try_parent_dir
if defined GAME_DIR exit /b 0
:detect_try_parent_game
for %%I in ("%SELF_DIR%\..") do set "_CAND=%%~fI"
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

:try_parent_dir
if defined GAME_DIR exit /b 0
if not defined _CAND exit /b 0
if "%_CAND:~-1%"=="\" set "_CAND=%_CAND:~0,-1%"
if not exist "%_CAND%\OpenLoader\" exit /b 0
set "GAME_DIR=%_CAND%"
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
if not exist "%_CAND%\OpenLoader\" exit /b 0
set "GAME_DIR=%_CAND%"
exit /b 0

:usage
echo Usage: uninstall_openloader_clean91923.bat [D2R_DIR] [--purge-config] [--no-pause]
echo        uninstall_openloader_clean91923.bat --game-dir "C:\path\to\Diablo II Resurrected" [--purge-config] [--no-pause]
echo.
echo Removes all installed OpenLoader Clean-91923 files and OpenLoader\cache\ from ^<D2R^>\OpenLoader\.
echo By default, OpenLoader.toml and user-added files are preserved; pass --purge-config to also remove OpenLoader.toml and logs\.
echo Retail D2R, mods, saves, and third-party folders are never touched.
set "RC=0"
goto restore_cp

:bad_arg
echo ERROR: unrecognised argument: %1 1>&2
echo Run uninstall_openloader_clean91923.bat --help for usage. 1>&2
set "RC=2"
goto done

:err_game_dir_val
echo ERROR: --game-dir requires a folder path. 1>&2
set "RC=2"
goto done

:err_not_detected
echo ERROR: could not locate a Diablo II Resurrected folder with OpenLoader\. 1>&2
echo Pass the path explicitly: uninstall_openloader_clean91923.bat "C:\path\to\Diablo II Resurrected" 1>&2
set "RC=3"
goto done

:err_drive_root
echo ERROR: refusing to uninstall from a drive root: "%GAME_DIR%" 1>&2
set "RC=3"
goto done

:err_no_dir
echo ERROR: folder not found: "%GAME_DIR%" 1>&2
set "RC=3"
goto done

:err_no_ol_dir
echo ERROR: OpenLoader folder not found at "%TARGET%". Nothing was removed. 1>&2
set "RC=3"
goto done

:err_reparse
echo ERROR: refusing to modify symlink or junction: "%REPARSE_PATH%" 1>&2
echo Nothing was removed. 1>&2
set "RC=2"
goto done

:err_bad_target
echo ERROR: refusing to remove unexpected entry at owned path: "%BAD_TARGET%" 1>&2
echo Nothing was removed. 1>&2
set "RC=2"
goto done

:err_protected
echo ERROR: refusing to modify "%TARGET%" because it contains a protected retail entry ("%PROTECTED%"). 1>&2
echo Nothing was removed. 1>&2
set "RC=3"
goto done

:err_copy
echo ERROR: failed to copy uninstaller to "%TMP_BAT%". Nothing was removed. 1>&2
if defined _TMP_CREATED if exist "%TMP_BAT%" del /f /q "%TMP_BAT%" >nul 2>&1
set "RC=4"
goto done

:err_left
echo ERROR: could not remove "%LEFT%" from "%TARGET%". 1>&2
echo Close Diablo II Resurrected and any OpenLoader window, then run the uninstaller again. 1>&2
set "RC=4"
goto done

:done
if not defined NO_PAUSE pause

:restore_cp
if defined OL_SAVED_CP chcp %OL_SAVED_CP% >nul 2>&1
if not "%RELOCATED%"=="1" exit /b %RC%
set "HANDOFF_TEMP=%TEMP%"
if not defined HANDOFF_TEMP set "HANDOFF_TEMP=%TMP%"
if not defined HANDOFF_TEMP exit /b %RC%
for %%I in ("%HANDOFF_TEMP%") do set "NORM_TEMP=%%~fI"
if "%NORM_TEMP:~-1%"=="\" set "NORM_TEMP=%NORM_TEMP:~0,-1%"
if /i not "%SELF_DIR%"=="%NORM_TEMP%" exit /b %RC%
if /i not "%SELF_NAME:~0,26%"=="openloader-full-uninstall-" exit /b %RC%
if /i not "%SELF_NAME:~-4%"==".bat" exit /b %RC%
del /f /q "%SELF_FILE%" >nul 2>&1 & exit /b %RC%

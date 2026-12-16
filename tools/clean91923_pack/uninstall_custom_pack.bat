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
set "RELOCATED=0"
set "RC=0"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="-h" goto usage
if /i "%~1"=="--help" goto usage
if "%~1"=="/?" goto usage
if /i "%~1"=="--no-pause" goto opt_no_pause
if /i "%~1"=="--yes" goto opt_noop
if /i "%~1"=="-y" goto opt_noop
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

set "_CHECK_PATH=%TARGET%\image"
call :reject_reparse
set "_CHECK_PATH=%TARGET%\bindings"
call :reject_reparse
set "_CHECK_PATH=%TARGET%\manifests"
call :reject_reparse
set "_CHECK_PATH=%TARGET%\manifests\d2r-91923-clean"
call :reject_reparse
set "_CHECK_PATH=%TARGET%\cache"
call :reject_reparse
if defined REPARSE_PATH goto err_reparse

rem Refuse if OpenLoader\ contains retail D2R files (allowing public OpenLoader's data\stash\).
set "PROTECTED="
if exist "%TARGET%\D2R.exe" set "PROTECTED=D2R.exe"
if exist "%TARGET%\.build.info" set "PROTECTED=.build.info"
if exist "%TARGET%\Data\" call :check_data_dir
if not defined PROTECTED for /r "%TARGET%" %%I in (D2R.exe .build.info) do if exist "%%~fI" set "PROTECTED=%%~nxI"
if defined PROTECTED goto err_protected

set "CP_OTHER=ol_private_launch.exe ol_private_host.dll OpenLoaderCompatCore.dll"
set "CP_OTHER=%CP_OTHER% image\d2r-91923-clean.exe bindings\d2r-91923-clean.toml clean91923.olpatch data-builds.toml"
set "CP_OTHER=%CP_OTHER% install_custom_pack.bat install_custom_pack.sh"
set "CP_OTHER=%CP_OTHER% uninstall_custom_pack.sh"
set "CP_OTHER=%CP_OTHER% launch_custom_pack.bat launch_custom_pack.sh"
set "CP_OTHER=%CP_OTHER% README-CustomPack.md"

set "MANIFESTS=automap.toml bindings.toml boot.toml chat.toml combat.toml"
set "MANIFESTS=%MANIFESTS% console.toml controller.toml gamedata.toml guards.toml lifecycle.toml"
set "MANIFESTS=%MANIFESTS% net.toml netguard.toml other.toml render_audio.toml saves.toml"
set "MANIFESTS=%MANIFESTS% stash_ui.toml strings_ui.toml ui.toml units.toml world.toml"

set "BAD_TARGET="
for %%F in (%CP_OTHER%) do (
  set "_REL=%%F"
  call :check_target_file
)
set "_REL=uninstall_custom_pack.bat"
call :check_target_file
for %%M in (%MANIFESTS%) do (
  set "_REL=manifests\d2r-91923-clean\%%M"
  call :check_target_file
)
call :check_cache_dir
if defined REPARSE_PATH goto err_reparse
if defined BAD_TARGET goto err_bad_target

if "%RELOCATED%"=="1" goto remove
if /i not "%SELF_DIR%"=="%TARGET%" goto remove

rem Hand off to a copy in %TEMP% so uninstall_custom_pack.bat can delete its own installed copy cleanly.
set "TMP_BAT=%TEMP%\openloader-cp-uninstall-%RANDOM%%RANDOM%.bat"
copy /y /b "%SELF_FILE%" "%TMP_BAT%" >nul
if errorlevel 1 goto err_copy
cd /d "%TEMP%"
if defined NO_PAUSE goto handoff_nopause
"%TMP_BAT%" --relocated --game-dir "%GAME_DIR%"

:handoff_nopause
"%TMP_BAT%" --relocated --no-pause --game-dir "%GAME_DIR%"

:remove
cd /d "%GAME_DIR%"
set "LEFT="
for %%F in (%CP_OTHER%) do (
  set "_REL=%%F"
  call :del_one
)
if exist "%TARGET%\uninstall_custom_pack.bat" call :del_self_copy
for %%M in (%MANIFESTS%) do (
  set "_REL=manifests\d2r-91923-clean\%%M"
  call :del_one
)
if exist "%TARGET%\cache\" rd /s /q "%TARGET%\cache" >nul 2>&1

if exist "%TARGET%\image\" rmdir "%TARGET%\image" >nul 2>&1
if exist "%TARGET%\bindings\" rmdir "%TARGET%\bindings" >nul 2>&1
if exist "%TARGET%\manifests\d2r-91923-clean\" rmdir "%TARGET%\manifests\d2r-91923-clean" >nul 2>&1
if exist "%TARGET%\manifests\" rmdir "%TARGET%\manifests" >nul 2>&1

for %%F in (%CP_OTHER%) do if not defined LEFT if exist "%TARGET%\%%F" set "LEFT=%%F"
if not defined LEFT if not "%RELOCATED%"=="1" if exist "%TARGET%\uninstall_custom_pack.bat" set "LEFT=uninstall_custom_pack.bat"
for %%M in (%MANIFESTS%) do if not defined LEFT if exist "%TARGET%\manifests\d2r-91923-clean\%%M" set "LEFT=manifests\d2r-91923-clean\%%M"
if not defined LEFT if exist "%TARGET%\cache" set "LEFT=cache"
if defined LEFT goto err_left

echo Removed OpenLoader Clean-91923 Custom Pack overlay and cache from "%TARGET%".
echo Public OpenLoader files, OpenLoader.toml, retail D2R, mods, and third-party folders were not touched.
set "RC=0"
goto done

:check_cache_dir
if not exist "%TARGET%\cache" exit /b 0
set "_CHECK_PATH=%TARGET%\cache"
call :inspect_path
if "%_IS_REPARSE%"=="1" set "REPARSE_PATH=%TARGET%\cache"
if defined REPARSE_PATH exit /b 0
if not "%_IS_DIR%"=="1" set "BAD_TARGET=%TARGET%\cache"
if defined BAD_TARGET exit /b 0
for /r "%TARGET%\cache" %%I in (*) do (
  set "_CHECK_PATH=%%~fI"
  call :reject_reparse
)
for /d /r "%TARGET%\cache" %%I in (*) do (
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
set "_CHECK_PATH=%TARGET%\uninstall_custom_pack.bat"
call :inspect_path
if "%_IS_DIR%"=="1" set "LEFT=uninstall_custom_pack.bat"
if defined LEFT exit /b 0
del /f /q "%TARGET%\uninstall_custom_pack.bat" >nul 2>&1
if errorlevel 1 set "LEFT=uninstall_custom_pack.bat"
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
echo Usage: uninstall_custom_pack.bat [D2R_DIR] [--no-pause]
echo        uninstall_custom_pack.bat --game-dir "C:\path\to\Diablo II Resurrected" [--no-pause]
echo.
echo Removes ONLY the Clean-91923 Custom Pack overlay files and cache from ^<D2R^>\OpenLoader\.
echo Public OpenLoader files, OpenLoader.toml, retail D2R, mods, and third-party folders are never touched.
set "RC=0"
goto restore_cp

:bad_arg
echo ERROR: unrecognised argument: %1 1>&2
echo Run uninstall_custom_pack.bat --help for usage. 1>&2
set "RC=2"
goto done

:err_game_dir_val
echo ERROR: --game-dir requires a folder path. 1>&2
set "RC=2"
goto done

:err_not_detected
echo ERROR: could not locate a Diablo II Resurrected folder with OpenLoader\. 1>&2
echo Pass the path explicitly: uninstall_custom_pack.bat "C:\path\to\Diablo II Resurrected" 1>&2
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
for %%I in ("%TEMP%") do set "NORM_TEMP=%%~fI"
if "%NORM_TEMP:~-1%"=="\" set "NORM_TEMP=%NORM_TEMP:~0,-1%"
if /i not "%SELF_DIR%"=="%NORM_TEMP%" exit /b %RC%
if /i not "%SELF_NAME:~0,24%"=="openloader-cp-uninstall-" exit /b %RC%
if /i not "%SELF_NAME:~-4%"==".bat" exit /b %RC%
del /f /q "%SELF_FILE%" >nul 2>&1 & exit /b %RC%

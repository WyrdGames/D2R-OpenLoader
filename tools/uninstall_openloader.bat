@echo off
rem Open-source (LGPL-3.0-or-later). Removes OpenLoader from a D2R folder; never touches D2R.exe, Data\, .build.info or any D2RLoader file.
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1

rem Captured before any argument parsing so %0/script identity is immutable.
set "SELF_FILE=%~f0"
set "SELF_DIR=%~dp0"
set "SELF_NAME=%~nx0"
set "GAME_DIR="
set "YES=0"
set "FROM_TEMP=0"
set "RC=0"

:args
if "%~1"=="" goto args_done
if /I "%~1"=="-h" goto usage
if /I "%~1"=="--help" goto usage
if "%~1"=="/?" goto usage
if /I "%~1"=="--yes" goto opt_yes
if /I "%~1"=="-y" goto opt_yes
if /I "%~1"=="--from-temp" goto opt_from_temp
if /I "%~1"=="--game-dir" goto opt_game_dir
echo error: unknown argument: %1 1>&2
echo Run uninstall_openloader.bat --help for usage. 1>&2
exit /b 2

:opt_yes
set "YES=1"
shift /1
goto args

:opt_from_temp
set "FROM_TEMP=1"
shift /1
goto args

:opt_game_dir
if "%~2"=="" goto err_game_dir_value
set "GAME_DIR=%~2"
shift /1
shift /1
goto args

:args_done
if not defined GAME_DIR for %%I in ("%SELF_DIR%..") do set "GAME_DIR=%%~fI"
for %%I in ("%GAME_DIR%") do set "GAME_DIR=%%~fI"
if "%GAME_DIR:~-1%"=="\" set "GAME_DIR=%GAME_DIR:~0,-1%"

if "%GAME_DIR:~1%"==":" goto err_drive_root
if not exist "%GAME_DIR%\" goto err_no_dir
set "HAS_OL=0"
if exist "%GAME_DIR%\OpenLoader\launch_d2r.bat" set "HAS_OL=1"
if exist "%GAME_DIR%\OpenLoader\ol_private_host.dll" set "HAS_OL=1"
if exist "%GAME_DIR%\ol_private_launch.exe" set "HAS_OL=1"
if "%HAS_OL%"=="0" goto err_no_openloader

set "TARGET=%GAME_DIR%\OpenLoader"
set "PROTECTED="
if exist "%TARGET%\" (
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
)
if defined PROTECTED goto err_protected_target

if "%FROM_TEMP%"=="1" goto remove
echo OpenLoader uninstall for "%GAME_DIR%"
echo   removes: OpenLoader\ (with OpenLoader.toml, logs and anything else in it)
echo            ol_private_launch.exe OpenLoaderCore.dll openloader-dump.exe OpenLoaderCompatCore.dll ol_tls_host.dll
echo   keeps:   D2R.exe, Data\, .build.info, mods\, saves, D2RLoader.exe and d2rloader\
if "%YES%"=="1" goto relocate
set "ANSWER="
set /p "ANSWER=Type YES to remove OpenLoader: "
if /I not "%ANSWER%"=="YES" goto cancelled

:relocate
rem A script inside OpenLoader\ hands over to a copy in %TEMP% so its own folder can be removed (Windows cmd; Wine keeps it open).
if /I not "%SELF_DIR%"=="%GAME_DIR%\OpenLoader\" goto remove
set "TMP_BAT=%TEMP%\openloader-uninstall-%RANDOM%%RANDOM%.bat"
copy /y "%SELF_FILE%" "%TMP_BAT%" >nul
if errorlevel 1 goto err_copy
cd /d "%TEMP%"
"%TMP_BAT%" --from-temp --yes --game-dir "%GAME_DIR%"

:remove
cd /d "%GAME_DIR%"
for %%F in (ol_private_launch.exe OpenLoaderCore.dll openloader-dump.exe OpenLoaderCompatCore.dll ol_tls_host.dll) do if exist "%GAME_DIR%\%%F" del /f /q "%GAME_DIR%\%%F"
if exist "%GAME_DIR%\OpenLoader\" rmdir /s /q "%GAME_DIR%\OpenLoader"
set "LEFT="
for %%F in (ol_private_launch.exe OpenLoaderCore.dll openloader-dump.exe OpenLoaderCompatCore.dll ol_tls_host.dll) do if exist "%GAME_DIR%\%%F" set "LEFT=1"
if exist "%GAME_DIR%\OpenLoader\" set "LEFT=1"
if defined LEFT goto err_left
echo OpenLoader removed from "%GAME_DIR%". Retail and D2RLoader files were not touched.
set "RC=0"
goto done

:usage
echo Usage: uninstall_openloader.bat [--game-dir DIR] [--yes]
echo.
echo Removes OpenLoader from a Diablo II Resurrected folder: the OpenLoader\ folder and the five
echo OpenLoader files in the D2R root. Never touches D2R.exe, Data\, .build.info, mods\, saves,
echo D2RLoader.exe or d2rloader\.
echo.
echo   --game-dir DIR   D2R folder (default: the folder above this script)
echo   --yes, -y        Do not ask for confirmation
echo.
echo Exit codes: 0 removed, 1 cancelled, 2 usage, 3 refused (not an OpenLoader install), 4 files left behind.
exit /b 0

:cancelled
echo Cancelled; nothing was removed.
set "RC=1"
goto done

:err_game_dir_value
echo error: --game-dir needs a folder 1>&2
exit /b 2

:err_drive_root
echo error: refusing to uninstall from a drive root: "%GAME_DIR%" 1>&2
exit /b 3

:err_no_dir
echo error: folder not found: "%GAME_DIR%" 1>&2
echo fix: pass --game-dir with your Diablo II Resurrected folder 1>&2
exit /b 3

:err_no_openloader
echo error: no OpenLoader install found in "%GAME_DIR%" (no OpenLoader\launch_d2r.bat, OpenLoader\ol_private_host.dll or ol_private_launch.exe); nothing removed 1>&2
echo fix: pass --game-dir with the D2R folder that holds the OpenLoader\ folder 1>&2
exit /b 3

:err_protected_target
echo error: refusing to remove "%TARGET%" because it contains a protected retail or D2RLoader entry ("%PROTECTED%"); nothing removed 1>&2
echo fix: move retail/D2RLoader files out of "%TARGET%" before uninstalling 1>&2
exit /b 3

:err_copy
echo error: cannot copy the uninstaller to "%TMP_BAT%"; nothing removed 1>&2
exit /b 4

:err_left
echo error: some OpenLoader files could not be removed from "%GAME_DIR%" 1>&2
echo fix: close the game and every OpenLoader window, then run the uninstaller again 1>&2
set "RC=4"
goto done

:done
if not "%FROM_TEMP%"=="1" exit /b %RC%
for %%I in ("%TEMP%") do set "NORM_TEMP=%%~fI"
if not "%NORM_TEMP:~-1%"=="\" set "NORM_TEMP=%NORM_TEMP%\"
if /I not "%SELF_DIR%"=="%NORM_TEMP%" exit /b %RC%
if /I not "%SELF_NAME:~0,21%"=="openloader-uninstall-" exit /b %RC%
if /I not "%SELF_NAME:~-4%"==".bat" exit /b %RC%
del /f /q "%SELF_FILE%" >nul 2>&1 & exit /b %RC%

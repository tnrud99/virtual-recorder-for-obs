@echo off
setlocal EnableExtensions

title Install Virtual Recorder for OBS

set "PLUGIN_NAME=virtuedit-obs"
set "SCRIPT_DIR=%~dp0"
set "SOURCE_DIR=%SCRIPT_DIR%%PLUGIN_NAME%"
set "DEST_ROOT=%ProgramData%\obs-studio\plugins"
set "DEST_DIR=%DEST_ROOT%\%PLUGIN_NAME%"
set "RUN_MODE=%~1"

rem Installing needs no administrator permission: a normal user can add a
rem folder under ProgramData\obs-studio\plugins. Permission is requested only
rem when files left by an older installer (which ran as administrator)
rem cannot be replaced with normal rights.

echo.
echo Virtual Recorder for OBS - Windows Installer
echo ===========================================
echo.

if not exist "%SOURCE_DIR%\virtuedit-obs.dll" (
    echo ERROR: Could not find "%SOURCE_DIR%\virtuedit-obs.dll".
    echo.
    echo Extract the ZIP first, then run Install-Windows.bat from the extracted folder.
    echo.
    pause
    exit /b 1
)

tasklist /FI "IMAGENAME eq obs64.exe" 2>nul | find /I "obs64.exe" >nul
if "%errorlevel%"=="0" goto :obs_running
tasklist /FI "IMAGENAME eq obs.exe" 2>nul | find /I "obs.exe" >nul
if "%errorlevel%"=="0" goto :obs_running

echo Installing to:
echo   %DEST_DIR%
echo.

if not exist "%DEST_ROOT%" mkdir "%DEST_ROOT%" >nul 2>&1
if not exist "%DEST_ROOT%" goto :needs_admin

if exist "%DEST_DIR%" (
    echo Updating existing installation...
    rmdir /S /Q "%DEST_DIR%" >nul 2>&1
)
if exist "%DEST_DIR%" goto :needs_admin

robocopy "%SOURCE_DIR%" "%DEST_DIR%" /MIR /R:2 /W:1 /NFL /NDL /NJH /NJS /NP >nul
if errorlevel 8 goto :needs_admin

echo Installation complete.
echo.
echo Next: open OBS Studio. Virtual Recorder appears as a dock.
echo If it is hidden, choose Tools ^> Open Virtual Recorder.
echo.
echo To update later, run the new Install-Windows.bat.
echo To uninstall, run Uninstall-Windows.bat. Your recordings are kept.
echo.
echo Press any key to close this window.
pause >nul
exit /b 0

:obs_running
echo ERROR: OBS Studio is currently running.
echo.
echo Close OBS completely, then run this installer again.
echo.
pause
exit /b 1

:needs_admin
if /I "%RUN_MODE%"=="elevated" (
    echo ERROR: Could not copy the plugin into:
    echo   %DEST_DIR%
    echo.
    echo Close OBS completely and check folder permissions, then try again.
    echo.
    pause
    exit /b 1
)
echo Files from an earlier installation need administrator permission to replace.
echo Requesting administrator permission...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -ArgumentList 'elevated' -WorkingDirectory '%~dp0' -Verb RunAs"
exit /b

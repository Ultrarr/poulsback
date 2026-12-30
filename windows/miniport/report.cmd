@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem Collects what the last starts of the driver left, in a folder on the desktop. Run as administrator.
setlocal
set to=%USERPROFILE%\Desktop\poulsback-report
mkdir "%to%" 2>nul
cd /d "%to%" || exit /b 1
reg query HKLM\SYSTEM\CurrentControlSet\Services\poulsback >driver.txt 2>&1
wmic path Win32_VideoController get /format:list >adapter.txt 2>&1
copy /y %SystemRoot%\inf\setupapi.dev.log . >nul
if exist %PUBLIC%\poulsback-modes.txt copy /y %PUBLIC%\poulsback-modes.txt . >nul
wevtutil epl System system.evtx /ow:true
if exist %SystemRoot%\Minidump copy /y %SystemRoot%\Minidump\*.dmp . >nul
echo The report is in %to%
pause

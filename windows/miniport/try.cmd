@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem The first start on a real machine, as administrator: installs the driver, allows it one start and
rem restarts. check.cmd then asks at the logon whether the picture is good. It works again after a failed
rem start. The logon waits for a RunOnce command to end before it shows the desktop, hence "start".
setlocal
set run=HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce
call "%~dp0install.cmd" || exit /b 1
reg add HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v Armed /t REG_DWORD /d 1 /f >nul || exit /b 1
reg add %run% /v poulsback /d "cmd /c start \"\" cmd /c call \"%~dp0check.cmd\"" /f >nul || exit /b 1
echo Windows restarts now and tries the driver once. If the screen stays dark for three minutes, hold
echo the power button until the machine is off. The next start is on the VGA driver again.
pause
shutdown /r /t 0

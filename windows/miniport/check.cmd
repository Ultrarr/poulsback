@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem try.cmd starts it at the next logon. Without an answer within a minute, as with a dark screen, the
rem machine restarts, and Windows comes back on its VGA driver.
echo Wait for the desktop. A black background around this window is normal until it appears.
timeout /t 20 /nobreak >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v Log | find "no permission" >nul && (
    echo The driver did not finish its trial, and Windows is on the VGA driver.
    echo Run report.cmd as administrator and send the folder it makes.
    pause
    exit /b 1
)
choice /c YN /t 60 /d N /m "Is the picture good? Without an answer the machine restarts in a minute"
if not %errorlevel% == 1 (
    shutdown /r /t 0
    exit /b 1
)
echo Now run keep.cmd as administrator. Without it the next start is on the VGA driver.
pause

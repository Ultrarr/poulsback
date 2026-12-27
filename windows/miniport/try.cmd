@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem The first start on a real machine, as administrator. Without an answer within a minute, as with a
rem dark screen, the machine restarts, and Windows comes back on its VGA driver.
setlocal
set key=HKLM\SYSTEM\CurrentControlSet\Services\poulsback
call "%~dp0install.cmd" || exit /b 1
reg query %key% /v Armed | find "0x1" >nul && (
    echo The driver has not started yet. Restart Windows. If the picture is good then, run keep.cmd.
    exit /b 0
)
choice /c YN /t 60 /d N /m "Is the picture good? Without an answer the machine restarts in a minute"
if not %errorlevel% == 1 (
    shutdown /r /t 0
    exit /b 1
)
reg add %key% /v Armed /t REG_DWORD /d 1 /f >nul || exit /b 1
echo Now restart Windows once. If the picture is good then too, run keep.cmd.

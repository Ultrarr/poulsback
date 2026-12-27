@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem try.cmd and try3d.cmd start it at the next logon. Without an answer within a minute, as with a dark
rem screen, the machine restarts: into VGA after a trial of the picture, without 3D after one of 3D.
setlocal
set key=HKLM\SYSTEM\CurrentControlSet\Services\poulsback
echo Wait for the desktop. A black background around this window is normal until it appears.
echo If another window covers this one, Alt+Tab brings it back.
timeout /t 20 /nobreak >nul
rem Armed is 2 once the picture is proved; the driver leaves a 0 in Sgx when it used up a trial of 3D.
set trial=picture
reg query %key% /v Armed | find "0x2" >nul
if not errorlevel 1 set trial=none
reg query %key% /v Sgx 2>nul | find "0x0" >nul
if not errorlevel 1 set trial=3d
rem A crash can bring the RunOnce command back after keep.cmd.
if %trial% == none exit /b 0
call "%~dp0running.cmd"
if errorlevel 1 (
    echo The driver is not running, and Windows is on the VGA driver.
    goto report
)
if not %trial% == 3d goto ask
reg query %key% /v Log | find "SGX is ready" >nul
if errorlevel 1 (
    echo 3D did not finish its trial and is off. The picture works without it.
    goto report
)
:ask
choice /c YN /t 60 /d N /m "Is the picture good? Without an answer the machine restarts in a minute"
if not %errorlevel% == 1 (
    shutdown /r /t 0
    exit /b 1
)
echo Now run keep.cmd as administrator. Without it the next start is as before the trial.
pause
exit /b 0
:report
echo Run report.cmd as administrator and send the folder it makes.
pause
exit /b 1

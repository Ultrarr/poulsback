@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem The first start of the SGX, as administrator, once try.cmd and keep.cmd have proved the picture.
rem After a crash or a hang the next start has the picture and no 3D.
setlocal
set key=HKLM\SYSTEM\CurrentControlSet\Services\poulsback
set run=HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce
reg query %key% /v Armed 2>nul | find "0x2" >nul
if errorlevel 1 (
    echo The picture comes first: try.cmd, then keep.cmd. Nothing restarts.
    pause
    exit /b 1
)
rem Aero without the machine's rating, which a new driver leaves out of date.
reg add HKLM\Software\Microsoft\Windows\DWM /v EnableMachineCheck /t REG_DWORD /d 0 /f >nul
if errorlevel 1 goto failed
reg add HKCU\Software\Microsoft\Windows\DWM /v CompositionPolicy /t REG_DWORD /d 2 /f >nul
reg add HKCU\Software\Microsoft\Windows\DWM /v Composition /t REG_DWORD /d 1 /f >nul
reg add %run% /v poulsback /d "cmd /c start \"\" cmd /c call \"%~dp0check.cmd\"" /f >nul
if errorlevel 1 goto failed
reg add %key% /v Sgx /t REG_DWORD /d 1 /f >nul
if errorlevel 1 goto failed
echo Windows restarts now and tries 3D once. If the screen stays dark or stands still for three
echo minutes, hold the power button until the machine is off. The next start has no 3D.
pause
shutdown /r /t 0
exit /b 0
:failed
echo Nothing restarts. Run this file as administrator.
pause
exit /b 1

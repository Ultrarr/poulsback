@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem Takes the SGX's permission back and leaves the picture. Works in safe mode too. As administrator.
reg add HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v Sgx /t REG_DWORD /d 0 /f >nul
if errorlevel 1 (
    echo Run this file as administrator.
    pause
    exit /b 1
)
reg delete HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v Sgx /f >nul
reg delete HKLM\Software\Microsoft\Windows\DWM /v EnableMachineCheck /f >nul 2>nul
reg delete HKCU\Software\Microsoft\Windows\DWM /v CompositionPolicy /f >nul 2>nul
echo 3D is off from the next start on. Windows restarts now.
pause
shutdown /r /t 0

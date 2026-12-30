@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem The driver may start at every boot from now on, if it runs now, and so may the SGX. Run as
rem administrator.
setlocal
set key=HKLM\SYSTEM\CurrentControlSet\Services\poulsback
call "%~dp0running.cmd"
if errorlevel 1 (
    echo The driver is not running, so it does not get the permission to start at every boot.
    pause
    exit /b 1
)
reg add %key% /v Armed /t REG_DWORD /d 2 /f
if errorlevel 1 (
    echo Run this file as administrator.
    pause
    exit /b 1
)
echo The driver starts at every boot from now on.
reg query %key% /v Log | find "SGX is ready" >nul
if errorlevel 1 goto end
rem The driver deletes Sgx when the SGX is lost, and so does off3d.cmd.
reg query %key% /v Sgx >nul 2>nul
if errorlevel 1 (
    echo 3D failed or was switched off, so it stays off at the next start.
    goto end
)
reg add %key% /v Sgx /t REG_DWORD /d 2 /f
echo 3D too.
:end
pause

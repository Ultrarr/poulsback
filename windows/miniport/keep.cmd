@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem The driver may start at every boot from now on, if it runs now. Run as administrator.
call "%~dp0running.cmd"
if errorlevel 1 (
    echo The driver is not running, so it does not get the permission to start at every boot.
    pause
    exit /b 1
)
reg add HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v Armed /t REG_DWORD /d 2 /f
if errorlevel 1 (
    echo Run this file as administrator.
    pause
    exit /b 1
)
echo The driver starts at every boot from now on.
pause

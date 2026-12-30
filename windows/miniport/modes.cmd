@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem Shows a test card in each smaller mode, first in its own shape and then over the whole screen. Every
rem card goes away by itself, so a dark screen is over after ten seconds. report.cmd takes the result.
setlocal
set to=%PUBLIC%\poulsback-modes.txt
call "%~dp0running.cmd"
if errorlevel 1 (
    echo The driver is not running. The modes need it.
    pause
    exit /b 1
)
echo The screen changes its mode six times, for eight seconds each. Do not press anything.
timeout /t 5 /nobreak >nul
"%~dp0modes.exe" list >"%to%"
for %%m in ("1024 768" "800 600" "640 480") do for %%s in (keep stretch) do call :card %%~m %%s
find "RESULT" "%to%"
echo Was the circle round between black borders each first time, and wide without borders each second?
pause
exit /b 0
:card
echo %1x%2 %3 >>"%to%"
"%~dp0modes.exe" gdi %1 %2 %3 8 >>"%to%"
exit /b 0

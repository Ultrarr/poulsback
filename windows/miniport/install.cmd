@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem Run as administrator on the test machine only: it trusts this package's test certificate.
cd /d "%~dp0"
certutil -f -addstore Root poulsback.cer || exit /b 1
certutil -f -addstore TrustedPublisher poulsback.cer || exit /b 1
pnputil -i -a poulsback.inf
rem 259: this version or a newer one is installed already. 3010: installed, a restart is due.
if %errorlevel% == 259 goto installed
if %errorlevel% == 3010 goto installed
if not %errorlevel% == 0 exit /b 1
:installed
reg query HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v ImagePath
exit /b %errorlevel%

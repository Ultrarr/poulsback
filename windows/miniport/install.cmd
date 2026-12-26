@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem Run as administrator on the test machine only: it trusts this package's test certificate.
cd /d "%~dp0"
certutil -f -addstore Root poulsback.cer || exit /b 1
certutil -f -addstore TrustedPublisher poulsback.cer || exit /b 1
pnputil -i -a poulsback.inf
exit /b %errorlevel%

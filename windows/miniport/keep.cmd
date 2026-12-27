@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem The driver may start at every boot from now on. Run as administrator.
reg add HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v Armed /t REG_DWORD /d 2 /f

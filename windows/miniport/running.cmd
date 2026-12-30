@echo off
rem SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
rem SPDX-License-Identifier: MIT
rem Succeeds when Windows shows its picture through this driver now. After a refused or failed start the
rem device has an error code and no mode.
wmic path Win32_VideoController where "ConfigManagerErrorCode=0 and CurrentHorizontalResolution>0" get Name <nul 2>nul | find "poulsback" >nul

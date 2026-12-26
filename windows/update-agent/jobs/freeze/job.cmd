@echo off
sc create trial_freeze type= kernel start= demand binPath= %CD%\trial_freeze.sys
reg add HKLM\SYSTEM\CurrentControlSet\Services\trial_freeze /v Armed /t REG_DWORD /d 1 /f || exit /b 1
echo before the freeze
sc start trial_freeze
echo the driver did not freeze
exit /b 1

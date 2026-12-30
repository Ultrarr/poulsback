@echo off
rem start= system: Windows loads this driver by itself at every boot, as it does a display driver
copy /y trial_crash.sys %SystemRoot%\system32\drivers\ || exit /b 1
sc create trial_crash type= kernel start= system binPath= %SystemRoot%\system32\drivers\trial_crash.sys
reg add HKLM\SYSTEM\CurrentControlSet\Services\trial_crash /v Armed /t REG_DWORD /d 1 /f || exit /b 1
echo before the crash
sc start trial_crash
echo the driver did not crash
exit /b 1

@echo off
rem Run once as administrator. Installs the agent service and the guard driver.
setlocal
cd /d "%~dp0"
set d=%SystemDrive%\vaio-agent
if not exist %d% mkdir %d%
sc stop vaioagent >nul 2>&1
copy /y vaio-agent.exe %d%\ >nul || goto bad
copy /y guard.sys %d%\ >nul || goto bad
sc create vaioguard type= kernel start= demand binPath= %d%\guard.sys
sc create vaioagent type= own start= auto binPath= %d%\vaio-agent.exe
sc query vaioguard >nul || goto bad
sc query vaioagent >nul || goto bad
rem a blue screen writes a kernel dump and restarts
set c=HKLM\SYSTEM\CurrentControlSet\Control\CrashControl
reg add %c% /v AutoReboot /t REG_DWORD /d 1 /f || goto bad
reg add %c% /v CrashDumpEnabled /t REG_DWORD /d 2 /f || goto bad
reg add %c% /v AlwaysKeepMemoryDump /t REG_DWORD /d 1 /f || goto bad
rem no recovery menu after a crash: nobody is there to answer it
bcdedit /set {current} bootstatuspolicy ignoreallfailures || goto boot
bcdedit /set {current} recoveryenabled no || goto boot
echo INSTALLED
exit /b 0
:boot
echo INSTALLED, but the boot settings were refused. Run as administrator.
exit /b 2
:bad
echo FAILED. Run as administrator.
exit /b 1

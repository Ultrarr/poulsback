@echo off
ver
sc create trial type= kernel start= demand binPath= %CD%\trial.sys
sc start trial || exit /b 1
sc stop trial
sc delete trial
exit /b 0

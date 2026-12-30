@echo off
echo waiting for ever
:again
ping -n 5 127.0.0.1 >nul
goto again

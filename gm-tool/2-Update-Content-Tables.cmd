@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\Update-Content-Schema.ps1" %*
set taskExit=%ERRORLEVEL%
pause
exit /b %taskExit%

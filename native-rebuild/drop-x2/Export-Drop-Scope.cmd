@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Export-Drop-Scope.ps1" %*
set taskExit=%ERRORLEVEL%
if not "%taskExit%"=="0" echo Export failed. Keep the error text for review.
pause
exit /b %taskExit%

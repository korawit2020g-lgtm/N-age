@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-MapTimeoutFix.ps1" -Mode Restore %*
set "NAGE9_PATCH_RC=%ERRORLEVEL%"
pause
exit /b %NAGE9_PATCH_RC%

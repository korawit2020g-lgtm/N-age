@echo off
setlocal
cd /d "%~dp0"
if not exist "nage64_map.ini" (
    copy /Y "nage64_map.ini.example" "nage64_map.ini" >nul
)
echo Starting N-Age 64bit Map Server...
"%~dp0nage64_map_server.exe" --config "%~dp0nage64_map.ini"
pause

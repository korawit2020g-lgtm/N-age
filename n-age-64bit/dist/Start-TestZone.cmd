@echo off
setlocal
cd /d "%~dp0"
echo Starting isolated n-age 64bit Test Zone (15001/17001/17101, NAGE_TEST)...
start "nage64_peer_hub" "%~dp0nage64_peer_hub.exe" --host 127.0.0.1 --sys-port 15001 --agent-port 17001 --probe
timeout /t 1 /nobreak >nul
"%~dp0nage64_map_server.exe" --config "%~dp0nage64_test_zone.ini"
endlocal

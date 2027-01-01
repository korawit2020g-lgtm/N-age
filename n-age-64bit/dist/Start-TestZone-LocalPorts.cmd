@echo off
setlocal
cd /d "%~dp0"
if not exist logs mkdir logs
echo Starting isolated n-age 64bit LOCALHOST REAL-CLIENT TEST ZONE (127.0.0.1 ONLY)...
echo   login_server : 127.0.0.1:16001 (native) / 127.0.0.1:300 (legacy N-Age-Play.test64.exe)
echo   peer_hub     : sys=15001, agent=17001, client=127.0.0.1:100
echo   map_server   : 127.0.0.1:17101
echo NOTE: Binds 127.0.0.1 ONLY. Never touches live server or C:\Nage9-TH!
start "nage64_login_server" "%~dp0nage64-win-x64\nage64_login_server.exe" --host 127.0.0.1 --port 16001 --legacy-port 300 --agent-host 127.0.0.1 --agent-port 100 --hub-agent-port 17001
start "nage64_peer_hub" "%~dp0nage64-win-x64\nage64_peer_hub.exe" --host 127.0.0.1 --sys-port 15001 --agent-port 17001 --client-port 100
timeout /t 1 /nobreak >nul
"%~dp0nage64-win-x64\nage64_map_server.exe" --config "%~dp0nage64_test_zone_local.ini"
endlocal

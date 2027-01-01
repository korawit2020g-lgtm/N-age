@echo off
setlocal
cd /d "%~dp0"
echo Starting isolated n-age 64bit FULL 3-SERVER TEST ZONE...
echo   login_server : 127.0.0.1:16001 (native) / 127.0.0.1:16300 (legacy N-Age 9.0 client)
echo   peer_hub     : sys=15001, agent=17001, client=17200
echo   map_server   : 127.0.0.1:17101 (NAGE_TEST)
start "nage64_login_server" "%~dp0nage64_login_server.exe" --host 127.0.0.1 --port 16001 --legacy-port 16300 --agent-host 127.0.0.1 --agent-port 17200 --hub-agent-port 17001
start "nage64_peer_hub" "%~dp0nage64_peer_hub.exe" --host 127.0.0.1 --sys-port 15001 --agent-port 17001 --client-port 17200 --log-client-ops --spawns "%~dp0data\world_spawns.tsv"
timeout /t 1 /nobreak >nul
"%~dp0nage64_map_server.exe" --config "%~dp0nage64_test_zone.ini"
endlocal

@echo off
setlocal
cd /d "%~dp0"
if not exist logs mkdir logs
rem "db": characters come from and are saved to NAGE_TEST on this computer. Without it everything is made up and forgotten.
set "GAMEDB="
if /i "%~1"=="db" set GAMEDB=--game-connstr "Driver={SQL Server};Server=.\SQLEXPRESS;Database=NAGE_TEST;Trusted_Connection=Yes"
if not exist "%~dp0..\build\x64-Release\nage64_login_server.exe" goto start
echo Updating servers from build\x64-Release...
for %%F in (login_server peer_hub map_server) do (
  copy /y "%~dp0..\build\x64-Release\nage64_%%F.exe" "%~dp0nage64-win-x64\" >nul || goto locked
)
:start
echo Starting isolated n-age 64bit LOCALHOST REAL-CLIENT TEST ZONE (127.0.0.1 ONLY)...
echo   login_server : 127.0.0.1:16001 (native) / 127.0.0.1:300 (legacy N-Age-Play.test64.exe)
echo   peer_hub     : sys=15001, agent=17001, client=127.0.0.1:100
echo   map_server   : 127.0.0.1:17101
echo NOTE: Binds 127.0.0.1 ONLY. Never touches live server or C:\Nage9-TH!
start "nage64_login_server" "%~dp0nage64-win-x64\nage64_login_server.exe" --host 127.0.0.1 --port 16001 --legacy-port 300 --agent-host 127.0.0.1 --agent-port 100 --hub-agent-port 17001 %GAMEDB%
start "nage64_peer_hub" "%~dp0nage64-win-x64\nage64_peer_hub.exe" --host 127.0.0.1 --sys-port 15001 --agent-port 17001 --client-port 100 --log-client-ops --spawns "%~dp0data\world_spawns.tsv" %GAMEDB%
timeout /t 1 /nobreak >nul
"%~dp0nage64-win-x64\nage64_map_server.exe" --config "%~dp0nage64_test_zone_local.ini"
endlocal
exit /b 0
:locked
echo ERROR: the old test servers are still running. Close their 3 windows, then run this file again.
pause
exit /b 1

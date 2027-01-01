@echo off
cd /d "%~dp0"
where python >nul 2>nul || (echo Python 3 is required. & pause & exit /b 1)
python "%~dp0..\tools\world_editor\world_editor.py" %*
if errorlevel 1 pause

@echo off
rem Build and run the web server. Open http://localhost:8080, press Ctrl+C to stop.
setlocal
cd /d "%~dp0"
call build_server.bat server.exe
if errorlevel 1 exit /b 1
server.exe

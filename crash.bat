@echo off
rem STEP 15c: kill the server at random moments and check every answer. Takes about 5 minutes.
rem Uses its own port and folder, so your server and your cache are safe.   crash.bat [rounds] [seed]
setlocal
cd /d "%~dp0"
call build_server.bat build\test_server.exe
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -I%V% tests\crash_test.cpp build\httplib.o -lws2_32 -lcrypt32 -static -o build\crash_test.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
set "ROUNDS=%~1"
if "%ROUNDS%"=="" set "ROUNDS=50"
set "SEED=%~2"
if "%SEED%"=="" set "SEED=1"
build\crash_test.exe build\test_server.exe %ROUNDS% %SEED%

@echo off
rem STEP 15d: too many visitors, visitors who leave, bad questions. Takes about a minute.
setlocal
cd /d "%~dp0"
call build_server.bat build\test_server.exe
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -I%V% tests\overload_test.cpp build\httplib.o -lws2_32 -lcrypt32 -static -o build\overload_test.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
build\overload_test.exe build\test_server.exe

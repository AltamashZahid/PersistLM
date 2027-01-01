@echo off
rem STEP 16a: how much does the cache help? The table is also saved in build\bench_results.txt
rem Stop your own server first and close heavy programs, or the times are wrong.   bench.bat [questions]
rem bench.bat threads   only looks for the best number of model threads
setlocal
cd /d "%~dp0"
call build_server.bat build\test_server.exe
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -I%V% tests\bench.cpp build\httplib.o -lws2_32 -lcrypt32 -static -o build\bench.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
set "N=%~1"
if "%N%"=="" set "N=20"
echo Running, this takes several minutes...
build\bench.exe build\test_server.exe %N% > build\bench_results.txt
set "RESULT=%errorlevel%"
type build\bench_results.txt
exit /b %RESULT%

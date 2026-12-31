@echo off
rem STEP 15c: kill the server at random moments and check every answer. Takes about 5 minutes.
rem Uses its own port and folder, so your server and your cache are safe.   crash.bat [rounds] [seed]
setlocal
cd /d "%~dp0"
set "PATH=D:\msys64\ucrt64\bin;%PATH%"
set "L=third_party\llama.cpp"
set "V=%L%\vendor\cpp-httplib"
set "K=third_party\persist_KV"
set "B=build\llama"
set "ROUNDS=%~1"
if "%ROUNDS%"=="" set "ROUNDS=50"
set "SEED=%~2"
if "%SEED%"=="" set "SEED=1"

if not exist build\httplib.o (
    echo Building the HTTP library, only once...
    g++ -std=c++17 -O1 -c %V%\httplib.cpp -I%V% -o build\httplib.o
    if errorlevel 1 exit /b 1
)
call pkv.bat
if errorlevel 1 exit /b 1

echo Building...
g++ -std=c++17 -O2 -I%L%\include -I%L%\ggml\include -I%V% -I%K%\include src\server.cpp src\engine.cpp src\notebook.cpp src\disk_store.cpp build\pkv.a build\httplib.o %B%\src\libllama.a %B%\ggml\src\ggml.a %B%\ggml\src\ggml-cpu.a %B%\ggml\src\ggml-base.a -fopenmp -lws2_32 -lcrypt32 -static -o build\crash_server.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
g++ -std=c++17 -O2 -I%V% tests\crash_test.cpp build\httplib.o -lws2_32 -lcrypt32 -static -o build\crash_test.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
build\crash_test.exe build\crash_server.exe %ROUNDS% %SEED%

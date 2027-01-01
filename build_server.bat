@echo off
rem Build the web server.   build_server.bat output.exe   Called by serve.bat, crash.bat, overload.bat and bench.bat.
if "%~1"=="" (
    echo usage: build_server.bat output.exe
    exit /b 1
)
set "PATH=D:\msys64\ucrt64\bin;%PATH%"
set "L=third_party\llama.cpp"
set "V=%L%\vendor\cpp-httplib"
set "K=third_party\persist_KV"
set "B=build\llama"

if not exist build\httplib.o (
    echo Building the HTTP library, only once...
    g++ -std=c++17 -O1 -c %V%\httplib.cpp -I%V% -o build\httplib.o
    if errorlevel 1 exit /b 1
)
call pkv.bat
if errorlevel 1 exit /b 1

echo Building the server...
g++ -std=c++17 -O2 -I%L%\include -I%L%\ggml\include -I%V% -I%K%\include src\server.cpp src\batcher.cpp src\engine.cpp src\notebook.cpp src\disk_store.cpp build\pkv.a build\httplib.o %B%\src\libllama.a %B%\ggml\src\ggml.a %B%\ggml\src\ggml-cpu.a %B%\ggml\src\ggml-base.a -fopenmp -lws2_32 -lcrypt32 -static -o %1
if errorlevel 1 (
    echo BUILD FAILED. If it says "Permission denied", an old server is still running: stop it first.
    exit /b 1
)
exit /b 0

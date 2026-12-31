@echo off
rem Build and run llm_notebook on Windows. The result is also saved in build\results.txt
setlocal
cd /d "%~dp0"
set "PATH=D:\msys64\ucrt64\bin;%PATH%"
set "L=third_party\llama.cpp"
set "K=third_party\persist_KV"
set "B=build\llama"

call pkv.bat
if errorlevel 1 exit /b 1

echo Building...
g++ -std=c++17 -O2 -I%L%\include -I%L%\ggml\include -I%K%\include src\llm_notebook.cpp src\engine.cpp src\notebook.cpp src\disk_store.cpp build\pkv.a %B%\src\libllama.a %B%\ggml\src\ggml.a %B%\ggml\src\ggml-cpu.a %B%\ggml\src\ggml-base.a -fopenmp -static -o llm_notebook.exe > build\results.txt 2>&1
if errorlevel 1 (
    echo BUILD FAILED
    type build\results.txt
    exit /b 1
)

echo Running, this can take a few minutes...
llm_notebook.exe > build\results.txt 2>&1
type build\results.txt

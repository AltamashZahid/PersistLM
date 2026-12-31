@echo off
rem STEP 13: SSD against model. The result is also saved in build\ssd_results.txt
setlocal
cd /d "%~dp0"
set "PATH=D:\msys64\ucrt64\bin;%PATH%"
set "L=third_party\llama.cpp"
set "K=third_party\persist_KV"
set "B=build\llama"

echo Building...
g++ -std=c++17 -O2 -I%L%\include -I%L%\ggml\include -I%K%\include src\ssd_test.cpp src\engine.cpp src\notebook.cpp src\disk_store.cpp %K%\src\btree.cpp %K%\src\crc32.cpp %K%\src\db.cpp %K%\src\failpoint.cpp %K%\src\file.cpp %K%\src\pager.cpp %K%\src\sync.cpp %K%\src\wal.cpp %B%\src\libllama.a %B%\ggml\src\ggml.a %B%\ggml\src\ggml-cpu.a %B%\ggml\src\ggml-base.a -fopenmp -static -o build\ssd_test.exe > build\ssd_results.txt 2>&1
if errorlevel 1 (
    echo BUILD FAILED
    type build\ssd_results.txt
    exit /b 1
)

echo Running, this can take a few minutes...
build\ssd_test.exe > build\ssd_results.txt 2>&1
type build\ssd_results.txt

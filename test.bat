@echo off
rem Build and run all tests. No model needed.
setlocal
cd /d "%~dp0"
set "PATH=D:\msys64\ucrt64\bin;%PATH%"
set "K=third_party\persist_KV"
if not exist build mkdir build
if not exist %K%\include\persistkv\db.h (
    echo PersistKV is missing. Run: git submodule update --init %K%
    exit /b 1
)

g++ -std=c++17 -O2 -Wall tests\test_notebook.cpp src\notebook.cpp -static -o build\test_notebook.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
build\test_notebook.exe
if errorlevel 1 exit /b 1

echo.
g++ -std=c++17 -O2 -Wall -I%K%\include tests\test_disk.cpp src\disk_store.cpp %K%\src\btree.cpp %K%\src\crc32.cpp %K%\src\db.cpp %K%\src\failpoint.cpp %K%\src\file.cpp %K%\src\pager.cpp %K%\src\sync.cpp %K%\src\wal.cpp -static -o build\test_disk.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
build\test_disk.exe

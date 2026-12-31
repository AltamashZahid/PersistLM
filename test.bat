@echo off
rem Build and run the Notebook tests. No model needed.
setlocal
cd /d "%~dp0"
set "PATH=D:\msys64\ucrt64\bin;%PATH%"
if not exist build mkdir build

g++ -std=c++17 -O2 -Wall tests\test_notebook.cpp src\notebook.cpp -static -o build\test_notebook.exe
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
build\test_notebook.exe

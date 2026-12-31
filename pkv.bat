@echo off
rem Build PersistKV once, into build\pkv.a. Called by serve.bat and run.bat.
rem After changing PersistKV: delete build\pkv.a
set "K=third_party\persist_KV"
if exist build\pkv.a exit /b 0
if not exist %K%\include\persistkv\db.h (
    echo PersistKV is missing. Run: git submodule update --init %K%
    exit /b 1
)
echo Building PersistKV, only once...
if not exist build\pkv mkdir build\pkv
for %%f in (btree crc32 db failpoint file pager sync wal) do (
    g++ -std=c++17 -O2 -I%K%\include -c %K%\src\%%f.cpp -o build\pkv\%%f.o
    if errorlevel 1 exit /b 1
)
ar rcs build\pkv.a build\pkv\btree.o build\pkv\crc32.o build\pkv\db.o build\pkv\failpoint.o build\pkv\file.o build\pkv\pager.o build\pkv\sync.o build\pkv\wal.o
exit /b %errorlevel%

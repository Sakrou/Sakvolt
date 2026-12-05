#!/bin/sh
# mingw-w64 build: cross-compile from Linux, or on Windows with w64devkit.
# Static exe, no DLL to ship: Sakvolt.exe is written to the project root.
set -e
cd "$(dirname "$0")"
mkdir -p bin
if command -v x86_64-w64-mingw32-windres >/dev/null 2>&1 && command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then P=x86_64-w64-mingw32-; else P=; fi
${P}windres res/app.rc -O coff -o bin/app.res
${P}g++ -std=c++17 -Os -s -municode -mwindows \
  -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections \
  -Wall -Wno-missing-field-initializers \
  src/main.cpp bin/app.res -o Sakvolt.exe \
  -static -Wl,--gc-sections \
  -luser32 -lgdi32 -lsetupapi -lhid -lcfgmgr32 -ladvapi32 -lcomctl32 -luxtheme
rm -f bin/app.res
rmdir bin 2>/dev/null || true
ls -l Sakvolt.exe

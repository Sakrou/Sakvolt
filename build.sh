#!/bin/sh
# Compilation mingw-w64 : croisee depuis Linux, ou sous Windows avec w64devkit (D:\Tools\w64devkit).
# Exe statique : aucune DLL a fournir, Sakvolt.exe est cree a la racine du projet.
set -e
cd "$(dirname "$0")"
mkdir -p bin
if command -v x86_64-w64-mingw32-g++>/dev/null 2>&1; then P=x86_64-w64-mingw32-; else P=; fi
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

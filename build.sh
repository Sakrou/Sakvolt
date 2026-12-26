#!/bin/sh
# mingw-w64 build: cross-compile from Linux, or on Windows with w64devkit.
# Sakvolt.exe is written to the project root. No C runtime (src/rt.h) and no DLL to ship.
set -e
cd "$(dirname "$0")"
mkdir -p bin
if command -v x86_64-w64-mingw32-windres >/dev/null 2>&1 && command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then P=x86_64-w64-mingw32-; else P=; fi
${P}windres res/app.rc -O coff -o bin/app.res
${P}dlltool -d res/kernel32reg.def -l bin/libkernel32reg.a
${P}g++ -std=c++17 -Os -s -municode -mwindows -DSAKVOLT_NOCRT $SAKVOLT_FLAGS \
  -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables -fno-threadsafe-statics -fno-stack-protector \
  -ffunction-sections -fdata-sections -fno-tree-loop-distribute-patterns -fno-ident \
  -Wall -Wno-missing-field-initializers \
  src/main.cpp bin/app.res -o "${SAKVOLT_OUT:-Sakvolt.exe}" \
  -nostdlib -nostartfiles -static -Wl,--gc-sections -Wl,-e,Start -Lbin \
  -lkernel32reg -lkernel32 -luser32 -lgdi32 -lhid -lcfgmgr32 -limm32 -lgcc
rm -f bin/app.res bin/libkernel32reg.a
rmdir bin 2>/dev/null || true
ls -l "${SAKVOLT_OUT:-Sakvolt.exe}"

#!/bin/sh
# Builds and runs the decoder tests (not part of Sakvolt.exe). w64devkit or mingw-w64.
set -e
cd "$(dirname "$0")/.."
mkdir -p bin
if command -v x86_64-w64-mingw32-g++>/dev/null 2>&1; then P=x86_64-w64-mingw32-; else P=; fi
${P}g++ -std=c++17 -O1 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-function \
  tests/test_decode.cpp -o bin/test_decode.exe
status=0
./bin/test_decode.exe || status=$?
rm -f bin/test_decode.exe
rmdir bin 2>/dev/null || true
exit $status

// Sakvolt runs without the C runtime: nothing but this file replaces it.
// (Visual Studio builds, build.bat, keep the normal runtime.)
#pragma once

#ifdef SAKVOLT_NOCRT
#include <intrin.h>

// The compiler may turn a loop or a struct copy into a call to these three.
extern "C" {
__attribute__((used)) void* memset(void* d, int v, size_t n) { __stosb((unsigned char*)d, (unsigned char)v, n); return d; }
__attribute__((used)) void* memcpy(void* d, const void* s, size_t n) { __movsb((unsigned char*)d, (const unsigned char*)s, n); return d; }
__attribute__((used)) int memcmp(const void* a, const void* b, size_t n) {
    const unsigned char *x = (const unsigned char*)a, *y = (const unsigned char*)b;
    for (; n; --n, ++x, ++y)
        if (*x != *y) return *x - *y;
    return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int);
void Start() { ExitProcess((UINT)wWinMain(GetModuleHandleW(nullptr), nullptr, nullptr, 0)); }
}
#endif

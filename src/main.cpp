// Sakvolt - wireless device battery levels in the Windows 11 taskbar.
//
// Goal: the absolute minimum of RAM / CPU / GPU.
//  - Pure Win32: no framework, no STL, no exceptions, no dynamic allocation
//    (except the widget bitmap).
//  - Two threads: the UI thread only draws (it must never block, because its input queue
//    is attached to explorer.exe's through the taskbar child window); the "worker" thread
//    does the HID / Bluetooth I/O, then sleeps.
//  - Polls every 60 s (15 s while a present device has not answered yet),
//    wakes up immediately when a HID device is plugged in or removed.
//  - Redraws only when a displayed value changes.
//
// Supported devices (see kHidTable for the HID ones):
//  - Wireless headsets: Logitech (HID++ voltage), SteelSeries Arctis / Nova / GameBuds, HyperX
//    Cloud II / Alpha / Flight, Corsair VOID / HS. Protocol facts from HeadsetControl
//    (Sapd/HeadsetControl), HyperHeadset and Linux-Arctis-Manager.
//  - Logitech mice and keyboards on Lightspeed / Unifying / Bolt receivers (HID++ 2.0 battery
//    features 0x1000 / 0x1001 / 0x1004).
//  - Razer wireless mice and keyboards (90-byte feature report, command 0x07 0x80, facts from
//    openrazer).
//  - Scyrox V6/V8 (VID 3554) and V6S/V8S (VID 395A) mice through the 8K dongle, and the other
//    mice of the same platform (ATK, VGN, VXE, Pulsar, Lamzu).
//  - SteelSeries (rivalcfg), Asus ROG (G-Helper), Glorious and WLMouse wireless mice.
//  - PlayStation controllers (DualSense, DualSense Edge, DualShock 4) over USB and Bluetooth:
//    battery read from the input report, nothing is ever sent to the controller.
//  - Any Bluetooth LE device exposing the GATT "Battery Service" (0x180F): recent Xbox
//    controllers, mice, keyboards, BLE headsets...
//  - Classic Bluetooth devices whose battery Windows knows (PnP property).
//  - XInput fallback (approximate level) for an Xbox controller not found otherwise.
//
// Only battery read commands are ever sent: nothing that changes a device setting.

#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <dbt.h>
#include <commctrl.h>
#include <xinput.h>
#include <uxtheme.h>
#include <shellapi.h>
#include "version.h"

// UI language: French if Windows is in French, English otherwise.
static bool g_fr;
#define TR(fr, en) (g_fr ? (fr) : (en))

template <class T> static inline T Min(T a, T b) { return a < b ? a : b; }
template <class T> static inline T Max(T a, T b) { return a > b ? a : b; }

// ---------------------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------------------

static const wchar_t kAppName[]   = L"Sakvolt";
static const wchar_t kRegKey[]    = L"Software\\Sakvolt";
static const wchar_t kRunKey[]    = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

enum { WM_APP_UPDATE = WM_APP + 1, WM_APP_MENU, WM_APP_ICON, WM_APP_DIAG };
enum { TIMER_POS = 1 };
enum { POLL_MS = 60000, POLL_PENDING_MS = 15000, POS_CHECK_MS = 3000 };
enum { MAX_DEV = 16 };

enum Kind { K_HEADSET, K_MOUSE, K_KEYBOARD, K_GAMEPAD, K_OTHER, K_NONE };  // K_NONE: nothing to show yet
// Segoe Fluent Icons glyphs (same code points in Segoe MDL2 Assets).
static const wchar_t kGlyph[] = { 0xE7F6, 0xE962, 0xE765, 0xE7FC, 0xE702, 0xE996 };
static const wchar_t kBolt = 0xE945;

enum Src { S_HID, S_HPP, S_GATT, S_PNP, S_XINPUT };  // S_HID: kHidTable entry, S_HPP: Logitech HID++ 2.0

enum { ID_REFRESH = 1, ID_AUTOSTART, ID_ICON, ID_DIAG, ID_UNINSTALL, ID_QUIT, ID_DEV0 = 100 };

// ---------------------------------------------------------------------------------------
// Shared state
// ---------------------------------------------------------------------------------------

struct Dev {
    wchar_t key[64];     // stable id (used to hide it, in the registry)
    wchar_t name[64];    // display name
    wchar_t path[260];   // interface path (HID / GATT) or instance ID (PnP)
    int     kind;
    int     src;
    int     pct;         // -1 = never read
    bool    approx;      // approximate value (XInput)
    bool    charging;
    bool    online;      // last read succeeded
    bool    seen;        // marked during a rescan
    DWORD   nextTry;     // GetTickCount() before which we do not retry (BLE device away)
    WORD    pid;         // USB product ID (HID devices)
    BYTE    ent;         // S_HID: index in kHidTable
    BYTE    slot;        // S_HPP: HID++ device index (1..6 behind a receiver, 0xFF direct)
    BYTE    feat;        // S_HPP: index of the battery feature
    BYTE    ftype;       // S_HPP: battery feature type (HPP_1000, HPP_1001, HPP_1004)
};

static CRITICAL_SECTION g_lock;
static Dev   g_dev[MAX_DEV];
static int   g_devCount;

static HANDLE g_evWake, g_evQuit;
static volatile LONG g_rescan = 1;
static volatile LONG g_diag;     // "Copy diagnostics" asked for
static volatile LONG g_ready;    // first read of every device done

static HINSTANCE g_inst;
static HWND  g_main, g_bar, g_tray, g_tip;
static UINT  g_msgTaskbarCreated;
static UINT  g_dpi;
static bool  g_iconOn;      // icon in the notification area instead of the widget
static bool  g_iconWanted;  // asked for in the menu

// ---------------------------------------------------------------------------------------
// Small helpers (no CRT)
// ---------------------------------------------------------------------------------------

static void Copy(wchar_t* d, const wchar_t* s, int n) { lstrcpynW(d, s, n); }

static bool ContainsI(const wchar_t* hay, const wchar_t* needle) {
    int n = lstrlenW(needle);
    for (; *hay; ++hay)
        if (CompareStringOrdinal(hay, Min(n, lstrlenW(hay)), needle, n, TRUE) == CSTR_EQUAL) return true;
    return false;
}

static int KindFromName(const wchar_t* n) {
    static const wchar_t* pad[] = { L"xbox", L"controller", L"gamepad", L"manette", L"dualsense", L"8bitdo", nullptr };
    static const wchar_t* mouse[] = { L"mouse", L"souris", L"mx master", L"mx anywhere", nullptr };
    static const wchar_t* kb[] = { L"keyboard", L"clavier", L"keys", nullptr };
    static const wchar_t* hs[] = { L"head", L"casque", L"buds", L"pods", L"audio", L"wh-", L"wf-", L"hands-free", nullptr };
    for (int i = 0; pad[i]; ++i)   if (ContainsI(n, pad[i]))   return K_GAMEPAD;
    for (int i = 0; mouse[i]; ++i) if (ContainsI(n, mouse[i])) return K_MOUSE;
    for (int i = 0; kb[i]; ++i)    if (ContainsI(n, kb[i]))    return K_KEYBOARD;
    for (int i = 0; hs[i]; ++i)    if (ContainsI(n, hs[i]))    return K_HEADSET;
    return K_OTHER;
}

static DWORD RegGetDword(const wchar_t* name, DWORD def) {
    DWORD v = def, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kRegKey, name, RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v;
}

static void RegSetDword(const wchar_t* name, DWORD v) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
        RegCloseKey(k);
    }
}

static bool IsHidden(const wchar_t* key) {
    wchar_t n[80];
    wsprintfW(n, L"Hide_%s", key);
    return RegGetDword(n, 0) != 0;
}

static void SetHidden(const wchar_t* key, bool h) {
    wchar_t n[80];
    wsprintfW(n, L"Hide_%s", key);
    RegSetDword(n, h ? 1 : 0);
}

static bool AutostartEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

static void SetAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH], cmd[MAX_PATH + 2];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        wsprintfW(cmd, L"\"%s\"", exe);
        RegSetValueExW(k, kAppName, 0, REG_SZ, (const BYTE*)cmd, (lstrlenW(cmd) + 1) * sizeof(wchar_t));
    } else {
        RegDeleteValueW(k, kAppName);
    }
    RegCloseKey(k);
}

// Uninstall: start-up entry, settings, then the exe itself once Sakvolt has quit.
// A hidden cmd.exe retries "del" for up to ~30 s, until the process has exited.
// Returns false if the exe could not be scheduled for deletion (to delete by hand).
static bool Uninstall() {
    SetAutostart(false);
    RegDeleteTreeW(HKEY_CURRENT_USER, kRegKey);
    wchar_t exe[MAX_PATH], sys[MAX_PATH], cmd[3 * MAX_PATH + 200];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    UINT ns = GetSystemDirectoryW(sys, MAX_PATH);
    if (!n || n >= MAX_PATH || !ns || ns >= MAX_PATH - 10) return false;
    for (const wchar_t* c = exe; *c; ++c)
        if (*c == L'%' || *c == L'"') return false;  // would be expanded / break the quoting
    lstrcatW(sys, L"\\cmd.exe");
    wsprintfW(cmd, L"\"%s\" /d /q /c for /l %%i in (1,1,30) do @(ping -n 2 127.0.0.1 >nul & "
                   L"del /f /q \"%s\" 2>nul & if not exist \"%s\" exit)", sys, exe, exe);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(sys, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// ---------------------------------------------------------------------------------------
// HID: I/O with timeout (overlapped)
// ---------------------------------------------------------------------------------------

struct Hid {
    HANDLE h;
    HANDLE ev;
    USHORT inLen, outLen, featLen;
};

// Read/write access first. Fallbacks: read only (game controllers), then no access at all:
// enough for feature reports on collections Windows keeps for itself (Razer mice).
static bool HidOpen(Hid& d, const wchar_t* path) {
    static const DWORD kAccess[] = { GENERIC_READ | GENERIC_WRITE, GENERIC_READ, 0 };
    d.h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 3 && d.h == INVALID_HANDLE_VALUE; ++i)
        d.h = CreateFileW(path, kAccess[i], FILE_SHARE_READ | FILE_SHARE_WRITE,
                          nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (d.h == INVALID_HANDLE_VALUE) return false;
    d.ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    d.inLen = d.outLen = d.featLen = 0;
    PHIDP_PREPARSED_DATA pp;
    if (HidD_GetPreparsedData(d.h, &pp)) {
        HIDP_CAPS c;
        if (HidP_GetCaps(pp, &c) == HIDP_STATUS_SUCCESS) {
            d.inLen = c.InputReportByteLength;
            d.outLen = c.OutputReportByteLength;
            d.featLen = c.FeatureReportByteLength;
        }
        HidD_FreePreparsedData(pp);
    }
    return true;
}

static void HidClose(Hid& d) {
    CloseHandle(d.ev);
    CloseHandle(d.h);
}

// Sends an output report (length padded to the descriptor's).
static bool HidWrite(Hid& d, const BYTE* data, DWORD len) {
    BYTE buf[128] = {};
    DWORD n = d.outLen ? d.outLen : len;
    if (n > sizeof(buf)) return false;
    CopyMemory(buf, data, Min(len, n));
    OVERLAPPED ov = {};
    ov.hEvent = d.ev;
    ResetEvent(d.ev);
    DWORD done = 0;
    if (!WriteFile(d.h, buf, n, nullptr, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) return HidD_SetOutputReport(d.h, buf, n) != FALSE;
        if (WaitForSingleObject(d.ev, 500) != WAIT_OBJECT_0) { CancelIo(d.h); GetOverlappedResult(d.h, &ov, &done, TRUE); return false; }
    }
    return GetOverlappedResult(d.h, &ov, &done, FALSE) && done == n;
}

// Reads input reports until match() accepts one, or until the timeout.
template <class F>
static bool HidReadMatch(Hid& d, BYTE* buf, DWORD cap, DWORD timeoutMs, F match) {
    DWORD n = d.inLen ? Min<DWORD>(d.inLen, cap) : cap;
    DWORD end = GetTickCount() + timeoutMs;
    for (;;) {
        DWORD now = GetTickCount();
        if ((LONG)(end - now) <= 0) return false;
        OVERLAPPED ov = {};
        ov.hEvent = d.ev;
        ResetEvent(d.ev);
        DWORD got = 0;
        if (!ReadFile(d.h, buf, n, nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(d.ev, end - now) != WAIT_OBJECT_0) {
            CancelIo(d.h);
            GetOverlappedResult(d.h, &ov, &got, TRUE);
            return false;
        }
        if (!GetOverlappedResult(d.h, &ov, &got, FALSE)) return false;
        if (match(buf, got)) return true;
    }
}

// ---------------------------------------------------------------------------------------
// Battery providers
// ---------------------------------------------------------------------------------------

// Frame decoders (pure functions, tested by tests/test_decode.cpp).
#include "decode.h"

// Logitech wireless headsets: HID++ long report to device 0xFF, one function -> voltage.
// Commands and calibrations from HeadsetControl (Sapd/HeadsetControl, GPL-3.0). A few samples
// are averaged: a single one moves by several mV. LogiStep turns the voltage into a level.
static LogiTrack g_logi[4];  // worker thread only

static Reading ReadLogitech(const wchar_t* path, const LogiHs& m, WORD pid) {
    Reading r = NoReading();
    LogiTrack* t = g_logi;
    while (t < g_logi + 3 && t->pid && t->pid != pid) ++t;
    if (t->pid != pid) { ZeroMemory(t, sizeof(*t)); t->pid = pid; }
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE req[20] = { 0x11, 0xFF, m.feat, m.fn };
    BYTE rx[64];
    int sum = 0, n = 0;
    bool chg = false;
    for (int i = 0; i < 4; ++i) {
        if (i) Sleep(30);
        if (!HidWrite(d, req, sizeof(req)) ||
            !HidReadMatch(d, rx, sizeof(rx), 600, [&m](const BYTE* b, DWORD k) { return LogiHsIsAnswer(b, (int)k, m); })) break;
        bool c = false;
        int v = LogiHsVolt(rx, sizeof(rx), m, &c);
        if (v < 0) break;
        if (n && c != chg) sum = n = 0;  // cable plugged or unplugged in between
        chg = c;
        sum += v;
        ++n;
    }
    HidClose(d);
    if (n) {
        r = Value(LogiStep(*t, m, sum / n, chg, GetTickCount()), chg);
        r.approx = chg && !m.charge.n;  // no charge curve known for this model
    }
    return r;
}

// Compx platform mice (Scyrox V6/V8, ATK, VGN, VXE, Pulsar, Lamzu...), see DecodeCompx.
static Reading ReadCompx(const wchar_t* path, bool scyrox) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE req[17] = { 0x08, 0x04 };
    req[16] = CompxSum(req);
    BYTE rx[64];
    for (int attempt = 0; attempt < 2 && !r.ok; ++attempt) {
        // Some dongles only listen to the control pipe: second try through it.
        if (!(attempt ? HidD_SetOutputReport(d.h, req, sizeof(req)) != FALSE : HidWrite(d, req, sizeof(req)))) continue;
        if (HidReadMatch(d, rx, sizeof(rx), 600, [](const BYTE* b, DWORD n) { return CompxIs(b, (int)n); }))
            r = DecodeCompx(rx, sizeof(rx), scyrox);
    }
    // No answer: mouse asleep / off (the dongle itself is there).
    HidClose(d);
    return r;
}

// Glorious, WLMouse, Lamzu (feature report), see AuroraStatus.
static Reading ReadAurora(const wchar_t* path) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE b[65] = { 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x83 };
    if (HidD_SetFeature(d.h, b, sizeof(b))) {
        for (int i = 0; i < 8; ++i) {
            Sleep(50);
            ZeroMemory(b, sizeof(b));
            if (!HidD_GetFeature(d.h, b, sizeof(b))) break;
            int st = AuroraStatus(b);
            if (st == AU_OK) r = Value(b[8], b[7] != 0);
            if (st != AU_WAIT) break;
        }
    }
    HidClose(d);
    return r;
}

// Logitech G PRO X 2 LIGHTSPEED, see DecodeProX2.
static Reading ReadProX2(const wchar_t* path) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE req[64] = { 0x51, 0x08, 0x00, 0x03, 0x1A, 0x00, 0x03, 0x00, 0x04, 0x0A };
    BYTE rx[64];
    if (HidWrite(d, req, sizeof(req)) &&
        HidReadMatch(d, rx, sizeof(rx), 1000, [](const BYTE* b, DWORD n) { return ProX2IsAnswer(b, (int)n); }))
        r = DecodeProX2(rx, sizeof(rx));
    HidClose(d);
    return r;
}

// Scyrox V6S/V8S (2nd gen, VID 395A): 64-byte report 0x08, checksum in the last byte.
// Command [0x2E, 0x00, 0x03] -> [4] = %, [5] = charging, [6] = connected.
static Reading ReadScyrox2(const wchar_t* path) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE req[64] = { 0x08, 0x2E, 0x00, 0x03 };
    req[63] = (BYTE)(0x08 + 0x2E + 0x03);
    BYTE rx[64];
    if (HidWrite(d, req, sizeof(req)) &&
        HidReadMatch(d, rx, sizeof(rx), 800, [](const BYTE* b, DWORD n) { return n >= 7 && b[0] == 0x08 && b[1] == 0x2E; })) {
        if (rx[6] == 1 && rx[4] <= 100) {
            r.pct = rx[4];
            r.charging = rx[5] == 1;
            r.ok = true;
        }
    }
    HidClose(d);
    return r;
}

// --- Generic request / answer on a HID collection ---------------------------------------
// The answer is handed over like hidapi does: without the leading report ID 0 of devices
// that do not number their reports, so the byte offsets are the ones HeadsetControl uses.
// m = up to 4 (offset, value) pairs the answer must have, after at least minLen bytes.
struct Want { BYTE minLen; signed char at[4]; BYTE val[4]; };

static int HidAsk(Hid& d, const BYTE* req, DWORD len, BYTE* out, const Want& m) {
    if (!HidWrite(d, req, len)) return -1;
    BYTE rx[256];
    int got = -1;
    if (!HidReadMatch(d, rx, sizeof(rx), 1000, [&](const BYTE* b, DWORD n) {
            if (n && b[0] == 0) { ++b; --n; }
            if (n < m.minLen) return false;
            for (int i = 0; i < 4; ++i)
                if (m.at[i] >= 0 && b[m.at[i]] != m.val[i]) return false;
            got = (int)Min<DWORD>(n, 128);
            CopyMemory(out, b, got);
            return true;
        })) return -1;
    return got;
}

// Protocols of kHidTable.
enum Proto {
    P_LOGI,        // Logitech headset, arg = kLogiHs index
    P_COMPX,       // Compx platform mice, arg 1 = Scyrox voltage curve, 0 = firmware %
    P_SCY2,
    P_AURORA,      // Glorious, WLMouse, Lamzu (65-byte feature report)
    P_PROX2,       // Logitech G PRO X 2 LIGHTSPEED
    P_ROG,         // Asus ROG / TUF mice, arg = ROG_xxx, + ROG_OMNI for report ID 3
    P_SS_MOUSE,    // SteelSeries Aerox / Prime (arg 0), Rival 3 / 650 Wireless (arg 1)
    P_SS_LEGACY,   // SteelSeries Arctis 1 / 7X / 7P (arg 0) and Arctis 7 (arg 1)
    P_SS_A9,       // SteelSeries Arctis 9
    P_SS_PROWL,    // SteelSeries Arctis Pro Wireless
    P_SS_NOVA,     // SteelSeries Nova "0xB0" status, arg = NV_xxx
    P_SS_NOVAPRO,  // SteelSeries Arctis Nova Pro Wireless base station
    P_SS_OMNI,     // SteelSeries Arctis Nova Pro Omni hub
    P_SS_BUDS,     // SteelSeries Arctis GameBuds dongle
    P_HX_CLOUD2,   // HyperX Cloud II Wireless (HP)
    P_HX_ALPHA,    // HyperX Cloud Alpha Wireless
    P_HX_ALPHA2,   // HyperX Cloud Alpha 2 Wireless
    P_HX_KING,     // HyperX Cloud II Wireless (Kingston)
    P_HX_FLIGHT,   // HyperX Cloud Flight
    P_CORSAIR,     // Corsair VOID / HS (legacy wireless protocol)
    P_HPP,         // Logitech HID++ 2.0 receiver or device (mice, keyboards)
    P_RAZER,       // Razer mouse (feature report), model in kRazer
    P_PS,          // PlayStation controller, arg 1 = DualSense, 0 = DualShock 4
};

// --- SteelSeries (Arctis, Nova). Facts from HeadsetControl and the Linux driver. ---
static Reading ReadSteelSeries(const wchar_t* path, int proto, int arg) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE b[128];
    const Want any = { 1, { -1, -1, -1, -1 }, {} };
    auto echo = [](BYTE a, BYTE c) { return Want{ 2, { 0, 1, -1, -1 }, { a, c } }; };
    int n;
    switch (proto) {
        case P_SS_LEGACY:
            if (arg == 0) {  // Arctis 1 / 7X / 7P
                BYTE req[2] = { 0x06, 0x12 };
                n = HidAsk(d, req, 2, b, echo(0x06, 0x12));
                r = DecodeArctis1(b, n);
            } else {         // Arctis 7: link state first, the battery byte is stale when off
                BYTE req[2] = { 0x06, 0x14 };   // (2019 model, Linux driver; no answer: ask anyway)
                n = HidAsk(d, req, 2, b, echo(0x06, 0x14));
                if (n > 0 && !Arctis7Linked(b, n)) break;
                req[1] = 0x18;
                n = HidAsk(d, req, 2, b, echo(0x06, 0x18));
                r = DecodeArctis7(b, n);
            }
            break;
        case P_SS_A9: {
            BYTE req[2] = { 0x00, 0x20 };
            n = HidAsk(d, req, 2, b, any);
            r = DecodeArctis9(b, n);
            break;
        }
        case P_SS_PROWL: {
            BYTE req[2] = { 0x41, 0xAA };
            n = HidAsk(d, req, 2, b, any);
            if (!ArctisProOnline(b, n)) break;
            req[0] = 0x40;
            n = HidAsk(d, req, 2, b, any);
            r = DecodeArctisPro(b, n);
            break;
        }
        case P_SS_NOVA: {
            BYTE req[2] = { 0x00, 0xB0 };
            n = HidAsk(d, req, 2, b, Want{ 5, { 0, -1, -1, -1 }, { 0xB0 } });
            r = DecodeNova(b, n, arg);
            break;
        }
        case P_SS_NOVAPRO: {
            BYTE req[2] = { 0x06, 0xB0 };
            n = HidAsk(d, req, 2, b, echo(0x06, 0xB0));
            r = DecodeNovaPro(b, n);
            break;
        }
        case P_SS_OMNI: {
            BYTE req[2] = { 0x01, 0xB0 };
            n = HidAsk(d, req, 2, b, echo(0x01, 0xB0));
            r = DecodeNovaOmni(b, n);
            break;
        }
        case P_SS_MOUSE:
            if (arg) {
                BYTE req[3] = { 0x00, 0xAA, 0x01 };
                n = HidAsk(d, req, 3, b, any);
                r = DecodeSsRival(b, n);
            } else {
                BYTE req[2] = { 0x00, 0xD2 };
                n = HidAsk(d, req, 2, b, Want{ 2, { 0, -1, -1, -1 }, { 0xD2 } });
                r = DecodeSsMouse(b, n);
            }
            break;
        case P_SS_BUDS: {
            BYTE req[2] = { 0x00, 0xB0 };
            n = HidAsk(d, req, 2, b, Want{ 7, { 0, -1, -1, -1 }, { 0xB0 } });
            r = DecodeGameBuds(b, n);
            break;
        }
    }
    HidClose(d);
    return r;
}

// --- HyperX Cloud. Facts from HeadsetControl. ---
static Reading ReadHyperX(const wchar_t* path, int proto) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE b[128], c[128];
    int n, m;
    if (proto == P_HX_CLOUD2) {
        BYTE req[52] = { 0x06, 0xFF, 0xBB, 0x02 };
        auto is = [](BYTE cmd) { return Want{ 8, { 0, 1, 2, 3 }, { 0x06, 0xFF, 0xBB, cmd } }; };
        n = HidAsk(d, req, sizeof(req), b, is(0x02));
        req[3] = 0x03;
        m = n > 0 ? HidAsk(d, req, sizeof(req), c, is(0x03)) : -1;
        r = DecodeHxCloud2(b, n, c, m);
    } else if (proto == P_HX_ALPHA) {
        BYTE req[31] = { 0x21, 0xBB, 0x03 };
        auto is = [](BYTE cmd) { return Want{ 4, { 0, 2, -1, -1 }, { 0x21, cmd } }; };
        n = HidAsk(d, req, sizeof(req), b, is(0x03));
        if (HxAlphaOnline(b, n)) {
            req[2] = 0x0C;
            n = HidAsk(d, req, sizeof(req), b, is(0x0C));
            if (HxAlphaCharging(b, n)) {
                r = Value(-1, true);  // no level while charging: the last one stays
            } else {
                req[2] = 0x0B;
                n = HidAsk(d, req, sizeof(req), b, is(0x0B));
                r = DecodeHxAlpha(b, n);
            }
        }
    } else if (proto == P_HX_ALPHA2) {
        // Request [cmd, sub] -> reply [cmd + 1, sub, ...], picked out of unrelated traffic.
        BYTE req[64] = { 0x52, 0x01 };
        n = HidAsk(d, req, sizeof(req), b, Want{ 3, { 0, 1, -1, -1 }, { 0x53, 0x01 } });
        if (HxAlpha2Online(b, n)) {
            req[0] = 0x50;
            req[1] = 0x02;
            n = HidAsk(d, req, sizeof(req), b, Want{ 4, { 0, 1, -1, -1 }, { 0x51, 0x02 } });
            r = DecodeHxAlpha2(b, n);
        }
    } else if (proto == P_HX_KING) {
        // Both reference projects fetch input report 0x06 before each write (may fail: ignored).
        BYTE req[62] = { 0x06, 0x00, 0x02, 0x00, 0x9A, 0x00, 0x00, 0x68, 0x4A, 0x8E, 0x0A, 0x00, 0x00, 0x00, 0xBB, 0x02 };
        auto is = [](BYTE cmd) { return Want{ 8, { 0, 2, 3, -1 }, { 0x0B, 0xBB, cmd } }; };
        BYTE in[128] = { 0x06 };
        HidD_GetInputReport(d.h, in, d.inLen && d.inLen <= sizeof(in) ? d.inLen : 64);
        n = HidAsk(d, req, sizeof(req), b, is(0x02));
        if (n > 0) {
            in[0] = 0x06;
            HidD_GetInputReport(d.h, in, d.inLen && d.inLen <= sizeof(in) ? d.inLen : 64);
            req[15] = 0x03;
            m = HidAsk(d, req, sizeof(req), c, is(0x03));
        } else m = -1;
        r = DecodeHxKing(b, n, c, m);
    } else if (proto == P_HX_FLIGHT) {
        // The headset also pushes power (0x64) and mute (0x65) reports: only 21 FF 05 is taken.
        BYTE req[20] = { 0x21, 0xFF, 0x05 };
        n = HidAsk(d, req, sizeof(req), b, Want{ 5, { 0, 1, 2, -1 }, { 0x21, 0xFF, 0x05 } });
        r = DecodeHxFlight(b, n);
    }
    HidClose(d);
    return r;
}

// --- Corsair VOID / HS (legacy wireless). Facts from HeadsetControl. ---
static Reading ReadCorsair(const wchar_t* path) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE req[2] = { 0xC9, 0x64 }, b[128];
    int n = HidAsk(d, req, 2, b, Want{ 5, { 0, -1, -1, -1 }, { 0x64 } });
    r = DecodeCorsair(b, n);
    HidClose(d);
    return r;
}

// --- Asus ROG / TUF mice. Facts from G-Helper and peripheral-battery-tray. ---
enum { ROG_OMNI = 0x80 };
static Reading ReadRog(const wchar_t* path, int arg) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    bool omni = (arg & ROG_OMNI) != 0;
    BYTE req[3] = { (BYTE)(omni ? 0x03 : 0x00), 0x12, 0x07 }, b[128];
    int n = omni ? HidAsk(d, req, 3, b, Want{ 11, { 0, 1, 2, -1 }, { 0x03, 0x12, 0x07 } })
                 : HidAsk(d, req, 3, b, Want{ 10, { 0, 1, -1, -1 }, { 0x12, 0x07 } });
    r = DecodeRog(b, n, arg & 0x7F);
    HidClose(d);
    return r;
}

// --- Razer mice and keyboards: 90-byte feature report (report ID 0). Facts from openrazer. ---
// [0] status, [1] transaction ID, [2..3] remaining packets, [4] protocol, [5] data size,
// [6] command class, [7] command ID, [8..87] arguments, [88] XOR of [2..87].
// 0x07 0x80: battery, arguments[1] = 0..255. 0x07 0x84: charging, arguments[1] = 1.
struct RazerModel { WORD pid; BYTE tid; BYTE mi; WORD waitMs; const wchar_t* name; };
static const RazerModel kRazer[] = {
    { 0x005A, 0x3F, 0,   1, L"Razer Lancehead Wireless" },
    { 0x0072, 0x3F, 0,  31, L"Razer Mamba Wireless" },
    { 0x007D, 0x3F, 0,  60, L"Razer DeathAdder V2 Pro" },
    { 0x0090, 0x1F, 0,  31, L"Razer Naga Pro" },
    { 0x0088, 0x1F, 0,  31, L"Razer Basilisk Ultimate" },
    { 0x006F, 0x1F, 0,  31, L"Razer Lancehead Wireless" },
    { 0x0062, 0x1F, 0, 400, L"Razer Atheris" },
    { 0x0094, 0x1F, 0, 400, L"Razer Orochi V2" },
    { 0x00E0, 0x1F, 0, 400, L"Razer Orochi V2" },
    { 0x0077, 0x1F, 0,  31, L"Razer Pro Click" },
    { 0x009C, 0x1F, 0,  31, L"Razer DeathAdder V2 X HyperSpeed" },
    { 0x00A6, 0x1F, 0,  31, L"Razer Viper V2 Pro" },
    { 0x009F, 0x1F, 0,  60, L"Razer Viper Mini SE" },
    { 0x00DB, 0x1F, 0,  31, L"Razer Cobra HyperSpeed" },
    { 0x00B0, 0x1F, 0,  31, L"Razer Cobra Pro" },
    { 0x00B7, 0x1F, 0,  31, L"Razer DeathAdder V3 Pro" },
    { 0x00C3, 0x1F, 0,  31, L"Razer DeathAdder V3 Pro" },
    { 0x00C5, 0x1F, 0,  31, L"Razer DeathAdder V3 HyperSpeed" },
    { 0x00B3, 0x1F, 0,  60, L"Razer HyperPolling Dongle" },
    { 0x00AB, 0x1F, 0,  31, L"Razer Basilisk V3 Pro" },
    { 0x00CD, 0x1F, 0,  31, L"Razer Basilisk V3 Pro 35K" },
    { 0x00D7, 0x1F, 0,  31, L"Razer Basilisk V3 Pro 35K" },
    { 0x009A, 0x1F, 0,  31, L"Razer Pro Click Mini" },
    { 0x00A8, 0x1F, 0,  31, L"Razer Naga V2 Pro" },
    { 0x00B4, 0x1F, 0,  31, L"Razer Naga V2 HyperSpeed" },
    { 0x00B8, 0x1F, 0,  60, L"Razer Viper V3 HyperSpeed" },
    { 0x00B9, 0x1F, 0,  31, L"Razer Basilisk V3 X HyperSpeed" },
    { 0x00D4, 0x1F, 0,  31, L"Razer Basilisk Mobile" },
    { 0x00BF, 0x1F, 0,  31, L"Razer DeathAdder V4 Pro" },
    { 0x00E6, 0x1F, 3,  60, L"Razer Viper V4 Pro" },
    { 0x00C1, 0x1F, 0,  60, L"Razer Viper V3 Pro" },
    { 0x00DF, 0x1F, 0,  60, L"Razer Viper V3 Pro SE" },
    { 0x00C8, 0x1F, 0,  31, L"Razer Pro Click V2 Vertical" },
    { 0x00D1, 0x1F, 0,  31, L"Razer Pro Click V2" },
    { 0x0025, 0xFF, 0,   1, L"Razer Mamba" },
    { 0x0045, 0xFF, 0,   1, L"Razer Mamba" },
    { 0x007B, 0xFF, 0,  60, L"Razer Viper Ultimate" },
    { 0x0083, 0xFF, 0,  31, L"Razer Basilisk X HyperSpeed" },
    // Keyboards (0x02xx).
    { 0x025C, 0x9F, 2,   5, L"Razer BlackWidow V3 Pro" },
    { 0x0271, 0x9F, 3,   5, L"Razer BlackWidow V3 Mini HyperSpeed" },
    { 0x0290, 0x9F, 2,   5, L"Razer DeathStalker V2 Pro" },
    { 0x0296, 0x9F, 2,   5, L"Razer DeathStalker V2 Pro TKL" },
    { 0x02BA, 0x9F, 3,   5, L"Razer BlackWidow V4 Mini HyperSpeed" },
    { 0x02D2, 0x9F, 2,   5, L"Razer BlackWidow V4 Low Profile TKL" },
    { 0x02D5, 0x9F, 2,   5, L"Razer BlackWidow V4 TKL" },
};

// Mice on AA batteries: no charging state (openrazer answers 0 without asking).
static const WORD kRazerNoCharge[] = { 0x0062, 0x0094, 0x00E0, 0x009C, 0x00B4, 0x00B8, 0x00B9, 0x00D4, 0x0083 };

static const RazerModel* FindRazer(WORD pid) {
    for (const RazerModel& m : kRazer)
        if (m.pid == pid) return &m;
    return nullptr;
}

// Returns the answer's arguments[1], or -1 (mouse off / asleep, or no answer).
static int RazerGet(HANDLE h, const RazerModel& m, BYTE cmd) {
    BYTE q[91] = {}, a[91];
    BYTE* r = q + 1;  // q[0] = report ID 0
    r[1] = m.tid;
    r[5] = 0x02;
    r[6] = 0x07;
    r[7] = cmd;
    for (int i = 2; i < 88; ++i) r[88] ^= r[i];
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (!HidD_SetFeature(h, q, sizeof(q))) return -1;
        Sleep(m.waitMs);
        ZeroMemory(a, sizeof(a));
        if (!HidD_GetFeature(h, a, sizeof(a))) return -1;
        int arg1 = -1;
        int st = RazerAnswer(a + 1, cmd, &arg1);
        if (st == RZ_OK) return arg1;
        if (st == RZ_FAIL) return -1;
        Sleep(10);  // busy or mismatched answer: try again
    }
    return -1;
}

static Reading ReadRazer(const wchar_t* path, WORD pid) {
    Reading r = NoReading();
    const RazerModel* m = FindRazer(pid);
    Hid d;
    if (!m || !HidOpen(d, path)) return r;
    int lvl = RazerGet(d.h, *m, 0x80);
    if (lvl >= 0) {
        bool aa = false;
        for (WORD p : kRazerNoCharge) aa |= p == pid;
        r = Value(RazerPct(lvl), !aa && RazerGet(d.h, *m, 0x84) == 1);
    }
    HidClose(d);
    return r;
}

// --- PlayStation controllers: battery from the input report (Linux hid-playstation.c). ---
// Nothing is sent to the controller. USB: report 0x01. Bluetooth: full report 0x31
// (DualSense) / 0x11 (DualShock 4). Over Bluetooth the controller only sends those once
// something has read its calibration feature report (Steam, DS4Windows...): until then it
// sends a short 0x01 report without battery. Reading that feature report ourselves would
// switch the controller and break games reading the short report (DirectInput), so it is
// opt-in: DWORD "PlayStationBluetooth" = 1 in HKCU\Software\Sakvolt.
// DualSense status byte: low nibble = level 0..10 (x10 + 5 %), high nibble 0 discharging,
// 1 charging, 2 full. DualShock 4: low nibble = level, bit 4 = cable plugged (11 = full).
static Reading ReadPlayStation(const wchar_t* path, bool ds5, WORD pid) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    bool usb = ContainsI(path, L"vid_054c");
    BYTE want = usb ? 0x01 : ds5 ? 0x31 : 0x11;
    BYTE rx[600];  // the DualShock 4 declares large Bluetooth reports (ReadFile needs the full size)
    bool got = false;
    for (int pass = 0; pass < 2 && !got; ++pass) {
        got = HidReadMatch(d, rx, sizeof(rx), 300, [want](const BYTE* b, DWORD n) { return n >= 64 && b[0] == want; });
        if (got || usb || pass || !RegGetDword(L"PlayStationBluetooth", 0) || !d.featLen || d.featLen > sizeof(rx)) break;
        ZeroMemory(rx, sizeof(rx));
        rx[0] = 0x05;  // calibration feature report: the controller then sends its full report
        HidD_GetFeature(d.h, rx, d.featLen);
    }
    if (got) r = ds5 ? DecodeDualSense(rx, sizeof(rx), usb) : DecodeDualShock4(rx, sizeof(rx), usb, pid == 0x0BA0);
    HidClose(d);
    return r;
}

// --- Logitech HID++ 2.0: mice and keyboards (Lightspeed / Unifying / Bolt receivers) ---
// Long request [0x11, device, feature index, function << 4 | software ID, params...] on the
// receiver's FF00:0002 collection. Answers come back there; HID++ 1.0 errors (device absent
// or asleep) come back as short 0x10 reports on the FF00:0001 collection, read in parallel.
// Feature indexes come from the Root feature (index 0, function 0 = getFeature(ID)).
// Battery: 0x1004 Unified Battery (fn 1), 0x1000 Battery Status (fn 0), 0x1001 Battery
// Voltage (fn 0). Name and type: 0x0005 Device Name. All read-only (Solaar, Linux hid-logitech-hidpp).
enum { HPP_1000, HPP_1001, HPP_1004 };
enum { HPP_OK, HPP_ERR10, HPP_ERR20, HPP_NOREPLY };
static const BYTE kHppSw = 0x0B;  // our software ID, echoed in the answer

struct HppRx {           // one receiver (or a device plugged by cable)
    wchar_t lng[200];    // FF00:0002 collection (long reports)
    wchar_t sht[200];    // FF00:0001 collection (short reports), may be empty
    DEVINST parent;
    WORD    pid;
    BYTE    skip;        // slots without a battery device (bit = slot, bit 0 = direct device)
};
enum { MAX_HPP = 4 };
static HppRx g_hpp[MAX_HPP];  // worker thread only
static int g_hppCount;

struct Hpp { Hid lg, sh; bool hasSh; };

static bool HppOpen(Hpp& p, const HppRx& x) {
    if (!HidOpen(p.lg, x.lng)) return false;
    p.hasSh = x.sht[0] && HidOpen(p.sh, x.sht);
    return true;
}

static void HppClose(Hpp& p) {
    HidClose(p.lg);
    if (p.hasSh) HidClose(p.sh);
}

// One HID++ call. out = the 16 parameter bytes of the answer, err = error code.
static int HppCall(Hpp& p, BYTE dev, BYTE feat, BYTE fn, BYTE p0, BYTE p1, BYTE* out, BYTE* err) {
    BYTE fs = (BYTE)((fn << 4) | kHppSw);
    BYTE req[20] = { 0x11, dev, feat, fs, p0, p1 };
    if (!HidWrite(p.lg, req, sizeof(req))) return HPP_NOREPLY;
    BYTE bl[64], bs[64];
    OVERLAPPED ol = {}, os = {};
    ol.hEvent = p.lg.ev;
    os.hEvent = p.hasSh ? p.sh.ev : nullptr;
    DWORD nl = Min<DWORD>(p.lg.inLen ? p.lg.inLen : 20, sizeof(bl));
    DWORD ns = p.hasSh ? Min<DWORD>(p.sh.inLen ? p.sh.inLen : 7, sizeof(bs)) : 0;
    bool pendL = false, pendS = false;
    int res = HPP_NOREPLY;
    DWORD end = GetTickCount() + 500;
    for (;;) {
        if (!pendL) {
            ResetEvent(p.lg.ev);
            if (!ReadFile(p.lg.h, bl, nl, nullptr, &ol) && GetLastError() != ERROR_IO_PENDING) break;
            pendL = true;
        }
        if (p.hasSh && !pendS) {
            ResetEvent(p.sh.ev);
            if (!ReadFile(p.sh.h, bs, ns, nullptr, &os) && GetLastError() != ERROR_IO_PENDING) break;
            pendS = true;
        }
        DWORD now = GetTickCount();
        if ((LONG)(end - now) <= 0) break;
        HANDLE evs[2] = { p.lg.ev, os.hEvent };
        DWORD w = WaitForMultipleObjects(p.hasSh ? 2 : 1, evs, FALSE, end - now);
        DWORD got = 0;
        if (w == WAIT_OBJECT_0) {
            pendL = false;
            if (!GetOverlappedResult(p.lg.h, &ol, &got, FALSE)) break;
            if (got >= 20 && bl[0] == 0x11 && bl[1] == dev) {
                if (bl[2] == feat && bl[3] == fs) { CopyMemory(out, bl + 4, 16); res = HPP_OK; }
                else if (bl[2] == 0xFF && bl[3] == feat && bl[4] == fs) { *err = bl[5]; res = HPP_ERR20; }
            }
        } else if (w == WAIT_OBJECT_0 + 1) {
            pendS = false;
            if (!GetOverlappedResult(p.sh.h, &os, &got, FALSE)) break;
            if (got >= 7 && bs[0] == 0x10 && bs[1] == dev && bs[2] == 0x8F && bs[3] == feat && bs[4] == fs) {
                *err = bs[5];
                res = HPP_ERR10;
            }
        } else {
            break;
        }
        if (res != HPP_NOREPLY) break;
    }
    DWORD g;
    if (pendL) { CancelIo(p.lg.h); GetOverlappedResult(p.lg.h, &ol, &g, TRUE); }
    if (pendS) { CancelIo(p.sh.h); GetOverlappedResult(p.sh.h, &os, &g, TRUE); }
    return res;
}

// Root.getFeature(id) -> index (0 = not supported).
static int HppFeature(Hpp& p, BYTE dev, WORD id, BYTE* idx, BYTE* err) {
    BYTE o[16];
    int rc = HppCall(p, dev, 0x00, 0, (BYTE)(id >> 8), (BYTE)id, o, err);
    *idx = rc == HPP_OK ? o[0] : 0;
    return rc;
}

static Reading ReadHpp(const Dev& d) {
    Reading r = NoReading();
    const HppRx* x = nullptr;
    for (int i = 0; i < g_hppCount; ++i)
        if (!lstrcmpW(g_hpp[i].lng, d.path)) x = &g_hpp[i];
    Hpp p;
    if (!x || !HppOpen(p, *x)) return r;
    BYTE o[16], err;
    BYTE fn = d.ftype == HPP_1004 ? 1 : 0;  // 0x1004 getStatus, 0x1000 / 0x1001 function 0
    if (HppCall(p, d.slot, d.feat, fn, 0, 0, o, &err) == HPP_OK)
        r = d.ftype == HPP_1004 ? DecodeHpp1004(o) : d.ftype == HPP_1000 ? DecodeHpp1000(o) : DecodeHpp1001(o);
    HppClose(p);
    return r;
}

// --- Bluetooth LE: GATT Battery Service (0x180F), Battery Level characteristic (0x2A19) ---
// Win32 API from BluetoothApis.dll, loaded on demand (minimal declarations, missing
// from the MinGW headers).

struct BTH_LE_UUID { BOOLEAN IsShortUuid; union { USHORT ShortUuid; GUID LongUuid; } Value; };
struct BTH_LE_GATT_SERVICE { BTH_LE_UUID ServiceUuid; USHORT AttributeHandle; };
struct BTH_LE_GATT_CHARACTERISTIC {
    USHORT ServiceHandle; BTH_LE_UUID CharacteristicUuid; USHORT AttributeHandle; USHORT CharacteristicValueHandle;
    BOOLEAN IsBroadcastable, IsReadable, IsWritable, IsWritableWithoutResponse, IsSignedWritable, IsNotifiable,
            IsIndicatable, HasExtendedProperties;
};
struct BTH_LE_GATT_CHARACTERISTIC_VALUE { ULONG DataSize; UCHAR Data[1]; };

typedef HRESULT (WINAPI* PFN_GetServices)(HANDLE, USHORT, BTH_LE_GATT_SERVICE*, USHORT*, ULONG);
typedef HRESULT (WINAPI* PFN_GetChars)(HANDLE, BTH_LE_GATT_SERVICE*, USHORT, BTH_LE_GATT_CHARACTERISTIC*, USHORT*, ULONG);
typedef HRESULT (WINAPI* PFN_GetValue)(HANDLE, BTH_LE_GATT_CHARACTERISTIC*, ULONG, BTH_LE_GATT_CHARACTERISTIC_VALUE*, USHORT*, ULONG);

static PFN_GetServices pGetServices;
static PFN_GetChars pGetChars;
static PFN_GetValue pGetValue;

static const GUID kBatteryServiceGuid = { 0x0000180F, 0x0000, 0x1000, { 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB } };
enum { GATT_FORCE_READ_FROM_DEVICE = 0x4 };

static bool LoadBleApi() {
    if (pGetValue) return true;
    HMODULE m = LoadLibraryExW(L"BluetoothApis.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return false;
    pGetServices = (PFN_GetServices)GetProcAddress(m, "BluetoothGATTGetServices");
    pGetChars = (PFN_GetChars)GetProcAddress(m, "BluetoothGATTGetCharacteristics");
    pGetValue = (PFN_GetValue)GetProcAddress(m, "BluetoothGATTGetCharacteristicValue");
    return pGetServices && pGetChars && pGetValue;
}

static Reading ReadGatt(const wchar_t* path) {
    Reading r = NoReading();
    if (!LoadBleApi()) return r;
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return r;
    BTH_LE_GATT_SERVICE svc[4];
    BTH_LE_GATT_CHARACTERISTIC ch[8];
    USHORT ns = 0, count = 0;
    if (SUCCEEDED(pGetServices(h, 4, svc, &ns, 0)) && ns > 0 &&
        SUCCEEDED(pGetChars(h, &svc[0], 8, ch, &count, 0))) {
        for (USHORT i = 0; i < count; ++i) {
            if (!ch[i].CharacteristicUuid.IsShortUuid || ch[i].CharacteristicUuid.Value.ShortUuid != 0x2A19) continue;
            union { BTH_LE_GATT_CHARACTERISTIC_VALUE v; BYTE raw[16]; } val = {};
            USHORT need = 0;
            if (SUCCEEDED(pGetValue(h, &ch[i], sizeof(val), &val.v, &need, GATT_FORCE_READ_FROM_DEVICE)) &&
                val.v.DataSize >= 1 && val.v.Data[0] <= 100) {
                r.pct = val.v.Data[0];
                r.ok = true;
            }
            break;
        }
    }
    CloseHandle(h);
    return r;
}

// --- Bluetooth (classic and LE): battery known to Windows (device PnP property) ---
// It is the value shown in Settings > Bluetooth. Read from the PnP cache: no radio I/O.
// BLE Xbox controllers go through here: the HID driver keeps the GATT 0x180F service to itself.
static const DEVPROPKEY kBtBatteryKey = { { 0x104EA319, 0x6EE2, 0x4701, { 0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5 } }, 2 };
// "Connected" boolean set by the Bluetooth stack on the BTHENUM / BTHLE\DEV_xxx node.
static const DEVPROPKEY kBtConnectedKey = { { 0x83DA6326, 0x97A6, 0x4088, { 0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29 } }, 15 };

// pct = last value known to Windows; ok = device connected (otherwise asleep, value greyed out).
static Reading ReadPnp(const wchar_t* instanceId) {
    Reading r = NoReading();
    DEVINST di;
    if (CM_Locate_DevNodeW(&di, (DEVINSTID_W)instanceId, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return r;
    DEVPROPTYPE t;
    BYTE v = 0;
    ULONG sz = sizeof(v);
    if (CM_Get_DevNode_PropertyW(di, &kBtBatteryKey, &t, &v, &sz, 0) != CR_SUCCESS || t != DEVPROP_TYPE_BYTE || v > 100)
        return r;
    r.pct = v;
    DEVPROP_BOOLEAN c = DEVPROP_TRUE;  // property missing: treat the device as connected
    sz = sizeof(c);
    CM_Get_DevNode_PropertyW(di, &kBtConnectedKey, &t, (PBYTE)&c, &sz, 0);
    r.ok = c != DEVPROP_FALSE;
    return r;
}

// --- XInput (fallback): coarse level empty / low / medium / full ---
typedef DWORD (WINAPI* PFN_XBatt)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);
static PFN_XBatt pXBatt;

static Reading ReadXInput(int index) {
    Reading r = NoReading();
    if (!pXBatt) {
        HMODULE m = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) pXBatt = (PFN_XBatt)GetProcAddress(m, "XInputGetBatteryInformation");
        if (!pXBatt) return r;
    }
    XINPUT_BATTERY_INFORMATION bi;
    if (pXBatt(index, BATTERY_DEVTYPE_GAMEPAD, &bi) != ERROR_SUCCESS) return r;
    if (bi.BatteryType == BATTERY_TYPE_DISCONNECTED || bi.BatteryType == BATTERY_TYPE_WIRED ||
        bi.BatteryType == BATTERY_TYPE_UNKNOWN) return r;
    static const int lv[] = { 5, 35, 70, 100 };
    r.pct = lv[bi.BatteryLevel & 3];
    r.ok = true;
    r.approx = true;
    return r;
}

// ---------------------------------------------------------------------------------------
// Device discovery (worker thread only, writes under g_lock)
// ---------------------------------------------------------------------------------------

static Dev* FindOrAdd(const wchar_t* key) {
    for (int i = 0; i < g_devCount; ++i)
        if (!lstrcmpW(g_dev[i].key, key)) return &g_dev[i];
    if (g_devCount >= MAX_DEV) return nullptr;
    Dev* d = &g_dev[g_devCount++];
    ZeroMemory(d, sizeof(*d));
    Copy(d->key, key, 64);
    d->pct = -1;
    return d;
}

static void AddDev(const wchar_t* key, const wchar_t* name, const wchar_t* path, int kind, int src,
                   int ent = 0, WORD pid = 0, BYTE slot = 0, BYTE feat = 0, BYTE ftype = 0) {
    EnterCriticalSection(&g_lock);
    if (Dev* d = FindOrAdd(key)) {
        Copy(d->name, name, 64);
        Copy(d->path, path, 260);
        d->kind = kind;
        d->src = src;
        d->seen = true;
        d->nextTry = 0;
        d->ent = (BYTE)ent;
        d->pid = pid;
        d->slot = slot;
        d->feat = feat;
        d->ftype = ftype;
    }
    LeaveCriticalSection(&g_lock);
}

static bool HasKind(int kind) {
    for (int i = 0; i < g_devCount; ++i)
        if (g_dev[i].kind == kind && g_dev[i].src != S_XINPUT) return true;
    return false;
}

static bool KeySeen(const wchar_t* key) {
    for (int k = 0; k < g_devCount; ++k)
        if (g_dev[k].seen && !lstrcmpW(g_dev[k].key, key)) return true;
    return false;
}

// --- Table of HID devices: one line per model family, read in order (first match wins) ---
enum { PAGE_VENDOR = 0, PAGE_ANY = 0xFFFF };  // PAGE_VENDOR: any vendor page (>= 0xFF00)
enum { F_OUT_EXACT = 1, F_USB = 2, F_FEAT91 = 4, F_FEAT65 = 8, F_COL03 = 16, F_NAME = 32 };
// F_COL03: 3rd collection of its interface. F_NAME: shown under the name the device gives itself.

struct HidModel {
    WORD vid;
    const WORD* pids;      // 0-terminated; nullptr = any product not listed elsewhere
    WORD page, usage;      // top-level collection; usage 0 = any
    signed char mi;        // USB interface, -1 = any
    BYTE out;              // output report length: minimum, or exact with F_OUT_EXACT
    BYTE flags;
    BYTE proto, arg, kind;
    const wchar_t* name;
};

static const WORD kPidGPro[]    = { 0x0AA7, 0 };
static const WORD kPidGProX[]   = { 0x0AAA, 0x0ABA, 0 };
static const WORD kPidGProX2[]  = { 0x0AFB, 0x0AFC, 0 };
static const WORD kPidG533[]    = { 0x0A66, 0 };
static const WORD kPidG535[]    = { 0x0AC4, 0 };
static const WORD kPidG633[]    = { 0x0A5C, 0x0A89, 0 };          // G633, G635
static const WORD kPidG733[]    = { 0x0AB5, 0x0AFE, 0x0B1F, 0 };
static const WORD kPidG933[]    = { 0x0A5B, 0x0A87, 0 };          // G933, G935
static const WORD kPidScy1[]    = { 0xF5F7, 0xF5F6, 0 };
static const WORD kPidScy2[]    = { 0x000E, 0x000B, 0x000C, 0 };
static const WORD kPidArctis1[] = { 0x12B3, 0x12B6, 0 };
static const WORD kPidArctis7X[] = { 0x12D7, 0 };
static const WORD kPidArctis7P[] = { 0x12D5, 0 };
static const WORD kPidArctis7[] = { 0x1260, 0x12AD, 0 };
static const WORD kPidArctis9[] = { 0x12C2, 0x12C4, 0 };
static const WORD kPidArcProW[] = { 0x1290, 0 };
static const WORD kPidArctis7p[] = { 0x220E, 0x2212, 0x2216, 0x2236, 0 };  // Arctis 7+
static const WORD kPidNova7s[]  = { 0x2202, 0x2206, 0x220A, 0x223A, 0x227A, 0x22A4, 0 };  // 0..4 steps
static const WORD kPidNova7p[]  = { 0x22A1, 0x227E, 0x2258, 0x229E, 0x22AD, 0x22A9, 0x22A5, 0x22A7, 0x2298, 0 };  // %
// Nova 5X (0x2253) left out: the Linux driver reads its battery at [2], HeadsetControl and
// Linux-Arctis-Manager at [3]. One of the two would show a false %.
static const WORD kPidNova5[]   = { 0x2232, 0 };
static const WORD kPidNova3P[]  = { 0x2269, 0x226D, 0 };
static const WORD kPidNovaPro[] = { 0x12E0, 0x12E5, 0 };
static const WORD kPidNovaOmni[] = { 0x2290, 0 };
static const WORD kPidGameBuds[] = { 0x230A, 0x2317, 0 };          // GameBuds, GameBuds X
static const WORD kPidCloud2[]  = { 0x0696, 0x018B, 0x0D93, 0 };  // 0D93: DTS (HyperHeadset)
static const WORD kPidCloud2K[] = { 0x1718, 0 };                  // Kingston VID 0951
static const WORD kPidFlightK[] = { 0x16C4, 0x1723, 0 };          // Kingston VID 0951
static const WORD kPidFlightH[] = { 0x0E90, 0x1749, 0 };          // HP VID 03F0 (HyperHeadset)
static const WORD kPidAlpha[]   = { 0x098D, 0 };
static const WORD kPidAlpha2[]  = { 0x08BE, 0 };
static const WORD kPidCorsair[] = { 0x1B1C, 0x1B27, 0x0A14, 0x0A16, 0x0A17, 0x0A1D, 0x0A1A, 0x1B2A, 0x1B23,
                                    0x1B29, 0x0A55, 0x0A51, 0x0A52, 0x0A38, 0x0A4F, 0x0A2B, 0x0A75, 0x0A56, 0 };
// Mice below: 2.4 GHz dongles only, the same mouse on its cable would show up twice.
static const WORD kPidAerox[]   = { 0x1838, 0x1878, 0x1852, 0x185C, 0x1860, 0x1858, 0x1874, 0x1840, 0x1848, 0 };
static const WORD kPidRival3W[] = { 0x1830, 0x1872, 0 };
static const WORD kPidRival650[] = { 0x1726, 0 };
static const WORD kPidRog0[]    = { 0x1A1A, 0x1A72, 0x1B0C, 0x197F, 0x1A94, 0x1A68, 0x1979, 0x19F4, 0x1A8D, 0x1AF5, 0x1C57, 0 };
static const WORD kPidRog0s[]   = { 0x18E5, 0x1960, 0x1A59, 0x1908, 0x1949, 0 };
static const WORD kPidRog1s[]   = { 0x18B4, 0 };                  // Strix Carry
static const WORD kPidRog2[]    = { 0x1A24, 0 };                  // MD200
static const WORD kPidRog2s[]   = { 0x18A0, 0 };                  // Gladius II Wireless
static const WORD kPidRog3[]    = { 0x1CD3, 0 };                  // MD301
static const WORD kPidRogOmni[] = { 0x1ACE, 0x1AD0, 0 };          // OMNI receiver
static const WORD kPidGlorious[] = { 0x2022, 0x2027, 0x2034, 0 }; // Model O, Model O PRO, Model D 2 PRO
static const WORD kPidProX2Ls[] = { 0x0AF7, 0 };
static const WORD kPidDualSense[] = { 0x0CE6, 0 };
static const WORD kPidDsEdge[]  = { 0x0DF2, 0 };
static const WORD kPidDs4[]     = { 0x05C4, 0x09CC, 0x0BA0, 0 };

static const HidModel kHidTable[] = {
    // Logitech headsets (Lightspeed dongle), HID++ voltage.
    { 0x046D, kPidGPro,    0xFF43, 0x0202, -1, 0, 0, P_LOGI, LH_PRO,  K_HEADSET, L"Logitech G PRO" },
    { 0x046D, kPidGProX,   0xFF43, 0x0202, -1, 0, 0, P_LOGI, LH_PRO,  K_HEADSET, L"Logitech G PRO X Wireless" },
    { 0x046D, kPidGProX2,  0xFF43, 0x0202, -1, 0, 0, P_LOGI, LH_PRO,  K_HEADSET, L"Logitech G PRO X 2" },
    { 0x046D, kPidG533,    0xFF43, 0x0202,  3, 0, 0, P_LOGI, LH_G533, K_HEADSET, L"Logitech G533" },
    { 0x046D, kPidG535,    0x000C, 0x0001,  3, 0, 0, P_LOGI, LH_G535, K_HEADSET, L"Logitech G535" },
    { 0x046D, kPidG633,    0xFF43, 0x0202, -1, 0, 0, P_LOGI, LH_G633, K_HEADSET, L"Logitech G633 / G635" },
    { 0x046D, kPidG733,    0xFF43, 0x0202, -1, 0, 0, P_LOGI, LH_G633, K_HEADSET, L"Logitech G733" },
    { 0x046D, kPidG933,    0xFF43, 0x0202, -1, 0, 0, P_LOGI, LH_G633, K_HEADSET, L"Logitech G933 / G935" },
    { 0x046D, kPidProX2Ls, 0xFFA0, 0x0001, -1, 64, 0, P_PROX2, 0, K_HEADSET, L"Logitech G PRO X 2 LIGHTSPEED" },
    // Logitech mice and keyboards: HID++ 2.0 through any other Logitech USB device.
    { 0x046D, nullptr,     0xFF00, 0x0002, -1, 0, F_USB, P_HPP, 0, K_MOUSE, L"Logitech" },
    // Scyrox mice (8K dongle).
    { 0x3554, kPidScy1,    0xFF02, 0x0002, -1, 17, F_OUT_EXACT, P_COMPX, 1, K_MOUSE, L"Scyrox" },
    { 0x395A, kPidScy2,    0xFF00, 0,      -1, 64, F_OUT_EXACT, P_SCY2, 0, K_MOUSE, L"Scyrox" },
    // Same platform, other brands (3554: VGN, VXE, Lamzu... 373B: ATK, VXE).
    { 0x3554, nullptr,     0xFF02, 0x0002, -1, 17, F_OUT_EXACT | F_USB | F_NAME, P_COMPX, 0, K_MOUSE, nullptr },
    { 0x373B, nullptr,     0xFF02, 0x0002, -1, 17, F_OUT_EXACT | F_USB | F_NAME, P_COMPX, 0, K_MOUSE, L"ATK" },
    { 0x3710, nullptr,     0xFF02, 0x0002, -1, 17, F_OUT_EXACT | F_USB | F_NAME, P_COMPX, 0, K_MOUSE, L"Pulsar" },
    { 0x373E, nullptr,     0xFF02, 0x0002, -1, 17, F_OUT_EXACT | F_USB | F_NAME, P_COMPX, 0, K_MOUSE, L"Lamzu" },
    { 0x37B0, nullptr,     0xFF02, 0x0002, -1, 17, F_OUT_EXACT | F_USB | F_NAME, P_COMPX, 0, K_MOUSE, L"Lamzu" },
    // 65-byte feature report on interface 2.
    { 0x373E, nullptr,     0xFFFF, 0,       2, 0, F_USB | F_FEAT65 | F_NAME, P_AURORA, 0, K_MOUSE, L"Lamzu" },
    { 0x37B0, nullptr,     0xFFFF, 0,       2, 0, F_USB | F_FEAT65 | F_NAME, P_AURORA, 0, K_MOUSE, L"Lamzu" },
    { 0x36A7, nullptr,     0xFFFF, 0,      -1, 0, F_USB | F_FEAT65 | F_NAME, P_AURORA, 0, K_MOUSE, L"WLMouse" },
    { 0x258A, kPidGlorious, 0xFFFF, 0,      2, 0, F_USB | F_FEAT65 | F_NAME, P_AURORA, 0, K_MOUSE, L"Glorious" },
    // Asus ROG / TUF mice.
    { 0x0B05, kPidRog0,    PAGE_VENDOR, 0,  0, 65, F_NAME, P_ROG, ROG_PCT, K_MOUSE, L"Asus ROG" },
    { 0x0B05, kPidRog0s,   PAGE_VENDOR, 0,  0, 65, F_NAME, P_ROG, ROG_STEP, K_MOUSE, L"Asus ROG" },
    { 0x0B05, kPidRog1s,   PAGE_VENDOR, 0,  1, 65, F_NAME, P_ROG, ROG_CARRY, K_MOUSE, L"Asus ROG Strix Carry" },
    { 0x0B05, kPidRog2,    PAGE_VENDOR, 0,  2, 65, F_NAME, P_ROG, ROG_PCT, K_MOUSE, L"Asus" },
    { 0x0B05, kPidRog2s,   PAGE_VENDOR, 0,  2, 65, F_NAME, P_ROG, ROG_STEP, K_MOUSE, L"Asus ROG Gladius II" },
    { 0x0B05, kPidRog3,    PAGE_VENDOR, 0,  3, 65, F_NAME, P_ROG, ROG_PCT, K_MOUSE, L"Asus" },
    { 0x0B05, kPidRogOmni, PAGE_VENDOR, 0,  2, 64, F_COL03, P_ROG, ROG_PCT | ROG_OMNI, K_MOUSE, L"Asus ROG" },
    // SteelSeries.
    { 0x1038, kPidAerox,   PAGE_VENDOR, 0,  3, 2, F_NAME, P_SS_MOUSE, 0, K_MOUSE, L"SteelSeries Aerox / Prime" },
    { 0x1038, kPidRival3W, PAGE_VENDOR, 0,  3, 3, F_NAME, P_SS_MOUSE, 1, K_MOUSE, L"SteelSeries Rival 3 Wireless" },
    { 0x1038, kPidRival650, PAGE_VENDOR, 0, 0, 3, F_NAME, P_SS_MOUSE, 1, K_MOUSE, L"SteelSeries Rival 650" },
    { 0x1038, kPidArctis1, 0xFF43, 0x0202, -1, 0, 0, P_SS_LEGACY, 0, K_HEADSET, L"SteelSeries Arctis 1 Wireless" },
    { 0x1038, kPidArctis7X, 0xFF43, 0x0202, -1, 0, 0, P_SS_LEGACY, 0, K_HEADSET, L"SteelSeries Arctis 7X" },
    { 0x1038, kPidArctis7P, 0xFF43, 0x0202, -1, 0, 0, P_SS_LEGACY, 0, K_HEADSET, L"SteelSeries Arctis 7P" },
    { 0x1038, kPidArctis7, 0xFF43, 0x0202, -1, 0, 0, P_SS_LEGACY, 1, K_HEADSET, L"SteelSeries Arctis 7" },
    { 0x1038, kPidArctis9, PAGE_VENDOR, 0,  0, 2, 0, P_SS_A9, 0, K_HEADSET, L"SteelSeries Arctis 9" },
    { 0x1038, kPidArcProW, PAGE_VENDOR, 0,  0, 2, 0, P_SS_PROWL, 0, K_HEADSET, L"SteelSeries Arctis Pro Wireless" },
    { 0x1038, kPidArctis7p, 0xFFC0, 0x0001, -1, 0, 0, P_SS_NOVA, NV_7PLUS, K_HEADSET, L"SteelSeries Arctis 7+" },
    { 0x1038, kPidNova7s,  0xFFC0, 0x0001, -1, 0, 0, P_SS_NOVA, NV_7_STEPS, K_HEADSET, L"SteelSeries Arctis Nova 7" },
    { 0x1038, kPidNova7p,  0xFFC0, 0x0001, -1, 0, 0, P_SS_NOVA, NV_7_PCT, K_HEADSET, L"SteelSeries Arctis Nova 7" },
    { 0x1038, kPidNova5,   0xFFC0, 0x0001, -1, 0, 0, P_SS_NOVA, NV_5, K_HEADSET, L"SteelSeries Arctis Nova 5" },
    { 0x1038, kPidNova3P,  0xFFC0, 0x0001, -1, 0, 0, P_SS_NOVA, NV_5, K_HEADSET, L"SteelSeries Arctis Nova 3 Wireless" },
    { 0x1038, kPidNovaPro, PAGE_VENDOR, 0,  4, 2, 0, P_SS_NOVAPRO, 0, K_HEADSET, L"SteelSeries Arctis Nova Pro Wireless" },
    { 0x1038, kPidNovaOmni, 0xFFC0, 0x0001, -1, 0, 0, P_SS_OMNI, 0, K_HEADSET, L"SteelSeries Arctis Nova Pro Omni" },
    { 0x1038, kPidGameBuds, 0xFFC0, 0x0001, -1, 0, 0, P_SS_BUDS, 0, K_HEADSET, L"SteelSeries Arctis GameBuds" },
    // HyperX.
    { 0x03F0, kPidCloud2,  0xFF90, 0x0303, -1, 0, 0, P_HX_CLOUD2, 0, K_HEADSET, L"HyperX Cloud II Wireless" },
    { 0x03F0, kPidAlpha,   PAGE_VENDOR, 0, -1, 31, 0, P_HX_ALPHA, 0, K_HEADSET, L"HyperX Cloud Alpha Wireless" },
    { 0x03F0, kPidAlpha2,  0xFF13, 0xFF00, -1, 0, 0, P_HX_ALPHA2, 0, K_HEADSET, L"HyperX Cloud Alpha 2 Wireless" },
    { 0x0951, kPidCloud2K, PAGE_VENDOR, 0, -1, 62, 0, P_HX_KING, 0, K_HEADSET, L"HyperX Cloud II Wireless" },
    // Cloud Flight status collection FF53:0303 (cloud-flight-tray, hyperx-battery, on Windows).
    { 0x0951, kPidFlightK, 0xFF53, 0x0303, -1, 0, 0, P_HX_FLIGHT, 0, K_HEADSET, L"HyperX Cloud Flight" },
    { 0x03F0, kPidFlightH, 0xFF53, 0x0303, -1, 0, 0, P_HX_FLIGHT, 0, K_HEADSET, L"HyperX Cloud Flight" },
    // Corsair VOID / HS.
    { 0x1B1C, kPidCorsair, 0xFFC5, 0x0001, -1, 0, 0, P_CORSAIR, 0, K_HEADSET, L"Corsair" },
    // Razer mice and keyboards: the model list is kRazer.
    { 0x1532, nullptr,     PAGE_ANY, 0,    -1, 0, F_USB | F_FEAT91, P_RAZER, 0, K_MOUSE, L"Razer" },
    // PlayStation controllers (USB and Bluetooth).
    { 0x054C, kPidDualSense, 0x0001, 0x0005, -1, 0, 0, P_PS, 1, K_GAMEPAD, L"DualSense" },
    { 0x054C, kPidDsEdge,  0x0001, 0x0005, -1, 0, 0, P_PS, 1, K_GAMEPAD, L"DualSense Edge" },
    { 0x054C, kPidDs4,     0x0001, 0x0005, -1, 0, 0, P_PS, 0, K_GAMEPAD, L"DualShock 4" },
};

static bool PidIn(const WORD* l, WORD pid) {
    for (; *l; ++l)
        if (*l == pid) return true;
    return false;
}

static bool VidKnown(WORD vid) {
    for (const HidModel& m : kHidTable)
        if (m.vid == vid) return true;
    return false;
}

// Vendor ID from an interface path, without opening anything.
// USB: ...vid_046d&pid_..., Bluetooth: ...vid&0002054c_pid&... (last 4 hex digits).
static WORD PathVid(const wchar_t* p, bool* usb) {
    for (; *p; ++p) {
        if ((p[0] | 32) != 'v' || (p[1] | 32) != 'i' || (p[2] | 32) != 'd' || (p[3] != '_' && p[3] != '&')) continue;
        DWORD v = 0;
        int n = 0;
        for (const wchar_t* q = p + 4;; ++q, ++n) {
            wchar_t c = *q | 32;
            int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (h < 0) break;
            v = (v << 4) | h;
        }
        if (n >= 4) { *usb = p[3] == '_'; return (WORD)v; }
    }
    return 0;
}

static int MatchModel(const HIDD_ATTRIBUTES& a, const HIDP_CAPS& c, const wchar_t* path, bool usb) {
    for (int i = 0; i < (int)(sizeof(kHidTable) / sizeof(kHidTable[0])); ++i) {
        const HidModel& m = kHidTable[i];
        if (m.vid != a.VendorID) continue;
        if (m.pids) {
            if (!PidIn(m.pids, a.ProductID)) continue;
        } else {
            bool listed = false;  // "any product": not one listed by another line
            for (const HidModel& o : kHidTable)
                if (o.vid == m.vid && o.pids && PidIn(o.pids, a.ProductID)) listed = true;
            if (listed) continue;
        }
        if ((m.flags & F_USB) && !usb) continue;
        if (m.page == PAGE_VENDOR ? c.UsagePage < 0xFF00 : m.page != PAGE_ANY && m.page != c.UsagePage) continue;
        if (m.usage && m.usage != c.Usage) continue;
        if (m.flags & F_OUT_EXACT ? c.OutputReportByteLength != m.out : c.OutputReportByteLength < m.out) continue;
        if ((m.flags & F_FEAT91) && c.FeatureReportByteLength != 91) continue;
        if ((m.flags & F_FEAT65) && c.FeatureReportByteLength != 65) continue;
        if ((m.flags & F_COL03) && !ContainsI(path, L"col03")) continue;
        if (m.mi >= 0) {
            wchar_t mi[8];
            wsprintfW(mi, L"mi_%02x", m.mi);
            if (!ContainsI(path, mi)) continue;
        }
        return i;
    }
    return -1;
}

static HppRx* HppRxFor(DEVINST parent, WORD pid) {
    for (int i = 0; i < g_hppCount; ++i)
        if (g_hpp[i].parent == parent) return &g_hpp[i];
    if (g_hppCount >= MAX_HPP) return nullptr;
    HppRx* x = &g_hpp[g_hppCount++];
    ZeroMemory(x, sizeof(*x));
    x->parent = parent;
    x->pid = pid;
    return x;
}

// Name a USB device gives itself. Dongles that only say "2.4G Receiver" are left unnamed.
static void ProductName(HANDLE h, wchar_t out[128]) {
    static const wchar_t* const kGeneric[] = { L"2.4", L"usb", L"wireless", L"receiver", L"dongle", L"nordic", L"compx" };
    out[0] = 0;
    if (!HidD_GetProductString(h, out, 127 * sizeof(wchar_t))) { out[0] = 0; return; }
    out[63] = 0;
    for (const wchar_t* g : kGeneric)
        if (CompareStringOrdinal(out, Min(lstrlenW(g), lstrlenW(out)), g, -1, TRUE) == CSTR_EQUAL) out[0] = 0;
}

static void ScanHid() {
    g_hppCount = 0;
    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO set = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA ifd = { sizeof(ifd) };
    union { SP_DEVICE_INTERFACE_DETAIL_DATA_W d; BYTE raw[sizeof(DWORD) + 520 * sizeof(wchar_t)]; } det;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hidGuid, i, &ifd); ++i) {
        SP_DEVINFO_DATA dd = { sizeof(dd) };
        det.d.cbSize = sizeof(det.d);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, &det.d, sizeof(det), nullptr, &dd)) continue;
        const wchar_t* path = det.d.DevicePath;
        // Quick filter on the path before opening anything: only the vendors of kHidTable.
        bool usb = false;
        if (!VidKnown(PathVid(path, &usb))) continue;
        HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES a = { sizeof(a) };
        HIDP_CAPS c = {};
        PHIDP_PREPARSED_DATA pp;
        bool okA = HidD_GetAttributes(h, &a);
        if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &c); HidD_FreePreparsedData(pp); }
        int e = okA ? MatchModel(a, c, path, usb) : -1;
        wchar_t own[128] = {};
        if (e >= 0 && (kHidTable[e].flags & F_NAME)) ProductName(h, own);
        CloseHandle(h);
        if (!okA) continue;
        // HID++ short-report collection: kept next to the long one of the same USB interface.
        if (e < 0 && a.VendorID == 0x046D && usb && c.UsagePage == 0xFF00 && c.Usage == 0x0001) {
            HIDP_CAPS lc = c;
            lc.Usage = 0x0002;
            int le = MatchModel(a, lc, path, usb);
            DEVINST parent;
            if (le >= 0 && kHidTable[le].proto == P_HPP && lstrlenW(path) < 200 &&
                CM_Get_Parent(&parent, dd.DevInst, 0) == CR_SUCCESS)
                if (HppRx* x = HppRxFor(parent, a.ProductID)) Copy(x->sht, path, 200);
            continue;
        }
        if (e < 0) continue;
        const HidModel& m = kHidTable[e];
        const wchar_t* name = own[0] ? own : m.name ? m.name : TR(L"Souris sans fil", L"Wireless mouse");
        int kind = own[0] && KindFromName(own) == K_KEYBOARD ? K_KEYBOARD : m.kind;
        wchar_t key[64];
        if (m.proto == P_HPP) {
            DEVINST parent;
            if (lstrlenW(path) < 200 && CM_Get_Parent(&parent, dd.DevInst, 0) == CR_SUCCESS)
                if (HppRx* x = HppRxFor(parent, a.ProductID)) Copy(x->lng, path, 200);
            continue;
        }
        if (m.proto == P_RAZER) {
            const RazerModel* rm = FindRazer(a.ProductID);
            if (!rm) continue;
            wchar_t mi[8];
            wsprintfW(mi, L"mi_%02x", rm->mi);
            if (!ContainsI(path, mi)) continue;
            name = rm->name;
            if (rm->pid >> 8 == 2) kind = K_KEYBOARD;
        }
        if (m.proto == P_LOGI) wsprintfW(key, L"logi_%04x", a.ProductID);  // same keys as Sakvolt 0.1
        else if (m.proto == P_SCY2 || (m.proto == P_COMPX && m.arg)) Copy(key, L"scyrox", 64);
        else wsprintfW(key, L"hid_%04x_%04x", a.VendorID, a.ProductID);
        if (KeySeen(key)) continue;  // several matching collections: keep the first one
        AddDev(key, name, path, kind, S_HID, e, a.ProductID);
    }
    SetupDiDestroyDeviceInfoList(set);
}

// HID++ devices behind the receivers found by ScanHid. A slot is probed until it gives an
// answer: battery device (added), no battery / empty slot (skipped until the next rescan).
// A paired device that is off or asleep (HID++ 1.0 error 0x04 / 0x09) is probed again at the
// next read. Called by the worker before each read: one short exchange per missing device.
static void HppDiscover() {
    static const WORD kBatt[3] = { 0x1004, 0x1000, 0x1001 };
    static const BYTE kType[3] = { HPP_1004, HPP_1000, HPP_1001 };
    for (int i = 0; i < g_hppCount; ++i) {
        HppRx& x = g_hpp[i];
        if (!x.lng[0]) continue;
        bool rx = (x.pid & 0xFF00) == 0xC500;  // receivers: 0xC5xx, devices index 1..6
        Hpp p;
        bool open = false;
        for (int s = rx ? 1 : 0xFF; s <= (rx ? 6 : 0xFF); ++s) {
            BYTE bit = (BYTE)(rx ? 1 << s : 1);
            if (x.skip & bit) continue;
            wchar_t key[64];
            wsprintfW(key, L"hpp_%04x_%u", x.pid, s);
            EnterCriticalSection(&g_lock);
            bool known = false;
            for (int k = 0; k < g_devCount; ++k)
                if (!lstrcmpW(g_dev[k].key, key)) known = true;
            LeaveCriticalSection(&g_lock);
            if (known) continue;
            if (!open) {
                if (!HppOpen(p, x)) break;
                open = true;
            }
            BYTE idx = 0, type = 0, err = 0;
            int rc = HPP_OK;
            for (int f = 0; f < 3 && rc == HPP_OK && !idx; ++f) {
                rc = HppFeature(p, (BYTE)s, kBatt[f], &idx, &err);
                type = kType[f];
            }
            if (rc == HPP_ERR10 && (err == 0x04 || err == 0x09)) continue;  // paired, off: later
            if (rc != HPP_OK || !idx) { x.skip |= bit; continue; }
            // Name and type (feature 0x0005), optional.
            wchar_t name[64] = L"Logitech";
            int kind = K_MOUSE;
            BYTE nf, o[16];
            if (HppFeature(p, (BYTE)s, 0x0005, &nf, &err) == HPP_OK && nf) {
                if (HppCall(p, (BYTE)s, nf, 0, 0, 0, o, &err) == HPP_OK) {
                    int len = Min<int>(o[0], 50), n = 9;
                    name[8] = L' ';
                    for (int k = 0; k < len; k += 16) {
                        if (HppCall(p, (BYTE)s, nf, 1, (BYTE)k, 0, o, &err) != HPP_OK) break;
                        for (int j = 0; j < 16 && k + j < len && o[j] >= 0x20 && o[j] < 0x7F; ++j) name[n++] = o[j];
                    }
                    name[n > 9 ? n : 8] = 0;
                }
                // 0 keyboard, 2 numpad, 3 mouse, 4 trackpad, 5 trackball, 8 headset, 11 joystick, 12 gamepad
                if (HppCall(p, (BYTE)s, nf, 2, 0, 0, o, &err) == HPP_OK)
                    kind = o[0] == 0 || o[0] == 2 ? K_KEYBOARD : o[0] == 8 ? K_HEADSET
                         : o[0] == 11 || o[0] == 12 ? K_GAMEPAD : o[0] >= 3 && o[0] <= 5 ? K_MOUSE : K_OTHER;
            }
            AddDev(key, name, x.lng, kind, S_HPP, i, x.pid, (BYTE)s, idx, type);
        }
        if (open) HppClose(p);
    }
}

static bool DevNodeName(DEVINST di, wchar_t* out, ULONG cch) {
    DEVPROPTYPE t;
    ULONG sz = cch * sizeof(wchar_t);
    if (CM_Get_DevNode_PropertyW(di, &DEVPKEY_Device_FriendlyName, &t, (PBYTE)out, &sz, 0) == CR_SUCCESS) return true;
    sz = cch * sizeof(wchar_t);
    return CM_Get_DevNode_PropertyW(di, &DEVPKEY_NAME, &t, (PBYTE)out, &sz, 0) == CR_SUCCESS;
}

// Stable key of a Bluetooth device: its address, taken from the instance ID.
// BTHLE\DEV_14CB6595F798\...  or  BTHENUM\{...}\7&...&0&0022486C1A2B_C00000000
// Two devices with the same name (e.g. two paired Xbox controllers) stay separate.
static void BtKey(const wchar_t* id, wchar_t* key) {
    const wchar_t* a = nullptr;
    for (const wchar_t* p = id; *p; ++p) {
        if ((p[0] == L'D' || p[0] == L'd') && (p[1] == L'E' || p[1] == L'e') && (p[2] == L'V' || p[2] == L'v') && p[3] == L'_') { a = p + 4; break; }
        if (*p == L'&') a = p + 1;
    }
    if (!a) a = id;
    wchar_t addr[13];
    lstrcpynW(addr, a, 13);
    wsprintfW(key, L"bt_%s", addr);
}

static void ScanGatt() {
    HDEVINFO set = SetupDiGetClassDevsW(&kBatteryServiceGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA ifd = { sizeof(ifd) };
    union { SP_DEVICE_INTERFACE_DETAIL_DATA_W d; BYTE raw[sizeof(DWORD) + 520 * sizeof(wchar_t)]; } det;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &kBatteryServiceGuid, i, &ifd); ++i) {
        SP_DEVINFO_DATA dd = { sizeof(dd) };
        det.d.cbSize = sizeof(det.d);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, &det.d, sizeof(det), nullptr, &dd)) continue;
        // The GATT service is a child of the BTHLE\DEV_xxx node that holds the device name.
        wchar_t name[64] = L"Bluetooth", id[260];
        DEVINST parent;
        bool hasParent = CM_Get_Parent(&parent, dd.DevInst, 0) == CR_SUCCESS;
        if (!hasParent || !DevNodeName(parent, name, 64))
            DevNodeName(dd.DevInst, name, 64);
        if (CM_Get_Device_IDW(hasParent ? parent : dd.DevInst, id, 260, 0) != CR_SUCCESS) continue;
        wchar_t key[64];
        BtKey(id, key);
        if (KeySeen(key)) continue;  // already covered by the PnP property (cheaper)
        AddDev(key, name, det.d.DevicePath, KindFromName(name), S_GATT);
    }
    SetupDiDestroyDeviceInfoList(set);
}

static void ScanPnp() {
    static const wchar_t* const kEnums[] = { L"BTHENUM", L"BTHLE" };
    for (const wchar_t* en : kEnums) {
        HDEVINFO set = SetupDiGetClassDevsW(nullptr, en, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
        if (set == INVALID_HANDLE_VALUE) continue;
        SP_DEVINFO_DATA dd = { sizeof(dd) };
        for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dd); ++i) {
            DEVPROPTYPE t;
            BYTE v;
            ULONG sz = sizeof(v);
            if (CM_Get_DevNode_PropertyW(dd.DevInst, &kBtBatteryKey, &t, &v, &sz, 0) != CR_SUCCESS) continue;
            wchar_t id[260], name[64] = L"Bluetooth";
            if (CM_Get_Device_IDW(dd.DevInst, id, 260, 0) != CR_SUCCESS) continue;
            DevNodeName(dd.DevInst, name, 64);
            wchar_t key[64];
            BtKey(id, key);  // same key as GATT: a single device if both exist
            if (!KeySeen(key)) AddDev(key, name, id, KindFromName(name), S_PNP);
        }
        SetupDiDestroyDeviceInfoList(set);
    }
}

static void Rescan() {
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_devCount; ++i) g_dev[i].seen = false;
    LeaveCriticalSection(&g_lock);

    ScanHid();
    // HID++ devices stay while their receiver is there (asleep or not).
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_devCount; ++i)
        for (int k = 0; k < g_hppCount && g_dev[i].src == S_HPP; ++k)
            if (!lstrcmpW(g_dev[i].path, g_hpp[k].lng)) g_dev[i].seen = true;
    LeaveCriticalSection(&g_lock);
    ScanPnp();   // before GATT: the Windows value is free, GATT is left for other BLE devices
    ScanGatt();

    EnterCriticalSection(&g_lock);
    if (!HasKind(K_GAMEPAD)) {
        for (int i = 0; i < 4; ++i) {
            Reading r = ReadXInput(i);
            if (!r.ok) continue;
            wchar_t key[16];
            wsprintfW(key, L"xinput_%d", i);
            if (Dev* d = FindOrAdd(key)) {
                Copy(d->name, TR(L"Manette Xbox", L"Xbox controller"), 64);
                d->kind = K_GAMEPAD;
                d->src = S_XINPUT;
                d->path[0] = (wchar_t)('0' + i);
                d->path[1] = 0;
                d->seen = true;
            }
        }
    }
    // Remove what has disappeared.
    int w = 0;
    for (int i = 0; i < g_devCount; ++i)
        if (g_dev[i].seen) g_dev[w++] = g_dev[i];
    g_devCount = w;
    LeaveCriticalSection(&g_lock);
}

// Windows only learns the battery of a Bluetooth headset once it is connected, and no HID
// device shows up then: look for new ones before each read.
static void PnpDiscover() { ScanPnp(); }

static Reading ReadHid(const Dev& d) {
    const HidModel& m = kHidTable[d.ent];
    switch (m.proto) {
        case P_LOGI:    return ReadLogitech(d.path, kLogiHs[m.arg], d.pid);
        case P_COMPX:   return ReadCompx(d.path, m.arg != 0);
        case P_SCY2:    return ReadScyrox2(d.path);
        case P_AURORA:  return ReadAurora(d.path);
        case P_PROX2:   return ReadProX2(d.path);
        case P_ROG:     return ReadRog(d.path, m.arg);
        case P_CORSAIR: return ReadCorsair(d.path);
        case P_RAZER:   return ReadRazer(d.path, d.pid);
        case P_PS:      return ReadPlayStation(d.path, m.arg != 0, d.pid);
        case P_HX_CLOUD2: case P_HX_ALPHA: case P_HX_ALPHA2: case P_HX_KING: case P_HX_FLIGHT:
            return ReadHyperX(d.path, m.proto);
        default:        return ReadSteelSeries(d.path, m.proto, m.arg);
    }
}

// Returns true if a present device has never given a value yet.
static bool PollAll() {
    HppDiscover();

    Dev snap[MAX_DEV];
    EnterCriticalSection(&g_lock);
    int n = g_devCount;
    CopyMemory(snap, g_dev, sizeof(Dev) * n);
    LeaveCriticalSection(&g_lock);

    bool pending = false;
    DWORD now = GetTickCount();
    for (int i = 0; i < n; ++i) {
        Dev& d = snap[i];
        if (d.nextTry && (LONG)(d.nextTry - now) > 0) continue;
        Reading r = NoReading();
        switch (d.src) {
            case S_HID:    r = ReadHid(d); break;
            case S_HPP:    r = ReadHpp(d); break;
            case S_GATT:   r = ReadGatt(d.path); break;
            case S_PNP:    r = ReadPnp(d.path); break;
            case S_XINPUT: r = ReadXInput(d.path[0] - '0'); break;
        }
        d.online = r.ok;
        d.nextTry = 0;
        // No answer: the charging state is unknown. Keeping the old one showed a headset
        // unplugged then switched off as "charging" for good.
        d.charging = r.ok && r.charging;
        if (r.ok) {
            if (r.pct >= 0) d.pct = r.pct;  // -1: answered without a level (kept)
            d.approx = r.approx;
        } else if (d.src == S_GATT) {
            d.nextTry = GetTickCount() + 5 * 60000;  // BLE device away: leave it alone for 5 min
        } else if (d.src == S_PNP && r.pct >= 0) {
            d.pct = r.pct;  // disconnected: last value known to Windows, shown greyed out
        }
        // Faster retry (15 s) only for the devices of Sakvolt 0.1 (Logitech headsets, Scyrox, XInput).
        if (!r.ok && d.pct < 0) {
            int p = d.src == S_HID ? kHidTable[d.ent].proto : -1;
            if (p == P_LOGI || p == P_COMPX || p == P_SCY2 || d.src == S_XINPUT) pending = true;
        }
        // Commit each device as soon as it answers: a slow one (BLE, Razer wait) no longer
        // delays the others on screen. The UI only redraws if a shown value changed.
        EnterCriticalSection(&g_lock);
        for (int k = 0; k < g_devCount; ++k)
            if (!lstrcmpW(g_dev[k].key, d.key)) {
                g_dev[k].pct = d.pct;
                g_dev[k].charging = d.charging;
                g_dev[k].online = d.online;
                g_dev[k].approx = d.approx;
                g_dev[k].nextTry = d.nextTry;
            }
        LeaveCriticalSection(&g_lock);
        PostMessageW(g_main, WM_APP_UPDATE, 0, 0);
    }
    return pending;
}

// --- "Copy diagnostics": what Sakvolt sees on this PC, as text for the clipboard ---
// Nothing personal: no serial number, no Bluetooth address, no Bluetooth device name (often
// "Someone's headphones"), no path.
enum { DIAG_MAX = 24000 };
static wchar_t* g_out;
static int g_outLen;

static void Put(const wchar_t* fmt, ...) {
    if (g_outLen > DIAG_MAX - 1100) return;  // wvsprintf writes 1024 characters at most
    va_list a;
    va_start(a, fmt);
    g_outLen += wvsprintfW(g_out + g_outLen, fmt, a);
    va_end(a);
}

static void PutWindow(const wchar_t* label, HWND w) {
    wchar_t cls[80] = L"none";
    RECT r = {};
    DWORD pid = 0, shell = 0;
    GetClassNameW(w, cls, 80);
    GetWindowRect(w, &r);
    GetWindowThreadProcessId(w, &pid);
    GetWindowThreadProcessId(g_tray, &shell);
    Put(L"%s%s [%d %d %d %d]%s%s\r\n", label, cls, r.left, r.top, r.right, r.bottom, IsWindowVisible(w) ? L"" : L" hidden",
        w == g_bar || pid == shell ? L"" : L" other program");
}

static void PutHid() {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA ifd = { sizeof(ifd) };
    union { SP_DEVICE_INTERFACE_DETAIL_DATA_W d; BYTE raw[sizeof(DWORD) + 520 * sizeof(wchar_t)]; } det;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &ifd); ++i) {
        det.d.cbSize = sizeof(det.d);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, &det.d, sizeof(det), nullptr, nullptr)) continue;
        HANDLE h = CreateFileW(det.d.DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES a = { sizeof(a) };
        HIDP_CAPS c = {};
        PHIDP_PREPARSED_DATA pp;
        HidD_GetAttributes(h, &a);
        if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &c); HidD_FreePreparsedData(pp); }
        bool usb = false;
        PathVid(det.d.DevicePath, &usb);
        wchar_t name[128] = {}, where[16] = L"-";
        if (usb && !HidD_GetProductString(h, name, 127 * sizeof(wchar_t))) name[0] = 0;
        CloseHandle(h);
        for (const wchar_t* q = det.d.DevicePath; *q; ++q)  // "mi_02&col03"
            if ((q[0] == L'&' || q[0] == L'#') && ((q[1] | 32) == 'm' || (q[1] | 32) == 'c') && ((q[2] | 32) == 'i' || (q[2] | 32) == 'o')) {
                lstrcpynW(where, q + 1, 12);
                for (wchar_t* z = where; *z; ++z) if (*z == L'#') { *z = 0; break; }
                break;
            }
        Put(L"  %04X:%04X %s %04X:%04X in %u out %u feature %u %s\r\n", a.VendorID, a.ProductID, where, c.UsagePage, c.Usage,
            c.InputReportByteLength, c.OutputReportByteLength, c.FeatureReportByteLength, usb ? name : L"(not USB)");
    }
    SetupDiDestroyDeviceInfoList(set);
}

static void Diagnose() {
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, DIAG_MAX * sizeof(wchar_t));
    if (!mem) return;
    g_out = (wchar_t*)GlobalLock(mem);
    g_outLen = 0;
    static const wchar_t kNt[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    wchar_t build[16] = L"?", rel[16] = L"";
    DWORD ubr = 0, sz = sizeof(build);
    RegGetValueW(HKEY_LOCAL_MACHINE, kNt, L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &sz);
    sz = sizeof(rel);
    RegGetValueW(HKEY_LOCAL_MACHINE, kNt, L"DisplayVersion", RRF_RT_REG_SZ, nullptr, rel, &sz);
    sz = sizeof(ubr);
    RegGetValueW(HKEY_LOCAL_MACHINE, kNt, L"UBR", RRF_RT_REG_DWORD, nullptr, &ubr, &sz);
    Put(L"Sakvolt " SAKVOLT_WIDE L", Windows build %s.%u %s\r\n\r\n", build, ubr, rel);

    Put(L"Taskbar: %u dpi, %d screen(s), %s\r\n", g_dpi, GetSystemMetrics(SM_CMONITORS), g_iconOn ? L"icon next to the clock" : L"widget");
    PutWindow(L"  ", g_tray);
    int k = 0;
    for (HWND c = g_tray ? GetWindow(g_tray, GW_CHILD) : nullptr; c && k < 24; c = GetWindow(c, GW_HWNDNEXT), ++k)
        PutWindow(L"    ", c);

    Put(L"\r\nDevices:\r\n");
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_devCount; ++i) {
        const Dev& d = g_dev[i];
        static const wchar_t* const kSrc[] = { L"USB dongle", L"Logitech HID++", L"Bluetooth LE", L"Bluetooth", L"XInput" };
        static const wchar_t* const kKind[] = { L"headset", L"mouse", L"keyboard", L"controller", L"other" };
        bool bt = d.src == S_GATT || d.src == S_PNP;
        wchar_t pct[16] = L"no level";
        if (d.pct >= 0) wsprintfW(pct, L"%d%%", d.pct);
        Put(L"  %s (%s, %04X) %s%s%s%s", bt ? kKind[d.kind] : d.name, kSrc[d.src], d.pid, pct,
            d.charging ? L" charging" : L"", d.online ? L"" : L" no answer", IsHidden(d.key) ? L" unticked" : L"");
        for (const LogiTrack& t : g_logi)
            if (d.src == S_HID && kHidTable[d.ent].proto == P_LOGI && t.valid && t.pid == d.pid)
                Put(L", %d mV (average %d)", t.raw, t.mv16 / 16);
        Put(L"\r\n");
    }
    if (!g_devCount) Put(L"  none\r\n");
    LeaveCriticalSection(&g_lock);

    Put(L"\r\nHID:\r\n");
    PutHid();
    GlobalUnlock(mem);
    if (!PostMessageW(g_main, WM_APP_DIAG, 0, (LPARAM)mem)) GlobalFree(mem);
}

static DWORD WINAPI Worker(void*) {
    HANDLE evs[2] = { g_evQuit, g_evWake };
    bool first = true;
    DWORD lastPnp = 0;
    for (;;) {
        if (InterlockedExchange(&g_rescan, 0)) {
            // Give Windows time to finish installing the interface that just arrived
            // (not at startup: nothing is being installed, the widget must show at once).
            if (!first && WaitForSingleObject(g_evQuit, 1500) == WAIT_OBJECT_0) break;
            first = false;
            Rescan();
            PostMessageW(g_main, WM_APP_UPDATE, 0, 0);  // device names first, levels as they come
            lastPnp = GetTickCount();
        } else if (GetTickCount() - lastPnp >= POLL_MS - 5000) {
            PnpDiscover();
            lastPnp = GetTickCount();
        }
        bool pending = PollAll();
        InterlockedExchange(&g_ready, 1);
        if (InterlockedExchange(&g_diag, 0)) Diagnose();
        PostMessageW(g_main, WM_APP_UPDATE, 0, 0);
        // Give unused pages back to the system between two reads.
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        if (WaitForMultipleObjects(2, evs, FALSE, pending ? POLL_PENDING_MS : POLL_MS) == WAIT_OBJECT_0) break;
    }
    return 0;
}

// ---------------------------------------------------------------------------------------
// Taskbar widget
// ---------------------------------------------------------------------------------------

struct Item { int kind; int pct; wchar_t text[8]; bool bolt; bool dim; COLORREF color; int x0, x1; };

static Item  g_items[MAX_DEV];
static int   g_itemCount;
static wchar_t g_lastSig[256];
static HFONT g_fIcon, g_fText, g_fPad;
static bool  g_padEmoji;  // controller drawn with U+1F3AE from Segoe UI Emoji (Xbox-like outline)
static bool  g_light;
static RECT  g_lastPos;

static bool SystemLight() {
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v != 0;
}

static HFONT MakeFont(const wchar_t* face, const wchar_t* fallback, int px) {
    HFONT f = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0,
                          ANTIALIASED_QUALITY, 0, face);
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, f);
    wchar_t got[LF_FACESIZE];
    GetTextFaceW(dc, LF_FACESIZE, got);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    if (lstrcmpiW(got, face) == 0 || !fallback) return f;
    DeleteObject(f);
    return CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0,
                       ANTIALIASED_QUALITY, 0, fallback);
}

static void EnsureFonts() {
    UINT dpi = g_tray ? GetDpiForWindow(g_tray) : 96;
    if (!dpi) dpi = 96;
    if (dpi == g_dpi && g_fIcon) return;
    g_dpi = dpi;
    if (g_fIcon) DeleteObject(g_fIcon);
    if (g_fText) DeleteObject(g_fText);
    if (g_fPad) DeleteObject(g_fPad);
    g_fIcon = MakeFont(L"Segoe Fluent Icons", L"Segoe MDL2 Assets", MulDiv(16, dpi, 96));
    g_fText = MakeFont(L"Segoe UI Variable Text", L"Segoe UI", MulDiv(13, dpi, 96));
    // GDI renders the emoji font in monochrome: we get the modern controller outline,
    // in the same line style as the Segoe Fluent headset and mouse.
    g_fPad = MakeFont(L"Segoe UI Emoji", nullptr, MulDiv(16, dpi, 96));
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, g_fPad);
    wchar_t got[LF_FACESIZE];
    GetTextFaceW(dc, LF_FACESIZE, got);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    g_padEmoji = !lstrcmpiW(got, L"Segoe UI Emoji");
}

// Font and text of a device type's icon.
static const wchar_t kPadEmoji[] = { 0xD83C, 0xDFAE, 0 };  // U+1F3AE
static HFONT IconFont(int kind) { return kind == K_GAMEPAD && g_padEmoji ? g_fPad : g_fIcon; }
static const wchar_t* IconText(int kind, int* len) {
    if (kind == K_GAMEPAD && g_padEmoji) { *len = 2; return kPadEmoji; }
    *len = 1;
    return &kGlyph[kind];
}

// Builds the list to display. Returns false if nothing changed since the last render.
static bool BuildItems() {
    static const int order[] = { K_HEADSET, K_MOUSE, K_KEYBOARD, K_GAMEPAD, K_OTHER };
    wchar_t sig[256];
    int sl = 0;
    g_itemCount = 0;
    EnterCriticalSection(&g_lock);
    for (int o = 0; o < 5; ++o)
        for (int i = 0; i < g_devCount && g_itemCount < MAX_DEV; ++i) {
            Dev& d = g_dev[i];
            if (d.kind != order[o] || d.pct < 0 || IsHidden(d.key)) continue;
            Item& it = g_items[g_itemCount++];
            it.kind = d.kind;
            it.pct = d.pct;
            wsprintfW(it.text, d.approx ? L"~%d%%" : L"%d%%", d.pct);
            it.bolt = d.charging;
            it.dim = !d.online;
            it.color = d.pct <= 15 && !d.charging ? (g_light ? RGB(196, 43, 28) : RGB(255, 153, 164))
                                                  : (g_light ? RGB(0, 0, 0) : RGB(255, 255, 255));
            if (sl < 230) sl += wsprintfW(sig + sl, L"%d%s%d%d|", it.kind, it.text, it.bolt, it.dim);
        }
    LeaveCriticalSection(&g_lock);
    // Nothing to show (no device, none has answered yet, all unticked): keep a small grey
    // battery, otherwise Sakvolt looks broken and its menu is out of reach.
    if (!g_itemCount && g_ready) {
        Item& it = g_items[g_itemCount++];
        ZeroMemory(&it, sizeof(it));
        it.kind = K_NONE;
        it.dim = true;
        it.color = g_light ? RGB(0, 0, 0) : RGB(255, 255, 255);
        sig[sl++] = L'-';
    }
    sl += wsprintfW(sig + sl, L"%u%d", g_dpi, g_light);
    if (!lstrcmpW(sig, g_lastSig)) return false;
    Copy(g_lastSig, sig, 256);
    return true;
}

// Another program's widget may already sit left of the clock (TrafficMonitor...): go next to it.
static int AvoidOthers(int x, int w, int barW) {
    DWORD shell = 0, pid = 0;
    GetWindowThreadProcessId(g_tray, &shell);
    for (int pass = 0; pass < 4; ++pass) {
        int was = x;
        for (HWND c = GetWindow(g_tray, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            GetWindowThreadProcessId(c, &pid);
            RECT r;
            if (c == g_bar || pid == shell || !IsWindowVisible(c) || !GetWindowRect(c, &r)) continue;
            MapWindowPoints(nullptr, g_tray, (POINT*)&r, 2);
            if (r.right > r.left && r.right - r.left < barW / 2 && r.left < x + w && r.right > x) x = r.left - w;
        }
        if (x == was) break;
    }
    return x;
}

// Hidden, moved, or covered: on some PCs the Windows 11 taskbar puts its own content back on
// top of the widget, which then stays invisible.
static bool Disturbed(const RECT& pos) {
    RECT me, r, o;
    if (!(GetWindowLongW(g_bar, GWL_STYLE) & WS_VISIBLE) || !GetWindowRect(g_bar, &me)) return true;
    for (HWND c = GetWindow(g_bar, GW_HWNDPREV); c; c = GetWindow(c, GW_HWNDPREV))
        if (IsWindowVisible(c) && GetWindowRect(c, &r) && IntersectRect(&o, &r, &me)) return true;
    MapWindowPoints(nullptr, g_tray, (POINT*)&me, 2);
    return me.left != pos.left || me.top != pos.top;
}

static void Position(int w, int h) {
    RECT tc;
    GetClientRect(g_tray, &tc);
    int x = tc.right - w - MulDiv(320, g_dpi, 96);
    if (HWND notify = FindWindowExW(g_tray, nullptr, L"TrayNotifyWnd", nullptr)) {
        RECT nr;
        GetWindowRect(notify, &nr);
        MapWindowPoints(nullptr, g_tray, (POINT*)&nr, 2);
        if (nr.right > nr.left) x = nr.left - w;
    }
    x = AvoidOthers(x, w, tc.right) + (int)RegGetDword(L"OffsetX", 0);
    int y = (tc.bottom - h) / 2;
    RECT pos = { x, y, w, h };
    if (EqualRect(&pos, &g_lastPos) && !Disturbed(pos)) return;
    g_lastPos = pos;
    SetWindowPos(g_bar, HWND_TOP, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// --- Fallback: icon in the notification area ---
// Used when there is no room for the widget (vertical taskbar), when Windows refuses it, or
// when asked for in the menu. Shows the lowest level as a number.
static wchar_t g_tipText[1024];

static bool IconMode() {
    if (g_iconWanted) return true;
    if (!g_tray) return false;
    RECT tc;
    return !g_bar || (GetClientRect(g_tray, &tc) && tc.bottom > tc.right);
}

static HICON DrawLevelIcon() {
    const Item* low = nullptr;
    for (int i = 0; i < g_itemCount; ++i)
        if (!low || (g_items[i].pct < low->pct && !g_items[i].dim) || (low->dim && !g_items[i].dim)) low = &g_items[i];
    int n = GetSystemMetricsForDpi(SM_CXSMICON, g_dpi ? g_dpi : 96);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = n;
    bi.bmiHeader.biHeight = -n;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    DWORD* px = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
    if (!bmp) { DeleteDC(dc); return nullptr; }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    bool num = low && low->kind != K_NONE;
    wchar_t t[8];
    if (num) wsprintfW(t, L"%d", low->pct);
    else { t[0] = kGlyph[K_NONE]; t[1] = 0; }
    HFONT f = num ? MakeFont(L"Segoe UI Semibold", L"Segoe UI", low->pct > 99 ? n * 9 / 16 : n * 13 / 16) : nullptr;
    HGDIOBJ oldFont = SelectObject(dc, num ? f : g_fIcon);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT r = { 0, 0, n, n };
    DrawTextW(dc, t, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_NOCLIP);
    GdiFlush();
    COLORREF c = low ? low->color : RGB(255, 255, 255);
    DWORD rgb = (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
    for (int i = 0; i < n * n; ++i) px[i] = ((px[i] & 0xFF) << 24) | rgb;
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    if (f) DeleteObject(f);
    DeleteDC(dc);
    ICONINFO ii = { TRUE, 0, 0, CreateBitmap(n, n, 1, 1, nullptr), bmp };
    HICON ic = CreateIconIndirect(&ii);
    DeleteObject(ii.hbmMask);
    DeleteObject(bmp);
    return ic;
}

enum { ICON_OFF, ICON_DRAW, ICON_TIP };
static void TrayIcon(int what) {
    typedef BOOL (WINAPI* PFN_Notify)(DWORD, NOTIFYICONDATAW*);
    static PFN_Notify notify;  // shell32 is only loaded by those who need the icon
    if (what != ICON_DRAW && !g_iconOn) return;
    if (!notify) {
        HMODULE m = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) notify = (PFN_Notify)GetProcAddress(m, "Shell_NotifyIconW");
        if (!notify) return;
    }
    static NOTIFYICONDATAW nd;
    nd.cbSize = sizeof(nd);
    nd.hWnd = g_main;
    nd.uID = 1;
    nd.uFlags = NIF_MESSAGE | NIF_TIP | (what == ICON_DRAW ? NIF_ICON : 0);
    nd.uCallbackMessage = WM_APP_ICON;
    Copy(nd.szTip, g_tipText[0] ? g_tipText : kAppName, 128);
    if (what == ICON_OFF) { notify(NIM_DELETE, &nd); g_iconOn = false; return; }
    if (what == ICON_DRAW) nd.hIcon = DrawLevelIcon();
    if (!g_iconOn || !notify(NIM_MODIFY, &nd)) g_iconOn = notify(NIM_ADD, &nd) != FALSE;
    if (what == ICON_DRAW && nd.hIcon) DestroyIcon(nd.hIcon);
}

static void Render(bool force) {
    EnsureFonts();
    if (IconMode()) {
        if (g_bar) ShowWindow(g_bar, SW_HIDE);
        SetRectEmpty(&g_lastPos);
        if (BuildItems() || force || !g_iconOn) TrayIcon(ICON_DRAW);
        return;
    }
    if (g_iconOn) { TrayIcon(ICON_OFF); force = true; }
    if (!g_bar) return;
    if (!BuildItems() && !force) { if (g_itemCount) Position(g_lastPos.right, g_lastPos.bottom); return; }

    if (!g_itemCount) { ShowWindow(g_bar, SW_HIDE); SetRectEmpty(&g_lastPos); return; }

    RECT tc;
    GetClientRect(g_tray, &tc);
    int h = tc.bottom > 0 ? tc.bottom : MulDiv(48, g_dpi, 96);
    int pad = MulDiv(6, g_dpi, 96), gap = MulDiv(4, g_dpi, 96), sep = MulDiv(12, g_dpi, 96);

    HDC sdc = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(sdc);
    ReleaseDC(nullptr, sdc);

    // Measure.
    int w = pad;
    for (int i = 0; i < g_itemCount; ++i) {
        Item& it = g_items[i];
        SIZE s;
        it.x0 = w;
        int gl;
        const wchar_t* g = IconText(it.kind, &gl);
        SelectObject(dc, IconFont(it.kind));
        GetTextExtentPoint32W(dc, g, gl, &s);
        w += s.cx + gap;
        SelectObject(dc, g_fText);
        GetTextExtentPoint32W(dc, it.text, lstrlenW(it.text), &s);
        w += s.cx;
        if (it.bolt) { SelectObject(dc, g_fIcon); GetTextExtentPoint32W(dc, &kBolt, 1, &s); w += s.cx * 3 / 4; }
        it.x1 = w;
        if (i + 1 < g_itemCount) w += sep;
    }
    w += pad;

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    BYTE* px = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
    if (!bmp) { DeleteDC(dc); return; }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));  // white-on-black mask, coloured afterwards

    for (int i = 0; i < g_itemCount; ++i) {
        Item& it = g_items[i];
        RECT r = { it.x0, 0, it.x1, h };
        SIZE s;
        int gl;
        const wchar_t* g = IconText(it.kind, &gl);
        SelectObject(dc, IconFont(it.kind));
        DrawTextW(dc, g, gl, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_LEFT);
        GetTextExtentPoint32W(dc, g, gl, &s);
        r.left += s.cx + gap;
        SelectObject(dc, g_fText);
        DrawTextW(dc, it.text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_LEFT);
        if (it.bolt) {
            GetTextExtentPoint32W(dc, it.text, lstrlenW(it.text), &s);
            r.left += s.cx;
            SelectObject(dc, g_fIcon);
            HFONT small = MakeFont(L"Segoe Fluent Icons", L"Segoe MDL2 Assets", MulDiv(12, g_dpi, 96));
            SelectObject(dc, small);
            DrawTextW(dc, &kBolt, 1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_LEFT);
            SelectObject(dc, g_fIcon);
            DeleteObject(small);
        }
    }
    GdiFlush();

    // Mask -> premultiplied pixels. Minimum alpha 1 so the background stays clickable.
    for (int y = 0; y < h; ++y) {
        BYTE* row = px + y * w * 4;
        int idx = 0;
        for (int x = 0; x < w; ++x) {
            while (idx + 1 < g_itemCount && x >= g_items[idx + 1].x0) ++idx;
            BYTE* p = row + x * 4;
            int a = Max<int>(p[0], Max<int>(p[1], p[2]));
            if (g_items[idx].dim) a = a * 45 / 100;
            COLORREF c = g_items[idx].color;
            if (a < 1) a = 1;
            p[0] = (BYTE)(GetBValue(c) * a / 255);
            p[1] = (BYTE)(GetGValue(c) * a / 255);
            p[2] = (BYTE)(GetRValue(c) * a / 255);
            p[3] = (BYTE)a;
        }
    }

    SetRectEmpty(&g_lastPos);
    Position(w, h);
    SIZE sz = { w, h };
    POINT src = {};
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_bar, nullptr, nullptr, &sz, dc, &src, 0, &bf, ULW_ALPHA);

    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

static void UpdateTooltip() {
    wchar_t* text = g_tipText;
    int n = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_devCount && n < 900; ++i) {
        Dev& d = g_dev[i];
        if (d.pct < 0) continue;
        n += wsprintfW(text + n, TR(L"%s%s : %s%d %%%s%s", L"%s%s: %s%d%%%s%s"), n ? L"\r\n" : L"", d.name, d.approx ? L"~" : L"", d.pct,
                       d.charging ? TR(L" (en charge)", L" (charging)") : L"", d.online ? L"" : TR(L" (en veille)", L" (asleep)"));
    }
    LeaveCriticalSection(&g_lock);
    if (!n) Copy(text, TR(L"Sakvolt : aucune batterie lue pour l'instant", L"Sakvolt: no battery read yet"), 1024);
    TOOLINFOW ti = { sizeof(ti) };
    ti.hwnd = g_main;
    ti.uId = (UINT_PTR)g_bar;
    ti.lpszText = text;
    SendMessageW(g_tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
    TrayIcon(ICON_TIP);
}

// ---------------------------------------------------------------------------------------
// Context menu (native Windows 11 menu, system dark/light theme)
// ---------------------------------------------------------------------------------------

typedef int  (WINAPI* PFN_SetPreferredAppMode)(int);
typedef void (WINAPI* PFN_FlushMenuThemes)();
typedef bool (WINAPI* PFN_AllowDarkModeForWindow)(HWND, bool);

static void EnableDarkMenus(HWND hwnd) {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    // Undocumented exports (by ordinal), stable since Windows 10 1903.
    auto setMode = (PFN_SetPreferredAppMode)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (PFN_FlushMenuThemes)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    auto allow = (PFN_AllowDarkModeForWindow)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    if (setMode) setMode(1);  // AllowDark: follows the system theme
    if (allow) allow(hwnd, true);
    if (flush) flush();
}

// Menu open: the check boxes (devices, startup) toggle without closing the menu.
// A WH_MSGFILTER hook catches click / Enter / Space on those lines during the modal loop.
static HMENU g_menu;
static HHOOK g_menuHook;
static wchar_t g_menuKeys[MAX_DEV][64];
static int g_menuKeyCount;

static bool ToggleMenuItem(UINT id) {
    bool on;
    if (id == ID_AUTOSTART) {
        on = !AutostartEnabled();
        SetAutostart(on);
    } else if (id == ID_ICON) {
        on = g_iconWanted = !g_iconWanted;
        RegSetDword(L"TrayIcon", on);
        Render(true);
    } else if (id >= ID_DEV0 && id < (UINT)(ID_DEV0 + g_menuKeyCount)) {
        const wchar_t* key = g_menuKeys[id - ID_DEV0];
        on = IsHidden(key);  // hidden -> becomes shown
        SetHidden(key, !on);
        Render(true);
    } else {
        return false;
    }
    CheckMenuItem(g_menu, id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
    if (HWND mw = FindWindowW(L"#32768", nullptr)) InvalidateRect(mw, nullptr, TRUE);
    return true;
}

static LRESULT CALLBACK MenuHook(int code, WPARAM wp, LPARAM lp) {
    if (code == MSGF_MENU) {
        MSG* m = (MSG*)lp;
        int pos = -1;
        if (m->message == WM_LBUTTONUP) {
            pos = MenuItemFromPoint(nullptr, g_menu, m->pt);
        } else if (m->message == WM_KEYDOWN && (m->wParam == VK_RETURN || m->wParam == VK_SPACE)) {
            int cnt = GetMenuItemCount(g_menu);
            for (int i = 0; i < cnt; ++i)
                if (GetMenuState(g_menu, i, MF_BYPOSITION) & MF_HILITE) { pos = i; break; }
        }
        if (pos >= 0 && ToggleMenuItem(GetMenuItemID(g_menu, pos))) return TRUE;  // swallowed: the menu stays open
    }
    return CallNextHookEx(g_menuHook, code, wp, lp);
}

static void ShowMenu() {
    if (g_menu) return;  // already open
    HMENU m = CreatePopupMenu();
    Dev snap[MAX_DEV];
    EnterCriticalSection(&g_lock);
    int n = g_devCount;
    CopyMemory(snap, g_dev, sizeof(Dev) * n);
    LeaveCriticalSection(&g_lock);
    for (int i = 0; i < n; ++i) Copy(g_menuKeys[i], snap[i].key, 64);
    g_menuKeyCount = n;

    int shown = 0;
    for (int i = 0; i < n; ++i) {
        Dev& d = snap[i];
        wchar_t line[128];
        if (d.pct < 0) wsprintfW(line, L"%s\t%s", d.name, d.online ? L"..." : TR(L"hors ligne", L"offline"));
        else wsprintfW(line, TR(L"%s\t%s%d %%%s", L"%s\t%s%d%%%s"), d.name, d.approx ? L"~" : L"", d.pct,
                       d.charging ? L" \x26A1" : d.online ? L"" : TR(L" (veille)", L" (asleep)"));
        AppendMenuW(m, MF_STRING | (IsHidden(d.key) ? 0 : MF_CHECKED), ID_DEV0 + i, line);
        ++shown;
    }
    if (!shown) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, TR(L"Aucun appareil d\x00E9tect\x00E9", L"No device found"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_REFRESH, TR(L"Actualiser", L"Refresh"));
    AppendMenuW(m, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, TR(L"Lancer au d\x00E9marrage", L"Start with Windows"));
    AppendMenuW(m, MF_STRING | (g_iconWanted ? MF_CHECKED : 0), ID_ICON, TR(L"Ic\x00F4ne pr\x00E8s de l'heure", L"Icon next to the clock"));
    AppendMenuW(m, MF_STRING, ID_DIAG, TR(L"Copier le diagnostic", L"Copy diagnostics"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_UNINSTALL, TR(L"D\x00E9sinstaller", L"Uninstall"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_QUIT, TR(L"Quitter", L"Quit"));

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_main);
    g_menu = m;
    g_menuHook = SetWindowsHookExW(WH_MSGFILTER, MenuHook, nullptr, GetCurrentThreadId());
    int cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_CENTERALIGN | TPM_NONOTIFY,
                               pt.x, pt.y, g_main, nullptr);
    if (g_menuHook) UnhookWindowsHookEx(g_menuHook);
    g_menuHook = nullptr;
    g_menu = nullptr;
    PostMessageW(g_main, WM_NULL, 0, 0);
    DestroyMenu(m);

    // Fallback if the hook could not be set: the command arrives here, the menu is already closed.
    if (cmd == ID_QUIT) DestroyWindow(g_main);
    else if (cmd == ID_UNINSTALL) {
        if (MessageBoxW(g_main, TR(L"Supprimer Sakvolt de ce PC ?\n\nIl ne se lancera plus au d\x00E9marrage et ses r\x00E9glages seront effac\x00E9s.",
                                   L"Remove Sakvolt from this PC?\n\nIt will no longer start with Windows and its settings will be erased."),
                        kAppName, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND) != IDYES) return;
        if (!Uninstall()) {
            wchar_t exe[MAX_PATH], msg[MAX_PATH + 200];
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            wsprintfW(msg, TR(L"Sakvolt est d\x00E9sinstall\x00E9, mais le fichier n'a pas pu \x00EAtre supprim\x00E9. Supprimez-le \x00E0 la main :\n\n%s",
                              L"Sakvolt is uninstalled, but the file could not be deleted. Delete it by hand:\n\n%s"), exe);
            MessageBoxW(g_main, msg, kAppName, MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
        }
        DestroyWindow(g_main);
    }
    else if (cmd == ID_REFRESH) { InterlockedExchange(&g_rescan, 1); SetEvent(g_evWake); }
    else if (cmd == ID_DIAG) { InterlockedExchange(&g_diag, 1); SetEvent(g_evWake); }
    else if (cmd == ID_AUTOSTART || cmd == ID_ICON) ToggleMenuItem(cmd);
    else if (cmd >= ID_DEV0 && cmd < ID_DEV0 + n) { SetHidden(snap[cmd - ID_DEV0].key, !IsHidden(snap[cmd - ID_DEV0].key)); Render(true); }
}

// ---------------------------------------------------------------------------------------
// Windows
// ---------------------------------------------------------------------------------------

static LRESULT CALLBACK BarProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            ShowMenu();
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void AttachToTaskbar() {
    if (g_bar && IsWindow(g_bar)) DestroyWindow(g_bar);
    g_bar = nullptr;
    g_tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!g_tray) return;
    g_bar = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, L"SakvoltBar", nullptr,
                            WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1, g_tray, nullptr, g_inst, nullptr);
    if (!g_bar) { Render(false); UpdateTooltip(); return; }  // refused: icon instead, tried again by the timer
    TOOLINFOW ti = { sizeof(ti) };
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = g_main;
    ti.uId = (UINT_PTR)g_bar;
    ti.lpszText = (LPWSTR)kAppName;
    SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    g_lastSig[0] = 0;
    SetRectEmpty(&g_lastPos);
    Render(true);
    UpdateTooltip();
}

static LRESULT CALLBACK MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_msgTaskbarCreated && msg) {  // explorer.exe restarted
        g_dpi = 0;
        g_iconOn = false;  // the icon went away with the old taskbar
        AttachToTaskbar();
        return 0;
    }
    switch (msg) {
        case WM_APP_UPDATE:
            if (!g_bar || !IsWindow(g_bar)) AttachToTaskbar();
            Render(false);
            UpdateTooltip();
            return 0;
        case WM_TIMER:
            if (!g_bar || !IsWindow(g_bar)) AttachToTaskbar();
            else Render(false);
            return 0;
        case WM_APP_MENU:   // Sakvolt launched a second time
            ShowMenu();
            return 0;
        case WM_APP_ICON:
            if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_RBUTTONUP) ShowMenu();
            return 0;
        case WM_APP_DIAG: {
            bool ok = OpenClipboard(h) != FALSE;
            if (ok) {
                EmptyClipboard();
                ok = SetClipboardData(CF_UNICODETEXT, (HGLOBAL)lp) != nullptr;
                CloseClipboard();
            }
            if (!ok) { GlobalFree((HGLOBAL)lp); return 0; }
            MessageBoxW(h, TR(L"Diagnostic copi\x00E9. Collez-le (Ctrl+V) dans votre message.\n\nIl d\x00E9crit la barre des t\x00E2ches et les appareils USB branch\x00E9s, rien de personnel.",
                              L"Diagnostics copied. Paste them (Ctrl+V) in your message.\n\nThey describe the taskbar and the USB devices plugged in, nothing personal."),
                        kAppName, MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            if (g_light != SystemLight()) { g_light = !g_light; Render(true); }
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            g_dpi = 0;
            Render(true);
            return 0;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
                InterlockedExchange(&g_rescan, 1);
                SetEvent(g_evWake);
            }
            return TRUE;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\Sakvolt.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Already running: open its menu, so that a second double-click does something.
        if (HWND w = FindWindowW(L"SakvoltMain", nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(w, WM_APP_MENU, 0, 0);
        }
        return 0;
    }

    g_inst = inst;
    g_fr = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH;
    InitializeCriticalSection(&g_lock);
    g_evWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_evQuit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_light = SystemLight();
    g_iconWanted = RegGetDword(L"TrayIcon", 0) != 0;
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSW wc = {};
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"SakvoltMain";
    RegisterClassW(&wc);
    wc.lpfnWndProc = BarProc;
    wc.lpszClassName = L"SakvoltBar";
    RegisterClassW(&wc);

    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, L"SakvoltMain", kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_main) return 1;
    ChangeWindowMessageFilterEx(g_main, g_msgTaskbarCreated, MSGFLT_ALLOW, nullptr);
    EnableDarkMenus(g_main);

    g_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                            0, 0, 0, 0, g_main, nullptr, inst, nullptr);
    SendMessageW(g_tip, TTM_SETMAXTIPWIDTH, 0, 600);
    SetWindowTheme(g_tip, L"DarkMode_Explorer", nullptr);

    DEV_BROADCAST_DEVICEINTERFACE_W filter = { sizeof(filter), DBT_DEVTYP_DEVICEINTERFACE };
    HidD_GetHidGuid(&filter.dbcc_classguid);
    RegisterDeviceNotificationW(g_main, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

    AttachToTaskbar();
    SetTimer(g_main, TIMER_POS, POS_CHECK_MS, nullptr);

    HANDLE worker = CreateThread(nullptr, 64 * 1024, Worker, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    SetEvent(g_evQuit);
    TrayIcon(ICON_OFF);
    WaitForSingleObject(worker, 3000);
    if (g_bar && IsWindow(g_bar)) DestroyWindow(g_bar);
    ReleaseMutex(single);
    return 0;
}

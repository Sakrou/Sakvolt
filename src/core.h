// Shared state and small helpers.
#pragma once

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

enum { TIMER_POS = 1, TIMER_SOON };
enum { WM_APP_UPDATE = WM_APP + 1, WM_APP_MENU, WM_APP_ICON, WM_APP_DIAG };

// How often a device is read. Everything due within SLACK_MS is read in one go.
enum {
    POLL_MS  = 60000,       // it answered
    RETRY_MS = 15000,       // dongle plugged in, device off: seen soon after it is switched on
    SLOW_MS  = 5 * 60000,   // devices that asking keeps awake or disturbs, Bluetooth LE device away
    DARK_MS  = 4 * 60000,   // screen off: nobody is looking (below LT_GAP, see LogiStep)
    SLACK_MS = 3000,
};
enum { MAX_DEV = 16 };

enum Kind { K_HEADSET, K_MOUSE, K_KEYBOARD, K_GAMEPAD, K_OTHER, K_NONE };  // K_NONE: nothing to show yet
// Segoe Fluent Icons glyphs (same code points in Segoe MDL2 Assets).
static const wchar_t kGlyph[] = { 0xE7F6, 0xE962, 0xE765, 0xE7FC, 0xE702, 0xE996 };
static const wchar_t kBolt = 0xE945;

enum Src { S_HID, S_HPP, S_GATT, S_DEMO, S_PNP, S_XINPUT };  // S_HID: kHidTable entry, S_HPP: Logitech HID++ 2.0, S_DEMO: test build

enum { ID_REFRESH = 1, ID_AUTOSTART, ID_ICON, ID_DIAG, ID_UNINSTALL, ID_QUIT, ID_DEV0 = 100 };

// ---------------------------------------------------------------------------------------
// Shared state
// ---------------------------------------------------------------------------------------

struct Dev {
    wchar_t key[32];     // stable id (used to hide it, in the registry)
    wchar_t name[64];    // display name
    wchar_t path[260];   // interface path (HID / GATT) or instance ID (PnP)
    int     kind;
    int     src;
    int     pct;         // -1 = never read
    bool    approx;      // approximate value (XInput)
    bool    charging;
    bool    online;      // last read succeeded
    bool    seen;        // marked during a rescan
    bool    hidden;      // unticked in the menu
    bool    read;        // read at least once, due is valid
    DWORD   due;         // GetTickCount() of the next read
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
static volatile LONG g_refresh;  // read everything now (menu, screen back on)
static volatile LONG g_audio;    // an audio device came: perhaps a Bluetooth headset, its level follows
static volatile LONG g_dark;     // screen off
static volatile LONG g_diag;     // "Copy diagnostics" asked for
static volatile LONG g_ready;    // first read of every device done

static HINSTANCE g_inst;
static HWND  g_main, g_bar, g_tray;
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

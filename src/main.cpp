// Sakvolt - wireless device battery levels in the Windows 10 / 11 taskbar.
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
//    Cloud II / Alpha / Flight, Corsair VOID / HS, Razer, Audeze, and the ones of kAsk (ask.h):
//    each new device there is a line of data, not code. Protocol facts from HeadsetControl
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
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <dbt.h>
#include <imm.h>
#include <xinput.h>
#include <shellapi.h>
#include "version.h"
#include "rt.h"

#include "core.h"
#include "hid.h"
#include "readers.h"
#include "models.h"
#include "scan.h"
#include "diag.h"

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
        case P_ASK:       return ReadAsk(d.path, m.arg);
        case P_CENTURION: return ReadCenturion(d.path);
        case P_RAZER_HS:  return ReadRazerHs(d.path, m.arg);
        case P_RACE:      return ReadRace(d.path);
        case P_BRAGI:     return ReadBragi(d);
        case P_XENTA:     return ReadXenta(d);
        case P_HX_MOUSE: case P_HX_CLOUD2: case P_HX_ALPHA: case P_HX_ALPHA2: case P_HX_KING: case P_HX_FLIGHT:
            return ReadHyperX(d.path, m.proto);
        default:        return ReadSteelSeries(d.path, m.proto, m.arg);
    }
}

// Time until the next read of a device, after an answer or not.
static DWORD NextRead(const Dev& d, bool ok, int pct) {
    if (d.src == S_GATT) return ok ? POLL_MS : pct == PCT_AWAY ? RETRY_MS : SLOW_MS;
    if (d.src == S_PNP) return POLL_MS;                  // Windows only learns it now and then
    if (d.src == S_HID) {
        const HidModel& m = kHidTable[d.ent];
        if (m.flags & F_SLOW) return ok ? SLOW_MS : POLL_MS;
        if (m.proto == P_PS) return POLL_MS;             // may only be sending its short report
    }
    return ok ? POLL_MS : RETRY_MS;
}

// Reads the devices that are due (all: every one, bt: the Bluetooth ones too). Returns the time until the next one.
static DWORD PollAll(bool all, bool bt) {
    HppDiscover();

    Dev snap[MAX_DEV];
    EnterCriticalSection(&g_lock);
    int n = g_devCount;
    CopyMemory(snap, g_dev, sizeof(Dev) * n);
    LeaveCriticalSection(&g_lock);

    // What Windows already knows first: a dongle whose device is off takes up to a second.
    // The mice that are only listened to take the longest: they come last.
    enum { LISTENED = 0x80 };
    static const BYTE kOrder[] = { S_PNP, S_XINPUT, S_HID, S_HPP, S_GATT, S_HID | LISTENED,
#ifdef SAKVOLT_DEMO
                                   S_DEMO,
#endif
                                 };
    DWORD wait = POLL_MS;
    for (int i = 0; i < n * (int)sizeof(kOrder); ++i) {
        Dev& d = snap[i % n];
        bool listened = d.src == S_HID && kHidTable[d.ent].proto == P_XENTA;
        if ((d.src | (listened ? LISTENED : 0)) != kOrder[i / n]) continue;
        LONG left = (LONG)(d.due - GetTickCount());
        if (!all && !(bt && d.src == S_PNP) && d.read && left > SLACK_MS) { wait = Min(wait, (DWORD)left); continue; }
        Reading r = NoReading();
        switch (d.src) {
            case S_HID:    r = ReadHid(d); break;
            case S_HPP:    r = ReadHpp(d); break;
            case S_GATT:   r = ReadGatt(d.path); break;
            case S_PNP:    r = ReadPnp(d.path); break;
            case S_XINPUT: r = ReadXInput(d.path[0] - '0'); break;
#ifdef SAKVOLT_DEMO
            case S_DEMO:   r = Value((d.path[0] - '0') * 10 + d.path[1] - '0', false); break;
#endif
        }
        DWORD next = NextRead(d, r.ok, r.pct);
        wait = Min(wait, next);
        // Commit each device as soon as it answers: a slow one (BLE, Razer wait) does not
        // delay the others on screen, and the UI thread only wakes up if something changed.
        bool changed = false;
        EnterCriticalSection(&g_lock);
        for (int k = 0; k < g_devCount; ++k) {
            Dev& g = g_dev[k];
            if (lstrcmpW(g.key, d.key)) continue;
            int pct = g.pct;
            // -1: answered without a level, the last one stays. Bluetooth device disconnected:
            // last value known to Windows, shown greyed out.
            if (r.pct >= 0 && (r.ok || d.src == S_PNP)) pct = r.pct;
            bool approx = r.ok ? r.approx : g.approx;
            // No answer: the charging state is unknown. Keeping the old one showed a headset
            // unplugged then switched off as "charging" for good.
            bool chg = r.ok && r.charging;
            changed = !g.read || pct != g.pct || approx != g.approx || chg != g.charging || r.ok != g.online;
            g.pct = pct;
            g.approx = approx;
            g.charging = chg;
            g.online = r.ok;
            g.read = true;
            g.due = GetTickCount() + next;
        }
        LeaveCriticalSection(&g_lock);
        if (changed) PostMessageW(g_main, WM_APP_UPDATE, 0, 0);
    }
    return wait;
}

// Gives the pages only used now and then (startup, scan, menu) back to the system. Not after
// each read: loading them again would cost more than the read itself.
static void Trim() { SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }

static DWORD WINAPI Worker(void*) {
    HANDLE evs[2] = { g_evQuit, g_evWake };
    // Efficiency cores and low frequency: reads never take anything from a game (Windows 10 1709+).
    THREAD_POWER_THROTTLING_STATE eco = { THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED,
                                          THREAD_POWER_THROTTLING_EXECUTION_SPEED };
    SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &eco, sizeof(eco));
    bool first = true;
    DWORD lastPnp = 0, headset = 0;  // headset: GetTickCount() until which its level is waited for
    for (;;) {
        DWORD now = GetTickCount();
        bool trim = false;
        bool all = InterlockedExchange(&g_refresh, 0) != 0;
        if (InterlockedExchange(&g_audio, 0)) headset = (now + 40000) | 1;
        if (headset && (LONG)(headset - now) <= 0) headset = 0;
        if (InterlockedExchange(&g_rescan, 0)) {
            // Let Windows install the other interfaces of the device that just arrived (not at
            // startup, the widget must show at once). One that comes later asks for a new scan.
            if (!first && WaitForSingleObject(g_evQuit, 400) == WAIT_OBJECT_0) break;
            Rescan();
            PostMessageW(g_main, WM_APP_UPDATE, 0, 0);
            lastPnp = now;
            trim = true;
        } else if (all || headset || now - lastPnp >= POLL_MS - SLACK_MS) {
            // Windows only learns the level of a Bluetooth headset some time after it connects,
            // and no HID device shows up then: look for new ones.
            ScanPnp();
            lastPnp = now;
        }
        DWORD wait = PollAll(all, headset != 0);
        if (InterlockedExchange(&g_diag, 0)) Diagnose();
        if (first) {
            InterlockedExchange(&g_ready, 1);
            PostMessageW(g_main, WM_APP_UPDATE, 0, 0);
            first = false;
        }
        if (headset) wait = 5000;
        if (g_dark) wait = DARK_MS;
        if (trim) Trim();
        if (WaitForMultipleObjects(2, evs, FALSE, wait) == WAIT_OBJECT_0) break;
    }
    return 0;
}

// ---------------------------------------------------------------------------------------
// Taskbar widget
// ---------------------------------------------------------------------------------------

struct Item { int kind; int pct; wchar_t text[8]; bool bolt; bool dim; COLORREF color; int x0, xText, xBolt; };

static Item  g_items[MAX_DEV];
static int   g_itemCount;
static wchar_t g_lastSig[256];
static HFONT g_fIcon, g_fText, g_fPad;
static wchar_t g_padGlyph;  // controller drawn with U+1F3AE from Segoe UI Emoji (Xbox-like outline), 0 = not there
static bool  g_light;
static RECT  g_lastPos;
static DWORD g_lastMove, g_moves;  // moves following each other closely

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

// Glyph number of a character above U+FFFF, read in the "cmap" table of the font (format 12:
// groups of { first, last, glyph of the first }). Giving the character itself to GDI would load
// the text shaping engine, 130 KB of memory for one icon.
static DWORD FontDword(HDC dc, DWORD at) {
    BYTE b[4] = {};
    GetFontData(dc, 0x70616D63, at, b, 4);  // "cmap"
    return (DWORD)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
}

static WORD FindGlyph(HDC dc, DWORD c) {
    int tables = FontDword(dc, 0) & 0xFFFF;
    for (int i = 0; i < tables && i < 16; ++i) {
        DWORD at = FontDword(dc, 4 + i * 8 + 4);
        if (FontDword(dc, at) >> 16 != 12) continue;
        DWORD lo = 0, hi = FontDword(dc, at + 12);
        while (lo < hi) {
            DWORD mid = (lo + hi) / 2, g = at + 16 + mid * 12, first = FontDword(dc, g);
            if (c < first) hi = mid;
            else if (c > FontDword(dc, g + 4)) lo = mid + 1;
            else return (WORD)(FontDword(dc, g + 8) + c - first);
        }
    }
    return 0;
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
    g_padGlyph = lstrcmpiW(got, L"Segoe UI Emoji") ? 0 : (wchar_t)FindGlyph(dc, 0x1F3AE);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
}

// Text drawing: DrawTextW costs 128 KB of memory the first time, ExtTextOutW nothing.
// With g_fPad, the text is a glyph number.
static int TextWidth(HDC dc, HFONT f, const wchar_t* t, int n) {
    SIZE s;
    SelectObject(dc, f);
    if (f == g_fPad) GetTextExtentPointI(dc, (LPWORD)t, n, &s);
    else GetTextExtentPoint32W(dc, t, n, &s);
    return s.cx;
}

static void DrawMid(HDC dc, HFONT f, int x, int h, const wchar_t* t, int n) {  // centred in the height
    TEXTMETRICW m;
    SelectObject(dc, f);
    GetTextMetricsW(dc, &m);
    ExtTextOutW(dc, x, (h - m.tmHeight) / 2, f == g_fPad ? ETO_GLYPH_INDEX : 0, nullptr, t, n, nullptr);
}

// Font and character of a device type's icon.
static HFONT IconFont(int kind) { return kind == K_GAMEPAD && g_padGlyph ? g_fPad : g_fIcon; }
static const wchar_t* IconText(int kind) { return kind == K_GAMEPAD && g_padGlyph ? &g_padGlyph : &kGlyph[kind]; }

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
            if (d.kind != order[o] || d.pct < 0 || d.hidden) continue;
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

// Windows 10 taskbar: the window buttons go all the way to the notification area. They are asked
// to stop a little earlier (w pixels), as if one more toolbar was there. Returns their right
// edge without the widget, in taskbar coordinates, -1 on a Windows 11 taskbar.
static HWND g_tasks;
static int  g_tasksCut, g_tasksWas, g_tasksEnd;  // right edges: asked for, asked before that (it may not
                                                 // be applied yet), given by Windows

static int RoomInTasks(int w) {
    RECT r;
    if (!g_tasks || !GetWindowRect(g_tasks, &r)) return -1;
    if (r.right != g_tasksCut && r.right != g_tasksWas) g_tasksEnd = r.right;  // laid out again by Windows
    int cut = g_tasksEnd - w;
    if (cut - r.left < w) cut = g_tasksEnd;  // no room to take
    if (r.right != cut)
        SetWindowPos(g_tasks, nullptr, 0, 0, cut - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    if (cut != g_tasksCut) { g_tasksWas = g_tasksCut; g_tasksCut = cut; }
    POINT p = { g_tasksEnd, 0 };
    ScreenToClient(g_tray, &p);
    return p.x;
}

static void HideBar() {
    if (g_bar) ShowWindow(g_bar, SW_HIDE);
    if (g_lastPos.right) RoomInTasks(0);
    SetRectEmpty(&g_lastPos);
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
    int end = RoomInTasks(w);
    if (end > w && end - w < x) x = end - w;  // left of the weather button too
    x = AvoidOthers(x, w, tc.right) + (int)RegGetDword(L"OffsetX", 0);
    int y = (tc.bottom - h) / 2;
    RECT pos = { x, y, w, h };
    if (EqualRect(&pos, &g_lastPos) && !Disturbed(pos)) return;
    g_lastPos = pos;
    DWORD now = GetTickCount();
    g_moves = now - g_lastMove < 5000 ? g_moves + 1 : 0;
    g_lastMove = now;
    SetWindowPos(g_bar, HWND_TOP, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// --- Fallback: icon in the notification area ---
// Used when there is no room for the widget (vertical taskbar), when Windows refuses it, or
// when asked for in the menu. Shows the lowest level as a number.

// One line per device, for the tooltip of the widget or of the icon.
static void TipText(wchar_t text[1024]) {
    int n = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_devCount && n < 900; ++i) {
        const Dev& d = g_dev[i];
        if (d.pct < 0) continue;
        n += wsprintfW(text + n, TR(L"%s%s : %s%d %%%s%s", L"%s%s: %s%d%%%s%s"), n ? L"\r\n" : L"", d.name, d.approx ? L"~" : L"", d.pct,
                       d.charging ? TR(L" (en charge)", L" (charging)") : L"", d.online ? L"" : TR(L" (en veille)", L" (asleep)"));
    }
    LeaveCriticalSection(&g_lock);
    if (!n) Copy(text, TR(L"Sakvolt : aucune batterie lue pour l'instant", L"Sakvolt: no battery read yet"), 1024);
}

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
    HFONT use = num ? f : g_fIcon;
    HGDIOBJ oldFont = SelectObject(dc, use);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawMid(dc, use, (n - TextWidth(dc, use, t, lstrlenW(t))) / 2, n, t, lstrlenW(t));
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

enum { ICON_OFF, ICON_DRAW };
static void TrayIcon(int what) {
    typedef BOOL (WINAPI* PFN_Notify)(DWORD, NOTIFYICONDATAW*);
    static PFN_Notify notify;  // shell32 is only loaded by those who need the icon
    if (what == ICON_OFF && !g_iconOn) return;
    if (!notify) {
        HMODULE m = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) notify = (PFN_Notify)GetProcAddress(m, "Shell_NotifyIconW");
        if (!notify) return;
    }
    static NOTIFYICONDATAW nd;
    nd.cbSize = sizeof(nd);
    nd.hWnd = g_main;
    nd.uID = 1;
    nd.uFlags = NIF_MESSAGE | NIF_TIP | NIF_ICON;
    nd.uCallbackMessage = WM_APP_ICON;
    wchar_t tip[1024];
    TipText(tip);
    Copy(nd.szTip, tip, 128);
    if (what == ICON_OFF) { notify(NIM_DELETE, &nd); g_iconOn = false; return; }
    nd.hIcon = DrawLevelIcon();
    if (!g_iconOn || !notify(NIM_MODIFY, &nd)) g_iconOn = notify(NIM_ADD, &nd) != FALSE;
    if (nd.hIcon) DestroyIcon(nd.hIcon);
}

static void Render(bool force) {
    EnsureFonts();
    if (IconMode()) {
        HideBar();
        if (BuildItems() || force || !g_iconOn) TrayIcon(ICON_DRAW);
        return;
    }
    if (g_iconOn) { TrayIcon(ICON_OFF); force = true; }
    if (!g_bar) return;
    if (!BuildItems() && !force) { if (g_itemCount) Position(g_lastPos.right, g_lastPos.bottom); return; }

    if (!g_itemCount) { HideBar(); return; }

    RECT tc;
    GetClientRect(g_tray, &tc);
    int h = tc.bottom > 0 ? tc.bottom : MulDiv(48, g_dpi, 96);
    int pad = MulDiv(6, g_dpi, 96), gap = MulDiv(4, g_dpi, 96), sep = MulDiv(12, g_dpi, 96);

    HDC sdc = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(sdc);
    ReleaseDC(nullptr, sdc);

    // Measure.
    HFONT bolt = nullptr;
    int w = pad;
    for (int i = 0; i < g_itemCount; ++i) {
        Item& it = g_items[i];
        it.x0 = w;
        it.xText = w + TextWidth(dc, IconFont(it.kind), IconText(it.kind), 1) + gap;
        w = it.xBolt = it.xText + TextWidth(dc, g_fText, it.text, lstrlenW(it.text));
        if (it.bolt) {
            if (!bolt) bolt = MakeFont(L"Segoe Fluent Icons", L"Segoe MDL2 Assets", MulDiv(12, g_dpi, 96));
            w += TextWidth(dc, bolt, &kBolt, 1);
        }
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
    if (!bmp) { DeleteDC(dc); if (bolt) DeleteObject(bolt); return; }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));  // white-on-black mask, coloured afterwards

    for (int i = 0; i < g_itemCount; ++i) {
        const Item& it = g_items[i];
        DrawMid(dc, IconFont(it.kind), it.x0, h, IconText(it.kind), 1);
        DrawMid(dc, g_fText, it.xText, h, it.text, lstrlenW(it.text));
        if (it.bolt) DrawMid(dc, bolt, it.xBolt, h, &kBolt, 1);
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
    SelectObject(dc, GetStockObject(SYSTEM_FONT));
    DeleteObject(bmp);
    DeleteDC(dc);
    if (bolt) DeleteObject(bolt);
}

// --- Tooltip ---
// A small window of our own, there only while the mouse rests on the widget: the system
// tooltip needs comctl32.dll, more than 100 KB of memory for good.
static HWND    g_tip;
static HFONT   g_tipFont;
static wchar_t g_tipText[1024];
static bool    g_tracking;  // the mouse is over the widget
static bool    g_tipFrame;  // border to draw (Windows 10: the system does not do it)

// Next line of the tooltip text, *n = its length.
static const wchar_t* TipLine(const wchar_t* t, int* n) {
    for (*n = 0; t[*n] && t[*n] != L'\r';) ++*n;
    return t[*n] ? t + *n + 2 : nullptr;
}

static LRESULT CALLBACK TipProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_PAINT) return DefWindowProcW(h, msg, wp, lp);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    if (g_tipFrame) {
        SetBkColor(dc, g_light ? RGB(204, 204, 204) : RGB(80, 80, 80));
        ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &r, nullptr, 0, nullptr);
        InflateRect(&r, -1, -1);
    }
    SetBkColor(dc, g_light ? RGB(249, 249, 249) : RGB(44, 44, 44));
    SetTextColor(dc, g_light ? RGB(27, 27, 27) : RGB(255, 255, 255));
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &r, nullptr, 0, nullptr);
    HGDIOBJ old = SelectObject(dc, g_tipFont);
    TEXTMETRICW m;
    GetTextMetricsW(dc, &m);
    int y = MulDiv(6, g_dpi, 96), n;
    for (const wchar_t *t = g_tipText, *next; t; t = next, y += m.tmHeight) {
        next = TipLine(t, &n);
        ExtTextOutW(dc, MulDiv(9, g_dpi, 96), y, 0, nullptr, t, n, nullptr);
    }
    SelectObject(dc, old);
    EndPaint(h, &ps);
    return 0;
}

static void HideTip() {
    if (!g_tip) return;
    DestroyWindow(g_tip);
    DeleteObject(g_tipFont);
    g_tip = nullptr;
}

static void ShowTip() {
    HideTip();
    TipText(g_tipText);
    g_tipFont = MakeFont(L"Segoe UI Variable Text", L"Segoe UI", MulDiv(12, g_dpi, 96));
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, g_tipFont);
    TEXTMETRICW m;
    GetTextMetricsW(dc, &m);
    int w = 0, h = MulDiv(12, g_dpi, 96), n;
    for (const wchar_t *t = g_tipText, *next; t; t = next, h += m.tmHeight) {
        next = TipLine(t, &n);
        w = Max(w, TextWidth(dc, g_tipFont, t, n));
    }
    w += MulDiv(18, g_dpi, 96);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);

    RECT bar, tray;
    MONITORINFO mi = { sizeof(mi) };
    GetWindowRect(g_bar, &bar);
    GetWindowRect(g_tray, &tray);
    GetMonitorInfoW(MonitorFromWindow(g_tray, MONITOR_DEFAULTTONEAREST), &mi);
    int gap = MulDiv(6, g_dpi, 96);
    int x = Max((int)mi.rcMonitor.left + gap, Min((int)(bar.left + bar.right - w) / 2, (int)mi.rcMonitor.right - w - gap));
    int y = tray.top - h - gap;
    if (y < mi.rcMonitor.top) y = tray.bottom + gap;  // taskbar at the top (Windows 10)
    g_tip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, L"SakvoltTip", nullptr,
                            WS_POPUP, x, y, w, h, nullptr, nullptr, g_inst, nullptr);
    if (!g_tip) { DeleteObject(g_tipFont); return; }
    // Windows 11: rounded corners and border drawn by the system.
    g_tipFrame = true;
    if (HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        typedef HRESULT (WINAPI* PFN_Set)(HWND, DWORD, const void*, DWORD);
        DWORD corner = 3, edge = g_light ? RGB(229, 229, 229) : RGB(60, 60, 60);  // DWMWCP_ROUNDSMALL
        if (PFN_Set set = (PFN_Set)GetProcAddress(dwm, "DwmSetWindowAttribute")) {
            set(g_tip, 33, &corner, sizeof(corner));                       // DWMWA_WINDOW_CORNER_PREFERENCE
            g_tipFrame = FAILED(set(g_tip, 34, &edge, sizeof(edge)));      // DWMWA_BORDER_COLOR
        }
        FreeLibrary(dwm);
    }
    ShowWindow(g_tip, SW_SHOWNOACTIVATE);
}

// ---------------------------------------------------------------------------------------
// Context menu (native Windows 11 menu, system dark/light theme)
// ---------------------------------------------------------------------------------------

typedef int  (WINAPI* PFN_SetPreferredAppMode)(int);
typedef void (WINAPI* PFN_FlushMenuThemes)();
typedef bool (WINAPI* PFN_AllowDarkModeForWindow)(HWND, bool);

static void EnableDarkMenus(HWND hwnd) {
    static bool done;
    if (done) return;
    done = true;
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
static wchar_t g_menuKeys[MAX_DEV][32];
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
        EnterCriticalSection(&g_lock);
        for (int i = 0; i < g_devCount; ++i)
            if (!lstrcmpW(g_dev[i].key, key)) g_dev[i].hidden = !on;
        LeaveCriticalSection(&g_lock);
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
    HideTip();
    EnableDarkMenus(g_main);
    HMENU m = CreatePopupMenu();
    Dev snap[MAX_DEV];
    EnterCriticalSection(&g_lock);
    int n = g_devCount;
    CopyMemory(snap, g_dev, sizeof(Dev) * n);
    LeaveCriticalSection(&g_lock);
    for (int i = 0; i < n; ++i) Copy(g_menuKeys[i], snap[i].key, 32);
    g_menuKeyCount = n;

    int shown = 0;
    for (int i = 0; i < n; ++i) {
        Dev& d = snap[i];
        wchar_t line[128];
        if (d.pct < 0) wsprintfW(line, L"%s\t%s", d.name, d.online ? L"..." : TR(L"hors ligne", L"offline"));
        else wsprintfW(line, TR(L"%s\t%s%d %%%s", L"%s\t%s%d%%%s"), d.name, d.approx ? L"~" : L"", d.pct,
                       d.charging ? L" \x26A1" : d.online ? L"" : TR(L" (veille)", L" (asleep)"));
        AppendMenuW(m, MF_STRING | (d.hidden ? 0 : MF_CHECKED), ID_DEV0 + i, line);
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
    Trim();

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
    else if (cmd == ID_REFRESH) { InterlockedExchange(&g_rescan, 1); InterlockedExchange(&g_refresh, 1); SetEvent(g_evWake); }
    else if (cmd == ID_DIAG) { InterlockedExchange(&g_diag, 1); SetEvent(g_evWake); }
    else if (cmd) ToggleMenuItem(cmd);
}

// ---------------------------------------------------------------------------------------
// Windows
// ---------------------------------------------------------------------------------------

static LRESULT CALLBACK BarProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_MOUSEMOVE:
            if (!g_tracking) {
                TRACKMOUSEEVENT t = { sizeof(t), TME_HOVER | TME_LEAVE, h, HOVER_DEFAULT };
                g_tracking = TrackMouseEvent(&t) != FALSE;
            }
            return 0;
        case WM_MOUSEHOVER:
            if (!g_menu) ShowTip();
            return 0;
        case WM_MOUSELEAVE:
            g_tracking = false;
            HideTip();
            return 0;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            ShowMenu();
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// Windows tells when something moves in the taskbar (icon added next to the clock, content put
// back on top of the widget...): the widget follows at once, without checking all the time.
static HWINEVENTHOOK g_hooks[2];
static bool g_soon;

static void CALLBACK OnTaskbar(HWINEVENTHOOK, DWORD, HWND w, LONG obj, LONG, DWORD, DWORD) {
    if (g_soon || w == g_bar || (obj != OBJID_WINDOW && obj != OBJID_CLIENT)) return;
    if (w != g_tray && w != g_tasks && GetAncestor(w, GA_PARENT) != g_tray) return;
    // Several changes come together: one check. Never a race with a program that insists.
    g_soon = SetTimer(g_main, TIMER_SOON, g_moves < 8 ? 30 : 3000, nullptr) != 0;
}

static void WatchTaskbar() {
    static const DWORD kEv[2][2] = { { EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER }, { EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE } };
    DWORD pid = 0, tid = g_tray ? GetWindowThreadProcessId(g_tray, &pid) : 0;
    bool ok = tid != 0;
    for (int i = 0; i < 2; ++i) {
        if (g_hooks[i]) UnhookWinEvent(g_hooks[i]);
        g_hooks[i] = tid ? SetWinEventHook(kEv[i][0], kEv[i][1], nullptr, OnTaskbar, pid, tid, WINEVENT_OUTOFCONTEXT) : nullptr;
        ok = ok && g_hooks[i];
    }
    // Safety net, grouped by Windows with its other wake-ups.
    SetCoalescableTimer(g_main, TIMER_POS, ok && g_bar ? 30000 : 3000, nullptr, ok && g_bar ? 10000 : 500);
}

static void AttachToTaskbar() {
    HideTip();
    g_tracking = false;
    if (g_bar && IsWindow(g_bar)) DestroyWindow(g_bar);
    g_bar = nullptr;
    g_tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    g_tasks = nullptr;
    // The Windows 11 taskbar keeps the old windows, unused: recognized by its XAML content.
    if (g_tray && !FindWindowExW(g_tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr))
        g_tasks = FindWindowExW(FindWindowExW(g_tray, nullptr, L"ReBarWindow32", nullptr), nullptr, L"MSTaskSwWClass", nullptr);
    if (g_tray)
        g_bar = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, L"SakvoltBar", nullptr,
                                WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1, g_tray, nullptr, g_inst, nullptr);
    WatchTaskbar();
    if (!g_tray) return;
    g_lastSig[0] = 0;
    SetRectEmpty(&g_lastPos);
    Render(g_bar != nullptr);  // no widget (refused): icon instead, tried again by the timer
}

// Something may have moved: back in place, or redrawn if the size of the taskbar changed.
static void Check() {
    RECT tc;
    if (!g_bar || !IsWindow(g_bar)) AttachToTaskbar();
    else if (IconMode() != g_iconOn || GetDpiForWindow(g_tray) != g_dpi) Render(true);
    else if (g_itemCount && !g_iconOn && GetClientRect(g_tray, &tc)) {
        if (tc.bottom != g_lastPos.bottom) Render(true);
        else Position(g_lastPos.right, g_lastPos.bottom);
    }
}

static const GUID kAudioOutGuid = { 0xE6327CAD, 0xDCEC, 0x4949, { 0xAE, 0x8A, 0x99, 0x1E, 0x97, 0x6A, 0x79, 0xD2 } };  // DEVINTERFACE_AUDIO_RENDER
static const GUID kDisplayGuid  = { 0x6FE69556, 0x704A, 0x47A0, { 0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47 } };  // GUID_CONSOLE_DISPLAY_STATE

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
            if (g_tip) ShowTip();
            return 0;
        case WM_TIMER:
            if (wp == TIMER_SOON) { KillTimer(h, TIMER_SOON); g_soon = false; }
            Check();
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
                const DEV_BROADCAST_DEVICEINTERFACE_W* i = (const DEV_BROADCAST_DEVICEINTERFACE_W*)lp;
                bool audio = i->dbcc_devicetype == DBT_DEVTYP_DEVICEINTERFACE && IsEqualGUID(i->dbcc_classguid, kAudioOutGuid);
                InterlockedExchange(audio ? &g_audio : &g_rescan, 1);
                SetEvent(g_evWake);
            }
            return TRUE;
        case WM_POWERBROADCAST:
            if (wp == PBT_POWERSETTINGCHANGE && lp) {
                LONG dark = ((const POWERBROADCAST_SETTING*)lp)->Data[0] == 0;
                if (InterlockedExchange(&g_dark, dark) == dark || dark) return TRUE;
            } else if (wp != PBT_APMRESUMEAUTOMATIC) {
                return TRUE;
            }
            InterlockedExchange(&g_refresh, 1);  // screen back on, PC awake again
            SetEvent(g_evWake);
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

    ImmDisableIME((DWORD)-1);  // no text input here: 100 KB less
    g_inst = inst;
    g_fr = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH;
    InitializeCriticalSection(&g_lock);
    g_evWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_evQuit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_light = SystemLight();
    g_iconWanted = RegGetDword(L"TrayIcon", 0) != 0;
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc = {};
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"SakvoltMain";
    RegisterClassW(&wc);
    wc.lpfnWndProc = BarProc;
    wc.lpszClassName = L"SakvoltBar";
    RegisterClassW(&wc);
    wc.lpfnWndProc = TipProc;
    wc.lpszClassName = L"SakvoltTip";
    wc.style = CS_DROPSHADOW;
    RegisterClassW(&wc);

    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, L"SakvoltMain", kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_main) return 1;
    ChangeWindowMessageFilterEx(g_main, g_msgTaskbarCreated, MSGFLT_ALLOW, nullptr);

    DEV_BROADCAST_DEVICEINTERFACE_W filter = { sizeof(filter), DBT_DEVTYP_DEVICEINTERFACE };
    HidD_GetHidGuid(&filter.dbcc_classguid);
    RegisterDeviceNotificationW(g_main, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    filter.dbcc_classguid = kAudioOutGuid;
    RegisterDeviceNotificationW(g_main, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    RegisterPowerSettingNotification(g_main, &kDisplayGuid, DEVICE_NOTIFY_WINDOW_HANDLE);

    AttachToTaskbar();

    HANDLE worker = CreateThread(nullptr, 64 * 1024, Worker, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    SetEvent(g_evQuit);
    TrayIcon(ICON_OFF);
    HideBar();
    if (g_bar && IsWindow(g_bar)) DestroyWindow(g_bar);
    WaitForSingleObject(worker, 1500);  // end of the exchange with a device
    ReleaseMutex(single);
    return 0;
}

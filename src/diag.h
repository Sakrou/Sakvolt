#pragma once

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
    wchar_t* list = Interfaces(guid);
    if (!list) return;
    for (const wchar_t* path = list; *path; path += lstrlenW(path) + 1) {
        HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES a = { sizeof(a) };
        HIDP_CAPS c = {};
        PHIDP_PREPARSED_DATA pp;
        HidD_GetAttributes(h, &a);
        if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &c); HidD_FreePreparsedData(pp); }
        bool usb = false;
        PathVid(path, &usb);
        wchar_t name[128] = {}, where[16] = L"-";
        if (usb && !HidD_GetProductString(h, name, 127 * sizeof(wchar_t))) name[0] = 0;
        CloseHandle(h);
        for (const wchar_t* q = path; *q; ++q)  // "mi_02&col03"
            if ((q[0] == L'&' || q[0] == L'#') && ((q[1] | 32) == 'm' || (q[1] | 32) == 'c') && ((q[2] | 32) == 'i' || (q[2] | 32) == 'o')) {
                lstrcpynW(where, q + 1, 12);
                for (wchar_t* z = where; *z; ++z) if (*z == L'#') { *z = 0; break; }
                break;
            }
        Put(L"  %04X:%04X %s %04X:%04X in %u out %u feature %u %s\r\n", a.VendorID, a.ProductID, where, c.UsagePage, c.Usage,
            c.InputReportByteLength, c.OutputReportByteLength, c.FeatureReportByteLength, usb ? name : L"(not USB)");
    }
    VirtualFree(list, 0, MEM_RELEASE);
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
            d.charging ? L" charging" : L"", d.online ? L"" : L" no answer", d.hidden ? L" unticked" : L"");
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

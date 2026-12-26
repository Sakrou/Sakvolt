#pragma once

// ---------------------------------------------------------------------------------------
// Device discovery (worker thread only, writes under g_lock)
// ---------------------------------------------------------------------------------------

static Dev* FindOrAdd(const wchar_t* key) {
    for (int i = 0; i < g_devCount; ++i)
        if (!lstrcmpW(g_dev[i].key, key)) return &g_dev[i];
    if (g_devCount >= MAX_DEV) return nullptr;
    Dev* d = &g_dev[g_devCount++];
    ZeroMemory(d, sizeof(*d));
    Copy(d->key, key, 32);
    d->hidden = IsHidden(key);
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
        d->read = false;
        d->ent = (BYTE)ent;
        d->pid = pid;
        d->slot = slot;
        d->feat = feat;
        d->ftype = ftype;
    }
    LeaveCriticalSection(&g_lock);
}

// Present interfaces of a device class: strings one after the other, an empty one at the end.
// To release with VirtualFree.
static wchar_t* Interfaces(const GUID& cls) {
    for (int i = 0; i < 3; ++i) {  // the list may grow between the two calls
        ULONG n = 0;
        if (CM_Get_Device_Interface_List_SizeW(&n, (LPGUID)&cls, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || n < 2) return nullptr;
        wchar_t* l = (wchar_t*)VirtualAlloc(nullptr, n * sizeof(wchar_t), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!l) return nullptr;
        if (CM_Get_Device_Interface_ListW((LPGUID)&cls, nullptr, l, n, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS) return l;
        VirtualFree(l, 0, MEM_RELEASE);
    }
    return nullptr;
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
    wchar_t* list = Interfaces(hidGuid);
    if (!list) return;
    for (const wchar_t* path = list; *path; path += lstrlenW(path) + 1) {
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
                ParentOf(path, &parent))
                if (HppRx* x = HppRxFor(parent, a.ProductID)) Copy(x->sht, path, 200);
            continue;
        }
        if (e < 0) continue;
        const HidModel& m = kHidTable[e];
        const wchar_t* name = own[0] ? own : m.name ? m.name : m.kind == K_KEYBOARD ? TR(L"Clavier sans fil", L"Wireless keyboard") : TR(L"Souris sans fil", L"Wireless mouse");
        int kind = own[0] && KindFromName(own) == K_KEYBOARD ? K_KEYBOARD : m.kind;
        wchar_t key[64];
        if (m.proto == P_HPP) {
            DEVINST parent;
            if (lstrlenW(path) < 200 && ParentOf(path, &parent))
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
    VirtualFree(list, 0, MEM_RELEASE);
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
    CharUpperW(addr);  // Windows does not always write it the same way
    wsprintfW(key, L"bt_%s", addr);
}

static void ScanGatt() {
    wchar_t* list = Interfaces(kBatteryServiceGuid);
    if (!list) return;
    for (const wchar_t* path = list; *path; path += lstrlenW(path) + 1) {
        DEVINST node;
        if (!NodeOf(path, &node)) continue;
        // The GATT service is a child of the BTHLE\DEV_xxx node that holds the device name.
        wchar_t name[64] = L"Bluetooth", id[260];
        DEVINST parent;
        bool hasParent = CM_Get_Parent(&parent, node, 0) == CR_SUCCESS;
        if (!hasParent || !DevNodeName(parent, name, 64))
            DevNodeName(node, name, 64);
        if (CM_Get_Device_IDW(hasParent ? parent : node, id, 260, 0) != CR_SUCCESS) continue;
        wchar_t key[64];
        BtKey(id, key);
        if (KeySeen(key)) continue;  // already covered by the PnP property (cheaper)
        AddDev(key, name, path, KindFromName(name), S_GATT);
    }
    VirtualFree(list, 0, MEM_RELEASE);
}

static void ScanPnp() {
    static const wchar_t* const kEnums[] = { L"BTHENUM", L"BTHLE" };
    for (const wchar_t* en : kEnums) {
        ULONG n = 0;
        if (CM_Get_Device_ID_List_SizeW(&n, en, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || n < 2) continue;
        wchar_t* list = (wchar_t*)VirtualAlloc(nullptr, (n + 512) * sizeof(wchar_t), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!list) continue;
        if (CM_Get_Device_ID_ListW(en, list, n + 511, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) list[0] = 0;
        for (const wchar_t* id = list; *id; id += lstrlenW(id) + 1) {
            DEVINST node;  // only the devices that are there have one
            if (CM_Locate_DevNodeW(&node, (DEVINSTID_W)id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;
            DEVPROPTYPE t;
            BYTE v;
            ULONG sz = sizeof(v);
            if (CM_Get_DevNode_PropertyW(node, &kBtBatteryKey, &t, &v, &sz, 0) != CR_SUCCESS) continue;
            wchar_t name[64] = L"Bluetooth";
            DevNodeName(node, name, 64);
            wchar_t key[64];
            BtKey(id, key);  // same key as GATT: a single device if both exist
            if (!KeySeen(key)) AddDev(key, name, id, KindFromName(name), S_PNP);
        }
        VirtualFree(list, 0, MEM_RELEASE);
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
#ifdef SAKVOLT_DEMO  // devices for tests/run_windows.ps1, never in a release
    AddDev(L"demo_mouse", L"Demo mouse", L"80", K_MOUSE, S_DEMO);
    AddDev(L"demo_headset", L"Demo headset", L"45", K_HEADSET, S_DEMO);
    AddDev(L"demo_pad", L"Demo controller", L"15", K_GAMEPAD, S_DEMO);
#endif

    for (int i = 0; i < 4 && !HasKind(K_GAMEPAD); ++i) {
        if (!ReadXInput(i).ok) continue;
        wchar_t key[16];
        wsprintfW(key, L"xinput_%d", i);
        AddDev(key, TR(L"Manette Xbox", L"Xbox controller"), key + 7, K_GAMEPAD, S_XINPUT);
    }
    EnterCriticalSection(&g_lock);
    // Remove what has disappeared.
    int w = 0;
    for (int i = 0; i < g_devCount; ++i)
        if (g_dev[i].seen) g_dev[w++] = g_dev[i];
    g_devCount = w;
    LeaveCriticalSection(&g_lock);
}


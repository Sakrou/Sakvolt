// Sakvolt - batterie des peripheriques sans fil dans la barre des taches Windows 11.
//
// Objectif : le minimum absolu de RAM / CPU / GPU.
//  - Win32 pur, pas de framework, pas de STL, pas d'exceptions, pas d'allocation dynamique
//    (sauf le bitmap du widget).
//  - Deux threads : le thread UI ne fait que dessiner (il ne bloque jamais, car sa file
//    d'entree est attachee a celle d'explorer.exe via la fenetre enfant de la barre des
//    taches) ; le thread "worker" fait les entrees/sorties HID / Bluetooth puis dort.
//  - Interrogation toutes les 60 s (15 s tant qu'un appareil present n'a pas encore repondu),
//    reveil immediat sur branchement / debranchement d'un appareil HID.
//  - Redessin uniquement quand une valeur affichee change.
//
// Appareils geres :
//  - Casques Logitech G PRO / PRO X / PRO X 2 (dongle Lightspeed, HID++ tension -> %).
//  - Souris Scyrox V6/V8 (VID 3554) et V6S/V8S (VID 395A) via le dongle 8K.
//  - Tout appareil Bluetooth LE exposant le "Battery Service" GATT (0x180F) : manettes Xbox
//    recentes, souris, claviers, casques BLE...
//  - Appareils Bluetooth classiques dont Windows connait la batterie (propriete PnP).
//  - Repli XInput (niveau approximatif) pour une manette Xbox non trouvee autrement.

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

template <class T> static inline T Min(T a, T b) { return a < b ? a : b; }
template <class T> static inline T Max(T a, T b) { return a > b ? a : b; }

// ---------------------------------------------------------------------------------------
// Constantes
// ---------------------------------------------------------------------------------------

static const wchar_t kAppName[]   = L"Sakvolt";
static const wchar_t kRegKey[]    = L"Software\\Sakvolt";
static const wchar_t kRunKey[]    = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

enum { WM_APP_UPDATE = WM_APP + 1 };
enum { TIMER_POS = 1 };
enum { POLL_MS = 60000, POLL_PENDING_MS = 15000, POS_CHECK_MS = 3000 };
enum { MAX_DEV = 16 };

enum Kind { K_HEADSET, K_MOUSE, K_KEYBOARD, K_GAMEPAD, K_OTHER };
// Glyphes de la police Segoe Fluent Icons (identiques dans Segoe MDL2 Assets).
static const wchar_t kGlyph[] = { 0xE7F6, 0xE962, 0xE765, 0xE7FC, 0xE702 };
static const wchar_t kBolt = 0xE945;

enum Src { S_LOGI, S_SCY1, S_SCY2, S_GATT, S_PNP, S_XINPUT };

enum { ID_REFRESH = 1, ID_AUTOSTART, ID_QUIT, ID_DEV0 = 100 };

// ---------------------------------------------------------------------------------------
// Etat partage
// ---------------------------------------------------------------------------------------

struct Dev {
    wchar_t key[64];     // identifiant stable (masquage dans le registre)
    wchar_t name[64];    // nom affiche
    wchar_t path[260];   // chemin d'interface (HID / GATT) ou ID d'instance (PnP)
    int     kind;
    int     src;
    int     pct;         // -1 = jamais lu
    bool    approx;      // valeur approximative (XInput)
    bool    charging;
    bool    online;      // derniere lecture reussie
    bool    seen;        // marque pendant un rescan
    DWORD   nextTry;     // GetTickCount() avant lequel on ne reessaie pas (BLE absent)
};

static CRITICAL_SECTION g_lock;
static Dev   g_dev[MAX_DEV];
static int   g_devCount;

static HANDLE g_evWake, g_evQuit;
static volatile LONG g_rescan = 1;

static HINSTANCE g_inst;
static HWND  g_main, g_bar, g_tray, g_tip;
static UINT  g_msgTaskbarCreated;

// ---------------------------------------------------------------------------------------
// Petits utilitaires (sans CRT)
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

// Interpolation lineaire sur une table tension (mV, decroissante) -> pourcentage.
static int Interp(const int* mv, const int* pct, int n, int v) {
    if (v >= mv[0]) return pct[0];
    for (int i = 0; i < n - 1; ++i)
        if (v >= mv[i + 1])
            return pct[i + 1] + (v - mv[i + 1]) * (pct[i] - pct[i + 1]) / (mv[i] - mv[i + 1]);
    return pct[n - 1];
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

// ---------------------------------------------------------------------------------------
// HID : entrees/sorties avec delai (overlapped)
// ---------------------------------------------------------------------------------------

struct Hid {
    HANDLE h;
    HANDLE ev;
    USHORT inLen, outLen;
};

static bool HidOpen(Hid& d, const wchar_t* path) {
    d.h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (d.h == INVALID_HANDLE_VALUE) return false;
    d.ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    d.inLen = d.outLen = 0;
    PHIDP_PREPARSED_DATA pp;
    if (HidD_GetPreparsedData(d.h, &pp)) {
        HIDP_CAPS c;
        if (HidP_GetCaps(pp, &c) == HIDP_STATUS_SUCCESS) { d.inLen = c.InputReportByteLength; d.outLen = c.OutputReportByteLength; }
        HidD_FreePreparsedData(pp);
    }
    return true;
}

static void HidClose(Hid& d) {
    CloseHandle(d.ev);
    CloseHandle(d.h);
}

// Envoie un rapport de sortie (longueur ajustee a celle du descripteur).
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

// Lit des rapports d'entree jusqu'a ce que match() accepte, ou jusqu'au delai.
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
// Fournisseurs de batterie
// ---------------------------------------------------------------------------------------

struct Reading { int pct; bool charging; bool ok; };

// Logitech G PRO / PRO X / PRO X 2 : HID++ "long" (0x11), fonction 0x06 0x0D -> tension.
// Protocole et calibrage repris de HeadsetControl (Sapd/HeadsetControl, GPL-3.0).
static Reading ReadLogitech(const wchar_t* path) {
    Reading r = { -1, false, false };
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE req[20] = { 0x11, 0xFF, 0x06, 0x0D };
    BYTE rx[64];
    if (HidWrite(d, req, sizeof(req)) &&
        HidReadMatch(d, rx, sizeof(rx), 600, [](const BYTE* b, DWORD n) {
            return n >= 7 && b[0] == 0x11 && b[1] == 0xFF && ((b[2] == 0x06 && b[3] == 0x0D) || b[2] == 0xFF);
        })) {
        if (rx[2] != 0xFF) {
            // Courbe de decharge officielle de Logitech (G Hub : pro_headset/pro_x_wireless_headset_battery.xml,
            // PID 0x0ABA), ramenee a 15 points. La table de HeadsetControl etait trop pessimiste sous 50 %.
            static const int mv[]  = { 4102, 4046, 3993, 3915, 3838, 3789, 3758, 3736, 3707, 3661, 3644, 3548, 3426, 3343, 3293 };
            static const int pct[] = {  100,   95,   90,   80,   70,   60,   50,   40,   30,   20,   15,   10,    5,    2,    0 };
            int v = (rx[4] << 8) | rx[5];
            if (v >= 3000) {
                r.pct = Interp(mv, pct, 15, v);
                r.charging = rx[6] == 0x03;
                r.ok = true;
            }
        }
        // b[2] == 0xFF : dongle present mais casque eteint.
    }
    HidClose(d);
    return r;
}

// Scyrox V6/V8 (1re generation, VID 3554) : rapport 0x08 de 17 octets, somme des 17 octets = 0x55.
// Reponse a 0x04 : [6] = % firmware, [7] = sur USB, [8..9] = tension mV (big-endian).
// Table tension -> % de l'appli officielle (reprise de ApidriuC/BateriaPerifericos et
// zzy6-a/ScyroxTray).
static int ScyroxCurve(int mv) {
    static const int c[] = { 3050, 3420, 3480, 3540, 3600, 3660, 3720, 3760, 3800, 3840, 3880,
                             3920, 3940, 3960, 3980, 4000, 4020, 4040, 4060, 4080, 4110 };
    if (mv <= c[0]) return 0;
    if (mv >= c[20]) return 100;
    int i = 1;
    while (mv > c[i]) ++i;
    return (i - 1) * 5 + (mv - c[i - 1]) * 5 / (c[i] - c[i - 1]);
}

static BYTE Scy1Sum(const BYTE* b) {
    int s = 0;
    for (int i = 0; i < 16; ++i) s += b[i];
    return (BYTE)(0x55 - s);
}

static Reading ReadScyrox1(const wchar_t* path) {
    Reading r = { -1, false, false };
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE req[17] = { 0x08, 0x04 };
    req[16] = Scy1Sum(req);
    BYTE rx[64];
    for (int attempt = 0; attempt < 2 && !r.ok; ++attempt) {
        if (!HidWrite(d, req, sizeof(req))) break;
        if (!HidReadMatch(d, rx, sizeof(rx), 600, [](const BYTE* b, DWORD n) {
                return n >= 17 && b[0] == 0x08 && b[1] == 0x04 && b[16] == Scy1Sum(b);
            })) continue;
        int fw = rx[6];
        if (fw > 100) continue;
        bool usb = rx[7] != 0;
        int mv = (rx[8] << 8) | rx[9];
        // Sur USB la tension monte avec le courant de charge : on retire ~35 mV.
        r.pct = mv == 0 ? fw : usb ? (fw >= 100 ? 100 : ScyroxCurve(mv - 35)) : ScyroxCurve(mv);
        r.charging = usb && r.pct < 100;
        r.ok = true;
    }
    // Pas de reponse : souris en veille / eteinte (le dongle, lui, est la).
    HidClose(d);
    return r;
}

// Scyrox V6S/V8S (2e generation, VID 395A) : rapport 0x08 de 64 octets, somme en dernier octet.
// Commande [0x2E, 0x00, 0x03] -> [4] = %, [5] = en charge, [6] = connectee.
static Reading ReadScyrox2(const wchar_t* path) {
    Reading r = { -1, false, false };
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

// --- Bluetooth LE : Battery Service GATT (0x180F), caracteristique Battery Level (0x2A19) ---
// API Win32 de BluetoothApis.dll, chargee a la demande (declarations minimales, absentes
// des en-tetes MinGW).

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
    Reading r = { -1, false, false };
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

// --- Bluetooth (classique et LE) : batterie connue de Windows (propriete PnP du peripherique) ---
// C'est la valeur qu'affiche Parametres > Bluetooth. Lecture dans le cache PnP : aucune I/O radio.
// Les manettes Xbox en BLE passent par la : le pilote HID garde le service GATT 0x180F pour lui.
static const DEVPROPKEY kBtBatteryKey = { { 0x104EA319, 0x6EE2, 0x4701, { 0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5 } }, 2 };
// Booleen "connecte" pose par la pile Bluetooth sur le noeud BTHENUM / BTHLE\DEV_xxx.
static const DEVPROPKEY kBtConnectedKey = { { 0x83DA6326, 0x97A6, 0x4088, { 0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29 } }, 15 };

// pct = derniere valeur connue de Windows ; ok = appareil connecte (sinon : en veille, valeur grisee).
static Reading ReadPnp(const wchar_t* instanceId) {
    Reading r = { -1, false, false };
    DEVINST di;
    if (CM_Locate_DevNodeW(&di, (DEVINSTID_W)instanceId, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return r;
    DEVPROPTYPE t;
    BYTE v = 0;
    ULONG sz = sizeof(v);
    if (CM_Get_DevNode_PropertyW(di, &kBtBatteryKey, &t, &v, &sz, 0) != CR_SUCCESS || t != DEVPROP_TYPE_BYTE || v > 100)
        return r;
    r.pct = v;
    DEVPROP_BOOLEAN c = DEVPROP_TRUE;  // propriete absente : on considere l'appareil connecte
    sz = sizeof(c);
    CM_Get_DevNode_PropertyW(di, &kBtConnectedKey, &t, (PBYTE)&c, &sz, 0);
    r.ok = c != DEVPROP_FALSE;
    return r;
}

// --- XInput (repli) : niveau grossier vide / faible / moyen / plein ---
typedef DWORD (WINAPI* PFN_XBatt)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);
static PFN_XBatt pXBatt;

static Reading ReadXInput(int index) {
    Reading r = { -1, false, false };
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
    return r;
}

// ---------------------------------------------------------------------------------------
// Decouverte des appareils (thread worker uniquement, sous g_lock pour les ecritures)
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

static void AddDev(const wchar_t* key, const wchar_t* name, const wchar_t* path, int kind, int src) {
    EnterCriticalSection(&g_lock);
    if (Dev* d = FindOrAdd(key)) {
        Copy(d->name, name, 64);
        Copy(d->path, path, 260);
        d->kind = kind;
        d->src = src;
        d->seen = true;
        d->nextTry = 0;
    }
    LeaveCriticalSection(&g_lock);
}

static bool HasKind(int kind) {
    for (int i = 0; i < g_devCount; ++i)
        if (g_dev[i].kind == kind && g_dev[i].src != S_XINPUT) return true;
    return false;
}

static void ScanHid() {
    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO set = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA ifd = { sizeof(ifd) };
    union { SP_DEVICE_INTERFACE_DETAIL_DATA_W d; BYTE raw[sizeof(DWORD) + 520 * sizeof(wchar_t)]; } det;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hidGuid, i, &ifd); ++i) {
        det.d.cbSize = sizeof(det.d);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, &det.d, sizeof(det), nullptr, nullptr)) continue;
        const wchar_t* path = det.d.DevicePath;
        // Filtre rapide sur le chemin avant toute ouverture.
        bool logi = ContainsI(path, L"vid_046d"), s1 = ContainsI(path, L"vid_3554"), s2 = ContainsI(path, L"vid_395a");
        if (!logi && !s1 && !s2) continue;
        HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES a = { sizeof(a) };
        HIDP_CAPS c = {};
        PHIDP_PREPARSED_DATA pp;
        bool okA = HidD_GetAttributes(h, &a);
        if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &c); HidD_FreePreparsedData(pp); }
        CloseHandle(h);
        if (!okA) continue;
        wchar_t key[64];
        if (a.VendorID == 0x046D && c.UsagePage == 0xFF43 && c.Usage == 0x0202) {
            const wchar_t* name = nullptr;
            switch (a.ProductID) {
                case 0x0AA7: name = L"Logitech G PRO"; break;
                case 0x0AAA: case 0x0ABA: name = L"Logitech G PRO X Wireless"; break;
                case 0x0AFB: case 0x0AFC: name = L"Logitech G PRO X 2"; break;
            }
            if (!name) continue;
            wsprintfW(key, L"logi_%04x", a.ProductID);
            AddDev(key, name, path, K_HEADSET, S_LOGI);
        } else if (a.VendorID == 0x3554 && (a.ProductID == 0xF5F7 || a.ProductID == 0xF5F6) &&
                   c.UsagePage == 0xFF02 && c.Usage == 0x0002 && c.OutputReportByteLength == 17) {
            AddDev(L"scyrox", L"Scyrox", path, K_MOUSE, S_SCY1);
        } else if (a.VendorID == 0x395A && (a.ProductID == 0x000E || a.ProductID == 0x000B || a.ProductID == 0x000C) &&
                   c.UsagePage == 0xFF00 && c.OutputReportByteLength == 64) {
            AddDev(L"scyrox", L"Scyrox", path, K_MOUSE, S_SCY2);
        }
    }
    SetupDiDestroyDeviceInfoList(set);
}

static bool DevNodeName(DEVINST di, wchar_t* out, ULONG cch) {
    DEVPROPTYPE t;
    ULONG sz = cch * sizeof(wchar_t);
    if (CM_Get_DevNode_PropertyW(di, &DEVPKEY_Device_FriendlyName, &t, (PBYTE)out, &sz, 0) == CR_SUCCESS) return true;
    sz = cch * sizeof(wchar_t);
    return CM_Get_DevNode_PropertyW(di, &DEVPKEY_NAME, &t, (PBYTE)out, &sz, 0) == CR_SUCCESS;
}

// Cle stable d'un appareil Bluetooth : son adresse, prise dans l'ID d'instance.
// BTHLE\DEV_14CB6595F798\...  ou  BTHENUM\{...}\7&...&0&0022486C1A2B_C00000000
// Deux appareils de meme nom (ex. deux manettes Xbox appairees) restent distincts.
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

static bool KeySeen(const wchar_t* key) {
    for (int k = 0; k < g_devCount; ++k)
        if (g_dev[k].seen && !lstrcmpW(g_dev[k].key, key)) return true;
    return false;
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
        // Le service GATT est un enfant du noeud BTHLE\DEV_xxx qui porte le nom de l'appareil.
        wchar_t name[64] = L"Bluetooth", id[260];
        DEVINST parent;
        bool hasParent = CM_Get_Parent(&parent, dd.DevInst, 0) == CR_SUCCESS;
        if (!hasParent || !DevNodeName(parent, name, 64))
            DevNodeName(dd.DevInst, name, 64);
        if (CM_Get_Device_IDW(hasParent ? parent : dd.DevInst, id, 260, 0) != CR_SUCCESS) continue;
        wchar_t key[64];
        BtKey(id, key);
        if (KeySeen(key)) continue;  // deja couvert par la propriete PnP (moins couteux)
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
            BtKey(id, key);  // meme cle que GATT : un seul appareil si les deux existent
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
    ScanPnp();   // avant GATT : la valeur de Windows est gratuite, GATT reste pour les autres BLE
    ScanGatt();

    EnterCriticalSection(&g_lock);
    if (!HasKind(K_GAMEPAD)) {
        for (int i = 0; i < 4; ++i) {
            Reading r = ReadXInput(i);
            if (!r.ok) continue;
            wchar_t key[16];
            wsprintfW(key, L"xinput_%d", i);
            if (Dev* d = FindOrAdd(key)) {
                Copy(d->name, L"Manette Xbox", 64);
                d->kind = K_GAMEPAD;
                d->src = S_XINPUT;
                d->path[0] = (wchar_t)('0' + i);
                d->path[1] = 0;
                d->seen = true;
            }
        }
    }
    // Retire ce qui a disparu.
    int w = 0;
    for (int i = 0; i < g_devCount; ++i)
        if (g_dev[i].seen) g_dev[w++] = g_dev[i];
    g_devCount = w;
    LeaveCriticalSection(&g_lock);
}

// Retourne true si un appareil present n'a encore jamais donne de valeur.
static bool PollAll() {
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
        Reading r = { -1, false, false };
        switch (d.src) {
            case S_LOGI:   r = ReadLogitech(d.path); break;
            case S_SCY1:   r = ReadScyrox1(d.path); break;
            case S_SCY2:   r = ReadScyrox2(d.path); break;
            case S_GATT:   r = ReadGatt(d.path); break;
            case S_PNP:    r = ReadPnp(d.path); break;
            case S_XINPUT: r = ReadXInput(d.path[0] - '0'); break;
        }
        d.online = r.ok;
        d.nextTry = 0;
        if (r.ok) {
            d.pct = r.pct;
            d.charging = r.charging;
            d.approx = d.src == S_XINPUT;
        } else if (d.src == S_GATT) {
            d.nextTry = GetTickCount() + 5 * 60000;  // appareil BLE absent : on le laisse tranquille 5 min
        } else if (d.src == S_PNP && r.pct >= 0) {
            d.pct = r.pct;  // deconnecte : derniere valeur connue de Windows, affichee grisee
            d.charging = false;
        }
        if (!r.ok && d.pct < 0 && d.src != S_GATT && d.src != S_PNP) pending = true;
    }

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < g_devCount; ++k)
            if (!lstrcmpW(g_dev[k].key, snap[i].key)) {
                g_dev[k].pct = snap[i].pct;
                g_dev[k].charging = snap[i].charging;
                g_dev[k].online = snap[i].online;
                g_dev[k].approx = snap[i].approx;
                g_dev[k].nextTry = snap[i].nextTry;
            }
    LeaveCriticalSection(&g_lock);
    return pending;
}

static DWORD WINAPI Worker(void*) {
    HANDLE evs[2] = { g_evQuit, g_evWake };
    for (;;) {
        if (InterlockedExchange(&g_rescan, 0)) {
            // Laisse le temps a Windows de finir d'installer l'interface qui vient d'arriver.
            if (WaitForSingleObject(g_evQuit, 1500) == WAIT_OBJECT_0) break;
            Rescan();
        }
        bool pending = PollAll();
        PostMessageW(g_main, WM_APP_UPDATE, 0, 0);
        // Rend les pages inutilisees au systeme entre deux lectures.
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        if (WaitForMultipleObjects(2, evs, FALSE, pending ? POLL_PENDING_MS : POLL_MS) == WAIT_OBJECT_0) break;
    }
    return 0;
}

// ---------------------------------------------------------------------------------------
// Widget de la barre des taches
// ---------------------------------------------------------------------------------------

struct Item { int kind; wchar_t text[8]; bool bolt; bool dim; COLORREF color; int x0, x1; };

static Item  g_items[MAX_DEV];
static int   g_itemCount;
static wchar_t g_lastSig[256];
static UINT  g_dpi;
static HFONT g_fIcon, g_fText, g_fPad;
static bool  g_padEmoji;  // manette dessinee avec le U+1F3AE de Segoe UI Emoji (contour facon Xbox)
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
    // GDI rend la police emoji en monochrome : on obtient le contour de manette moderne,
    // dans le meme style trait que le casque et la souris de Segoe Fluent.
    g_fPad = MakeFont(L"Segoe UI Emoji", nullptr, MulDiv(16, dpi, 96));
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, g_fPad);
    wchar_t got[LF_FACESIZE];
    GetTextFaceW(dc, LF_FACESIZE, got);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    g_padEmoji = !lstrcmpiW(got, L"Segoe UI Emoji");
}

// Police et texte de l'icone d'un type d'appareil.
static const wchar_t kPadEmoji[] = { 0xD83C, 0xDFAE, 0 };  // U+1F3AE
static HFONT IconFont(int kind) { return kind == K_GAMEPAD && g_padEmoji ? g_fPad : g_fIcon; }
static const wchar_t* IconText(int kind, int* len) {
    if (kind == K_GAMEPAD && g_padEmoji) { *len = 2; return kPadEmoji; }
    *len = 1;
    return &kGlyph[kind];
}

// Construit la liste a afficher. Renvoie false si rien n'a change depuis le dernier rendu.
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
            wsprintfW(it.text, d.approx ? L"~%d%%" : L"%d%%", d.pct);
            it.bolt = d.charging;
            it.dim = !d.online;
            it.color = d.pct <= 15 && !d.charging ? (g_light ? RGB(196, 43, 28) : RGB(255, 153, 164))
                                                  : (g_light ? RGB(0, 0, 0) : RGB(255, 255, 255));
            if (sl < 230) sl += wsprintfW(sig + sl, L"%d%s%d%d|", it.kind, it.text, it.bolt, it.dim);
        }
    LeaveCriticalSection(&g_lock);
    sl += wsprintfW(sig + sl, L"%u%d", g_dpi, g_light);
    if (!lstrcmpW(sig, g_lastSig)) return false;
    Copy(g_lastSig, sig, 256);
    return true;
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
    x += (int)RegGetDword(L"OffsetX", 0);
    int y = (tc.bottom - h) / 2;
    RECT pos = { x, y, w, h };
    if (EqualRect(&pos, &g_lastPos)) return;
    g_lastPos = pos;
    SetWindowPos(g_bar, HWND_TOP, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void Render(bool force) {
    if (!g_bar) return;
    EnsureFonts();
    if (!BuildItems() && !force) { if (g_itemCount) Position(g_lastPos.right, g_lastPos.bottom); return; }

    if (!g_itemCount) { ShowWindow(g_bar, SW_HIDE); SetRectEmpty(&g_lastPos); return; }

    RECT tc;
    GetClientRect(g_tray, &tc);
    int h = tc.bottom > 0 ? tc.bottom : MulDiv(48, g_dpi, 96);
    int pad = MulDiv(6, g_dpi, 96), gap = MulDiv(4, g_dpi, 96), sep = MulDiv(12, g_dpi, 96);

    HDC sdc = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(sdc);
    ReleaseDC(nullptr, sdc);

    // Mesure.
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
    SetTextColor(dc, RGB(255, 255, 255));  // masque blanc sur noir, colore ensuite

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

    // Masque -> pixels premultiplies. Alpha minimum 1 pour que le fond reste cliquable.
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
    static wchar_t text[1024];
    int n = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_devCount && n < 900; ++i) {
        Dev& d = g_dev[i];
        if (d.pct < 0) continue;
        n += wsprintfW(text + n, L"%s%s : %s%d %%%s%s", n ? L"\r\n" : L"", d.name, d.approx ? L"~" : L"", d.pct,
                       d.charging ? L" (en charge)" : L"", d.online ? L"" : L" (en veille)");
    }
    LeaveCriticalSection(&g_lock);
    if (!n) Copy(text, kAppName, 1024);
    TOOLINFOW ti = { sizeof(ti) };
    ti.hwnd = g_main;
    ti.uId = (UINT_PTR)g_bar;
    ti.lpszText = text;
    SendMessageW(g_tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
}

// ---------------------------------------------------------------------------------------
// Menu contextuel (menu natif Windows 11, theme sombre/clair du systeme)
// ---------------------------------------------------------------------------------------

typedef int  (WINAPI* PFN_SetPreferredAppMode)(int);
typedef void (WINAPI* PFN_FlushMenuThemes)();
typedef bool (WINAPI* PFN_AllowDarkModeForWindow)(HWND, bool);

static void EnableDarkMenus(HWND hwnd) {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    // Exports non documentes (par ordinal), stables depuis Windows 10 1903.
    auto setMode = (PFN_SetPreferredAppMode)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (PFN_FlushMenuThemes)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    auto allow = (PFN_AllowDarkModeForWindow)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    if (setMode) setMode(1);  // AllowDark : suit le theme systeme
    if (allow) allow(hwnd, true);
    if (flush) flush();
}

// Menu ouvert : les cases a cocher (appareils, demarrage) basculent sans refermer le menu.
// Un hook WH_MSGFILTER intercepte le clic / Entree / Espace sur ces lignes pendant la boucle modale.
static HMENU g_menu;
static HHOOK g_menuHook;
static wchar_t g_menuKeys[MAX_DEV][64];
static int g_menuKeyCount;

static bool ToggleMenuItem(UINT id) {
    bool on;
    if (id == ID_AUTOSTART) {
        on = !AutostartEnabled();
        SetAutostart(on);
    } else if (id >= ID_DEV0 && id < (UINT)(ID_DEV0 + g_menuKeyCount)) {
        const wchar_t* key = g_menuKeys[id - ID_DEV0];
        on = IsHidden(key);  // masque -> devient affiche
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
        if (pos >= 0 && ToggleMenuItem(GetMenuItemID(g_menu, pos))) return TRUE;  // avale : le menu reste ouvert
    }
    return CallNextHookEx(g_menuHook, code, wp, lp);
}

static void ShowMenu() {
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
        if (d.pct < 0) wsprintfW(line, L"%s\t%s", d.name, d.online ? L"..." : L"hors ligne");
        else wsprintfW(line, L"%s\t%s%d %%%s", d.name, d.approx ? L"~" : L"", d.pct,
                       d.charging ? L" \x26A1" : d.online ? L"" : L" (veille)");
        AppendMenuW(m, MF_STRING | (IsHidden(d.key) ? 0 : MF_CHECKED), ID_DEV0 + i, line);
        ++shown;
    }
    if (!shown) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"Aucun appareil d\x00E9tect\x00E9");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_REFRESH, L"Actualiser");
    AppendMenuW(m, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, L"Lancer au d\x00E9marrage");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_QUIT, L"Quitter");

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

    // Repli si le hook n'a pas pu etre pose : la commande arrive ici, le menu est deja ferme.
    if (cmd == ID_QUIT) DestroyWindow(g_main);
    else if (cmd == ID_REFRESH) { InterlockedExchange(&g_rescan, 1); SetEvent(g_evWake); }
    else if (cmd == ID_AUTOSTART) SetAutostart(!AutostartEnabled());
    else if (cmd >= ID_DEV0 && cmd < ID_DEV0 + n) { SetHidden(snap[cmd - ID_DEV0].key, !IsHidden(snap[cmd - ID_DEV0].key)); Render(true); }
}

// ---------------------------------------------------------------------------------------
// Fenetres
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
    if (!g_bar) return;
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
    if (msg == g_msgTaskbarCreated && msg) {  // explorer.exe a redemarre
        g_dpi = 0;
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
            else if (g_itemCount) { EnsureFonts(); if (!BuildItems()) Position(g_lastPos.right, g_lastPos.bottom); else Render(true); }
            return 0;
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
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    g_inst = inst;
    InitializeCriticalSection(&g_lock);
    g_evWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_evQuit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_light = SystemLight();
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
    WaitForSingleObject(worker, 3000);
    if (g_bar && IsWindow(g_bar)) DestroyWindow(g_bar);
    ReleaseMutex(single);
    return 0;
}

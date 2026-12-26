#pragma once

// ---------------------------------------------------------------------------------------
// Battery providers
// ---------------------------------------------------------------------------------------

// Frame decoders (pure functions, tested by tests/test_decode.cpp).
#include "decode.h"
#include "ask.h"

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
    return HidTalk(d, req, len, out, 1000, [&m](const BYTE* b, int n) {
        if (n < m.minLen) return false;
        for (int i = 0; i < 4; ++i)
            if (m.at[i] >= 0 && b[m.at[i]] != m.val[i]) return false;
        return true;
    });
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
    P_ASK,         // chain of questions, arg = its first line in kAsk
    P_HX_MOUSE,    // HyperX Pulsefire Haste 2 Wireless
    P_CENTURION,   // Logitech G522 / G325 / PRO X 3, ASTRO A20 X
    P_RAZER_HS,    // Razer headset, arg = RZH_xxx
    P_RACE,        // Airoha dongle: Audeze Maxwell, AKG N9, Skullcandy
    P_BRAGI,       // Corsair receiver (mouse, keyboard)
    P_XENTA,       // Attack Shark and co: listened to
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
    } else if (proto == P_HX_ALPHA2 || proto == P_HX_MOUSE) {
        // Request [cmd, sub] -> reply [cmd + 1, sub, ...], picked out of unrelated traffic.
        BYTE req[64] = { 0x52, 0x01 };
        n = HidAsk(d, req, sizeof(req), b, Want{ 3, { 0, 1, -1, -1 }, { 0x53, 0x01 } });
        // The mouse gives a false level for a few seconds after it wakes up: next time then.
        static bool away;
        bool woke = away && proto == P_HX_MOUSE;
        if (proto == P_HX_MOUSE) away = !HxAlpha2Online(b, n);
        if (HxAlpha2Online(b, n) && !woke) {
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

// --- Devices of kAsk: a chain of questions. ---
static bool AskOne(Hid& d, const Ask& a, BYTE* out) {
    BYTE f[1024] = {};
    int io = a.flags & A_IO;
    if (io == A_FEAT || io == A_FEATIN) {
        if (d.featLen < a.len || d.featLen > sizeof(f)) return false;
        AskRequest(a, f, d.featLen);
        HidD_FlushQueue(d.h);
        if (!HidD_SetFeature(d.h, f, d.featLen)) return false;
        if (io == A_FEATIN) return HidTalk(d, nullptr, 0, out, 800, [&a](const BYTE* b, int n) { return AskIsAnswer(a, b, n); }) > 0;
        for (int i = 0; i < 8; ++i) {
            Sleep(a.wait * 10);
            ZeroMemory(f, d.featLen);
            f[0] = a.req[0];
            if (!HidD_GetFeature(d.h, f, d.featLen)) return false;
            if (!AskIsAnswer(a, f, d.featLen)) continue;
            CopyMemory(out, f, Min<int>(d.featLen, 128));
            return true;
        }
        return false;
    }
    if (d.outLen > 128) return false;
    int len = AskRequest(a, f, d.outLen);
    if (io == A_SEND) {
        if (!HidWrite(d, f, len)) return false;
        Sleep(a.wait * 10);
        return true;
    }
    return HidTalk(d, f, len, out, 1000, [&a](const BYTE* b, int n) { return AskIsAnswer(a, b, n); }) > 0;
}

static Reading ReadAsk(const wchar_t* path, int first) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    for (const Ask* a = &kAsk[first];; ++a) {
        BYTE b[128] = {};
        if (!AskOne(d, *a, b) || ((a->flags & A_IO) != A_SEND && !AskApply(*a, b, &r)) || !(a->flags & A_MORE)) break;
    }
    HidClose(d);
    return r;
}

// Receivers shared by several models: name and kind of the device behind it, once it answered.
static void Identify(const wchar_t* key, const wchar_t* name, int kind) {
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_devCount; ++i)
        if (!lstrcmpW(g_dev[i].key, key)) {
            Copy(g_dev[i].name, name, 64);
            g_dev[i].kind = kind;
        }
    LeaveCriticalSection(&g_lock);
}

// --- Logitech "Centurion" headsets, see CentReply. ---
static int CentAsk(Hid& d, BYTE bridge, BYTE feat, BYTE fn, WORD param, bool hasParam, BYTE* out) {
    BYTE q[64] = { 0x50, 0x23 };
    BYTE* p = q + 4;
    if (bridge) {
        *p++ = bridge;
        *p++ = 0x10 | CENT_SW;
        *p++ = 0;
        *p++ = hasParam ? 5 : 3;
        *p++ = 0;
    }
    *p++ = feat;
    *p++ = fn | CENT_SW;
    if (hasParam) { *p++ = param >> 8; *p++ = (BYTE)param; }
    q[2] = (BYTE)(p - q - 3);
    BYTE b[128] = {};
    int par = 0, st = CENT_OTHER;
    if (HidTalk(d, q, sizeof(q), b, 1000, [&](const BYTE* r, int n) {
            st = CentReply(r, n, bridge, feat, fn, &par);
            return st != CENT_OTHER;
        }) < 0 || st != CENT_DATA) return -1;
    CopyMemory(out, b + par, 3);
    return 0;
}

static Reading ReadCenturion(const wchar_t* path) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    BYTE a[3], b[3], c[3];
    // Root feature (index 0): where are the bridge (receiver) and the battery (headset)?
    if (!CentAsk(d, 0, 0, 0, 0x0003, true, a) && a[0] &&
        !CentAsk(d, a[0], 0, 0, 0x0104, true, b) && b[0] &&
        !CentAsk(d, a[0], b[0], 0, 0, false, c))
        r = DecodeCenturion(c);
    HidClose(d);
    return r;
}

// --- Razer headsets. Facts from OpenRazer pull requests 2794, 2882, 2899, 2974. ---
enum { RZH_02, RZH_02_COUNT, RZH_V3, RZH_V3PRO, RZH_V3X };

static void RazerHsRequest(BYTE q[64], BYTE route, BYTE cmd, BYTE seq, BYTE zeros) {
    ZeroMemory(q, 64);
    q[0] = 0x02;
    q[2] = 0x60 | (seq & 0x1F);
    q[6] = 0x04 + zeros;
    q[9] = route;
    q[10] = cmd;
    q[62] = Xor(q, 0, 61);
}

static int RazerHsGet(Hid& d, BYTE cmd, int arg) {
    for (int i = 0; i < 2; ++i) {
        BYTE q[64], b[128];
        RazerHsRequest(q, 0x80, cmd, arg == RZH_02_COUNT ? (BYTE)(GetTickCount() >> 4) : 0, arg == RZH_V3PRO && cmd == 0x21);
        int v = RZH_OTHER;
        if (HidTalk(d, q, 64, b, 800, [&](const BYTE* r, int n) { return (v = RazerHsValue(r, n, q)) != RZH_OTHER; }) < 0) return -1;
        if (v != RZH_BUSY) return v;
        Sleep(50);
    }
    return -1;
}

static int RazerV3xGet(Hid& d, BYTE cmd) {
    if (d.featLen != 64) return -1;
    for (int i = 0; i < 4; ++i) {
        BYTE q[64] = { 0x07, 0, (BYTE)(GetTickCount() >> 4), 0, 0, 0, 0x02, 0x07, cmd }, b[64] = { 0x07 };
        q[62] = Xor(q, 3, 60);
        if (!HidD_SetFeature(d.h, q, 64)) return -1;
        Sleep(60);
        if (!HidD_GetFeature(d.h, b, 64)) return -1;
        int v = RazerV3xValue(b, q);
        if (v != RZH_BUSY) return v;
        Sleep(50);
    }
    return -1;
}

static Reading ReadRazerHs(const wchar_t* path, int arg) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    if (arg == RZH_V3 || arg == RZH_V3PRO) {
        // The receiver only passes requests on after these two, addressed to itself.
        BYTE q[64];
        RazerHsRequest(q, 0x00, 0x02, 0, 0);
        HidWrite(d, q, 64);
        Sleep(3);
        RazerHsRequest(q, 0x00, 0x2A, 0, 0);
        HidWrite(d, q, 64);
        Sleep(3);
    }
    bool x = arg == RZH_V3X;
    int l = x ? RazerV3xGet(d, 0x80) : RazerHsGet(d, 0x21, arg);
    if (l >= 1 && l <= 100) r = Value(l, (x ? RazerV3xGet(d, 0x84) : RazerHsGet(d, 0x2A, arg)) == 1);
    HidClose(d);
    return r;
}

// --- Airoha dongles, see RaceLevel. The answer is fetched, not sent. ---
static Reading ReadRace(const wchar_t* path) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, path)) return r;
    // Without a headset the Maxwell's dongle calls itself "... Dongle".
    wchar_t name[128] = {};
    HidD_GetProductString(d.h, name, 127 * sizeof(wchar_t));
    int n = lstrlenW(name);
    if (d.inLen >= 16 && d.inLen <= 64 && !(n > 6 && !lstrcmpiW(name + n - 6, L"dongle"))) {
        BYTE q[62] = { 0x06, 0x07, 0x80, 0x05, 0x5A, 0x03, 0x00, 0xD6, 0x0C }, b[64], s[256];
        for (int i = 0; i < 8; ++i) {  // what it still holds from before
            b[0] = 0x07;
            if (!HidD_GetInputReport(d.h, b, d.inLen) || !b[1]) break;
        }
        int got = 0, l = -1;
        if (HidWrite(d, q, sizeof(q)))
            for (int i = 0; i < 16 && l == -1; ++i) {
                Sleep(60);
                b[0] = 0x07;
                if (!HidD_GetInputReport(d.h, b, d.inLen) || b[0] != 0x07) continue;
                int k = Min<int>(b[1], d.inLen - 3);
                if (got + k > (int)sizeof(s)) break;
                CopyMemory(s + got, b + 3, k);
                l = RaceLevel(s, got += k);
            }
        if (l > 0) r = Value(l, false);  // 0: just switched on
    }
    HidClose(d);
    return r;
}

// --- Corsair receivers: the first device linked to it. ---
static int BragiGet(Hid& d, BYTE target, BYTE prop) {
    BYTE q[4] = { 0x00, target, 0x02, prop }, b[128];
    return HidTalk(d, q, 4, b, 500, [target](const BYTE* r, int n) { return BragiIs(r, n, target); }) < 0 ? -1 : BragiValue(b);
}

// iCUE may be asking too and the answer does not say what it answers: two alike are needed.
static int BragiSure(Hid& d, BYTE target, BYTE prop, int max, int apart) {
    int was = -1000;
    for (int i = 0; i < 3; ++i) {
        int v = BragiGet(d, target, prop);
        if (v < 0) return -1;
        if (v >= 1 && v <= max) {
            if (v - was <= apart && was - v <= apart) return v;
            was = v;
        }
    }
    return -1;
}

struct CorsairName { WORD pid; const wchar_t* name; };
static const CorsairName kCorsair[] = {
    { 0x1B7E, L"Corsair Dark Core RGB Pro SE" }, { 0x1B80, L"Corsair Dark Core RGB Pro" }, { 0x1B4C, L"Corsair Ironclaw RGB Wireless" },
    { 0x2B32, L"Corsair Ironclaw Wireless SE" }, { 0x1B5E, L"Corsair Harpoon RGB Wireless" }, { 0x2B2E, L"Corsair Harpoon V2 Wireless" },
    { 0x1B98, L"Corsair Sabre RGB Pro Wireless" }, { 0x1BB5, L"Corsair M65 RGB Ultra Wireless" }, { 0x1BD6, L"Corsair M65 RGB Ultra Wireless" },
    { 0x1BF1, L"Corsair M75 Wireless" }, { 0x2B08, L"Corsair M75 Wireless" }, { 0x1BF2, L"Corsair M75 Air" },
    { 0x1BDB, L"Corsair Scimitar RGB Elite Wireless" }, { 0x2B22, L"Corsair Scimitar Elite SE Wireless" },
    { 0x1BB8, L"Corsair Nightsabre Wireless" }, { 0x1BB2, L"Corsair Darkstar Wireless" }, { 0x1BFB, L"Corsair M55 Wireless" },
    { 0x1B6E, L"Corsair K57 RGB Wireless" }, { 0x1BAB, L"Corsair K100 Air Wireless" }, { 0x1BB6, L"Corsair K70 Pro Mini Wireless" },
    { 0x1BD3, L"Corsair K70 Pro Mini Wireless" }, { 0x2B02, L"Corsair K70 Core TKL Wireless" }, { 0x2B10, L"Corsair K65 Plus Wireless" },
    { 0x2B11, L"Corsair K65 Plus Wireless" }, { 0x2B23, L"Corsair K65 Plus Wireless" }, { 0x2B04, L"Corsair MAKR 75" },
};

static Reading ReadBragi(const Dev& dev) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, dev.path)) return r;
    int linked = BragiGet(d, 0x08, BRAGI_LINKED);
    if (linked < 0) linked = 0x0E;       // it does not say: slots 1 to 3
    if (!(linked & 0xFE)) linked = 0x02;
    for (int slot = 1; slot < 8; ++slot) {
        if (!(linked >> slot & 1)) continue;
        BYTE target = (BYTE)(0x08 | slot);
        int l = BragiSure(d, target, BRAGI_LEVEL, 1000, 10);
        if (l < 0) continue;
        r = Value(Max(l / 10, 1), BragiSure(d, target, BRAGI_POWER, 3, 0) == 1);
        if (!dev.read || !dev.online) {
            int pid = BragiSure(d, target, BRAGI_PRODUCT, 0xFFFE, 0);
            for (const CorsairName& c : kCorsair)
                if (c.pid == pid) Identify(dev.key, c.name, ContainsI(c.name, L" K") || pid == 0x2B04 ? K_KEYBOARD : K_MOUSE);
        }
        break;
    }
    HidClose(d);
    return r;
}

// --- Attack Shark and co: nothing is sent. Two reports alike, as the first one after the mouse
// wakes up always says 100 %. Takes 2 to 4 s, so PollAll keeps it for the end. ---
static Reading ReadXenta(const Dev& dev) {
    Reading r = NoReading();
    Hid d;
    if (!HidOpen(d, dev.path)) return r;
    BYTE a[128] = {}, b[128];
    for (int i = 0; i < 4 && !r.ok; ++i) {
        if (HidTalk(d, nullptr, 0, b, 2600, XentaIs) < 0) break;
        if (i && a[1] == b[1] && a[3] == b[3] && a[4] == b[4]) {
            r = DecodeXenta(b);
            if (XentaBrand(b[1])) Identify(dev.key, XentaBrand(b[1]), K_MOUSE);
            break;
        }
        CopyMemory(a, b, 5);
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

// "Connected" boolean set by the Bluetooth stack on the BTHENUM / BTHLE\DEV_xxx node.
static const DEVPROPKEY kBtConnectedKey = { { 0x83DA6326, 0x97A6, 0x4088, { 0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29 } }, 15 };

static bool BtConnected(DEVINST di) {
    DEVPROPTYPE t;
    DEVPROP_BOOLEAN c = DEVPROP_TRUE;  // property missing: treat the device as connected
    ULONG sz = sizeof(c);
    CM_Get_DevNode_PropertyW(di, &kBtConnectedKey, &t, (PBYTE)&c, &sz, 0);
    return c != DEVPROP_FALSE;
}

enum { PCT_AWAY = -2 };  // Bluetooth LE device not connected: nothing was asked

static Reading ReadGatt(const wchar_t* path) {
    Reading r = NoReading();
    DEVINST dev;  // asking an absent device would block for 8 s
    if (ParentOf(path, &dev) && !BtConnected(dev)) { r.pct = PCT_AWAY; return r; }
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
    r.ok = BtConnected(di);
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

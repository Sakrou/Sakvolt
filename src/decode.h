// decode.h - pure battery frame decoders: bytes in, Reading out. No I/O, no allocation,
// no global state, so they can be fed sample frames by tests/test_decode.cpp.
// Included once by main.cpp (after <windows.h>, for BYTE).
//
// Frames are given the way hidapi hands them over (and HeadsetControl indexes them): without
// the leading report ID 0 of devices that do not number their reports.
// Sources: HeadsetControl (Sapd/HeadsetControl), Linux hid-steelseries-arctis.c and
// hid-playstation.c, Linux-Arctis-Manager, openrazer, Solaar, Logitech G Hub battery curves.

#ifndef SAKVOLT_DECODE_H
#define SAKVOLT_DECODE_H

// pct: 0..100, or -1 with ok = true: the device answered but gave no level (keep the last one).
struct Reading { int pct; bool charging; bool ok; bool approx; };

static inline Reading NoReading() { Reading r = { -1, false, false, false }; return r; }
static inline Reading Value(int pct, bool charging) { Reading r = { pct, charging, true, false }; return r; }

static inline int Clamp100(int v) { return v < 0 ? 0 : v > 100 ? 100 : v; }

// Linear interpolation on a voltage table (mV, descending) -> percentage. The percentage
// column may go either way (the "topping" charge curve rises while the voltage falls).
static int Interp(const int* mv, const int* pct, int n, int v) {
    if (v >= mv[0]) return pct[0];
    for (int i = 0; i < n - 1; ++i)
        if (v >= mv[i + 1])
            return pct[i + 1] + (v - mv[i + 1]) * (pct[i] - pct[i + 1]) / (mv[i] - mv[i + 1]);
    return pct[n - 1];
}

// ---------------------------------------------------------------------------------------
// Logitech wireless headsets: HID++ long report [0x11, 0xFF, feature, function, ...].
// Answer: [4..5] = mV (big-endian), [6] = flags of feature 0x1F20 (ADC measurement, Solaar):
// bit 0 = measurement valid, bit 1 = charging. HeadsetControl tests 0x01 / 0x03, same result.
// [2] == 0xFF: dongle present but headset off. Below the lowest calibrated voltage the
// reading is invalid (HeadsetControl).
// ---------------------------------------------------------------------------------------
struct Curve { const int* mv; const int* pct; int n; };
struct LogiHs { BYTE feat, fn; Curve curve; Curve charge, topping; };

// G PRO / PRO X / PRO X 2: Logitech's own curves (G Hub pro_headset/
// pro_x_wireless_headset_battery.xml, PID 0x0ABA), reduced to a few points.
// Discharge: rest voltage. HeadsetControl's 6-point table was too pessimistic below 50 %.
static const int kProMv[]   = { 4102, 4046, 3993, 3915, 3838, 3789, 3758, 3736, 3707, 3661, 3644, 3548, 3426, 3343, 3293 };
static const int kProPct[]  = {  100,   95,   90,   80,   70,   60,   50,   40,   30,   20,   15,   10,    5,    2,    0 };
// Charging, constant-current phase: the charge current lifts the voltage (4.0 V = 20 %).
static const int kProChgMv[]  = { 4269, 4224, 4164, 4117, 4078, 4049, 4029, 4001, 3942, 3903, 3749, 3444 };
static const int kProChgPct[] = {   86,   80,   70,   60,   50,   40,   30,   20,   10,    5,    2,    0 };
// Charging, topping phase (constant voltage): the voltage falls back while it fills up.
static const int kProTopMv[]  = { 4273, 4257, 4241, 4224, 4218, 4208 };
static const int kProTopPct[] = {   87,   90,   93,   96,   98,  100 };
// Other models: HeadsetControl calibrations (no charge curve known: discharge curve).
static const int kG533Mv[]  = { 4200, 3850, 3790, 3750, 3680, 3330 };
static const int kG535Mv[]  = { 4175, 3817, 3766, 3730, 3664, 3310 };
static const int kG6Pct[]   = {  100,   50,   30,   20,    5,    0 };
static const int kG633Mv[]  = { 4100, 3950, 3850, 3750, 3650, 3500, 3300, 3150 };
static const int kG633Pct[] = {  100,   80,   60,   40,   20,   10,    5,    0 };

enum { LH_PRO, LH_G533, LH_G535, LH_G633 };
static const LogiHs kLogiHs[] = {
    { 0x06, 0x0D, { kProMv, kProPct, 15 }, { kProChgMv, kProChgPct, 12 }, { kProTopMv, kProTopPct, 6 } },
    { 0x07, 0x01, { kG533Mv, kG6Pct, 6 }, {}, {} },
    { 0x05, 0x0D, { kG535Mv, kG6Pct, 6 }, {}, {} },
    { 0x08, 0x0A, { kG633Mv, kG633Pct, 8 }, {}, {} },   // G633 / G635 / G733 / G933 / G935
};

// The answer to our request, or the "headset off" error of the dongle.
static bool LogiHsIsAnswer(const BYTE* b, int n, const LogiHs& m) {
    return n >= 7 && b[0] == 0x11 && b[1] == 0xFF && ((b[2] == m.feat && b[3] == m.fn) || b[2] == 0xFF);
}

// One voltage sample in mV, or -1 (headset off, no valid measurement, below the table).
static int LogiHsVolt(const BYTE* b, int n, const LogiHs& m, bool* chg) {
    if (!LogiHsIsAnswer(b, n, m) || b[2] == 0xFF || !(b[6] & 0x01)) return -1;
    int v = (b[4] << 8) | b[5];
    if (v < m.curve.mv[m.curve.n - 1]) return -1;
    *chg = (b[6] & 0x02) != 0;
    return v;
}

// Voltage -> level, over time. The headset only gives a voltage, and the same battery shows a
// different one while it charges, right after it is unplugged, or when the sound gets louder
// (20 mV = 10 points in the middle of the curve). So: average the voltage, and let the shown
// level move only the way and at the speed a real battery does.
//  - Charging: never down, at most 1 point a minute.
//  - On battery: never up (unless the voltage has said so for 15 minutes), at most 2 points
//    a minute down. This absorbs the charge that lingers in the voltage after unplugging.
//  - First minutes after switching on: nothing known yet, follow the voltage.
struct LogiTrack {
    WORD  pid;
    bool  valid, chg;
    bool  free;          // level still a guess: follow the voltage
    int   mv16;          // averaged voltage, mV x 16
    int   raw;           // last voltage sample, mV (diagnostics)
    int   top;           // highest voltage of this charge
    int   pct;
    DWORD start, last;   // first / last sample since the headset was switched on
    DWORD since;         // last time the cable was plugged or unplugged
    DWORD step;          // last time pct was allowed to move
    DWORD high;          // since when the voltage says more than pct
    DWORD full;          // since when the voltage is that of a full battery on its cable
};

enum { LT_GAP = 5 * 60000, LT_SETTLE = 10 * 60000, LT_STEP = 50000, LT_RELAX = 20 * 60000, LT_HIGH = 15 * 60000, LT_FULL = 5 * 60000 };

static int LogiStep(LogiTrack& t, const LogiHs& m, int mv, bool chg, DWORD now) {
    bool fresh = !t.valid || now - t.last > LT_GAP;
    if (fresh) { t.valid = t.free = true; t.start = t.step = now; }
    if (fresh || chg != t.chg) {
        t.chg = chg;
        t.mv16 = mv * 16;
        t.top = 0;
        t.since = t.high = t.full = now;
    } else {
        t.mv16 += (mv * 16 - t.mv16) / (chg || now - t.since < LT_RELAX ? 4 : 8);
    }
    t.raw = mv;
    t.last = now;
    int v = (t.mv16 + 8) / 16;
    if (v > t.top) t.top = v;

    int pct = Interp(m.curve.mv, m.curve.pct, m.curve.n, v);
    if (chg && m.charge.n) {
        // Constant voltage phase: only once the voltage has been seen falling from its top.
        bool topping = m.topping.n && t.top >= m.topping.mv[m.topping.n - 1] && t.top - v >= 10;
        const Curve& c = topping ? m.topping : m.charge;
        pct = Interp(c.mv, c.pct, c.n, v);
    }
    pct = Clamp100(pct);
    if (pct <= t.pct + 4 || now - t.since < LT_RELAX) t.high = now;  // cable just unplugged: not yet
    if (chg || v < m.curve.mv[0] + 40) t.full = now;

    if (fresh) { t.pct = pct; return pct; }
    if (!chg && now - t.start > LT_SETTLE) t.free = false;
    if (t.free) {
        // Charging: the voltage is still climbing, never below what was shown.
        if (pct > t.pct || !chg) t.pct = pct;
        t.step = now;
        return t.pct;
    }
    int n = (int)((now - t.step) / LT_STEP);  // whole minutes since the last move
    if (!n) return t.pct;
    t.step = now;
    if (pct < t.pct && !chg) t.pct = t.pct - pct > 2 * n ? t.pct - 2 * n : pct;
    else if (pct > t.pct && (chg || now - t.high > LT_HIGH)) t.pct = pct - t.pct > n ? t.pct + n : pct;
    if (now - t.full > LT_FULL) t.pct = 100;  // charge finished, cable still plugged
    return t.pct;
}

// ---------------------------------------------------------------------------------------
// SteelSeries
// ---------------------------------------------------------------------------------------

// Arctis 1 / 7X / 7P: 06 12 -> [06 12 status battery%], status 0x01 = headset off.
static Reading DecodeArctis1(const BYTE* b, int n) {
    if (n < 4 || b[0] != 0x06 || b[1] != 0x12 || b[2] == 0x01) return NoReading();
    return Value(Clamp100(b[3]), false);
}

// Arctis 7 (2017 / 2019): 06 14 -> [06 14 03] when the headset is linked (Linux driver),
// then 06 18 -> [06 18 battery%] (sometimes above 100: capped).
static bool Arctis7Linked(const BYTE* b, int n) { return n >= 3 && b[0] == 0x06 && b[1] == 0x14 && b[2] == 0x03; }
static Reading DecodeArctis7(const BYTE* b, int n) {
    if (n < 3 || b[0] != 0x06 || b[1] != 0x18) return NoReading();
    return Value(Clamp100(b[2]), false);
}

// Arctis 9: 00 20 -> [AA 01 ? level charging], level 0x64..0x9A. Anything else (0x55, 0x03)
// = headset off (Linux driver).
static Reading DecodeArctis9(const BYTE* b, int n) {
    if (n < 5 || b[0] != 0xAA || b[1] != 0x01) return NoReading();
    return Value(Clamp100((b[3] - 0x64) * 100 / (0x9A - 0x64)), b[4] == 0x01);
}

// Arctis Pro Wireless: 41 AA -> [status], 0x02 = headset off; 40 AA -> [level 0..4].
static bool ArctisProOnline(const BYTE* b, int n) { return n >= 1 && b[0] != 0x02; }
static Reading DecodeArctisPro(const BYTE* b, int n) {
    if (n < 1 || b[0] > 4) return NoReading();
    return Value(b[0] * 25, false);
}

// Nova family status: 00 B0 -> [B0 link ...], link 0x03 = headset connected (Linux driver,
// Linux-Arctis-Manager: 0 / 1 not paired, 2 paired but off). Charging state 1 = charging,
// 2 = plugged in, full, 3 = on battery.
enum { NV_7PLUS, NV_7_STEPS, NV_7_PCT, NV_5 };
static Reading DecodeNova(const BYTE* b, int n, int variant) {
    if (n < 5 || b[0] != 0xB0 || b[1] != 0x03) return NoReading();
    switch (variant) {
        case NV_7PLUS:                 // Arctis 7+: [2] = 0..4, [3] = charging
        case NV_7_STEPS: return Value(Clamp100(b[2] * 25), b[3] == 0x01);   // Nova 7, 1st firmware
        case NV_7_PCT:   return b[2] <= 100 ? Value(b[2], b[3] == 0x01) : NoReading();  // Nova 7 gen 2
        default:         return b[3] <= 100 ? Value(b[3], b[4] == 0x01) : NoReading();  // Nova 5, Nova 3P
    }
}

// Arctis Nova Pro Wireless base station: 06 B0 -> [06 B0 .. [6] = 0..8 .. [15] = state],
// state 0x01 = headset off, 0x02 = charging by cable.
static Reading DecodeNovaPro(const BYTE* b, int n) {
    if (n < 16 || b[0] != 0x06 || b[1] != 0xB0 || b[15] == 0x01 || b[6] > 8) return NoReading();
    return Value(b[6] * 100 / 8, b[15] == 0x02);
}

// Arctis Nova Pro Omni hub: 01 B0 -> [01 B0 .. [6] = % .. [15] = state] (same states).
static Reading DecodeNovaOmni(const BYTE* b, int n) {
    if (n < 16 || b[0] != 0x01 || b[1] != 0xB0 || b[15] == 0x01 || b[6] > 100) return NoReading();
    return Value(b[6], b[15] == 0x02);
}

// Arctis GameBuds / GameBuds X dongle: 00 B0 -> [B0 btL btR left right left% right% ...],
// bud status 0x03 = out of the case and connected (0x02 = docked, off). The lower of the two
// active buds is shown; no charging state (a docked bud is off). HeadsetControl and
// Linux-Arctis-Manager agree on this layout.
static Reading DecodeGameBuds(const BYTE* b, int n) {
    if (n < 7 || b[0] != 0xB0) return NoReading();
    int pct = -1;
    if (b[3] == 0x03 && b[5] <= 100) pct = b[5];
    if (b[4] == 0x03 && b[6] <= 100 && (pct < 0 || b[6] < pct)) pct = b[6];
    return pct < 0 ? NoReading() : Value(pct, false);
}

// Aerox 3 / 5 / 9, Prime, Prime Mini Wireless dongles: D2 -> [D2 level], bit 7 = charging, then
// 1..21 in steps of 5 % (rivalcfg, Aerox_5). An off mouse answers [40 FF].
static Reading DecodeSsMouse(const BYTE* b, int n) {
    int l = n >= 2 && b[0] == 0xD2 ? b[1] & 0x7F : 0;
    if (l < 1 || l > 21) return NoReading();
    return Value((l - 1) * 5, (b[1] & 0x80) != 0);
}

// Rival 3 Wireless, Rival 650: AA 01 -> [% ? charging] (rivalcfg, battery_checker).
static Reading DecodeSsRival(const BYTE* b, int n) {
    if (n < 3 || b[0] < 1 || b[0] > 100) return NoReading();
    return Value(b[0], b[2] != 0);
}

// ---------------------------------------------------------------------------------------
// HyperX
// ---------------------------------------------------------------------------------------

// Cloud II Wireless, Kingston revision (0951:1718): 62-byte request [06 00 02 00 9A 00 00 68
// 4A 8E 0A 00 00 00 BB cmd]; answer [0B 00 BB cmd ...]. cmd 02: [7] = %, cmd 03: [4] == 1
// charging (HeadsetControl, HyperHeadset).
static bool HxKingIs(const BYTE* b, int n, BYTE cmd) { return n >= 8 && b[0] == 0x0B && b[2] == 0xBB && b[3] == cmd; }
static Reading DecodeHxKing(const BYTE* level, int nl, const BYTE* chg, int nc) {
    if (!HxKingIs(level, nl, 0x02) || level[7] > 100) return NoReading();
    return Value(level[7], HxKingIs(chg, nc, 0x03) && chg[4] == 0x01);
}

// Cloud Flight: 21 FF 05 -> [21 FF 05 hi lo], raw value hi:lo (big-endian). 0 = headset off
// (cloud-flight-tray). Above 0x100B = charging, no level (HeadsetControl; HyperHeadset and
// cloud-flight-tray agree from 0x1014). Level: the HyperHeadset step table, top end moved to
// 4096 as measured by cloud-flight-tray (3970..4093 held at 100 % for hours otherwise).
static const int kFlightMv[]  = { 4096, 3960, 3940, 3910, 3890, 3860, 3840, 3824, 3804, 3794, 3784,
                                  3774, 3764, 3754, 3744, 3732, 3704, 3674, 3584, 3328, 3200 };
static const int kFlightPct[] = {  100,   95,   90,   85,   80,   75,   70,   65,   60,   55,   50,
                                    45,   40,   35,   30,   25,   20,   15,   10,    5,    0 };
static Reading DecodeHxFlight(const BYTE* b, int n) {
    if (n < 5 || b[0] != 0x21 || b[1] != 0xFF || b[2] != 0x05) return NoReading();
    int v = (b[3] << 8) | b[4];
    if (!v) return NoReading();
    if (v > 0x100B) return Value(-1, true);  // charging: no level, the last one stays
    return Value(Interp(kFlightMv, kFlightPct, 21, v), false);
}

// Cloud II Wireless: 06 FF BB 02 -> [06 FF BB 02 .. [7] = %]; 06 FF BB 03 -> [4] == 1 charging.
static bool HxCloud2Is(const BYTE* b, int n, BYTE cmd) { return n >= 8 && b[0] == 0x06 && b[1] == 0xFF && b[2] == 0xBB && b[3] == cmd; }
static Reading DecodeHxCloud2(const BYTE* level, int nl, const BYTE* chg, int nc) {
    if (!HxCloud2Is(level, nl, 0x02) || level[7] > 100) return NoReading();
    return Value(level[7], HxCloud2Is(chg, nc, 0x03) && chg[4] == 0x01);
}

// Cloud Alpha Wireless: 21 BB 03 -> [3] == 1 headset off; 21 BB 0C -> [3] == 1 charging (no
// level while charging, HeadsetControl); 21 BB 0B -> [3] = %.
static bool HxAlphaIs(const BYTE* b, int n, BYTE cmd) { return n >= 4 && b[0] == 0x21 && b[2] == cmd; }
static bool HxAlphaOnline(const BYTE* b, int n) { return HxAlphaIs(b, n, 0x03) && b[3] != 0x01; }
static bool HxAlphaCharging(const BYTE* b, int n) { return HxAlphaIs(b, n, 0x0C) && b[3] == 0x01; }
static Reading DecodeHxAlpha(const BYTE* b, int n) {
    if (!HxAlphaIs(b, n, 0x0B) || b[3] > 100) return NoReading();
    return Value(b[3], false);
}

// Cloud Alpha 2 Wireless: 52 01 -> [53 01 connected]; 50 02 -> [51 02 % charging ...].
static bool HxAlpha2Online(const BYTE* b, int n) { return n >= 3 && b[0] == 0x53 && b[1] == 0x01 && b[2] != 0x00; }
static Reading DecodeHxAlpha2(const BYTE* b, int n) {
    if (n < 4 || b[0] != 0x51 || b[1] != 0x02 || b[2] > 100) return NoReading();
    return Value(b[2], b[3] == 0x01);
}

// ---------------------------------------------------------------------------------------
// Corsair VOID / HS (legacy wireless): C9 64 -> [64 00 battery ? state].
// battery bit 7 = microphone up. state: 0 disconnected, 1 normal, 2 low, 4 / 5 charging.
// ---------------------------------------------------------------------------------------
static Reading DecodeCorsair(const BYTE* b, int n) {
    if (n < 5 || b[0] != 0x64) return NoReading();
    int st = b[4], pct = b[2] & 0x7F;
    if ((st != 1 && st != 2 && st != 4 && st != 5) || pct > 100) return NoReading();
    return Value(pct, st == 4 || st == 5);
}

// ---------------------------------------------------------------------------------------
// Razer mice and keyboards: 90-byte report [status, transaction, remaining(2), protocol, size, class, id,
// arguments[80], crc]. Battery 07 80: arguments[1] = 0..255. Charging 07 84: arguments[1] = 1.
// ---------------------------------------------------------------------------------------
enum { RZ_OK = 0, RZ_BUSY = 1, RZ_FAIL = 2, RZ_OTHER = 3 };
static int RazerAnswer(const BYTE* s, BYTE cmd, int* arg1) {
    if (s[6] != 0x07 || s[7] != cmd) return RZ_OTHER;
    if (s[0] == 0x02) { *arg1 = s[9]; return RZ_OK; }   // successful
    return s[0] == 0x01 ? RZ_BUSY : RZ_FAIL;            // busy / failed, timeout (mouse off), not supported
}
static int RazerPct(int raw) { return raw * 100 / 255; }

// ---------------------------------------------------------------------------------------
// Mice built on the Compx platform (Scyrox, ATK, VGN, VXE, Pulsar, Lamzu...): 17-byte report
// 0x08, the 17 bytes sum to 0x55. 04 -> [6] = firmware %, [7] = 0 on battery, 1 charging,
// 2 full, [8..9] = mV (big-endian).
// ---------------------------------------------------------------------------------------
static BYTE CompxSum(const BYTE* b) {
    int s = 0;
    for (int i = 0; i < 16; ++i) s += b[i];
    return (BYTE)(0x55 - s);
}
static bool CompxIs(const BYTE* b, int n) { return n >= 17 && b[0] == 0x08 && b[1] == 0x04 && b[16] == CompxSum(b); }

// Scyrox: voltage -> % table from the official app (taken from ApidriuC/BateriaPerifericos and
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

// The other brands use the firmware % (checked against the official ATK web driver).
static Reading DecodeCompx(const BYTE* b, int n, bool scyrox) {
    if (!CompxIs(b, n) || b[6] > 100) return NoReading();
    int fw = b[6], mv = (b[8] << 8) | b[9];
    bool usb = b[7] != 0;
    if (!scyrox) return Value(fw, b[7] == 1 && fw < 100);
    // On USB the charging current raises the voltage: subtract ~35 mV.
    int pct = mv == 0 ? fw : usb ? (fw >= 100 ? 100 : ScyroxCurve(mv - 35)) : ScyroxCurve(mv);
    return Value(pct, usb && pct < 100);
}

// ---------------------------------------------------------------------------------------
// Glorious, WLMouse, Lamzu mice: 65-byte feature report. 00 00 00 02 02 00 83 -> [1] = status
// (A1 done, A4 asleep, else not ready yet), [6] = 83 echoed, [7] = charging, [8] = %.
// ---------------------------------------------------------------------------------------
enum { AU_OK, AU_WAIT, AU_ASLEEP };
static int AuroraStatus(const BYTE* b) {
    if (b[1] == 0xA4) return AU_ASLEEP;
    return b[1] == 0xA1 && b[6] == 0x83 && b[8] <= 100 ? AU_OK : AU_WAIT;
}

// ---------------------------------------------------------------------------------------
// Asus ROG / TUF mice: 12 07 -> [12 07 .. level at 4 .. charging at 9] after the report ID.
// FF AA = error; level 0 = the mouse has stopped answering. Older models count in steps of
// 25 % (Strix Carry: at 6). G-Helper, peripheral-battery-tray, pugio-go.
// ---------------------------------------------------------------------------------------
enum { ROG_PCT, ROG_STEP, ROG_CARRY };
static Reading DecodeRog(const BYTE* b, int n, int variant) {
    if (n && b[0] == 0x03) { ++b; --n; }  // OMNI receiver: numbered reports
    if (n < 10 || b[0] != 0x12 || b[1] != 0x07) return NoReading();
    int l = variant == ROG_CARRY ? b[6] : b[4];
    if (variant != ROG_PCT) l *= 25;
    if (l < 1 || l > 100) return NoReading();
    return Value(l, b[9] != 0);
}

// ---------------------------------------------------------------------------------------
// Logitech G PRO X 2 LIGHTSPEED (0AF7): 51 08 .. 04 0A -> [51 0B .. 04 at 8, % at 10, state at
// 12], state 2 = charging, 3 = full. [51 05 ..] = headset off. HeadsetControl,
// PRO-X-2-LIGHTSPEED-Battery-Monitor.
// ---------------------------------------------------------------------------------------
static bool ProX2IsAnswer(const BYTE* b, int n) {
    return n >= 13 && b[0] == 0x51 && (b[1] == 0x05 || (b[1] == 0x0B && b[8] == 0x04));
}
static Reading DecodeProX2(const BYTE* b, int n) {
    if (!ProX2IsAnswer(b, n) || b[1] != 0x0B || b[10] > 100) return NoReading();
    return Value(b[10], b[12] == 0x02);
}

// ---------------------------------------------------------------------------------------
// PlayStation controllers: status byte of the input report (Linux hid-playstation.c).
// DualSense: USB report 0x01 byte 53, Bluetooth report 0x31 byte 54. Low nibble = level
// 0..10 (x10 + 5 %), high nibble 0 discharging, 1 charging, 2 full, other = error.
// DualShock 4: USB report 0x01 byte 30, Bluetooth 0x11 byte 32. Low nibble = level, bit 4 =
// cable (then 11 = full). Dongle (USB): byte 31 bit 2 = no controller.
// ---------------------------------------------------------------------------------------
static Reading DecodeDualSense(const BYTE* b, int n, bool usb) {
    if (n < 64 || b[0] != (usb ? 0x01 : 0x31)) return NoReading();
    int s = b[usb ? 53 : 54], lvl = s & 0x0F, st = s >> 4;
    if (st > 2) return NoReading();
    return Value(st == 2 ? 100 : (lvl * 10 + 5 > 100 ? 100 : lvl * 10 + 5), st == 1);
}

static Reading DecodeDualShock4(const BYTE* b, int n, bool usb, bool dongle) {
    if (n < 64 || b[0] != (usb ? 0x01 : 0x11)) return NoReading();
    if (usb && dongle && (b[31] & 0x04)) return NoReading();  // dongle without a controller
    int s = b[usb ? 30 : 32], lvl = s & 0x0F;
    if (s & 0x10) {
        if (lvl > 11) return NoReading();
        return Value(lvl >= 10 ? 100 : lvl * 10 + 5, lvl <= 10);
    }
    return Value(lvl >= 10 ? 100 : lvl * 10 + 5, false);
}

// ---------------------------------------------------------------------------------------
// Logitech HID++ 2.0 battery features (mice, keyboards). o = the answer's parameters.
// ---------------------------------------------------------------------------------------

// 0x1004 Unified Battery, getStatus: [0] = %, [1] = level flags (1 critical, 2 low, 4 good,
// 8 full), [2] = 0 discharging, 1 charging, 2 slow charging, 3 full, 4 error (Linux).
static Reading DecodeHpp1004(const BYTE* o) {
    if (o[0] > 100 || o[2] == 4) return NoReading();
    Reading r = Value(o[0], o[2] == 1 || o[2] == 2);
    if (!o[0] && o[1]) {  // no percentage: coarse level only (Solaar's approximations)
        r.pct = o[1] & 8 ? 90 : o[1] & 4 ? 50 : o[1] & 2 ? 20 : 5;
        r.approx = true;
    }
    return r;
}

// 0x1000 Battery Status, GetBatteryLevelStatus: [0] = %, [2] = 0 discharging, 1 recharging,
// 2 almost full, 3 full, 4 slow recharge, 5 invalid battery, 6 thermal error.
static Reading DecodeHpp1000(const BYTE* o) {
    if (o[0] > 100 || o[2] > 4) return NoReading();
    return Value(o[2] == 3 && !o[0] ? 100 : o[0], o[2] == 1 || o[2] == 2 || o[2] == 4);
}

// 0x1001 Battery Voltage, GetBatteryVoltage: [0..1] = mV (big-endian), [2] bit 7 = external
// power, then bits 0..2: 0 charging, 1 full. Voltage -> % table of Solaar.
static const int kHppMv[]  = { 4186, 4067, 3989, 3922, 3859, 3811, 3778, 3751, 3717, 3671, 3646, 3579, 3500 };
static const int kHppPct[] = {  100,   90,   80,   70,   60,   50,   40,   30,   20,   10,    5,    2,    0 };
static Reading DecodeHpp1001(const BYTE* o) {
    int v = (o[0] << 8) | o[1];
    if (v < 3000 || v > 5000) return NoReading();
    return Value(Interp(kHppMv, kHppPct, 13, v), (o[2] & 0x80) && (o[2] & 0x07) == 0);
}

#endif

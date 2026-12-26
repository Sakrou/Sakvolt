// ask.h - devices read by a fixed chain of "send these bytes, look at those": one line of kAsk
// per question. Pure data and pure functions like decode.h, tested by tests/test_decode.cpp.
//
// Every question only reads. A link line whose test fails ends the chain: nothing is shown for a
// device that is off, even when its receiver still remembers the last level.
// Sources: HeadsetControl, OpenRazer, HaloBattery, Wireless-Device-Battery-Monitor, OpenLinkHub,
// ckb-next, G-Helper, SDL, BatteryTray (protocol facts only).
#pragma once

// How a question is sent and answered.
enum {
    A_OUT,          // output report, answered by an input report
    A_FEAT,         // feature report, read back (up to 8 times) until it holds the answer
    A_FEATIN,       // feature report, answered by an input report
    A_SEND,         // output report, whatever comes back is dropped
    A_IO     = 3,
    A_MORE   = 4,       // the next line goes on with the same device
    A_NOT    = 8,       // linked when the link test fails
    A_ZERO   = 16,      // level 0 is a real one (otherwise: not known yet)
    A_HIDE   = 32,      // the level means nothing while charging: the last one stays
    A_LOWER  = 64,      // two earbuds, levels at pct.at and pct.alt: the lower one
    A_TWIN   = 128,     // pct.alt must hold the same byte as pct.at
    A_SUM    = 256,     // the last byte of the request is the sum of the others
    A_LOW7   = 512,     // the device may set bit 7 of the bytes it echoes
    A_ID0    = 1024,    // report ID 0 goes in front when the reports are 65 bytes long
    A_APPROX = 2048,    // estimated level
};
enum { L_PCT, L_X5, L_X10, L_X20, L_TENTHS, L_STINGER };  // L_TENTHS, L_STINGER: 16 bits, little-endian

struct AskKey { BYTE at, val; };                 // val 0: unused
struct AskBit { BYTE at, mask, is; };            // at 0: unused, is 0: any bit of the mask
struct AskPct { BYTE at, mask, unit, alt; };     // at 0: unused

struct Ask {
    WORD flags;
    BYTE wait;          // before each read of a feature report, x 10 ms
    BYTE len;
    BYTE req[20];
    AskKey key[4];      // what makes a report the answer
    AskBit link;
    AskPct pct;
    AskBit chg;
};

// First line of each chain. Same order as kAsk.
enum {
    Q_HX_NG2, Q_HX_C3 = Q_HX_NG2 + 2, Q_HX_C3S = Q_HX_C3 + 3, Q_HX_STINGER = Q_HX_C3S + 3,
    Q_CSR_HS = Q_HX_STINGER + 2, Q_CSR_VOID2 = Q_CSR_HS + 2,
    Q_A50_G4 = Q_CSR_VOID2 + 4, Q_A50_G5 = Q_A50_G4 + 2,
    Q_NOVA_ELITE, Q_SONY, Q_SONY_BUDS, Q_RZ_V2PRO, Q_CMEDIA, Q_JBL,
    Q_ROG_HS, Q_ROG_SPEEDNOVA = Q_ROG_HS + 2, Q_ROG_OPEN = Q_ROG_SPEEDNOVA + 2,
    Q_FINAL, Q_VAXEE = Q_FINAL + 3, Q_SORA = Q_VAXEE + 2, Q_TEN, Q_CM = Q_TEN + 3, Q_ZOWIE, Q_ROCCAT, Q_MSI,
    Q_REDRAGON, Q_RY = Q_REDRAGON + 2,
    Q_ROG_KB, Q_ROG_FALCHION, Q_AULA, Q_SONIX,
    Q_8BITDO, Q_FLYDIGI = Q_8BITDO + 2, Q_FLYDIGI_A5, Q_FLYDIGI_A6, Q_NOVA2, Q_SUPERNOVA,
    Q_COUNT
};

static const Ask kAsk[] = {
    // --- Headsets, and two HyperX mice ---
    // HyperX Pulsefire Haste / Dart Wireless.
    { A_OUT | A_MORE, 0, 2, { 0x00, 0x46 }, { { 0, 0x46 } }, { 4, 0xFF, 1 }, {}, {} },
    { A_OUT, 0, 2, { 0x00, 0x51 }, { { 0, 0x51 } }, {}, { 4, 0xFF, L_PCT }, { 5, 0xFF, 1 } },
    // HyperX Cloud III Wireless, Cloud II Core Wireless.
    { A_OUT | A_MORE, 0, 2, { 0x66, 0x82 }, { { 0, 0x66 }, { 1, 0x82 } }, { 2, 0xFF, 1 }, {}, {} },
    { A_OUT | A_MORE, 0, 2, { 0x66, 0x89 }, { { 0, 0x66 }, { 1, 0x89 } }, {}, { 4, 0xFF, L_PCT }, {} },
    { A_OUT, 0, 2, { 0x66, 0x8A }, { { 0, 0x66 }, { 1, 0x8A } }, {}, {}, { 2, 0xFF, 1 } },
    // HyperX Cloud III S Wireless.
    { A_OUT | A_MORE, 0, 6, { 0x0C, 0x02, 0x03, 0x01, 0x00, 0x02 }, { { 0, 0x0C }, { 5, 0x02 } }, { 6, 0xFF, 2 }, {}, {} },
    { A_OUT | A_MORE, 0, 6, { 0x0C, 0x02, 0x03, 0x01, 0x00, 0x06 }, { { 0, 0x0C }, { 5, 0x06 } }, {}, { 6, 0xFF, L_PCT }, {} },
    { A_OUT, 0, 6, { 0x0C, 0x02, 0x03, 0x01, 0x00, 0x48 }, { { 0, 0x0C }, { 5, 0x48 } }, {}, {}, { 6, 0xFF, 1 } },
    // HyperX Cloud Stinger Core Wireless: a voltage.
    { A_FEAT | A_MORE, 2, 20, { 0xFF, 0x07, 0x00, 0xFD, 0x04, 0x00, 0x00, 0x02, 0x82, 0x03, 0x05, 0x29, 0x0F, 0x00, 0x00, 0x03, 0x68, 0x10 },
      { { 0, 0xFF } }, { 11, 0xFF, 1 }, {}, {} },
    { A_FEAT | A_HIDE | A_APPROX, 2, 12, { 0xFF, 0x07, 0x00, 0xFD, 0x04, 0x0C, 0xF1, 0x02, 0x01, 0x04, 0xF0, 0x0C },
      { { 0, 0xFF }, { 1, 0x12 }, { 2, 0x05 } }, {}, { 11, 0xFF, L_STINGER }, { 9, 0xFF, 5 } },
    // Corsair Virtuoso, HS80 RGB: [3] = error.
    { A_OUT | A_NOT | A_MORE, 0, 4, { 0x02, 0x09, 0x02, 0x0F }, { { 0, 0x01 }, { 1, 0x01 }, { 2, 0x02 } }, { 3, 0xFF, 0 }, { 4, 0xFF, L_TENTHS }, {} },
    { A_OUT, 0, 4, { 0x02, 0x09, 0x02, 0x10 }, { { 0, 0x01 }, { 1, 0x01 }, { 2, 0x02 } }, {}, {}, { 4, 0xFF, 1 } },
    // Corsair Void Wireless v2, HS80 MAX, Virtuoso MAX.
    { A_SEND | A_ID0 | A_MORE, 5, 4, { 0x02, 0x08, 0x02, 0x13 }, {}, {}, {}, {} },
    { A_SEND | A_ID0 | A_MORE, 5, 4, { 0x02, 0x08, 0x02, 0x12 }, {}, {}, {}, {} },
    { A_OUT | A_ID0 | A_MORE, 0, 4, { 0x02, 0x09, 0x02, 0x12 }, { { 0, 0x01 }, { 1, 0x01 }, { 2, 0x02 } }, {}, {}, {} },
    { A_OUT | A_ID0, 0, 4, { 0x02, 0x09, 0x02, 0x0F }, { { 0, 0x01 }, { 1, 0x01 }, { 2, 0x02 } }, {}, { 4, 0xFF, L_TENTHS }, {} },
    // ASTRO A50 Gen 4 (docked or linked, then the level), A50 X / Gen 5.
    { A_OUT | A_MORE, 0, 2, { 0x02, 0x54 }, { { 0, 0x02 }, { 1, 0x02 } }, { 3, 0x03, 0 }, {}, {} },
    { A_OUT, 0, 2, { 0x02, 0x7C }, { { 0, 0x02 }, { 1, 0x02 } }, {}, { 3, 0x7F, L_PCT }, { 3, 0x80, 0 } },
    { A_OUT, 0, 6, { 0x02, 0x0C, 0x03, 0x00, 0x06, 0x0C }, { { 0, 0x02 }, { 1, 0x0C }, { 4, 0x06 } }, {}, { 6, 0xFF, L_PCT }, { 8, 0xFF, 0 } },
    // SteelSeries Arctis Nova Elite.
    { A_OUT | A_NOT, 0, 2, { 0x01, 0xB0 }, { { 0, 0x01 }, { 1, 0xB0 } }, { 14, 0xFF, 1 }, { 6, 0xFF, L_PCT }, { 15, 0xFF, 2 } },
    // Sony INZONE H5 / H9 II, INZONE Buds.
    { A_OUT, 0, 14, { 0x02, 0x0C, 0x01, 0x00, 0xFC, 0x08, 0x96, 0xC3, 0x41, 0x04, 0x01, 0x02, 0x00, 0xA1 },
      { { 0, 0x02 }, { 6, 0x96 }, { 9, 0x04 }, { 11, 0x02 } }, {}, { 14, 0xFF, L_PCT }, { 13, 0xFF, 0 } },
    { A_OUT | A_LOWER, 0, 14, { 0x02, 0x0C, 0x01, 0x00, 0xFC, 0x08, 0x96, 0xC3, 0x41, 0x04, 0x01, 0x02, 0x00, 0xA1 },
      { { 0, 0x02 }, { 6, 0x96 }, { 9, 0x04 }, { 11, 0x02 } }, {}, { 14, 0xFF, L_PCT, 16 }, {} },
    // Razer BlackShark V2 Pro (2020): voltage [12..13] = 0 without a headset. Jumps to 80 % on the charger.
    { A_FEAT | A_HIDE, 10, 9, { 0xFF, 0x0A, 0x00, 0xFD, 0x04, 0x12, 0xF1, 0x02, 0x05 },
      { { 0, 0xFF }, { 1, 0x0F }, { 2, 0x05 }, { 3, 0xFE } }, { 12, 0xFF, 0 }, { 14, 0xFF, L_PCT }, { 11, 0xFF, 9 } },
    // MCHOSE X9, FIFINE, ATK N9, VGN: [3] = 1A when the headset is away.
    { A_OUT | A_NOT, 0, 3, { 0x55, 0x65, 0x01 }, { { 0, 0x55 }, { 1, 0x65 } }, { 3, 0xFF, 0x1A }, { 2, 0xFF, L_PCT }, { 3, 0xFF, 3 } },
    // JBL Quantum: status [10] bit 7 = error.
    { A_FEATIN | A_NOT, 0, 11, { 0x88, 0x00, 0xDD, 0x01, 0x00, 0x01, 0x00, 0x02, 0x00, 0x0D, 0x00 },
      { { 0, 0x86 }, { 2, 0xDD }, { 3, 0x01 }, { 11, 0x0D } }, { 10, 0x80, 0 }, { 15, 0x7F, L_PCT }, { 15, 0x80, 0 } },
    // Asus ROG Pelta / Delta II, Cetra SpeedNova, Cetra Open.
    { A_OUT | A_MORE, 0, 3, { 0xCC, 0x12, 0x07 }, { { 0, 0xCC }, { 1, 0x12 }, { 2, 0x07 } }, {}, { 6, 0xFF, L_PCT }, {} },
    { A_OUT, 0, 3, { 0xCC, 0x12, 0x08 }, { { 0, 0xCC }, { 1, 0x12 }, { 2, 0x08 } }, {}, {}, { 5, 0xFF, 1 } },
    { A_OUT | A_MORE | A_LOWER, 0, 3, { 0xCC, 0x12, 0x07 }, { { 0, 0xCC }, { 1, 0x12 }, { 2, 0x07 } }, {}, { 6, 0xFF, L_PCT, 7 }, {} },
    { A_OUT, 0, 3, { 0xCC, 0x12, 0x08 }, { { 0, 0xCC }, { 1, 0x12 }, { 2, 0x08 } }, {}, {}, { 5, 0x03, 0 } },
    { A_OUT | A_LOWER, 0, 3, { 0xCC, 0x12, 0x12 }, { { 0, 0xCC }, { 1, 0x12 }, { 2, 0x12 } }, {}, { 5, 0xFF, L_PCT, 6 }, {} },

    // --- Mice ---
    // Finalmouse UltralightX.
    { A_OUT | A_LOW7 | A_MORE, 0, 4, { 0x04, 0x02, 0xA4, 0x00 }, { { 0, 0x05 }, { 2, 0x24 } }, { 4, 0xFF, 0 }, {}, {} },
    { A_OUT | A_LOW7 | A_MORE, 0, 4, { 0x04, 0x02, 0xA6, 0x00 }, { { 0, 0x05 }, { 2, 0x26 } }, {}, { 4, 0xFF, L_PCT }, {} },
    { A_OUT | A_LOW7, 0, 4, { 0x04, 0x02, 0xA5, 0x00 }, { { 0, 0x05 }, { 2, 0x25 } }, {}, {}, { 4, 0xFF, 0 } },
    // VAXEE.
    { A_FEAT | A_MORE, 10, 5, { 0x0E, 0xA5, 0x0B, 0x01, 0x01 }, { { 0, 0x0E }, { 1, 0xA5 }, { 2, 0x0B }, { 4, 0x01 } }, {}, { 5, 0xFF, L_X5 }, {} },
    { A_FEAT, 10, 5, { 0x0E, 0xA5, 0x10, 0x01, 0x01 }, { { 0, 0x0E }, { 1, 0xA5 }, { 2, 0x10 }, { 4, 0x01 } }, {}, {}, { 5, 0xFF, 0 } },
    // Ninjutso Sora V2, Sprime PM1.
    { A_FEAT, 3, 5, { 0x05, 0x15, 0x00, 0x00, 0x01 }, { { 0, 0x05 }, { 1, 0x15 } }, { 12, 0xFF, 0 }, { 9, 0xFF, L_PCT }, { 10, 0xFF, 0 } },
    // Ninjutso Ten.
    { A_FEAT | A_MORE, 3, 5, { 0x06, 0x13, 0x00, 0x00, 0x01 }, { { 0, 0x06 }, { 1, 0x13 } }, { 8, 0xFF, 1 }, {}, {} },
    { A_FEAT | A_MORE, 3, 5, { 0x06, 0x12, 0x00, 0x00, 0x01 }, { { 0, 0x06 }, { 1, 0x12 } }, {}, { 8, 0xFF, L_PCT }, {} },
    { A_FEAT, 3, 5, { 0x06, 0x11, 0x00, 0x00, 0x01 }, { { 0, 0x06 }, { 1, 0x11 } }, {}, {}, { 8, 0xFF, 0 } },
    // Cooler Master MM712 / MM731.
    { A_OUT, 0, 3, { 0x00, 0x46, 0x81 }, { { 0, 0x47 }, { 1, 0x81 } }, {}, { 10, 0xFF, L_PCT }, { 11, 0xFF, 0 } },
    // ZOWIE EC-CW: voltage [0..1] = 0 without a mouse. No other A5 command: they restart and unpair.
    { A_OUT, 0, 3, { 0x00, 0xA5, 0x03 }, { { 3, 0xEC } }, { 1, 0xFF, 0 }, { 2, 0xFF, L_PCT }, {} },
    // ROCCAT Kone Pro Air: 04 awake, 03 asleep.
    { A_OUT | A_TWIN, 0, 3, { 0x00, 0x90, 0x0A }, { { 0, 0x90 }, { 1, 0x0A } }, { 2, 0xFF, 4 }, { 5, 0xFF, L_PCT, 10 }, {} },
    // MSI Versa 300 Elite, Clutch GM31.
    { A_OUT, 0, 3, { 0x00, 0x0F, 0x20 }, { { 0, 0x0F }, { 1, 0x20 } }, {}, { 14, 0x7F, L_PCT }, { 14, 0x80, 0 } },
    // Sinowealth stock receiver (Redragon M602-KS, M690 Pro...).
    { A_FEAT | A_MORE, 3, 2, { 0x05, 0x80 }, { { 0, 0x05 }, { 1, 0x80 }, { 2, 0x01 } }, { 3, 0xFF, 0 }, {}, {} },
    { A_FEAT, 3, 2, { 0x05, 0x90 }, { { 0, 0x05 }, { 1, 0x90 }, { 2, 0x11 } }, {}, { 3, 0xFF, L_PCT }, {} },
    // Rongyuan receiver (Attack Shark R3): [5] = 0 when the mouse is there.
    { A_FEAT | A_NOT, 2, 2, { 0x00, 0xF7 }, {}, { 5, 0xFF, 0 }, { 3, 0xFF, L_PCT }, {} },

    // --- Keyboards ---
    // Asus ROG Azoth, Falchion.
    { A_OUT, 0, 3, { 0x00, 0x12, 0x01 }, { { 0, 0x12 }, { 1, 0x01 } }, {}, { 5, 0xFF, L_PCT }, { 8, 0xFF, 1 } },
    { A_OUT, 0, 3, { 0x00, 0x12, 0x01 }, { { 0, 0x12 }, { 1, 0x01 } }, {}, { 10, 0xFF, L_PCT }, { 8, 0xFF, 1 } },
    // AULA, MCHOSE.
    { A_OUT | A_SUM | A_LOW7, 0, 3, { 0x13, 0x4A, 0x01 }, { { 0, 0x13 }, { 1, 0x4A } }, {}, { 5, 0xFF, L_PCT }, { 6, 0xF0, 0x10 } },

    // Attack Shark X85, AJAZZ AK820 Pro, AULA F87 Pro... on a SONiX dongle.
    { A_OUT | A_SUM, 0, 3, { 0x00, 0x20, 0x01 }, { { 0, 0x20 }, { 1, 0x01 } }, {}, { 3, 0xFF, L_PCT }, {} },

    // --- Controllers ---
    // 8BitDo Ultimate 2 Wireless.
    { A_OUT | A_MORE, 0, 8, { 0x81, 0x04, 0x20, 0x01, 0x00, 0x00, 0x00, 0x00 }, { { 0, 0x02 }, { 1, 0x04 }, { 4, 0x20 }, { 5, 0x01 } }, { 18, 0xFF, 0 }, {}, {} },
    { A_OUT, 0, 8, { 0x81, 0x04, 0x21, 0x01, 0x00, 0x00, 0x06, 0x00 }, { { 0, 0x02 }, { 4, 0x21 }, { 5, 0x01 }, { 6, 0x06 } }, {}, { 18, 0x7F, L_PCT }, { 18, 0x80, 0 } },
    // Flydigi Vader 5 Pro, Apex 5 (numbered reports), Apex 6: steps of 20 or 10 %.
    { A_OUT | A_ZERO | A_HIDE | A_APPROX, 0, 6, { 0x00, 0x5A, 0xA5, 0x01, 0x02, 0x00 }, { { 0, 0x5A }, { 1, 0xA5 }, { 2, 0x01 } }, {}, { 11, 0x0F, L_X20 }, { 11, 0xF0, 0x10 } },
    { A_OUT | A_ZERO | A_HIDE | A_APPROX, 0, 6, { 0x03, 0x5A, 0xA5, 0x01, 0x02, 0x00 }, { { 0, 0x04 }, { 1, 0x5A }, { 2, 0xA5 }, { 3, 0x01 } }, {}, { 12, 0x0F, L_X20 }, { 12, 0xF0, 0x10 } },
    { A_OUT | A_ZERO | A_HIDE | A_APPROX, 0, 6, { 0x00, 0x5A, 0xA5, 0x01, 0x02, 0x00 }, { { 0, 0x5A }, { 1, 0xA5 }, { 2, 0x01 } }, {}, { 11, 0x0F, L_X10 }, { 11, 0xF0, 0x10 } },
    // GameSir Nova 2, Super Nova / Tarantula Pro: level FF while charging.
    { A_OUT | A_HIDE, 0, 3, { 0x00, 0x01, 0x01 }, { { 0, 0x01 } }, {}, { 18, 0xFF, L_PCT }, { 18, 0xFF, 0xFF } },
    { A_OUT | A_HIDE, 0, 4, { 0x07, 0x03, 0x0A, 0x01 }, { { 0, 0x06 }, { 2, 0x0A }, { 3, 0x01 } }, {}, { 13, 0xFF, L_PCT }, { 13, 0xFF, 0xFF } },
};
static_assert(sizeof(kAsk) / sizeof(kAsk[0]) == Q_COUNT, "Q_xxx and kAsk do not match");

static const int kStingerMv[]  = { 4121, 4042, 3954, 3905, 3838, 3785, 3763, 3738, 3700, 3651, 3517 };
static const int kStingerPct[] = {  100,   90,   80,   70,   60,   50,   40,   30,   20,   10,    0 };

static inline int Max2(int a, int b) { return a > b ? a : b; }

static bool AskBitOn(const AskBit& t, const BYTE* b) {
    BYTE v = b[t.at] & t.mask;
    return t.is ? v == t.is : v != 0;
}

// One level, -1 if the bytes hold none.
static int AskLevel(const Ask& a, const BYTE* b, int at) {
    int v = b[at] & a.pct.mask;
    if (a.pct.unit == L_TENTHS || a.pct.unit == L_STINGER) v = b[at] | b[at + 1] << 8;
    if (!v && !(a.flags & A_ZERO)) return -1;
    switch (a.pct.unit) {
        case L_X5:      v *= 5; break;
        case L_X10:     v *= 10; break;
        case L_X20:     v *= 20; break;
        case L_TENTHS:  v = v > 1000 ? 255 : Max2(v / 10, 1); break;
        case L_STINGER: v = v < 3000 || v > 4400 ? 255 : Interp(kStingerMv, kStingerPct, 11, v); break;
    }
    return v > 100 ? -1 : v;
}

static bool AskIsAnswer(const Ask& a, const BYTE* b, int n) {
    int last = Max2(Max2(a.pct.at + 1, a.pct.alt), Max2(a.link.at, a.chg.at));
    if (n <= last) return false;
    BYTE any = 0;
    for (int i = 1; i <= last; ++i) any |= b[i];  // a receiver that has not filled its report yet
    if (!any || (b[0] == 0xFF && b[1] == 0x01 && !b[2])) return false;  // FF 01 00: C-Media, busy
    for (const AskKey& k : a.key)
        if (k.val && (n <= k.at || (b[k.at] & (a.flags & A_LOW7 ? 0x7F : 0xFF)) != k.val)) return false;
    return true;
}

// Adds what the answer says to r. False: the device is off or away, stop there.
static bool AskApply(const Ask& a, const BYTE* b, Reading* r) {
    if (a.link.at && AskBitOn(a.link, b) == ((a.flags & A_NOT) != 0)) return false;
    if (a.chg.at) r->charging = AskBitOn(a.chg, b);
    if (a.pct.at) {
        r->pct = AskLevel(a, b, a.pct.at);
        if (a.flags & A_LOWER) {
            int o = AskLevel(a, b, a.pct.alt);
            if (o >= 0 && (r->pct < 0 || o < r->pct)) r->pct = o;
        }
        if ((a.flags & A_TWIN) && b[a.pct.at] != b[a.pct.alt]) r->pct = -1;
        r->approx = (a.flags & A_APPROX) != 0;
    }
    if ((a.flags & A_HIDE) && r->charging) r->pct = -1;
    r->ok = r->pct >= 0 || r->charging;
    return a.pct.at == 0 || r->ok;
}

// The request as sent: b holds 128 bytes, len is the report length. Returns the length to send.
static int AskRequest(const Ask& a, BYTE* b, int len) {
    int at = (a.flags & A_ID0) && len == 65 ? 1 : 0;
    for (int i = 0; i < a.len; ++i) b[at + i] = a.req[i];
    if (!(a.flags & A_SUM)) return at + a.len;
    for (int i = 0; i < len - 1; ++i) b[len - 1] = (BYTE)(b[len - 1] + b[i]);
    return len;
}

#pragma once

// --- Table of HID devices: one line per model family, read in order (first match wins) ---
enum { PAGE_VENDOR = 0, PAGE_ANY = 0xFFFF };  // PAGE_VENDOR: any vendor page (>= 0xFF00)
enum { F_OUT_EXACT = 1, F_USB = 2, F_FEAT91 = 4, F_FEAT65 = 8, F_COL03 = 16, F_NAME = 32, F_SLOW = 64, F_FEAT = 128 };
// F_COL03: 3rd collection of its interface. F_NAME: shown under the name the device gives itself.
// F_SLOW: read every 5 minutes only (asking keeps it awake, or disturbs it).
// F_FEAT: "out" is the length of the feature report instead.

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
static const WORD kPidArctis7[] = { 0x1252, 0x1260, 0x1280, 0x12AD, 0 };
static const WORD kPidArctis9[] = { 0x12C2, 0x12C4, 0 };
static const WORD kPidArcProW[] = { 0x1290, 0 };
static const WORD kPidArctis7p[] = { 0x220E, 0x2212, 0x2216, 0x2236, 0 };  // Arctis 7+
static const WORD kPidNova7s[]  = { 0x2202, 0x2206, 0x220A, 0x223A, 0x227A, 0x22A4, 0 };  // 0..4 steps
static const WORD kPidNova7p[]  = { 0x22A1, 0x227E, 0x2258, 0x229E, 0x22AD, 0x22A9, 0x22A5, 0x22A7, 0x2298, 0 };  // %
// Nova 5X (0x2253) left out: the Linux driver reads its battery at [2], HeadsetControl and
// Linux-Arctis-Manager at [3]. One of the two would show a false %.
static const WORD kPidNova5[]   = { 0x2232, 0 };
static const WORD kPidNova3P[]  = { 0x2269, 0x226D, 0 };
static const WORD kPidNovaPro[] = { 0x12E0, 0x12E5, 0x225D, 0 };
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

static const WORD kPidCenturion[] = { 0x0B18, 0x0B21, 0x0B45, 0x0B35, 0 };  // G522, G325, G PRO X 3, A20 X
static const WORD kPidA50G4[]   = { 0x002C, 0 };
static const WORD kPidA50G5[]   = { 0x0B1C, 0x0B0B, 0 };
static const WORD kPidNovaElite[] = { 0x2244, 0x2246, 0x2249, 0x2270, 0 };
static const WORD kPidHaste2[]  = { 0x0F98, 0x0AB5, 0x0DA0, 0 };
static const WORD kPidHaste[]   = { 0x028E, 0 };
static const WORD kPidDart[]    = { 0x16E1, 0 };                  // Kingston VID 0951
static const WORD kPidCloud3[]  = { 0x05B7, 0x0C9D, 0 };
static const WORD kPidCloud2C[] = { 0x069F, 0x0995, 0 };
static const WORD kPidCloud3S[] = { 0x06BE, 0x02CC, 0 };
static const WORD kPidFlightS[] = { 0x16EA, 0x16EB, 0 };          // Kingston VID 0951
static const WORD kPidStinger[] = { 0x0A93, 0x0A8E, 0 };
static const WORD kPidStingerK[] = { 0x1713, 0 };                 // Kingston VID 0951
static const WORD kPidVirtuoso[] = { 0x0A64, 0x0A3E, 0x0A40, 0x0A42, 0x0A44, 0 };
static const WORD kPidHs80[]    = { 0x0A6B, 0x0A73, 0 };
static const WORD kPidVoid2[]   = { 0x2A08, 0x2A02, 0x0A97, 0x2A0F, 0x2A03, 0 };
static const WORD kPidVoid2b[]  = { 0x2A0C, 0x2A12, 0x2A05, 0 };
static const WORD kPidBragi[]   = { 0x1BA6, 0x1BDC, 0x2B00, 0x1B7F, 0x1B81, 0x1B65, 0x1B66, 0x1B94, 0 };
static const WORD kPidBragiKb[] = { 0x1B62, 0x2B07, 0 };          // K57, K65 Plus
static const WORD kPidBsV2Hs[]  = { 0x0565, 0 };
static const WORD kPidKrakenV4[] = { 0x056C, 0 };
static const WORD kPidKrakenV4P[] = { 0x0568, 0 };
static const WORD kPidKitty[]   = { 0x0588, 0 };
static const WORD kPidBsV3[]    = { 0x057A, 0 };
static const WORD kPidBsV3Pro[] = { 0x0577, 0 };
static const WORD kPidBsV3X[]   = { 0x057D, 0 };
static const WORD kPidBsV2Pro[] = { 0x0528, 0 };
static const WORD kPidInzone[]  = { 0x0EBF, 0 };
static const WORD kPidInzone9[] = { 0x0FA8, 0 };
static const WORD kPidInzoneB[] = { 0x0EC2, 0 };
static const WORD kPidMaxwell[] = { 0x4B19, 0x4B18, 0 };
static const WORD kPidMaxwell2[] = { 0x4B29, 0x4B28, 0 };
static const WORD kPidAkgN9[]   = { 0x20D9, 0 };
static const WORD kPidPlyr[]    = { 0x3210, 0x5310, 0 };
static const WORD kPidJbl650[]  = { 0x2125, 0x213B, 0 };
static const WORD kPidJbl950[]  = { 0x2127, 0x213E, 0 };
static const WORD kPidJbl520[]  = { 0x218D, 0x21A7, 0 };
static const WORD kPidJbl850[]  = { 0x219A, 0 };
static const WORD kPidPelta[]   = { 0x1B84, 0 };
static const WORD kPidDelta2[]  = { 0x1AFA, 0x1D41, 0 };
static const WORD kPidCetraSn[] = { 0x1AD3, 0 };
static const WORD kPidCetraOp[] = { 0x1CAC, 0 };
static const WORD kPidMchose[]  = { 0x6045, 0 };
static const WORD kPidFifine[]  = { 0x00C3, 0 };
static const WORD kPidAtkN9[]   = { 0x1262, 0x12D4, 0x12D6, 0 };
static const WORD kPidXenta[]   = { 0xFA60, 0xFA65, 0 };
static const WORD kPidRy[]      = { 0x402D, 0 };
static const WORD kPidUlx[]     = { 0x0100, 0 };
static const WORD kPidVaxee[]   = { 0x0005, 0x1001, 0x1002, 0x2001, 0x2002, 0 };
static const WORD kPidSora[]    = { 0xAE1C, 0 };
static const WORD kPidPm1[]     = { 0xAC1C, 0 };
static const WORD kPidTen[]     = { 0xEB01, 0 };
static const WORD kPidMm712[]   = { 0x01B7, 0 };
static const WORD kPidEcCw[]    = { 0x8006, 0 };
static const WORD kPidKoneAir[] = { 0x2C8E, 0 };
static const WORD kPidVersa[]   = { 0x9E22, 0 };
static const WORD kPidGm31[]    = { 0x0D3C, 0 };
static const WORD kPidSino[]    = { 0x002F, 0 };
static const WORD kPidAzoth[]   = { 0x1A85, 0x1C25, 0 };
static const WORD kPidFalchion[] = { 0x193E, 0 };
static const WORD kPidAula[]    = { 0xFA09, 0 };
static const WORD kPidSonix[]   = { 0xFEFE, 0xFDFD, 0 };
static const WORD kPidSonixF87[] = { 0xFEFC, 0 };
static const WORD kPidU2W[]     = { 0x310B, 0 };
static const WORD kPidVader5[]  = { 0x2401, 0 };
static const WORD kPidApex5[]   = { 0x2501, 0 };
static const WORD kPidApex6[]   = { 0x2502, 0 };
static const WORD kPidNova2[]   = { 0x1098, 0 };
static const WORD kPidSuperNova[] = { 0x103E, 0 };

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
    { 0x046D, kPidCenturion, 0xFFA0, 0x0001, -1, 64, F_NAME, P_CENTURION, 0, K_HEADSET, L"Logitech G" },
    { 0x046D, kPidA50G5,   0xFF32, 0x0074, -1, 0, 0, P_ASK, Q_A50_G5, K_HEADSET, L"ASTRO A50" },
    { 0x9886, kPidA50G4,   0xFF32, 0x0074, -1, 0, 0, P_ASK, Q_A50_G4, K_HEADSET, L"ASTRO A50" },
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
    { 0x1038, kPidNovaElite, PAGE_VENDOR, 0, 3, 64, 0, P_ASK, Q_NOVA_ELITE, K_HEADSET, L"SteelSeries Arctis Nova Elite" },
    // HyperX.
    { 0x03F0, kPidHaste2,  PAGE_VENDOR, 0, -1, 64, 0, P_HX_MOUSE, 0, K_MOUSE, L"HyperX Pulsefire Haste 2 Wireless" },
    { 0x03F0, kPidHaste,   0xFF00, 0x0001,  2, 65, 0, P_ASK, Q_HX_NG2, K_MOUSE, L"HyperX Pulsefire Haste Wireless" },
    { 0x0951, kPidDart,    0xFF00, 0x0001,  2, 65, 0, P_ASK, Q_HX_NG2, K_MOUSE, L"HyperX Pulsefire Dart" },
    { 0x03F0, kPidCloud3,  PAGE_VENDOR, 0, -1, 62, 0, P_ASK, Q_HX_C3, K_HEADSET, L"HyperX Cloud III Wireless" },
    { 0x03F0, kPidCloud2C, PAGE_VENDOR, 0, -1, 62, 0, P_ASK, Q_HX_C3, K_HEADSET, L"HyperX Cloud II Core Wireless" },
    { 0x03F0, kPidCloud3S, 0x01C0, 0,      -1, 64, 0, P_ASK, Q_HX_C3S, K_HEADSET, L"HyperX Cloud III S Wireless" },
    { 0x0951, kPidFlightS, PAGE_VENDOR, 0, -1, 62, 0, P_HX_KING, 0, K_HEADSET, L"HyperX Cloud Flight S" },
    { 0x03F0, kPidStinger, 0xFF00, 0x0001,  3, 32, F_FEAT, P_ASK, Q_HX_STINGER, K_HEADSET, L"HyperX Cloud Stinger Core Wireless" },
    { 0x0951, kPidStingerK, 0xFF00, 0x0001, 3, 32, F_FEAT, P_ASK, Q_HX_STINGER, K_HEADSET, L"HyperX Cloud Stinger Core Wireless" },
    { 0x03F0, kPidCloud2,  0xFF90, 0x0303, -1, 0, 0, P_HX_CLOUD2, 0, K_HEADSET, L"HyperX Cloud II Wireless" },
    { 0x03F0, kPidAlpha,   PAGE_VENDOR, 0, -1, 31, 0, P_HX_ALPHA, 0, K_HEADSET, L"HyperX Cloud Alpha Wireless" },
    { 0x03F0, kPidAlpha2,  0xFF13, 0xFF00, -1, 0, 0, P_HX_ALPHA2, 0, K_HEADSET, L"HyperX Cloud Alpha 2 Wireless" },
    { 0x0951, kPidCloud2K, PAGE_VENDOR, 0, -1, 62, 0, P_HX_KING, 0, K_HEADSET, L"HyperX Cloud II Wireless" },
    // Cloud Flight status collection FF53:0303 (cloud-flight-tray, hyperx-battery, on Windows).
    { 0x0951, kPidFlightK, 0xFF53, 0x0303, -1, 0, 0, P_HX_FLIGHT, 0, K_HEADSET, L"HyperX Cloud Flight" },
    { 0x03F0, kPidFlightH, 0xFF53, 0x0303, -1, 0, 0, P_HX_FLIGHT, 0, K_HEADSET, L"HyperX Cloud Flight" },
    // Corsair VOID / HS.
    { 0x1B1C, kPidCorsair, 0xFFC5, 0x0001, -1, 0, 0, P_CORSAIR, 0, K_HEADSET, L"Corsair" },
    // Corsair, newer headsets, then the receivers of the mice and keyboards.
    { 0x1B1C, kPidVirtuoso, 0xFF42, 0x0001, 3, 64, 0, P_ASK, Q_CSR_HS, K_HEADSET, L"Corsair Virtuoso" },
    { 0x1B1C, kPidHs80,    0xFF42, 0x0001,  3, 64, 0, P_ASK, Q_CSR_HS, K_HEADSET, L"Corsair HS80 RGB Wireless" },
    { 0x1B1C, kPidVoid2,   0xFF42, 0x0001,  4, 64, F_NAME, P_ASK, Q_CSR_VOID2, K_HEADSET, L"Corsair" },
    { 0x1B1C, kPidVoid2b,  0xFF42, 0x0001,  3, 64, F_NAME, P_ASK, Q_CSR_VOID2, K_HEADSET, L"Corsair" },
    { 0x1B1C, kPidBragi,   0xFF42, 0x0001,  1, 65, 0, P_BRAGI, 0, K_MOUSE, L"Corsair" },
    { 0x1B1C, kPidBragiKb, 0xFF42, 0x0001,  1, 65, 0, P_BRAGI, 0, K_KEYBOARD, L"Corsair" },
    // Razer headsets.
    { 0x1532, kPidBsV2Hs,  PAGE_VENDOR, 1, -1, 64, 0, P_RAZER_HS, RZH_02_COUNT, K_HEADSET, L"Razer BlackShark V2 HyperSpeed" },
    { 0x1532, kPidKrakenV4, PAGE_VENDOR, 1, -1, 64, 0, P_RAZER_HS, RZH_02, K_HEADSET, L"Razer Kraken V4" },
    { 0x1532, kPidKrakenV4P, PAGE_VENDOR, 1, -1, 64, 0, P_RAZER_HS, RZH_02, K_HEADSET, L"Razer Kraken V4 Pro" },
    { 0x1532, kPidKitty,   PAGE_VENDOR, 1, -1, 64, 0, P_RAZER_HS, RZH_02, K_HEADSET, L"Razer Kraken Kitty V3 Pro" },
    { 0x1532, kPidBsV3,    PAGE_VENDOR, 1, -1, 64, F_SLOW, P_RAZER_HS, RZH_V3, K_HEADSET, L"Razer BlackShark V3" },
    { 0x1532, kPidBsV3Pro, PAGE_VENDOR, 1, -1, 64, F_SLOW, P_RAZER_HS, RZH_V3PRO, K_HEADSET, L"Razer BlackShark V3 Pro" },
    { 0x1532, kPidBsV3X,   PAGE_VENDOR, 0, -1, 64, F_FEAT, P_RAZER_HS, RZH_V3X, K_HEADSET, L"Razer BlackShark V3 X HyperSpeed" },
    { 0x1532, kPidBsV2Pro, 0xFF00, 0x0001, -1, 64, F_FEAT, P_ASK, Q_RZ_V2PRO, K_HEADSET, L"Razer BlackShark V2 Pro" },
    // Razer mice and keyboards: the model list is kRazer.
    { 0x1532, nullptr,     PAGE_ANY, 0,    -1, 0, F_USB | F_FEAT91, P_RAZER, 0, K_MOUSE, L"Razer" },
    // Other headsets.
    { 0x054C, kPidInzone,  0xFF04, 0,      -1, 64, 0, P_ASK, Q_SONY, K_HEADSET, L"Sony INZONE H5" },
    { 0x054C, kPidInzone9, 0xFF04, 0,      -1, 64, 0, P_ASK, Q_SONY, K_HEADSET, L"Sony INZONE H9 II" },
    { 0x054C, kPidInzoneB, 0xFF04, 0,      -1, 64, 0, P_ASK, Q_SONY_BUDS, K_HEADSET, L"Sony INZONE Buds" },
    { 0x3329, kPidMaxwell, 0xFF13, 0x0001, -1, 62, 0, P_RACE, 0, K_HEADSET, L"Audeze Maxwell" },
    { 0x3329, kPidMaxwell2, 0xFF13, 0x0001, -1, 62, 0, P_RACE, 0, K_HEADSET, L"Audeze Maxwell 2" },
    { 0x0ECB, kPidAkgN9,   0xFF13, 0x0001, -1, 62, 0, P_RACE, 0, K_HEADSET, L"AKG N9 Hybrid" },
    { 0x34F0, kPidPlyr,    0xFF13, 0x0001, -1, 62, 0, P_RACE, 0, K_HEADSET, L"Skullcandy PLYR" },
    { 0x0ECB, kPidJbl520,  0xFF12, 0,      -1, 11, F_FEAT, P_ASK, Q_JBL, K_HEADSET, L"JBL Quantum 520" },
    { 0x0ECB, kPidJbl650,  0xFF12, 0,      -1, 11, F_FEAT, P_ASK, Q_JBL, K_HEADSET, L"JBL Quantum 650" },
    { 0x0ECB, kPidJbl850,  0xFF12, 0,      -1, 11, F_FEAT, P_ASK, Q_JBL, K_HEADSET, L"JBL Quantum 850" },
    { 0x0ECB, kPidJbl950,  0xFF12, 0,      -1, 11, F_FEAT, P_ASK, Q_JBL, K_HEADSET, L"JBL Quantum 950" },
    { 0x0B05, kPidPelta,   0xFF00, 0,      -1, 64, 0, P_ASK, Q_ROG_HS, K_HEADSET, L"Asus ROG Pelta" },
    { 0x0B05, kPidDelta2,  0xFF00, 0,      -1, 64, 0, P_ASK, Q_ROG_HS, K_HEADSET, L"Asus ROG Delta II" },
    { 0x0B05, kPidCetraSn, 0xFF00, 0,      -1, 64, 0, P_ASK, Q_ROG_SPEEDNOVA, K_HEADSET, L"Asus ROG Cetra SpeedNova" },
    { 0x0B05, kPidCetraOp, 0xFF00, 0,      -1, 64, 0, P_ASK, Q_ROG_OPEN, K_HEADSET, L"Asus ROG Cetra Open Wireless" },
    { 0x3837, kPidMchose,  0xFF90, 0x0001, -1, 3, 0, P_ASK, Q_CMEDIA, K_HEADSET, L"MCHOSE X9" },
    { 0x3142, kPidFifine,  0xFF90, 0x0001, -1, 3, 0, P_ASK, Q_CMEDIA, K_HEADSET, L"FIFINE HT6" },
    { 0x373B, kPidAtkN9,   0xFF90, 0x0001, -1, 3, 0, P_ASK, Q_CMEDIA, K_HEADSET, L"ATK N9" },
    // Other mice.
    { 0x1D57, kPidXenta,   0x000A, 0,      -1, 0, 0, P_XENTA, 0, K_MOUSE, nullptr },
    { 0x1D57, kPidXenta,   0xFF00, 0x0001, -1, 0, 0, P_XENTA, 0, K_MOUSE, nullptr },
    { 0x3151, kPidRy,      0xFFFF, 0x0002,  2, 65, F_FEAT, P_ASK, Q_RY, K_MOUSE, L"Attack Shark R3" },
    { 0x361D, kPidUlx,     0xFF00, 0x0001, -1, 64, 0, P_ASK, Q_FINAL, K_MOUSE, L"Finalmouse ULX" },
    { 0x3057, kPidVaxee,   0xFF05, 0x0001, -1, 64, F_FEAT | F_NAME, P_ASK, Q_VAXEE, K_MOUSE, L"VAXEE" },
    { 0x1915, kPidSora,    0xFFA0, 0x0001, -1, 32, F_FEAT, P_ASK, Q_SORA, K_MOUSE, L"Ninjutso Sora V2" },
    { 0x1915, kPidPm1,     0xFFA0, 0x0001, -1, 32, F_FEAT, P_ASK, Q_SORA, K_MOUSE, L"Sprime PM1" },
    { 0x093A, kPidTen,     0xFF01, 0x0001, -1, 16, F_FEAT, P_ASK, Q_TEN, K_MOUSE, L"Ninjutso Ten" },
    { 0x2516, kPidMm712,   0xFF0A, 0x0001,  3, 4, 0, P_ASK, Q_CM, K_MOUSE, L"Cooler Master MM712 / MM731" },
    { 0x04A5, kPidEcCw,    PAGE_VENDOR, 0, -1, 65, F_OUT_EXACT, P_ASK, Q_ZOWIE, K_MOUSE, L"ZOWIE EC-CW" },
    { 0x04A5, kPidEcCw,    0x00FF, 0,      -1, 65, F_OUT_EXACT, P_ASK, Q_ZOWIE, K_MOUSE, L"ZOWIE EC-CW" },
    { 0x1E7D, kPidKoneAir, 0xFF00, 0x0001,  2, 3, 0, P_ASK, Q_ROCCAT, K_MOUSE, L"ROCCAT Kone Pro Air" },
    { 0x0DB0, kPidVersa,   0xFF0D, 0x00B0,  1, 3, 0, P_ASK, Q_MSI, K_MOUSE, L"MSI VERSA 300 ELITE" },
    { 0x0DB0, kPidGm31,    0xFF00, 0x0001,  1, 3, 0, P_ASK, Q_MSI, K_MOUSE, L"MSI CLUTCH GM31" },
    { 0x258A, kPidSino,    0xFF00, 0x0001,  1, 8, F_FEAT | F_NAME, P_ASK, Q_REDRAGON, K_MOUSE, nullptr },
    // Keyboards.
    { 0x0B05, kPidAzoth,   0xFF00, 0,       1, 65, F_SLOW, P_ASK, Q_ROG_KB, K_KEYBOARD, L"Asus ROG Azoth" },
    { 0x0B05, kPidFalchion, 0xFF00, 0,      1, 65, F_SLOW, P_ASK, Q_ROG_FALCHION, K_KEYBOARD, L"Asus ROG Falchion" },
    { 0x3554, kPidAula,    0xFF02, 0x0002, -1, 20, F_OUT_EXACT | F_SLOW, P_ASK, Q_AULA, K_KEYBOARD, nullptr },
    { 0x0C45, kPidSonix,   0xFF60, 0x0061, -1, 33, F_OUT_EXACT | F_SLOW, P_ASK, Q_SONIX, K_KEYBOARD, nullptr },
    { 0x0C45, kPidSonixF87, 0xFF80, 0x0001, -1, 33, F_OUT_EXACT | F_SLOW, P_ASK, Q_SONIX, K_KEYBOARD, L"AULA F87 Pro" },
    // Other controllers.
    { 0x2DC8, kPidU2W,     0xFF7A, 0x0001, -1, 64, 0, P_ASK, Q_8BITDO, K_GAMEPAD, L"8BitDo Ultimate 2 Wireless" },
    { 0x2DC8, kPidU2W,     0xFFA0, 0x0001, -1, 64, 0, P_ASK, Q_8BITDO, K_GAMEPAD, L"8BitDo Ultimate 2 Wireless" },
    { 0x37D7, kPidVader5,  0xFFA0, 0x0001, -1, 6, 0, P_ASK, Q_FLYDIGI, K_GAMEPAD, L"Flydigi Vader 5 Pro" },
    { 0x37D7, kPidApex5,   0xFFA0, 0x0001, -1, 6, 0, P_ASK, Q_FLYDIGI_A5, K_GAMEPAD, L"Flydigi Apex 5" },
    { 0x37D7, kPidApex6,   0xFFA0, 0x0001, -1, 6, 0, P_ASK, Q_FLYDIGI_A6, K_GAMEPAD, L"Flydigi Apex 6" },
    { 0x3537, kPidNova2,   0xFF7A, 0,      -1, 3, 0, P_ASK, Q_NOVA2, K_GAMEPAD, L"GameSir Nova 2" },
    { 0x3537, kPidSuperNova, 0xFFA0, 0,    -1, 32, F_OUT_EXACT, P_ASK, Q_SUPERNOVA, K_GAMEPAD, L"GameSir Super Nova" },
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
        WORD len = m.flags & F_FEAT ? c.FeatureReportByteLength : c.OutputReportByteLength;
        if (m.flags & F_OUT_EXACT ? len != m.out : len < m.out) continue;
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

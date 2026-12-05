// Tests for the pure frame decoders of src/decode.h. Not part of Sakvolt.exe.
// Build and run: sh tests/run.sh (w64devkit / mingw-w64).
//
// Sample frames come from the reference projects' own tests and documentation:
//  - HeadsetControl tests/test_protocols.cpp and tests/test_hyperx_cloud_alpha_2_wireless.cpp
//  - Solaar tests/logitech_receiver/test_hidpp20_simple.py
//  - Linux hid-steelseries-arctis.c, hid-playstation.c (report layouts), openrazer (report layout)
//  - Logitech G Hub pro_x_wireless_headset_battery.xml (G PRO X curves)
// Frames built by hand from a documented layout are marked "layout".

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <initializer_list>
#include "../src/decode.h"

static int g_run, g_fail;

static void Check(const char* name, Reading r, bool ok, int pct, bool charging) {
    ++g_run;
    bool good = r.ok == ok && (!ok || (r.pct == pct && r.charging == charging));
    if (!good) {
        ++g_fail;
        printf("FAIL %s: got ok=%d pct=%d chg=%d, want ok=%d pct=%d chg=%d\n",
               name, r.ok, r.pct, r.charging, ok, pct, charging);
    }
}
static void CheckTrue(const char* name, bool v) {
    ++g_run;
    if (!v) { ++g_fail; printf("FAIL %s\n", name); }
}

// A frame padded with zeros to 64 bytes (HID reports are read at their full length).
struct Frame {
    BYTE b[128];
    Frame(std::initializer_list<int> l) { memset(b, 0, sizeof(b)); int i = 0; for (int v : l) b[i++] = (BYTE)v; }
};

static void TestLogitechHeadsets() {
    const LogiHs& g633 = kLogiHs[LH_G633];
    const LogiHs& pro = kLogiHs[LH_PRO];
    // HeadsetControl testHIDPPBatteryResponseParsing: 0x0F50 = 3920 mV, state 0x01; 0x1068 =
    // 4200 mV, state 0x03 (sent to device 0xFF with the G633 feature 0x08 0x0A here).
    Check("logi g633 3920 mV", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x08, 0x0A, 0x0F, 0x50, 0x01 }.b, 64, g633, -1), true, 74, false);
    Check("logi g633 4200 mV charging", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x08, 0x0A, 0x10, 0x68, 0x03 }.b, 64, g633, -1), true, 100, true);
    // HeadsetControl testHIDPPOfflineDetection: [2] == 0xFF.
    Check("logi off", DecodeLogiHs(Frame{ 0x11, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00 }.b, 64, g633, -1), false, 0, false);
    // Below the lowest calibrated voltage: invalid (HeadsetControl).
    Check("logi g633 too low", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x08, 0x0A, 0x0C, 0x1C, 0x01 }.b, 64, g633, -1), false, 0, false);
    // Answer to another feature: not ours.
    Check("logi other answer", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x0F, 0x50, 0x01 }.b, 64, g633, -1), false, 0, false);
    // 0x1F20 flags bit 0 clear: no valid measurement (Solaar decipher_adc_measurement).
    Check("logi flags 0", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x0E, 0xAE, 0x00 }.b, 64, pro, -1), false, 0, false);
    // G PRO X, G Hub curves. 3758 mV on battery = 50 %.
    Check("logi pro 3758 mV", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x0E, 0xAE, 0x01 }.b, 64, pro, -1), true, 50, false);
    // 4058 mV while charging = 43 % (G Hub charge curve). The discharge curve gave 96 %.
    Check("logi pro 4058 mV charging", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x0F, 0xDA, 0x03 }.b, 64, pro, -1), true, 43, true);
    Check("logi pro 4058 mV on battery", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x0F, 0xDA, 0x01 }.b, 64, pro, -1), true, 96, false);
    // While charging the level never goes down.
    Check("logi pro floor", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x0F, 0xA1, 0x03 }.b, 64, pro, 60), true, 60, true);
    // Topping phase: once at the top of the charge curve, the falling voltage means fuller.
    Check("logi pro topping 4224 mV", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x10, 0x80, 0x03 }.b, 64, pro, 86), true, 96, true);
    Check("logi pro topping 4208 mV", DecodeLogiHs(Frame{ 0x11, 0xFF, 0x06, 0x0D, 0x10, 0x70, 0x03 }.b, 64, pro, 96), true, 100, true);
    // Monotonic tables: higher voltage never gives a lower % (HeadsetControl testHIDPPVoltageToPercent).
    for (int t = 0; t < 4; ++t) {
        const Curve& c = kLogiHs[t].curve;
        int prev = -1;
        bool mono = true;
        for (int mv = 3000; mv <= 4400; mv += 10) {
            int p = Interp(c.mv, c.pct, c.n, mv);
            if (p < prev || p < 0 || p > 100) mono = false;
            prev = p;
        }
        CheckTrue("logi curve monotonic", mono);
    }
}

static void TestSteelSeries() {
    // Arctis 1: [06 12 status battery] (Linux: echo of the request, status 0x01 = off).
    Check("arctis1 75", DecodeArctis1(Frame{ 0x06, 0x12, 0x00, 75 }.b, 8), true, 75, false);
    Check("arctis1 off", DecodeArctis1(Frame{ 0x06, 0x12, 0x01, 75 }.b, 8), false, 0, false);
    Check("arctis1 other report", DecodeArctis1(Frame{ 0x06, 0x14, 0x03, 75 }.b, 8), false, 0, false);
    // Arctis 7: 06 14 -> 03 linked; 06 18 -> battery, overreports above 100 (capped).
    CheckTrue("arctis7 linked", Arctis7Linked(Frame{ 0x06, 0x14, 0x03 }.b, 8));
    CheckTrue("arctis7 not linked", !Arctis7Linked(Frame{ 0x06, 0x14, 0x01 }.b, 8));
    Check("arctis7 60", DecodeArctis7(Frame{ 0x06, 0x18, 60 }.b, 8), true, 60, false);
    Check("arctis7 capped", DecodeArctis7(Frame{ 0x06, 0x18, 110 }.b, 8), true, 100, false);
    // Arctis 9: [AA 01 ? level charging], level 0x64..0x9A (Linux driver).
    Check("arctis9 50 charging", DecodeArctis9(Frame{ 0xAA, 0x01, 0x00, 0x7F, 0x01 }.b, 12), true, 50, true);
    Check("arctis9 full", DecodeArctis9(Frame{ 0xAA, 0x01, 0x00, 0x9A, 0x00 }.b, 12), true, 100, false);
    Check("arctis9 off 55", DecodeArctis9(Frame{ 0x55 }.b, 12), false, 0, false);
    Check("arctis9 off stale", DecodeArctis9(Frame{ 0x03, 0x01, 0x00, 0x7F, 0x00 }.b, 12), false, 0, false);
    // Arctis Pro Wireless: status 0x02 = off, level 0..4 (HeadsetControl map 0..4 -> 0..100).
    CheckTrue("arctis pro online", ArctisProOnline(Frame{ 0x04 }.b, 2));
    CheckTrue("arctis pro off", !ArctisProOnline(Frame{ 0x02 }.b, 2));
    Check("arctis pro 3/4", DecodeArctisPro(Frame{ 0x03 }.b, 2), true, 75, false);
    // Nova: [B0 link ...] (Linux driver, Linux-Arctis-Manager).
    Check("arctis7+ 4 steps charging", DecodeNova(Frame{ 0xB0, 0x03, 0x04, 0x01 }.b, 128, NV_7PLUS), true, 100, true);
    Check("nova7 2 steps", DecodeNova(Frame{ 0xB0, 0x03, 0x02, 0x03 }.b, 128, NV_7_STEPS), true, 50, false);
    Check("nova7 pct", DecodeNova(Frame{ 0xB0, 0x03, 90, 0x03 }.b, 128, NV_7_PCT), true, 90, false);
    Check("nova7 pct full on cable", DecodeNova(Frame{ 0xB0, 0x03, 100, 0x02 }.b, 128, NV_7_PCT), true, 100, false);
    Check("nova7 off", DecodeNova(Frame{ 0xB0, 0x02, 90, 0x00 }.b, 128, NV_7_PCT), false, 0, false);
    Check("nova5 64 charging", DecodeNova(Frame{ 0xB0, 0x03, 0x00, 64, 0x01 }.b, 128, NV_5), true, 64, true);
    Check("nova5 off", DecodeNova(Frame{ 0xB0, 0x02, 0x00, 64, 0x00 }.b, 128, NV_5), false, 0, false);
    Check("nova other report", DecodeNova(Frame{ 0xB7, 0x03, 0x00, 64, 0x00 }.b, 128, NV_5), false, 0, false);
    // GameBuds: [B0 btL btR left right left% right%], 3 = out of the case (HeadsetControl,
    // Linux-Arctis-Manager; layout).
    Check("gamebuds both out, lower", DecodeGameBuds(Frame{ 0xB0, 0x01, 0x01, 0x03, 0x03, 80, 62 }.b, 64), true, 62, false);
    Check("gamebuds left only", DecodeGameBuds(Frame{ 0xB0, 0x01, 0x01, 0x03, 0x02, 80, 0 }.b, 64), true, 80, false);
    Check("gamebuds right only", DecodeGameBuds(Frame{ 0xB0, 0x01, 0x01, 0x02, 0x03, 0, 45 }.b, 64), true, 45, false);
    Check("gamebuds both docked", DecodeGameBuds(Frame{ 0xB0, 0x01, 0x01, 0x02, 0x02, 0, 0 }.b, 64), false, 0, false);
    Check("gamebuds other report", DecodeGameBuds(Frame{ 0xB7, 0x01, 0x01, 0x03, 0x03, 80, 62 }.b, 64), false, 0, false);
    Check("gamebuds bad level", DecodeGameBuds(Frame{ 0xB0, 0x01, 0x01, 0x03, 0x02, 200, 0 }.b, 64), false, 0, false);
    // Nova Pro Wireless: [6] = 0..8, [15] = 1 off, 2 charging (HeadsetControl).
    Check("nova pro 6/8 charging", DecodeNovaPro(Frame{ 0x06, 0xB0, 0, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0x02 }.b, 128), true, 75, true);
    Check("nova pro off", DecodeNovaPro(Frame{ 0x06, 0xB0, 0, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 }.b, 128), false, 0, false);
    // Nova Pro Omni: HeadsetControl testSteelSeriesNovaProOmniBattery capture.
    Frame omni{ 0x01, 0xb0, 0x00, 0x00, 0x04, 0x01, 0x30, 0x3c, 0x08, 0x01, 0x00, 0x0a, 0x05, 0x00, 0x08, 0x08, 0x03 };
    Check("omni capture", DecodeNovaOmni(omni.b, 64), true, 0x30, false);
    omni.b[15] = 0x02;
    Check("omni charging", DecodeNovaOmni(omni.b, 64), true, 0x30, true);
    omni.b[15] = 0x01;
    Check("omni off", DecodeNovaOmni(omni.b, 64), false, 0, false);
    Check("omni event 07", DecodeNovaOmni(Frame{ 0x07, 0x19 }.b, 64), false, 0, false);
    Check("omni truncated", DecodeNovaOmni(Frame{ 0x01, 0xb0, 0x00, 0x00, 0x04, 0x01, 0x30 }.b, 7), false, 0, false);
}

static void TestHyperX() {
    // Cloud II Wireless: [06 FF BB 02 .. [7] = %], [06 FF BB 03 [4] = charging] (HeadsetControl, layout).
    Frame lvl{ 0x06, 0xFF, 0xBB, 0x02, 0x00, 0x0F, 0xA0, 80 }, chg{ 0x06, 0xFF, 0xBB, 0x03, 0x01 };
    Check("cloud2 80 charging", DecodeHxCloud2(lvl.b, 20, chg.b, 20), true, 80, true);
    Check("cloud2 no charge answer", DecodeHxCloud2(lvl.b, 20, chg.b, -1), true, 80, false);
    Check("cloud2 wrong answer", DecodeHxCloud2(chg.b, 20, lvl.b, 20), false, 0, false);
    // Cloud Alpha Wireless: 21 BB 03 [3] == 1 off, 21 BB 0C [3] == 1 charging, 21 BB 0B [3] = %.
    CheckTrue("alpha online", HxAlphaOnline(Frame{ 0x21, 0xBB, 0x03, 0x02 }.b, 31));
    CheckTrue("alpha off", !HxAlphaOnline(Frame{ 0x21, 0xBB, 0x03, 0x01 }.b, 31));
    CheckTrue("alpha charging", HxAlphaCharging(Frame{ 0x21, 0xBB, 0x0C, 0x01 }.b, 31));
    Check("alpha 85", DecodeHxAlpha(Frame{ 0x21, 0xBB, 0x0B, 85 }.b, 31), true, 85, false);
    // Cloud Alpha 2 Wireless: HeadsetControl test_hyperx_cloud_alpha_2_wireless.cpp frames.
    CheckTrue("alpha2 connected", HxAlpha2Online(Frame{ 0x53, 0x01, 0x01 }.b, 64));
    CheckTrue("alpha2 off", !HxAlpha2Online(Frame{ 0x53, 0x01, 0x00 }.b, 64));
    Check("alpha2 93", DecodeHxAlpha2(Frame{ 0x51, 0x02, 0x5d, 0x00, 0x19, 0x00, 0x61, 0x10, 0x01, 0x01, 0x0a }.b, 64), true, 93, false);
    Check("alpha2 91 charging", DecodeHxAlpha2(Frame{ 0x51, 0x02, 0x5b, 0x01, 0x1c, 0x00, 0xea, 0x10, 0x01, 0x01, 0x0a }.b, 64), true, 91, true);
    // Cloud II Wireless (Kingston): [0B 00 BB 02 .. [7] = %], [0B 00 BB 03 [4] = charging]
    // (HeadsetControl, HyperHeadset; layout).
    Frame klvl{ 0x0B, 0x00, 0xBB, 0x02, 0x00, 0x00, 0x00, 67 }, kchg{ 0x0B, 0x00, 0xBB, 0x03, 0x01 };
    Check("cloud2 kingston 67 charging", DecodeHxKing(klvl.b, 64, kchg.b, 64), true, 67, true);
    Check("cloud2 kingston no charge answer", DecodeHxKing(klvl.b, 64, kchg.b, -1), true, 67, false);
    Check("cloud2 kingston not charging", DecodeHxKing(klvl.b, 64, Frame{ 0x0B, 0x00, 0xBB, 0x03, 0x00 }.b, 64), true, 67, false);
    Check("cloud2 kingston other cmd", DecodeHxKing(kchg.b, 64, klvl.b, 64), false, 0, false);
    Check("cloud2 kingston report 0A", DecodeHxKing(Frame{ 0x0A, 0x00, 0x02 }.b, 64, kchg.b, 64), false, 0, false);
    Check("cloud2 kingston above 100", DecodeHxKing(Frame{ 0x0B, 0x00, 0xBB, 0x02, 0, 0, 0, 200 }.b, 64, kchg.b, 64), false, 0, false);
    // Cloud Flight: [21 FF 05 hi lo] (HeadsetControl, HyperHeadset, cloud-flight-tray; layout).
    Check("flight 3784 = 50", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x0E, 0xC8 }.b, 20), true, 50, false);
    Check("flight 4096 = 100", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x10, 0x00 }.b, 20), true, 100, false);
    Check("flight 4093 = 99", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x0F, 0xFD }.b, 20), true, 99, false);
    Check("flight 3200 = 0", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x0C, 0x80 }.b, 20), true, 0, false);
    Check("flight 3100 = 0", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x0C, 0x1C }.b, 20), true, 0, false);
    Check("flight charging", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x10, 0x14 }.b, 20), true, -1, true);
    Check("flight 0x100C charging", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x10, 0x0C }.b, 20), true, -1, true);
    Check("flight 0x100B = 100", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x10, 0x0B }.b, 20), true, 100, false);
    Check("flight off", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x00, 0x00 }.b, 20), false, 0, false);
    Check("flight power event", DecodeHxFlight(Frame{ 0x64, 0x01 }.b, 2), false, 0, false);
    Check("flight short", DecodeHxFlight(Frame{ 0x21, 0xFF, 0x05, 0x0E }.b, 4), false, 0, false);
}

static void TestCorsair() {
    // HeadsetControl testCorsairBatteryResponseParsing frames.
    Check("corsair 75", DecodeCorsair(Frame{ 100, 0, 75, 177, 1 }.b, 5), true, 75, false);
    Check("corsair 50 charging", DecodeCorsair(Frame{ 100, 0, 50, 177, 4 }.b, 5), true, 50, true);
    Check("corsair disconnected", DecodeCorsair(Frame{ 100, 0, 0, 177, 0 }.b, 5), false, 0, false);
    Check("corsair mic up 65", DecodeCorsair(Frame{ 100, 0, 0x80 | 65, 177, 2 }.b, 5), true, 65, false);
}

static void TestRazer() {
    // openrazer razer_report layout: [0] status, [6] class, [7] id, [8..] arguments.
    int a = -1;
    CheckTrue("razer ok", RazerAnswer(Frame{ 0x02, 0x1F, 0, 0, 0, 0x02, 0x07, 0x80, 0x00, 0xFF }.b, 0x80, &a) == RZ_OK && a == 255);
    CheckTrue("razer 100 %", RazerPct(255) == 100 && RazerPct(128) == 50 && RazerPct(0) == 0);
    CheckTrue("razer busy", RazerAnswer(Frame{ 0x01, 0x1F, 0, 0, 0, 0x02, 0x07, 0x80 }.b, 0x80, &a) == RZ_BUSY);
    CheckTrue("razer timeout", RazerAnswer(Frame{ 0x04, 0x1F, 0, 0, 0, 0x02, 0x07, 0x80 }.b, 0x80, &a) == RZ_FAIL);
    CheckTrue("razer other command", RazerAnswer(Frame{ 0x02, 0x1F, 0, 0, 0, 0x02, 0x07, 0x84, 0, 1 }.b, 0x80, &a) == RZ_OTHER);
}

static void TestPlayStation() {
    // hid-playstation.c layouts (status byte: DualSense 1 + 52, DualShock 4 1 + 29).
    Frame ds{ 0x01 };
    ds.b[53] = 0x18;  // charging, level 8
    Check("dualsense usb 85 charging", DecodeDualSense(ds.b, 64, true), true, 85, true);
    ds.b[53] = 0x2A;
    Check("dualsense full", DecodeDualSense(ds.b, 64, true), true, 100, false);
    ds.b[53] = 0x0A;
    Check("dualsense level 10", DecodeDualSense(ds.b, 64, true), true, 100, false);
    ds.b[53] = 0xA5;
    Check("dualsense error", DecodeDualSense(ds.b, 64, true), false, 0, false);
    Frame bt{ 0x31 };
    bt.b[54] = 0x07;
    Check("dualsense bt 75", DecodeDualSense(bt.b, 78, false), true, 75, false);
    Check("dualsense bt short report", DecodeDualSense(Frame{ 0x01 }.b, 10, false), false, 0, false);
    Frame d4{ 0x01 };
    d4.b[30] = 0x1B;  // cable, 11 = full
    Check("ds4 full", DecodeDualShock4(d4.b, 64, true, false), true, 100, false);
    d4.b[30] = 0x15;  // cable, level 5
    Check("ds4 55 charging", DecodeDualShock4(d4.b, 64, true, false), true, 55, true);
    d4.b[30] = 0x08;
    Check("ds4 85", DecodeDualShock4(d4.b, 64, true, false), true, 85, false);
    d4.b[31] = 0x04;
    Check("ds4 dongle empty", DecodeDualShock4(d4.b, 64, true, true), false, 0, false);
    Frame d4bt{ 0x11 };
    d4bt.b[32] = 0x0A;
    Check("ds4 bt 100", DecodeDualShock4(d4bt.b, 78, false, false), true, 100, false);
}

static void TestHidpp() {
    // Solaar test_hidpp20_simple.py frames.
    Check("hpp 1000 50 20 00", DecodeHpp1000(Frame{ 0x50, 0x20, 0x00, 0xFF, 0xFF }.b), true, 80, false);
    Check("hpp 1004 50 01 00", DecodeHpp1004(Frame{ 0x50, 0x01, 0x00, 0xFF, 0xFF }.b), true, 80, false);
    // 10 00 FF: 4096 mV = 92 % (Solaar). Flags 0x07 is no known charge state (Linux: unknown).
    Check("hpp 1001 10 00 FF", DecodeHpp1001(Frame{ 0x10, 0x00, 0xFF }.b), true, 92, false);
    Check("hpp 1001 charging", DecodeHpp1001(Frame{ 0x0F, 0xE3, 0x80 }.b), true, 90, true);
    Check("hpp 1001 full on cable", DecodeHpp1001(Frame{ 0x10, 0x5A, 0x81 }.b), true, 100, false);
    // Layout: 0x1004 coarse level only, charging states.
    Reading r = DecodeHpp1004(Frame{ 0x00, 0x08, 0x00 }.b);
    Check("hpp 1004 coarse full", r, true, 90, false);
    CheckTrue("hpp 1004 coarse is approx", r.approx);
    Check("hpp 1004 charging", DecodeHpp1004(Frame{ 0x37, 0x04, 0x01 }.b), true, 55, true);
    Check("hpp 1004 error", DecodeHpp1004(Frame{ 0x37, 0x04, 0x04 }.b), false, 0, false);
    Check("hpp 1000 full", DecodeHpp1000(Frame{ 0x00, 0x00, 0x03 }.b), true, 100, false);
    Check("hpp 1000 invalid battery", DecodeHpp1000(Frame{ 0x30, 0x00, 0x05 }.b), false, 0, false);
}

int main() {
    TestLogitechHeadsets();
    TestSteelSeries();
    TestHyperX();
    TestCorsair();
    TestRazer();
    TestPlayStation();
    TestHidpp();
    printf("%d tests, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}

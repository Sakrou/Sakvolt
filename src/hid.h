#pragma once

// ---------------------------------------------------------------------------------------
// HID: I/O with timeout (overlapped)
// ---------------------------------------------------------------------------------------

struct Hid {
    HANDLE h;
    HANDLE ev;
    USHORT inLen, outLen, featLen;
};

// Read/write access first. Fallbacks: read only (game controllers), then no access at all:
// enough for feature reports on collections Windows keeps for itself (Razer mice).
static bool HidOpen(Hid& d, const wchar_t* path) {
    static const DWORD kAccess[] = { GENERIC_READ | GENERIC_WRITE, GENERIC_READ, 0 };
    d.h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 3 && d.h == INVALID_HANDLE_VALUE; ++i)
        d.h = CreateFileW(path, kAccess[i], FILE_SHARE_READ | FILE_SHARE_WRITE,
                          nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (d.h == INVALID_HANDLE_VALUE) return false;
    d.ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    d.inLen = d.outLen = d.featLen = 0;
    PHIDP_PREPARSED_DATA pp;
    if (HidD_GetPreparsedData(d.h, &pp)) {
        HIDP_CAPS c;
        if (HidP_GetCaps(pp, &c) == HIDP_STATUS_SUCCESS) {
            d.inLen = c.InputReportByteLength;
            d.outLen = c.OutputReportByteLength;
            d.featLen = c.FeatureReportByteLength;
        }
        HidD_FreePreparsedData(pp);
    }
    return true;
}

static void HidClose(Hid& d) {
    CloseHandle(d.ev);
    CloseHandle(d.h);
}

// Sends an output report (length padded to the descriptor's).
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

// Reads input reports until match() accepts one, or until the timeout.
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

// Request, then the first report match() accepts, without the leading report ID 0 of devices that
// do not number their reports. out: 128 bytes. Returns the length, -1 without an answer.
template <class F>
static int HidTalk(Hid& d, const BYTE* req, DWORD len, BYTE* out, DWORD timeoutMs, F match) {
    if (len) {
        HidD_FlushQueue(d.h);  // what came before the request cannot be its answer
        if (!HidWrite(d, req, len)) return -1;
    }
    BYTE rx[256];
    int got = -1;
    HidReadMatch(d, rx, sizeof(rx), timeoutMs, [&](const BYTE* b, DWORD n) {
        if (n && b[0] == 0) { ++b; --n; }
        if (!match(b, (int)n)) return false;
        got = (int)Min<DWORD>(n, 128);
        CopyMemory(out, b, got);
        return true;
    });
    return got;
}

// Device node behind an interface path.
static bool NodeOf(const wchar_t* path, DEVINST* di) {
    wchar_t id[MAX_DEVICE_ID_LEN];
    DEVPROPTYPE t;
    ULONG sz = sizeof(id);
    return CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_Device_InstanceId, &t, (PBYTE)id, &sz, 0) == CR_SUCCESS &&
           CM_Locate_DevNodeW(di, id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS;
}

static bool ParentOf(const wchar_t* path, DEVINST* parent) {
    DEVINST di;
    return NodeOf(path, &di) && CM_Get_Parent(parent, di, 0) == CR_SUCCESS;
}

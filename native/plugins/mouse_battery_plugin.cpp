// Taskbar SysMon example plugin: wireless mouse battery reader.
//
// Supported devices (read-only HID queries, no vendor software required):
//   1. Attack Shark X11 (X11 Mouse software, 2.4G receiver VID_1D57 PID_FA60)
//      HID collection MI_02 Col03 (Usage Page 0x0A, 5-byte input report).
//      Report: [reportId=0x03][0x55][0x40][charging][battery %]
//   2. VXE Dragonfly R1 Pro Max ("잠자리 마우스", ATK HUB, VID_3554 PID_F58A)
//      HID collection 0xFF02 / usage 2 (MI_01 Col05, 17-byte in/out report).
//      16-byte COMPX command (Report ID 0x08) with checksum
//      checksum = 85 - ((8 + sum(command[0..14])) & 0xFF)
//      Commands: 0x03 online check, 0x01 session read, 0x04 battery level.
//      Battery response: [5]=valid length, [6]=battery %, [7]=charging, [8..9]=mV.
//
// Protocol v1 output (UTF-8 lines on stdout):
//   ITEM|mouse|<tone>|<label>|<value>
//   END
//
// The plugin keeps running; it emits a new block about once per second.
// It is a WIN32-subsystem process, so no console window is shown.
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr USHORT kX11Vendor = 0x1D57;
constexpr USHORT kX11Product = 0xFA60;
constexpr USHORT kX11UsagePage = 0x000A;
constexpr USHORT kX11Usage = 0;

constexpr USHORT kVxeVendor = 0x3554;
constexpr USHORT kVxeProduct = 0xF58A;
constexpr USHORT kVxeUsagePage = 0xFF02;
constexpr USHORT kVxeUsage = 2;

constexpr BYTE kVxeReportId = 0x08;
constexpr BYTE kVxeCmdDownloadData = 0x01;
constexpr BYTE kVxeCmdOnline = 0x03;
constexpr BYTE kVxeCmdBattery = 0x04;

constexpr ULONGLONG kX11ReportTimeoutMs = 500;
constexpr ULONGLONG kVxePollIntervalMs = 20000;

struct Snapshot {
    bool valid = false;
    int percent = 0;
    bool charging = false;
};

class DeviceState {
public:
    void Update(int percent, bool charging) {
        if (percent < 0) percent = 0;
        if (percent > 100) percent = 100;
        std::lock_guard<std::mutex> lock(mu_);
        valid_ = true;
        percent_ = percent;
        charging_ = charging;
    }

    Snapshot Get() const {
        std::lock_guard<std::mutex> lock(mu_);
        Snapshot s;
        s.valid = valid_;
        s.percent = percent_;
        s.charging = charging_;
        return s;
    }

private:
    mutable std::mutex mu_;
    bool valid_ = false;
    int percent_ = 0;
    bool charging_ = false;
};

struct HidInfo {
    std::wstring path;
    USHORT vendorId = 0;
    USHORT productId = 0;
    USHORT usagePage = 0;
    USHORT usage = 0;
    USHORT inputLen = 0;
    USHORT outputLen = 0;
    USHORT featureLen = 0;
};

std::wstring Lower(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(towlower(ch));
    return s;
}

std::vector<HidInfo> EnumerateHid() {
    std::vector<HidInfo> out;
    GUID guid{};
    HidD_GetHidGuid(&guid);
    HDEVINFO devs = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs == INVALID_HANDLE_VALUE) return out;

    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA did{};
        did.cbSize = sizeof(did);
        if (!SetupDiEnumDeviceInterfaces(devs, nullptr, &guid, index, &did)) break;

        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(devs, &did, nullptr, 0, &required, nullptr);
        if (required == 0) continue;

        std::vector<BYTE> buffer(required);
        auto* detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(devs, &did, detail, required, &required, nullptr)) continue;

        HidInfo info;
        info.path = detail->DevicePath;

        HANDLE h = CreateFileW(info.path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;

        HIDD_ATTRIBUTES attr{};
        attr.Size = sizeof(attr);
        if (HidD_GetAttributes(h, &attr)) {
            info.vendorId = attr.VendorID;
            info.productId = attr.ProductID;
        }

        PHIDP_PREPARSED_DATA preparsed = nullptr;
        if (HidD_GetPreparsedData(h, &preparsed)) {
            HIDP_CAPS caps{};
            if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS) {
                info.usagePage = caps.UsagePage;
                info.usage = caps.Usage;
                info.inputLen = caps.InputReportByteLength;
                info.outputLen = caps.OutputReportByteLength;
                info.featureLen = caps.FeatureReportByteLength;
            }
            HidD_FreePreparsedData(preparsed);
        }
        CloseHandle(h);
        out.push_back(std::move(info));
    }
    SetupDiDestroyDeviceInfoList(devs);
    return out;
}

bool QuitRequested() {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE) return false;
    DWORD avail = 0;
    if (!PeekNamedPipe(in, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) return false;
    char buf[64] = {};
    DWORD got = 0;
    if (!ReadFile(in, buf, sizeof(buf) - 1, &got, nullptr) || got == 0) return true;
    return true;
}

void EmitBlock(const std::string& s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &written, nullptr);
}

const char* ToneFor(int percent, bool charging) {
    if (charging) return "good";
    if (percent >= 50) return "good";
    if (percent >= 25) return "warn";
    if (percent >= 10) return "high";
    return "critical";
}

void AppendItem(std::string& out, const Snapshot& s, const char* label) {
    if (!s.valid) return;
    char value[32];
    snprintf(value, sizeof(value), "%d%%", s.percent);
    out += "ITEM|mouse|";
    out += ToneFor(s.percent, s.charging);
    out += "|";
    out += label;
    out += "|";
    out += value;
    out += "\n";
}

std::string BuildBlock(const Snapshot& x11, const Snapshot& vxe) {
    std::string out;
    AppendItem(out, x11, "Attack Shark X11");
    AppendItem(out, vxe, "VXE R1 Pro Max");
    out += "END\n";
    return out;
}

// ---------------------------------------------------------------------------
// Attack Shark X11 / X11 Mouse receiver (VID_1D57 PID_FA60)
// ---------------------------------------------------------------------------
bool IsX11Interface(const HidInfo& info) {
    if (info.vendorId != kX11Vendor || info.productId != kX11Product) return false;
    if (info.usagePage != kX11UsagePage || info.usage != kX11Usage) return false;
    return info.inputLen >= 5 && info.featureLen == 0;
}

void ParseX11Report(const BYTE* data, DWORD length, DeviceState& state) {
    // Full HID input report: 03 55 40 <charging> <percent>
    if (length >= 5 && data[1] == 0x55 && data[2] == 0x40) {
        int percent = data[4];
        if (percent <= 100) state.Update(percent, data[3] != 0);
        return;
    }
    // Tolerate a driver that strips the report ID.
    if (length >= 4 && data[0] == 0x55 && data[1] == 0x40) {
        int percent = data[3];
        if (percent <= 100) state.Update(percent, data[2] != 0);
    }
}

void X11Thread(std::atomic<bool>& stop, DeviceState& state) {
    while (!stop.load()) {
        std::vector<HidInfo> interfaces = EnumerateHid();
        const HidInfo* target = nullptr;
        for (const auto& info : interfaces) {
            if (IsX11Interface(info)) {
                target = &info;
                break;
            }
        }
        if (!target) {
            Sleep(1500);
            continue;
        }

        HANDLE h = CreateFileW(target->path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            Sleep(1500);
            continue;
        }
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ev) {
            CloseHandle(h);
            Sleep(1500);
            continue;
        }

        while (!stop.load()) {
            OVERLAPPED ov{};
            ov.hEvent = ev;
            ResetEvent(ev);

            BYTE report[64] = {};
            DWORD got = 0;
            BOOL ok = ReadFile(h, report, sizeof(report), &got, &ov);
            DWORD err = ok ? 0 : GetLastError();

            if (ok) {
                ParseX11Report(report, got, state);
                continue;
            }
            if (err != ERROR_IO_PENDING) break; // device removed or handle invalid

            DWORD wait = WaitForSingleObject(ev, static_cast<DWORD>(kX11ReportTimeoutMs));
            if (wait == WAIT_OBJECT_0) {
                DWORD done = 0;
                if (GetOverlappedResult(h, &ov, &done, FALSE) && done > 0) {
                    ParseX11Report(report, done, state);
                }
                continue;
            }
            if (wait == WAIT_TIMEOUT) {
                CancelIoEx(h, &ov);
                WaitForSingleObject(ev, 200);
                continue;
            }
            break;
        }

        CloseHandle(ev);
        CloseHandle(h);
        if (!stop.load()) Sleep(1000);
    }
}

// ---------------------------------------------------------------------------
// VXE Dragonfly R1 Pro Max / ATK HUB receiver (VID_3554 PID_F58A)
// ---------------------------------------------------------------------------
bool IsVxeInterface(const HidInfo& info) {
    if (info.vendorId != kVxeVendor || info.productId != kVxeProduct) return false;
    if (info.usagePage != kVxeUsagePage || info.usage != kVxeUsage) return false;
    return info.inputLen >= 17 && info.outputLen >= 17;
}

void BuildVxeReport(BYTE report[17], BYTE commandId, const BYTE* data, size_t dataLen) {
    ZeroMemory(report, 17);
    report[0] = kVxeReportId;
    report[1] = commandId;
    report[4] = static_cast<BYTE>(dataLen);
    if (dataLen && data) memcpy(report + 5, data, dataLen);
    int sum = 8;
    for (int i = 1; i <= 15; ++i) sum += report[i];
    report[16] = static_cast<BYTE>(85 - (sum & 0xFF));
}

bool OverlappedWrite(HANDLE h, HANDLE ev, const BYTE* data, DWORD length, DWORD timeoutMs) {
    OVERLAPPED ov{};
    ov.hEvent = ev;
    ResetEvent(ev);
    DWORD written = 0;
    BOOL ok = WriteFile(h, data, length, &written, &ov);
    if (!ok) {
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(ev, timeoutMs) != WAIT_OBJECT_0) {
            CancelIoEx(h, &ov);
            WaitForSingleObject(ev, 200);
            return false;
        }
        if (!GetOverlappedResult(h, &ov, &written, FALSE)) return false;
    }
    return written > 0;
}

bool OverlappedReadSome(HANDLE h, HANDLE ev, BYTE* buffer, DWORD size, DWORD timeoutMs, DWORD* outRead) {
    *outRead = 0;
    OVERLAPPED ov{};
    ov.hEvent = ev;
    ResetEvent(ev);
    DWORD got = 0;
    BOOL ok = ReadFile(h, buffer, size, &got, &ov);
    if (!ok) {
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(ev, timeoutMs) != WAIT_OBJECT_0) {
            CancelIoEx(h, &ov);
            WaitForSingleObject(ev, 200);
            return false;
        }
        if (!GetOverlappedResult(h, &ov, &got, FALSE)) return false;
    }
    *outRead = got;
    return true;
}

// Send one COMPX command and wait for the input report with the same command ID.
bool VxeTransact(HANDLE h, HANDLE ev, BYTE commandId, const BYTE* data, size_t dataLen,
                 DWORD timeoutMs, BYTE* response, DWORD responseCap, DWORD* responseLen) {
    BYTE report[17];
    BuildVxeReport(report, commandId, data, dataLen);
    if (!OverlappedWrite(h, ev, report, 17, timeoutMs)) return false;

    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        DWORD remaining = static_cast<DWORD>(deadline - now);
        BYTE buffer[64] = {};
        DWORD got = 0;
        if (!OverlappedReadSome(h, ev, buffer, sizeof(buffer), remaining, &got)) {
            now = GetTickCount64();
            if (now >= deadline) return false;
            continue;
        }
        if (got >= 2 && buffer[0] == kVxeReportId && buffer[1] == commandId) {
            DWORD copyLen = got < responseCap ? got : responseCap;
            if (response && responseCap) memcpy(response, buffer, copyLen);
            if (responseLen) *responseLen = got;
            return true;
        }
    }
}

void VxeReadOnce(DeviceState& state) {
    std::vector<HidInfo> interfaces = EnumerateHid();
    const HidInfo* target = nullptr;
    for (const auto& info : interfaces) {
        if (IsVxeInterface(info)) {
            target = &info;
            break;
        }
    }
    if (!target) return;

    HANDLE h = CreateFileW(target->path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) {
        CloseHandle(h);
        return;
    }

    BYTE response[64] = {};
    DWORD responseLen = 0;
    bool online = false;
    if (VxeTransact(h, ev, kVxeCmdOnline, nullptr, 0, 700, response, sizeof(response), &responseLen)) {
        // Online response: [5]=valid length, [6]=online flag.
        if (responseLen >= 7 && response[5] >= 1 && response[6] != 0) online = true;
    }

    if (online) {
        const BYTE session[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        if (VxeTransact(h, ev, kVxeCmdDownloadData, session, sizeof(session), 700,
                        response, sizeof(response), &responseLen)) {
            for (int attempt = 0; attempt < 4; ++attempt) {
                if (VxeTransact(h, ev, kVxeCmdBattery, nullptr, 0, 500,
                                response, sizeof(response), &responseLen)) {
                    // Battery response: [5]=valid length, [6]=%, [7]=charging, [8..9]=mV.
                    if (responseLen >= 10 && response[5] >= 2 && response[6] <= 100) {
                        state.Update(response[6], response[7] == 1);
                        break;
                    }
                }
                Sleep(150);
            }
        }
    }

    CloseHandle(ev);
    CloseHandle(h);
}

void VxeThread(std::atomic<bool>& stop, DeviceState& state) {
    // Let the quick X11 stream appear first, then poll the VXE receiver.
    for (int i = 0; i < 8 && !stop.load(); ++i) Sleep(100);
    while (!stop.load()) {
        VxeReadOnce(state);
        const int steps = static_cast<int>(kVxePollIntervalMs / 100);
        for (int i = 0; i < steps && !stop.load(); ++i) Sleep(100);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    DeviceState x11State;
    DeviceState vxeState;
    std::atomic<bool> stop{false};

    std::thread x11Thread(X11Thread, std::ref(stop), std::ref(x11State));
    std::thread vxeThread(VxeThread, std::ref(stop), std::ref(vxeState));

    bool first = true;
    ULONGLONG lastEmit = 0;
    for (;;) {
        if (QuitRequested()) break;
        ULONGLONG now = GetTickCount64();
        if (first || now - lastEmit >= 1000) {
            EmitBlock(BuildBlock(x11State.Get(), vxeState.Get()));
            lastEmit = now;
            first = false;
        }
        Sleep(100);
    }

    stop.store(true);
    if (x11Thread.joinable()) x11Thread.join();
    if (vxeThread.joinable()) vxeThread.join();
    return 0;
}

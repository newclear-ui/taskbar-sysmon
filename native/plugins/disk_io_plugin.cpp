// Taskbar SysMon example plugin: physical disk read/write speed.
//
// Protocol v1 (UTF-8 lines on stdout):
//   ITEM|disk|good|Disk 0 (C:)|W 4.5 MB/s
//   ITEM|disk|good|Disk 0 (C:)|R 12.3 MB/s
//   END
//
// Item order: first = write (top row when stacked), second = read (bottom row).
//
// Reads the Windows PDH counters:
//   \PhysicalDisk(*)\Disk Read Bytes/sec
//   \PhysicalDisk(*)\Disk Write Bytes/sec
//
// Select a disk with args in the plugin .ini:
//   args=-disk C:     (drive letter; default: the Windows system drive)
//   args=-disk 0      (physical disk number)
//
// The label includes the PDH instance, e.g. "Disk 0 (C: D:)", so it is clear
// which disk is being shown. This plugin is read-only and needs no admin rights.
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <string>
#include <vector>

namespace {

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring Lower(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(towlower(ch));
    return s;
}

void EmitBlock(const std::string& s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &written, nullptr);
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

bool WaitQuit(DWORD totalMs) {
    for (DWORD waited = 0; waited < totalMs; waited += 100) {
        if (QuitRequested()) return true;
        Sleep(100);
    }
    return false;
}

std::wstring ParseDiskArg() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring disk;
    if (!argv) return disk;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if ((arg == L"-disk" || arg == L"--disk") && i + 1 < argc) {
            disk = argv[++i];
        } else if (arg.rfind(L"-disk=", 0) == 0) {
            disk = arg.substr(6);
        } else if (arg.rfind(L"--disk=", 0) == 0) {
            disk = arg.substr(7);
        }
    }
    LocalFree(argv);
    return TrimW(disk);
}

std::wstring SystemDriveLetter() {
    wchar_t winDir[MAX_PATH] = {};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) >= 2 && winDir[1] == L':') {
        wchar_t drive[3] = {static_cast<wchar_t>(towupper(winDir[0])), L':', 0};
        return drive;
    }
    return L"C:";
}

std::wstring DiskLabelFromInstance(const std::wstring& rawInstance) {
    std::wstring instance = TrimW(rawInstance);
    if (instance.empty()) return L"Disk";
    size_t sp = instance.find(L' ');
    if (sp == std::wstring::npos) return L"Disk " + instance;
    std::wstring number = instance.substr(0, sp);
    std::wstring rest = TrimW(instance.substr(sp + 1));
    if (rest.empty()) return L"Disk " + number;
    return L"Disk " + number + L" (" + rest + L")";
}

bool InstanceMatches(const std::wstring& rawInstance, const std::wstring& rawSelector) {
    std::wstring instance = Lower(TrimW(rawInstance));
    std::wstring selector = Lower(TrimW(rawSelector));
    if (selector.empty() || instance == L"_total") return false;
    if (selector.size() == 1 && iswalpha(selector[0])) selector += L':';
    size_t sp = instance.find(L' ');
    std::wstring number = sp == std::wstring::npos ? instance : instance.substr(0, sp);
    if (selector == number) return true;
    if (selector.find(L':') != std::wstring::npos) {
        // Drive letter selector: avoid matching "c:" inside an unrelated token.
        size_t pos = instance.find(selector);
        while (pos != std::wstring::npos) {
            bool leftOk = (pos == 0 || iswspace(instance[pos - 1]));
            bool rightOk = (pos + selector.size() == instance.size() || iswspace(instance[pos + selector.size()]));
            if (leftOk && rightOk) return true;
            pos = instance.find(selector, pos + 1);
        }
        return false;
    }
    return instance.find(selector) != std::wstring::npos;
}

std::string FormatSpeed(double bytesPerSec) {
    if (bytesPerSec < 0.0) bytesPerSec = 0.0;
    char buf[32];
    if (bytesPerSec >= 1024.0 * 1024.0 * 1024.0) {
        snprintf(buf, sizeof(buf), "%.1f GB/s", bytesPerSec / (1024.0 * 1024.0 * 1024.0));
    } else if (bytesPerSec >= 1024.0 * 1024.0) {
        snprintf(buf, sizeof(buf), "%.1f MB/s", bytesPerSec / (1024.0 * 1024.0));
    } else if (bytesPerSec >= 1024.0) {
        snprintf(buf, sizeof(buf), "%.1f KB/s", bytesPerSec / 1024.0);
    } else {
        snprintf(buf, sizeof(buf), "%.0f B/s", bytesPerSec);
    }
    return buf;
}

struct PdhState {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER readCounter = nullptr;
    PDH_HCOUNTER writeCounter = nullptr;

    bool Open() {
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
            query = nullptr;
            return false;
        }
        if (PdhAddEnglishCounterW(query, L"\\PhysicalDisk(*)\\Disk Read Bytes/sec", 0, &readCounter) != ERROR_SUCCESS ||
            PdhAddEnglishCounterW(query, L"\\PhysicalDisk(*)\\Disk Write Bytes/sec", 0, &writeCounter) != ERROR_SUCCESS) {
            Close();
            return false;
        }
        PdhCollectQueryData(query);
        return true;
    }

    void Close() {
        if (query) {
            PdhCloseQuery(query);
            query = nullptr;
        }
        readCounter = nullptr;
        writeCounter = nullptr;
    }
};

struct CounterArray {
    std::vector<BYTE> buffer;
    DWORD count = 0;

    bool Load(PDH_HCOUNTER counter) {
        buffer.clear();
        count = 0;
        DWORD size = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, nullptr);
        if (status != PDH_MORE_DATA || size == 0) return false;
        buffer.resize(size);
        status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count,
                                              reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data()));
        return status == ERROR_SUCCESS && count > 0;
    }

    const PDH_FMT_COUNTERVALUE_ITEM_W* Items() const {
        return reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
    }
};

bool ValidValue(const PDH_FMT_COUNTERVALUE& value) {
    return value.CStatus == PDH_CSTATUS_VALID_DATA || value.CStatus == PDH_CSTATUS_NEW_DATA;
}

void BuildAndEmit(const CounterArray& reads, const CounterArray& writes, const std::wstring& selector) {
    const int n = static_cast<int>(std::min(reads.count, static_cast<DWORD>(0x7fffffff)));
    const auto* readItems = reads.Items();
    int selected = -1;
    std::wstring selectedInstance;

    if (!selector.empty()) {
        for (int i = 0; i < n; ++i) {
            if (readItems[i].szName && InstanceMatches(readItems[i].szName, selector)) {
                selected = i;
                selectedInstance = readItems[i].szName;
                break;
            }
        }
    } else {
        std::wstring sysDrive = SystemDriveLetter();
        for (int i = 0; i < n; ++i) {
            if (readItems[i].szName && InstanceMatches(readItems[i].szName, sysDrive)) {
                selected = i;
                selectedInstance = readItems[i].szName;
                break;
            }
        }
        if (selected < 0) {
            for (int i = 0; i < n; ++i) {
                std::wstring name = readItems[i].szName ? TrimW(readItems[i].szName) : L"";
                if (!name.empty() && _wcsicmp(name.c_str(), L"_Total") != 0) {
                    selected = i;
                    selectedInstance = name;
                    break;
                }
            }
        }
    }

    if (selected < 0) {
        EmitBlock("END\n");
        return;
    }

    double readBps = ValidValue(readItems[selected].FmtValue) ? readItems[selected].FmtValue.doubleValue : 0.0;
    double writeBps = 0.0;
    const auto* writeItems = writes.Items();
    int wn = static_cast<int>(std::min(writes.count, static_cast<DWORD>(0x7fffffff)));
    for (int i = 0; i < wn; ++i) {
        if (writeItems[i].szName && _wcsicmp(writeItems[i].szName, selectedInstance.c_str()) == 0) {
            if (ValidValue(writeItems[i].FmtValue)) writeBps = writeItems[i].FmtValue.doubleValue;
            break;
        }
    }
    if (readBps < 0.0) readBps = 0.0;
    if (writeBps < 0.0) writeBps = 0.0;

    std::wstring label = DiskLabelFromInstance(selectedInstance);
    if (label.size() > 63) label.resize(63);
    std::string out = "ITEM|disk|good|";
    out += WideToUtf8(label);
    out += "|W ";
    out += FormatSpeed(writeBps); // top row: write
    out += "\nITEM|disk|good|";
    out += WideToUtf8(label);
    out += "|R ";
    out += FormatSpeed(readBps); // bottom row: read
    out += "\nEND\n";
    EmitBlock(out);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const std::wstring selector = ParseDiskArg();
    PdhState pdh;
    for (;;) {
        if (QuitRequested()) return 0;
        if (!pdh.Open()) {
            EmitBlock("END\n");
            if (WaitQuit(3000)) return 0;
            continue;
        }
        while (!QuitRequested()) {
            if (WaitQuit(1000)) {
                pdh.Close();
                return 0;
            }
            if (PdhCollectQueryData(pdh.query) != ERROR_SUCCESS) {
                EmitBlock("END\n");
                continue;
            }
            CounterArray reads, writes;
            if (!reads.Load(pdh.readCounter) || !writes.Load(pdh.writeCounter)) {
                EmitBlock("END\n");
                continue;
            }
            BuildAndEmit(reads, writes, selector);
        }
        pdh.Close();
        return 0;
    }
}

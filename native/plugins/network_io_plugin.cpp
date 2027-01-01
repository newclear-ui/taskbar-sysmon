// Taskbar SysMon example plugin: LAN / Wi-Fi upload & download speed.
//
// Protocol v1 (UTF-8 lines on stdout):
//   ITEM|dot|good|LAN (Ethernet)|↑ 0.3 MB/s
//   ITEM|dot|good|LAN (Ethernet)|↓ 1.2 MB/s
//   END
//
// Reads per-interface byte counters with GetIfTable2 (iphlpapi) and computes
// one-second deltas. Only active Ethernet / Wi-Fi interfaces are considered.
//
// Select an adapter with args in the plugin .ini:
//   args=                         (auto: active adapter with the most traffic)
//   args=-adapter "Wi-Fi"         (matches alias or description, case-insensitive)
//   args=-adapter 12              (interface index)
//
// The label starts with "LAN" or "WiFi" so the connection type is always clear.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <ipifcons.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <map>
#include <string>
#include <utility>
#include <vector>

#ifndef IF_TYPE_IEEE80211
#define IF_TYPE_IEEE80211 71
#endif
#ifndef IF_TYPE_ETHERNET_CSMACD
#define IF_TYPE_ETHERNET_CSMACD 6
#endif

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

std::wstring ParseAdapterArg() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring adapter;
    if (!argv) return adapter;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if ((arg == L"-adapter" || arg == L"--adapter") && i + 1 < argc) {
            adapter = argv[++i];
        } else if (arg.rfind(L"-adapter=", 0) == 0) {
            adapter = arg.substr(9);
        } else if (arg.rfind(L"--adapter=", 0) == 0) {
            adapter = arg.substr(10);
        }
    }
    LocalFree(argv);
    return TrimW(adapter);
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

struct AdapterSnap {
    ULONG64 luid = 0;
    ULONG index = 0;
    bool wifi = false;
    bool hardware = false;
    std::wstring alias;
    std::wstring description;
    unsigned long long inBytes = 0;
    unsigned long long outBytes = 0;
    unsigned long long inDelta = 0;
    unsigned long long outDelta = 0;
};

bool CollectAdapters(bool hardwareOnly, std::vector<AdapterSnap>& out) {
    out.clear();
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table) return false;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        if (row.OperStatus != IfOperStatusUp) continue;
        if (row.Type != IF_TYPE_ETHERNET_CSMACD && row.Type != IF_TYPE_IEEE80211) continue;
        bool hardware = row.InterfaceAndOperStatusFlags.HardwareInterface != 0;
        if (hardwareOnly && !hardware) continue;
        AdapterSnap s;
        s.luid = static_cast<ULONG64>(row.InterfaceLuid.Value);
        s.index = row.InterfaceIndex;
        s.wifi = (row.Type == IF_TYPE_IEEE80211);
        s.hardware = hardware;
        s.alias = row.Alias;
        s.description = row.Description;
        s.inBytes = row.InOctets;
        s.outBytes = row.OutOctets;
        out.push_back(std::move(s));
    }
    FreeMibTable(table);
    return true;
}

bool SelectorMatches(const AdapterSnap& adapter, const std::wstring& selector) {
    std::wstring sel = Lower(TrimW(selector));
    if (sel.empty()) return false;
    bool numeric = true;
    for (wchar_t ch : sel) {
        if (!iswdigit(ch)) {
            numeric = false;
            break;
        }
    }
    if (numeric) return adapter.index == static_cast<ULONG>(_wtoi(sel.c_str()));
    if (Lower(adapter.alias).find(sel) != std::wstring::npos) return true;
    if (Lower(adapter.description).find(sel) != std::wstring::npos) return true;
    return false;
}

std::wstring BuildLabel(const AdapterSnap& adapter) {
    std::wstring label = adapter.wifi ? L"WiFi" : L"LAN";
    std::wstring alias = TrimW(adapter.alias);
    if (!alias.empty()) {
        label += L" (" + alias + L")";
    }
    if (label.size() > 60) label.resize(60);
    return label;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const std::wstring selector = ParseAdapterArg();
    std::map<unsigned long long, std::pair<unsigned long long, unsigned long long>> previous;
    bool havePrevious = false;

    for (;;) {
        if (WaitQuit(1000)) return 0;

        std::vector<AdapterSnap> adapters;
        bool ok = CollectAdapters(true, adapters);
        if (adapters.empty()) ok = CollectAdapters(false, adapters);
        if (!ok || adapters.empty()) {
            previous.clear();
            havePrevious = false;
            EmitBlock("END\n");
            continue;
        }

        for (auto& adapter : adapters) {
            auto it = previous.find(adapter.luid);
            if (it != previous.end()) {
                if (adapter.inBytes >= it->second.first) adapter.inDelta = adapter.inBytes - it->second.first;
                if (adapter.outBytes >= it->second.second) adapter.outDelta = adapter.outBytes - it->second.second;
            }
        }
        previous.clear();
        for (const auto& adapter : adapters) {
            previous[adapter.luid] = {adapter.inBytes, adapter.outBytes};
        }
        if (!havePrevious) {
            havePrevious = true;
            continue;
        }

        int chosen = -1;
        if (!selector.empty()) {
            for (int i = 0; i < static_cast<int>(adapters.size()); ++i) {
                if (SelectorMatches(adapters[static_cast<size_t>(i)], selector)) {
                    chosen = i;
                    break;
                }
            }
        } else {
            unsigned long long best = 0;
            for (int i = 0; i < static_cast<int>(adapters.size()); ++i) {
                const auto& a = adapters[static_cast<size_t>(i)];
                unsigned long long total = a.inDelta + a.outDelta;
                if (chosen < 0 || total > best) {
                    chosen = i;
                    best = total;
                }
            }
        }
        if (chosen < 0) {
            EmitBlock("END\n");
            continue;
        }

        const AdapterSnap& a = adapters[static_cast<size_t>(chosen)];
        std::wstring label = BuildLabel(a);
        std::string out = "ITEM|dot|good|";
        out += WideToUtf8(label);
        out += "|↑ ";
        out += FormatSpeed(static_cast<double>(a.outDelta)); // top row: upload
        out += "\nITEM|dot|good|";
        out += WideToUtf8(label);
        out += "|↓ ";
        out += FormatSpeed(static_cast<double>(a.inDelta)); // bottom row: download
        out += "\nEND\n";
        EmitBlock(out);
    }
}

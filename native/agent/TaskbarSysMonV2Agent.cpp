// Taskbar SysMon v2 — TaskbarSysMonV2Agent.exe
//
// Per-user agent + tray UI for the native (non-Windhawk) Taskbar SysMon v2.
// Finds the explorer.exe process that owns the taskbar (Shell_TrayWnd) and
// injects TaskbarSysMonV2Bootstrap.dll into it with CreateRemoteThread +
// LoadLibraryW. Watches for explorer restarts and re-injects automatically.
//
// Also provides a notification-area icon (Settings / About / restart widget /
// exit) and the Settings / About windows. Settings are stored in
// HKCU\Software\TaskbarSysMon and picked up by the widget within ~1 second.
//
// Commands:
//   run      supervisor + tray icon (started at logon via HKCU Run)
//   inject   inject once and verify
//   reload   tell the bootstrap to reload the widget DLL (pairs with .new file)
//   unload   stop the widget inside explorer (bootstrap stays idle)
//   wake     wake an idle bootstrap to start the widget again
//   stop     stop the supervisor/tray process
//   status   write/print current state
//   settings open the Settings window of the running tray agent
//   about    open the About window of the running tray agent

#include <windows.h>
#include <shellapi.h>
#include <dxgi.h>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
#include "resource.h"
#include "../common/log_util.h"

namespace {

const wchar_t* kAgentMutex = L"Local\\TaskbarSysMonV2AgentMutex";
const wchar_t* kAgentStopEvent = L"Local\\TaskbarSysMonV2AgentStop";
const wchar_t* kBootstrapDll = L"TaskbarSysMonV2Bootstrap.dll";
const wchar_t* kTrayWndClass = L"TaskbarSysMonV2AgentTrayWnd";
const wchar_t* kSettingsWndClass = L"TaskbarSysMonV2SettingsWnd";
const wchar_t* kAboutWndClass = L"TaskbarSysMonV2AboutWnd";
const wchar_t* kSettingsRegKey = L"Software\\TaskbarSysMon";
const wchar_t* kRunRegKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValueName = L"TaskbarSysMonV2Agent";
const wchar_t* kAppVersion = L"0.1.6b";

const UINT WM_APP_TRAY = WM_APP + 10;
const UINT WM_APP_SUPERVISOR_STOPPED = WM_APP + 11;
const UINT WM_APP_RELANG_SETTINGS = WM_APP + 12;
const UINT IDM_SETTINGS = 41001;
const UINT IDM_ABOUT = 41002;
const UINT IDM_RESTART = 41003;
const UINT IDM_EXIT = 41004;

const int IDC_SET_PLACEMENT = 2001;
const int IDC_SET_LINES = 2002;
const int IDC_SET_TEMP = 2003;
const int IDC_SET_LOAD = 2004;
const int IDC_SET_CLOCK = 2005;
const int IDC_SET_POWER = 2006;
const int IDC_SET_FAN = 2007;
const int IDC_SET_ORDER = 2008;
const int IDC_SET_UP = 2009;
const int IDC_SET_DOWN = 2010;
const int IDC_SET_MINVIS = 2011;
const int IDC_SET_ROTATE = 2012;
const int IDC_SET_GPU = 2013;
const int IDC_SET_AUTORUN = 2014;
const int IDC_SET_APPLY = 2015;
const int IDC_SET_OK = 2016;
const int IDC_SET_CANCEL = 2017;
const int IDC_SET_STATUS = 2018;
const int IDC_SET_LANGUAGE = 2023;
const int IDC_SET_SHOWGPU = 2024;
const int IDC_SET_MEM = 2025;
const int IDC_SET_LOGS = 2026;
const int IDC_SET_FANPCT = 2027;
const int IDC_SET_MEMPCT = 2028;
const int IDC_SET_METRICICONS = 2029;
const int IDC_ABOUT_CLOSE = 2020;
const int IDC_ABOUT_GITHUB = 2021;

HINSTANCE g_hInst = nullptr;
HWND g_hTrayWnd = nullptr;
HWND g_hSettingsWnd = nullptr;
HWND g_hAboutWnd = nullptr;
HANDLE g_supStopEvent = nullptr;
HANDLE g_supervisorThread = nullptr;
NOTIFYICONDATAW g_nid{};
bool g_trayAdded = false;
HICON g_hTrayIcon = nullptr;
UINT g_msgTaskbarCreated = 0;
UINT g_uiDpi = 96;
HFONT g_uiFont = nullptr;
HFONT g_uiBoldFont = nullptr;
HFONT g_uiTitleFont = nullptr;
HICON g_hAboutIcon = nullptr;
bool g_trayExitRequested = false;
bool g_english = false;
std::wstring g_pendingStatus;

void OpenSettingsWindow();
void OpenAboutWindow();
void RefreshTrayIconTip();

inline const wchar_t* T(const wchar_t* ko, const wchar_t* en) { return g_english ? en : ko; }

void LoadLanguage() {
    HKEY key = nullptr;
    std::wstring lang = L"ko";
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\TaskbarSysMon", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        wchar_t buf[32] = {};
        DWORD cb = sizeof(buf), type = 0;
        if (RegQueryValueExW(key, L"language", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ)) {
            lang = buf;
        }
        RegCloseKey(key);
    }
    g_english = (lang == L"en" || lang == L"EN" || lang == L"English");
}

std::wstring LogFolderPath() {
    return TsmResolveLogDir(reinterpret_cast<const void*>(&LogFolderPath), L"v2-agent.log");
}

std::wstring LogFilePath() {
    std::wstring base = LogFolderPath();
    return base.empty() ? base : base + L"\\v2-agent.log";
}

void Log(const wchar_t* fmt, ...) {
    std::wstring path = LogFilePath();
    if (path.empty()) return;
    TsmRotateLogIfNeeded(path);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"a, ccs=UTF-8") != 0 || !f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d.%03d [pid=%lu] ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
             GetCurrentProcessId());
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fputws(L"\n", f);
    fclose(f);
}

void OpenLogFolder() {
    std::wstring folder = LogFolderPath();
    if (folder.empty()) return;
    std::wstring target = folder;
    const wchar_t* names[] = {L"v2-widget.log", L"v2-agent.log", L"v2-bootstrap.log"};
    for (const wchar_t* name : names) {
        std::wstring p = folder + L"\\" + name;
        DWORD attr = GetFileAttributesW(p.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            target = p;
            break;
        }
    }
    Log(L"view log requested");
    DWORD attr = GetFileAttributesW(target.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        std::wstring args = L"/select,\"" + target + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path, n);
    size_t p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : s.substr(0, p);
}

std::wstring ExePath() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::wstring(path, n);
}

std::wstring EvName(const wchar_t* base, DWORD pid) {
    return std::wstring(L"Local\\") + base + L"_" + std::to_wstring(pid);
}

DWORD FindShellExplorerPid() {
    HWND h = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!h) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid;
}

bool EventExists(const std::wstring& name) {
    HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, name.c_str());
    if (h) {
        CloseHandle(h);
        return true;
    }
    return false;
}

bool WaitEventExists(const std::wstring& name, bool exists, DWORD timeoutMs) {
    ULONGLONG start = GetTickCount64();
    for (;;) {
        if (EventExists(name) == exists) return true;
        if (GetTickCount64() - start >= timeoutMs) return false;
        Sleep(100);
    }
}

bool InjectDll(DWORD pid, const std::wstring& dllPath, DWORD* outErr) {
    if (outErr) *outErr = 0;
    HANDLE h = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                               PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE,
                           FALSE, pid);
    if (!h) {
        if (outErr) *outErr = GetLastError();
        return false;
    }
    const SIZE_T bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        if (outErr) *outErr = GetLastError();
        CloseHandle(h);
        return false;
    }
    SIZE_T written = 0;
    if (!WriteProcessMemory(h, remote, dllPath.c_str(), bytes, &written)) {
        if (outErr) *outErr = GetLastError();
        VirtualFreeEx(h, remote, 0, MEM_RELEASE);
        CloseHandle(h);
        return false;
    }
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        reinterpret_cast<void*>(GetProcAddress(k32, "LoadLibraryW")));
    if (!loadLibrary) {
        if (outErr) *outErr = ERROR_PROC_NOT_FOUND;
        VirtualFreeEx(h, remote, 0, MEM_RELEASE);
        CloseHandle(h);
        return false;
    }
    HANDLE th = CreateRemoteThread(h, nullptr, 0, loadLibrary, remote, 0, nullptr);
    if (!th) {
        if (outErr) *outErr = GetLastError();
        VirtualFreeEx(h, remote, 0, MEM_RELEASE);
        CloseHandle(h);
        return false;
    }
    DWORD wr = WaitForSingleObject(th, 5000);
    if (wr != WAIT_OBJECT_0) {
        if (outErr) *outErr = ERROR_TIMEOUT;
        CloseHandle(th);
        // Do not free remote memory or close the process while the thread may still run.
        return false;
    }
    DWORD exitCode = 0;
    GetExitCodeThread(th, &exitCode);
    CloseHandle(th);
    VirtualFreeEx(h, remote, 0, MEM_RELEASE);
    CloseHandle(h);
    if (exitCode == 0) {
        if (outErr) *outErr = ERROR_DLL_INIT_FAILED;
        return false;
    }
    return true;
}

bool EnsureInjected(DWORD pid) {
    if (!pid) return false;
    std::wstring boot = EvName(L"TaskbarSysMonV2Boot", pid);
    if (EventExists(boot)) return true;
    std::wstring dll = ExeDir() + L"\\" + kBootstrapDll;
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log(L"bootstrap dll missing");
        return false;
    }
    DWORD err = 0;
    if (!InjectDll(pid, dll, &err)) {
        Log(L"inject into pid=%lu failed gle=%lu", pid, err);
        return false;
    }
    bool ok = WaitEventExists(boot, true, 4000);
    Log(L"inject into pid=%lu: %ls", pid, ok ? L"ok" : L"no boot event");
    return ok;
}

HANDLE OpenEventFor(DWORD pid, const wchar_t* base) {
    return OpenEventW(EVENT_MODIFY_STATE, FALSE, EvName(base, pid).c_str());
}

bool SignalEvent(DWORD pid, const wchar_t* base) {
    HANDLE h = OpenEventFor(pid, base);
    if (!h) return false;
    SetEvent(h);
    CloseHandle(h);
    return true;
}

// ============================================================================
// Supervisor thread (inject / re-inject into the shell explorer process)
// ============================================================================
DWORD WINAPI SupervisorThreadProc(LPVOID) {
    DWORD lastTriedPid = 0;
    ULONGLONG lastTryTick = 0;
    DWORD wakePid = 0;
    ULONGLONG lastWakeTick = 0;
    for (;;) {
        if (WaitForSingleObject(g_supStopEvent, 0) == WAIT_OBJECT_0) break;
        DWORD pid = FindShellExplorerPid();
        if (pid) {
            std::wstring boot = EvName(L"TaskbarSysMonV2Boot", pid);
            std::wstring loaded = EvName(L"TaskbarSysMonV2Loaded", pid);
            if (!EventExists(boot)) {
                ULONGLONG now = GetTickCount64();
                if (pid != lastTriedPid || now - lastTryTick >= 5000) {
                    lastTriedPid = pid;
                    lastTryTick = now;
                    EnsureInjected(pid);
                }
            } else if (!EventExists(loaded)) {
                // Bootstrap is loaded but the widget is not running (idle after unload/switch).
                ULONGLONG now = GetTickCount64();
                if (pid != wakePid || now - lastWakeTick >= 4000) {
                    wakePid = pid;
                    lastWakeTick = now;
                    if (SignalEvent(pid, L"TaskbarSysMonV2Reload")) Log(L"woke idle bootstrap pid=%lu", pid);
                }
            } else {
                wakePid = 0;
            }
        }
        WaitForSingleObject(g_supStopEvent, 1000);
    }
    if (g_hTrayWnd) PostMessageW(g_hTrayWnd, WM_APP_SUPERVISOR_STOPPED, 0, 0);
    return 0;
}

// ============================================================================
// Settings storage (same HKCU\Software\TaskbarSysMon values the widget reads)
// ============================================================================
struct UiConfig {
    std::wstring placement = L"left";
    int lines = 2;
    bool show[6] = {true, true, true, true, true, true}; // temp, load, clock, power, fan, mem
    bool fanPercent = false;
    bool memPercent = false;
    bool metricIcons = true;
    bool showGpu = true;
    int gpuIndex = 0;
    std::wstring itemOrder = L"temp,load,clock,power,fan,mem";
    int minVisible = 2;
    int rotateSeconds = 2;
    bool shiftTaskbarLeft = true;
    std::wstring language = L"ko";
};

DWORD RegGetInt(HKEY key, const wchar_t* name, DWORD def) {
    DWORD type = 0, data = 0, cb = sizeof(data);
    LONG rc = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb);
    if (rc == ERROR_SUCCESS && type == REG_DWORD) return data;
    if (rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        wchar_t buf[64] = {};
        DWORD bcb = sizeof(buf), btype = 0;
        if (RegQueryValueExW(key, name, nullptr, &btype, reinterpret_cast<LPBYTE>(buf), &bcb) == ERROR_SUCCESS)
            return static_cast<DWORD>(_wtoi(buf));
    }
    return def;
}

std::wstring RegGetStr(HKEY key, const wchar_t* name, const wchar_t* def) {
    wchar_t buf[1024] = {};
    DWORD cb = sizeof(buf), type = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        buf[ARRAYSIZE(buf) - 1] = 0;
        return buf;
    }
    return def;
}

bool RegSetStr(HKEY key, const wchar_t* name, const std::wstring& value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool RegSetInt(HKEY key, const wchar_t* name, DWORD value) {
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS;
}

const int kMetricCount = 6;
const wchar_t* kMetricKeys[kMetricCount] = {L"temp", L"load", L"clock", L"power", L"fan", L"mem"};
const wchar_t* MetricLabel(int idx) {
    switch (idx) {
        case 0: return T(L"온도 (°C)", L"Temp (°C)");
        case 1: return T(L"사용률 (%)", L"Usage (%)");
        case 2: return T(L"클럭 (GHz)", L"Clock (GHz)");
        case 3: return T(L"전력 (W)", L"Power (W)");
        case 4: return T(L"팬 (RPM/%)", L"Fan (RPM/%)");
        case 5: return T(L"메모리 (RAM/VRAM)", L"Memory (RAM/VRAM)");
    }
    return L"";
}

void LoadUiConfig(UiConfig& c) {
    c = UiConfig{};
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsRegKey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        c.placement = RegGetStr(key, L"placement", L"left");
        c.lines = RegGetInt(key, L"lines", 2) == 1 ? 1 : 2;
        c.show[0] = RegGetInt(key, L"showTemp", 1) != 0;
        c.show[1] = RegGetInt(key, L"showLoad", 1) != 0;
        c.show[2] = RegGetInt(key, L"showClock", 1) != 0;
        c.show[3] = RegGetInt(key, L"showPower", 1) != 0;
        c.show[4] = RegGetInt(key, L"showFan", 1) != 0;
        c.show[5] = RegGetInt(key, L"showMem", 1) != 0;
        c.fanPercent = RegGetInt(key, L"fanPercent", 0) != 0;
        c.memPercent = RegGetInt(key, L"memPercent", 0) != 0;
        c.metricIcons = RegGetInt(key, L"metricIcons", 1) != 0;
        c.showGpu = RegGetInt(key, L"showGpu", 1) != 0;
        DWORD gi = RegGetInt(key, L"gpuIndex", 0);
        c.gpuIndex = static_cast<int>(gi > 15 ? 15 : gi);
        c.itemOrder = RegGetStr(key, L"itemOrder", L"temp,load,clock,power,fan,mem");
        DWORD mv = RegGetInt(key, L"minVisible", 2);
        c.minVisible = (mv < 1 || mv > 6) ? 2 : static_cast<int>(mv);
        DWORD rs = RegGetInt(key, L"rotateSeconds", 2);
        c.rotateSeconds = (rs < 1 || rs > 10) ? 2 : static_cast<int>(rs);
        c.shiftTaskbarLeft = RegGetInt(key, L"shiftTaskbarLeft", 1) != 0;
        c.language = RegGetStr(key, L"language", L"ko");
        RegCloseKey(key);
    }
    if (c.placement != L"left" && c.placement != L"right") c.placement = L"left";
    if (!(c.show[0] || c.show[1] || c.show[2] || c.show[3] || c.show[4] || c.show[5])) c.show[0] = true;
    if (c.itemOrder.empty()) c.itemOrder = L"temp,load,clock,power,fan,mem";
    if (c.language != L"en" && c.language != L"EN") c.language = L"ko"; else c.language = L"en";
}

bool SaveUiConfig(const UiConfig& c) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    bool ok = true;
    ok &= RegSetStr(key, L"placement", c.placement == L"right" ? L"right" : L"left");
    ok &= RegSetInt(key, L"lines", c.lines == 1 ? 1u : 2u);
    ok &= RegSetInt(key, L"showTemp", c.show[0] ? 1u : 0u);
    ok &= RegSetInt(key, L"showLoad", c.show[1] ? 1u : 0u);
    ok &= RegSetInt(key, L"showClock", c.show[2] ? 1u : 0u);
    ok &= RegSetInt(key, L"showPower", c.show[3] ? 1u : 0u);
    ok &= RegSetInt(key, L"showFan", c.show[4] ? 1u : 0u);
    ok &= RegSetInt(key, L"showMem", c.show[5] ? 1u : 0u);
    ok &= RegSetInt(key, L"fanPercent", c.fanPercent ? 1u : 0u);
    ok &= RegSetInt(key, L"memPercent", c.memPercent ? 1u : 0u);
    ok &= RegSetInt(key, L"metricIcons", c.metricIcons ? 1u : 0u);
    ok &= RegSetInt(key, L"showGpu", c.showGpu ? 1u : 0u);
    ok &= RegSetInt(key, L"gpuIndex", static_cast<DWORD>(c.gpuIndex < 0 ? 0 : c.gpuIndex));
    ok &= RegSetStr(key, L"itemOrder", c.itemOrder.empty() ? L"temp,load,clock,power,fan,mem" : c.itemOrder);
    ok &= RegSetInt(key, L"minVisible", static_cast<DWORD>(c.minVisible));
    ok &= RegSetInt(key, L"rotateSeconds", static_cast<DWORD>(c.rotateSeconds));
    ok &= RegSetInt(key, L"shiftTaskbarLeft", c.shiftTaskbarLeft ? 1u : 0u);
    ok &= RegSetStr(key, L"language", c.language == L"en" ? L"en" : L"ko");
    RegCloseKey(key);
    return ok;
}

bool GetAutorunPref() {
    wchar_t buf[1024] = {};
    DWORD cb = sizeof(buf), type = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kRunRegKey, kRunValueName, RRF_RT_REG_SZ, &type, buf, &cb) == ERROR_SUCCESS;
}

bool SetAutorunPref(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    bool ok = true;
    if (enable) {
        std::wstring cmd = L"\"" + ExePath() + L"\" run";
        ok = RegSetStr(key, kRunValueName, cmd);
    } else {
        LONG rc = RegDeleteValueW(key, kRunValueName);
        ok = (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(key);
    return ok;
}

std::vector<int> BuildOrderFromConfig(const UiConfig& c) {
    std::vector<int> order;
    auto add = [&](const std::wstring& tok) {
        for (int i = 0; i < kMetricCount; ++i) {
            if (c.show[i] && _wcsicmp(tok.c_str(), kMetricKeys[i]) == 0) {
                bool dup = false;
                for (int v : order) if (v == i) dup = true;
                if (!dup) order.push_back(i);
                return;
            }
        }
    };
    std::wstring tok;
    for (wchar_t ch : c.itemOrder) {
        if (ch == L',' || ch == L';' || iswspace(ch)) {
            add(tok);
            tok.clear();
        } else {
            tok.push_back(ch);
        }
    }
    add(tok);
    for (int i = 0; i < kMetricCount; ++i) {
        if (!c.show[i]) continue;
        bool have = false;
        for (int v : order) if (v == i) have = true;
        if (!have) order.push_back(i);
    }
    if (order.empty()) order.push_back(0);
    return order;
}

std::wstring OrderToString(const std::vector<int>& order) {
    std::wstring s;
    for (size_t i = 0; i < order.size(); ++i) {
        if (i) s += L',';
        s += kMetricKeys[order[i]];
    }
    return s;
}

// ============================================================================
// UI helpers
// ============================================================================
int S(int px) { return MulDiv(px, static_cast<int>(g_uiDpi), 96); }

void InitUiDpiAndFonts() {
    HDC dc = GetDC(nullptr);
    if (dc) {
        g_uiDpi = static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX));
        ReleaseDC(nullptr, dc);
    }
    if (g_uiDpi < 96) g_uiDpi = 96;
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        g_uiFont = CreateFontIndirectW(&ncm.lfMessageFont);
    } else {
        g_uiFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    }
    LOGFONTW lf{};
    if (g_uiFont && GetObjectW(g_uiFont, sizeof(lf), &lf)) {
        lf.lfWeight = FW_SEMIBOLD;
        g_uiBoldFont = CreateFontIndirectW(&lf);
        lf.lfWeight = FW_BOLD;
        lf.lfHeight = -MulDiv(15, static_cast<int>(g_uiDpi), 72);
        g_uiTitleFont = CreateFontIndirectW(&lf);
    }
}

void DestroyUiFonts() {
    if (g_uiBoldFont) { DeleteObject(g_uiBoldFont); g_uiBoldFont = nullptr; }
    if (g_uiTitleFont) { DeleteObject(g_uiTitleFont); g_uiTitleFont = nullptr; }
    if (g_uiFont) {
        if (g_uiFont != (HFONT)GetStockObject(DEFAULT_GUI_FONT)) DeleteObject(g_uiFont);
        g_uiFont = nullptr;
    }
}

HWND MakeCtrl(HWND parent, DWORD exStyle, LPCWSTR cls, LPCWSTR text, DWORD style, int x, int y, int w, int h,
              int id, HFONT font = nullptr) {
    HWND c = CreateWindowExW(exStyle, cls, text, style | WS_CHILD | WS_VISIBLE, S(x), S(y), S(w), S(h), parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_hInst, nullptr);
    if (c && font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

void CenterWindowOnWorkArea(HWND hwnd) {
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    int x = wa.left + ((wa.right - wa.left) - w) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - h) / 2;
    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void FillOrderList(HWND dlg, const std::vector<int>& order) {
    HWND lb = GetDlgItem(dlg, IDC_SET_ORDER);
    if (!lb) return;
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    for (int idx : order) {
        int pos = static_cast<int>(SendMessageW(lb, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(MetricLabel(idx))));
        if (pos >= 0) SendMessageW(lb, LB_SETITEMDATA, static_cast<WPARAM>(pos), static_cast<LPARAM>(idx));
    }
}

std::vector<int> GetOrderList(HWND dlg) {
    std::vector<int> out;
    HWND lb = GetDlgItem(dlg, IDC_SET_ORDER);
    if (!lb) return out;
    int n = static_cast<int>(SendMessageW(lb, LB_GETCOUNT, 0, 0));
    for (int i = 0; i < n; ++i) {
        LRESULT d = SendMessageW(lb, LB_GETITEMDATA, static_cast<WPARAM>(i), 0);
        if (d >= 0 && d < kMetricCount) out.push_back(static_cast<int>(d));
    }
    return out;
}

bool ReadCheckboxes(HWND dlg, bool show[6]) {
    show[0] = IsDlgButtonChecked(dlg, IDC_SET_TEMP) == BST_CHECKED;
    show[1] = IsDlgButtonChecked(dlg, IDC_SET_LOAD) == BST_CHECKED;
    show[2] = IsDlgButtonChecked(dlg, IDC_SET_CLOCK) == BST_CHECKED;
    show[3] = IsDlgButtonChecked(dlg, IDC_SET_POWER) == BST_CHECKED;
    show[4] = IsDlgButtonChecked(dlg, IDC_SET_FAN) == BST_CHECKED;
    show[5] = IsDlgButtonChecked(dlg, IDC_SET_MEM) == BST_CHECKED;
    return show[0] || show[1] || show[2] || show[3] || show[4] || show[5];
}

void SyncListWithCheckboxes(HWND dlg) {
    bool show[6] = {};
    ReadCheckboxes(dlg, show);
    std::vector<int> cur = GetOrderList(dlg);
    std::vector<int> next;
    for (int idx : cur) {
        if (show[idx]) next.push_back(idx);
    }
    for (int i = 0; i < kMetricCount; ++i) {
        if (!show[i]) continue;
        bool have = false;
        for (int v : next) if (v == i) have = true;
        if (!have) next.push_back(i);
    }
    FillOrderList(dlg, next);
}

bool ReadSettingsControls(HWND dlg, UiConfig& c) {
    c = UiConfig{};
    int pi = static_cast<int>(SendDlgItemMessageW(dlg, IDC_SET_PLACEMENT, CB_GETCURSEL, 0, 0));
    c.placement = (pi == 1) ? L"right" : L"left";
    int li = static_cast<int>(SendDlgItemMessageW(dlg, IDC_SET_LINES, CB_GETCURSEL, 0, 0));
    c.lines = (li == 1) ? 1 : 2;
    c.fanPercent = IsDlgButtonChecked(dlg, IDC_SET_FANPCT) == BST_CHECKED;
    c.memPercent = IsDlgButtonChecked(dlg, IDC_SET_MEMPCT) == BST_CHECKED;
    c.metricIcons = IsDlgButtonChecked(dlg, IDC_SET_METRICICONS) == BST_CHECKED;
    if (!ReadCheckboxes(dlg, c.show)) {
        MessageBoxW(dlg, T(L"최소 한 개의 표시 항목을 선택해야 합니다.", L"Select at least one visible item."),
                    L"Taskbar SysMon", MB_OK | MB_ICONWARNING);
        return false;
    }
    std::vector<int> order = GetOrderList(dlg);
    if (order.empty()) {
        MessageBoxW(dlg, T(L"최소 한 개의 표시 항목을 선택해야 합니다.", L"Select at least one visible item."),
                    L"Taskbar SysMon", MB_OK | MB_ICONWARNING);
        return false;
    }
    c.itemOrder = OrderToString(order);
    int mv = static_cast<int>(SendDlgItemMessageW(dlg, IDC_SET_MINVIS, CB_GETCURSEL, 0, 0));
    c.minVisible = (mv < 0) ? 2 : (mv + 1);
    int rs = static_cast<int>(SendDlgItemMessageW(dlg, IDC_SET_ROTATE, CB_GETCURSEL, 0, 0));
    c.rotateSeconds = (rs < 0) ? 2 : (rs + 1);
    int gi = static_cast<int>(SendDlgItemMessageW(dlg, IDC_SET_GPU, CB_GETCURSEL, 0, 0));
    c.gpuIndex = (gi < 0) ? 0 : gi;
    c.showGpu = IsDlgButtonChecked(dlg, IDC_SET_SHOWGPU) == BST_CHECKED;
    // Right placement always reserves taskbar space by default; the option is
    // hidden from the Settings UI (still controllable via registry/CLI).
    c.shiftTaskbarLeft = true;
    int langi = static_cast<int>(SendDlgItemMessageW(dlg, IDC_SET_LANGUAGE, CB_GETCURSEL, 0, 0));
    c.language = (langi == 1) ? L"en" : L"ko";
    return true;
}

void SettingsApply(HWND dlg, bool closeAfter) {
    UiConfig c;
    if (!ReadSettingsControls(dlg, c)) return;
    bool ok = SaveUiConfig(c);
    bool autorun = IsDlgButtonChecked(dlg, IDC_SET_AUTORUN) == BST_CHECKED;
    ok = SetAutorunPref(autorun) && ok;
    if (ok) Log(L"settings saved from UI: placement=%ls lines=%d order=%ls minVisible=%d rotate=%d showGpu=%d gpu=%d fanPct=%d memPct=%d icons=%d autorun=%d shiftLeft=%d language=%ls",
                c.placement.c_str(), c.lines, c.itemOrder.c_str(), c.minVisible, c.rotateSeconds, c.showGpu ? 1 : 0,
                c.gpuIndex, c.fanPercent ? 1 : 0, c.memPercent ? 1 : 0, c.metricIcons ? 1 : 0, autorun ? 1 : 0,
                c.shiftTaskbarLeft ? 1 : 0, c.language.c_str());
    bool oldEnglish = g_english;
    bool newEnglish = (c.language == L"en");
    if (ok && newEnglish != oldEnglish) {
        g_english = newEnglish;
        RefreshTrayIconTip();
        bool aboutOpen = g_hAboutWnd && IsWindow(g_hAboutWnd);
        if (aboutOpen) DestroyWindow(g_hAboutWnd);
        if (aboutOpen) OpenAboutWindow();
        if (!closeAfter) {
            g_pendingStatus = T(L"설정이 저장되었습니다.", L"Settings saved.");
            PostMessageW(dlg, WM_APP_RELANG_SETTINGS, 0, 0);
            return;
        }
    } else {
        SetDlgItemTextW(dlg, IDC_SET_STATUS,
                        ok ? T(L"설정이 저장되었습니다.", L"Settings saved.")
                           : T(L"설정 저장에 실패했습니다.", L"Failed to save settings."));
    }
    if (ok && closeAfter) DestroyWindow(dlg);
}

void MoveOrderSelection(HWND dlg, int delta) {
    HWND lb = GetDlgItem(dlg, IDC_SET_ORDER);
    if (!lb) return;
    int sel = static_cast<int>(SendMessageW(lb, LB_GETCURSEL, 0, 0));
    int n = static_cast<int>(SendMessageW(lb, LB_GETCOUNT, 0, 0));
    int target = sel + delta;
    if (sel < 0 || target < 0 || target >= n) return;
    std::vector<int> order = GetOrderList(dlg);
    if (sel >= static_cast<int>(order.size()) || target >= static_cast<int>(order.size())) return;
    std::swap(order[sel], order[target]);
    FillOrderList(dlg, order);
    SendMessageW(lb, LB_SETCURSEL, static_cast<WPARAM>(target), 0);
    SetFocus(lb);
}

std::vector<std::wstring> GetSystemGpuNames() {
    // Mirror the widget's GPU indexing: NVML devices first (NVIDIA), then DXGI
    // adapters with NVIDIA skipped when NVML is available.
    std::vector<std::wstring> nvmlNames;
    {
        typedef int nvmlReturn_t;
        typedef void* nvmlDevice_t;
        HMODULE mod = LoadLibraryW(L"nvml.dll");
        if (!mod) mod = LoadLibraryW(L"C:\\Windows\\System32\\nvml.dll");
        if (mod) {
            auto init = reinterpret_cast<nvmlReturn_t (*)()>(GetProcAddress(mod, "nvmlInit_v2"));
            auto shutdown = reinterpret_cast<nvmlReturn_t (*)()>(GetProcAddress(mod, "nvmlShutdown"));
            auto getCount = reinterpret_cast<nvmlReturn_t (*)(unsigned int*)>(
                GetProcAddress(mod, "nvmlDeviceGetCount_v2"));
            auto getHandle = reinterpret_cast<nvmlReturn_t (*)(unsigned int, nvmlDevice_t*)>(
                GetProcAddress(mod, "nvmlDeviceGetHandleByIndex_v2"));
            auto getName = reinterpret_cast<nvmlReturn_t (*)(nvmlDevice_t, char*, unsigned int)>(
                GetProcAddress(mod, "nvmlDeviceGetName"));
            if (init && shutdown && getCount && getHandle && getName && init() == 0) {
                unsigned int count = 0;
                if (getCount(&count) == 0) {
                    for (unsigned int i = 0; i < count; ++i) {
                        nvmlDevice_t h = nullptr;
                        if (getHandle(i, &h) != 0 || !h) continue;
                        char name[128] = {};
                        if (getName(h, name, sizeof(name)) != 0 || !name[0]) {
                            nvmlNames.push_back(L"NVIDIA GPU");
                            continue;
                        }
                        wchar_t wname[160] = {};
                        int n = MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 160);
                        if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, name, -1, wname, 160);
                        nvmlNames.push_back(n > 0 ? wname : L"NVIDIA GPU");
                    }
                }
                shutdown();
            }
            FreeLibrary(mod);
        }
    }

    struct Entry {
        UINT vendor;
        UINT device;
        UINT subsys;
        std::wstring name;
    };
    std::vector<Entry> entries;
    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
        for (UINT i = 0;; ++i) {
            IDXGIAdapter1* adapter = nullptr;
            if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND || !adapter) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc)) && desc.Description[0] &&
                !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.VendorId != 0x1414) {
                if (!(desc.VendorId == 0x10DE && !nvmlNames.empty())) {
                    bool duplicate = false;
                    if (desc.VendorId != 0x1002 && desc.VendorId != 0x8086) {
                        for (const auto& e : entries) {
                            if (e.vendor == desc.VendorId && e.device == (desc.DeviceId & 0xFFFFu) &&
                                e.subsys == desc.SubSysId && e.name == desc.Description) {
                                duplicate = true;
                                break;
                            }
                        }
                    }
                    if (!duplicate) entries.push_back({desc.VendorId, desc.DeviceId & 0xFFFFu, desc.SubSysId,
                                                       desc.Description});
                }
            }
            adapter->Release();
        }
        factory->Release();
    }
    std::vector<std::wstring> names = nvmlNames;
    for (const auto& e : entries) names.push_back(e.name);
    return names;
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            LoadLanguage();
            HFONT f = g_uiFont ? g_uiFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            // Group 1: taskbar placement / lines
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"작업표시줄", L"Taskbar"), BS_GROUPBOX, 12, 8, 436, 62, 0, f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"배치:", L"Placement:"), SS_LEFT, 28, 34, 62, 18, 0, f);
            HWND place = MakeCtrl(hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 92, 29, 200, 200,
                                  IDC_SET_PLACEMENT, f);
            SendMessageW(place, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"왼쪽 (날씨·위젯 옆)",
                                                                           L"Left (next to weather/widgets)")));
            SendMessageW(place, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"오른쪽 (앱 아이콘·트레이 사이)",
                                                                           L"Right (between apps and tray)")));
            MakeCtrl(hwnd, 0, L"STATIC", T(L"줄 수:", L"Lines:"), SS_LEFT, 302, 34, 36, 18, 0, f);
            HWND lines = MakeCtrl(hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 342, 29, 84, 200,
                                  IDC_SET_LINES, f);
            SendMessageW(lines, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"2줄", L"2 lines")));
            SendMessageW(lines, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"1줄", L"1 line")));

            // Group 2: items + priority order
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"표시 항목", L"Visible items"), BS_GROUPBOX, 12, 78, 436, 214, 0, f);
            MakeCtrl(hwnd, 0, L"BUTTON", MetricLabel(0), BS_AUTOCHECKBOX | WS_TABSTOP, 28, 100, 86, 20, IDC_SET_TEMP, f);
            MakeCtrl(hwnd, 0, L"BUTTON", MetricLabel(1), BS_AUTOCHECKBOX | WS_TABSTOP, 120, 100, 96, 20, IDC_SET_LOAD, f);
            MakeCtrl(hwnd, 0, L"BUTTON", MetricLabel(2), BS_AUTOCHECKBOX | WS_TABSTOP, 222, 100, 92, 20, IDC_SET_CLOCK, f);
            MakeCtrl(hwnd, 0, L"BUTTON", MetricLabel(3), BS_AUTOCHECKBOX | WS_TABSTOP, 320, 100, 86, 20, IDC_SET_POWER, f);
            MakeCtrl(hwnd, 0, L"BUTTON", MetricLabel(4), BS_AUTOCHECKBOX | WS_TABSTOP, 28, 124, 110, 20, IDC_SET_FAN, f);
            MakeCtrl(hwnd, 0, L"BUTTON", MetricLabel(5), BS_AUTOCHECKBOX | WS_TABSTOP, 150, 124, 240, 20, IDC_SET_MEM, f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"우선순위 (왼쪽 → 오른쪽)", L"Priority (left → right)"), SS_LEFT, 28, 150,
                     240, 18, 0, f);
            HWND lb = MakeCtrl(hwnd, WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                               LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP | LBS_NOINTEGRALHEIGHT, 28, 170, 240, 96,
                               IDC_SET_ORDER, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"▲ 위로", L"▲ Up"), BS_PUSHBUTTON | WS_TABSTOP, 284, 170, 64, 26,
                     IDC_SET_UP, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"▼ 아래로", L"▼ Down"), BS_PUSHBUTTON | WS_TABSTOP, 284, 202, 64, 26,
                     IDC_SET_DOWN, f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"항목을 켜면\r\n목록에 추가,\r\n위/아래로\r\n순서 변경",
                                           L"Check to add\r\nto the list;\r\nuse Up/Down\r\nto reorder"),
                     SS_LEFT, 356, 170, 84, 82, 0, f);
            MakeCtrl(hwnd, 0, L"STATIC",
                     T(L"목록 순서가 작업표시줄의 왼쪽 → 오른쪽 우선순위입니다.",
                       L"List order is the left → right priority in the taskbar."),
                     SS_LEFT, 28, 274, 410, 18, 0, f);

            // Group 3: narrow slot / GPU
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"좁은 슬롯 · GPU", L"Narrow slot · GPU"), BS_GROUPBOX, 12, 304, 436, 104, 0,
                     f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"최소 고정 열:", L"Min fixed columns:"), SS_LEFT, 28, 330, 100, 18, 0, f);
            HWND mv = MakeCtrl(hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 132, 325, 56, 200,
                               IDC_SET_MINVIS, f);
            for (int i = 1; i <= 6; ++i) {
                wchar_t b[8];
                swprintf_s(b, L"%d", i);
                SendMessageW(mv, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
            }
            MakeCtrl(hwnd, 0, L"STATIC", T(L"회전 간격:", L"Rotate interval:"), SS_LEFT, 198, 330, 82, 18, 0, f);
            HWND rs = MakeCtrl(hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 282, 325, 74, 200,
                               IDC_SET_ROTATE, f);
            for (int i = 1; i <= 10; ++i) {
                wchar_t b[16];
                swprintf_s(b, T(L"%d초", L"%d s"), i);
                SendMessageW(rs, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
            }
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"GPU 표시", L"Show GPU"), BS_AUTOCHECKBOX | WS_TABSTOP, 28, 363, 94, 22,
                     IDC_SET_SHOWGPU, f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"GPU 선택:", L"GPU:"), SS_LEFT, 130, 368, 72, 18, 0, f);
            HWND gpu = MakeCtrl(hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 204, 363, 232, 240,
                                IDC_SET_GPU, f);
            std::vector<std::wstring> gpuNames = GetSystemGpuNames();
            int gpuItems = 0;
            for (size_t i = 0; i < gpuNames.size() && i < 16; ++i) {
                std::wstring label = gpuNames[i];
                size_t dup = 0;
                for (const auto& n : gpuNames) {
                    if (_wcsicmp(n.c_str(), gpuNames[i].c_str()) == 0) ++dup;
                }
                if (dup > 1) {
                    wchar_t suffix[32];
                    swprintf_s(suffix, L" (%zu)", i);
                    label += suffix;
                }
                SendMessageW(gpu, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
                ++gpuItems;
            }
            if (gpuItems == 0) {
                for (int i = 0; i <= 15; ++i) {
                    wchar_t b[8];
                    swprintf_s(b, L"%d", i);
                    SendMessageW(gpu, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
                    ++gpuItems;
                }
            }

            // Group 4: display units / icons
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"표시 옵션", L"Display options"), BS_GROUPBOX, 12, 416, 436, 78, 0, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"팬 속도 %로 표시", L"Show fan as %"),
                     BS_AUTOCHECKBOX | WS_TABSTOP, 28, 438, 176, 20, IDC_SET_FANPCT, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"메모리 사용량 %로 표시", L"Show memory as %"),
                     BS_AUTOCHECKBOX | WS_TABSTOP, 214, 438, 224, 20, IDC_SET_MEMPCT, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"팬·메모리 아이콘 표시", L"Show fan/memory icons"),
                     BS_AUTOCHECKBOX | WS_TABSTOP, 28, 461, 240, 20, IDC_SET_METRICICONS, f);

            // Autostart + status + buttons
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"Windows 시작 시 자동 실행", L"Run at Windows startup"),
                     BS_AUTOCHECKBOX | WS_TABSTOP, 16, 504, 220, 20, IDC_SET_AUTORUN, f);
            MakeCtrl(hwnd, 0, L"STATIC", L"", SS_LEFT, 240, 506, 208, 18, IDC_SET_STATUS, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"로그 보기", L"View log"), BS_PUSHBUTTON | WS_TABSTOP, 16, 530, 96, 26,
                     IDC_SET_LOGS, f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"언어:", L"Language:"), SS_LEFT, 120, 535, 48, 18, 0, f);
            HWND lang = MakeCtrl(hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 170, 530, 66, 200,
                                 IDC_SET_LANGUAGE, f);
            SendMessageW(lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"한국어"));
            SendMessageW(lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"확인", L"OK"), BS_DEFPUSHBUTTON | WS_TABSTOP, 240, 531, 64, 28,
                     IDC_SET_OK, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"적용", L"Apply"), BS_PUSHBUTTON | WS_TABSTOP, 312, 531, 64, 28,
                     IDC_SET_APPLY, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"취소", L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, 384, 531, 64, 28,
                     IDC_SET_CANCEL, f);
            wchar_t verLabel[96];
            swprintf_s(verLabel, L"Taskbar SysMon v%ls", kAppVersion);
            MakeCtrl(hwnd, 0, L"STATIC", verLabel, SS_LEFT, 16, 565, 220, 16, 0, f);

            UiConfig c;
            LoadUiConfig(c);
            SendDlgItemMessageW(hwnd, IDC_SET_PLACEMENT, CB_SETCURSEL, c.placement == L"right" ? 1 : 0, 0);
            SendDlgItemMessageW(hwnd, IDC_SET_LINES, CB_SETCURSEL, c.lines == 1 ? 1 : 0, 0);
            CheckDlgButton(hwnd, IDC_SET_TEMP, c.show[0] ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_LOAD, c.show[1] ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_CLOCK, c.show[2] ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_POWER, c.show[3] ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_FAN, c.show[4] ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_MEM, c.show[5] ? BST_CHECKED : BST_UNCHECKED);
            FillOrderList(hwnd, BuildOrderFromConfig(c));
            SendDlgItemMessageW(hwnd, IDC_SET_MINVIS, CB_SETCURSEL, c.minVisible - 1, 0);
            SendDlgItemMessageW(hwnd, IDC_SET_ROTATE, CB_SETCURSEL, c.rotateSeconds - 1, 0);
            CheckDlgButton(hwnd, IDC_SET_SHOWGPU, c.showGpu ? BST_CHECKED : BST_UNCHECKED);
            int gpuSel = c.gpuIndex;
            if (gpuSel < 0) gpuSel = 0;
            if (gpuSel >= gpuItems) gpuSel = gpuItems > 0 ? gpuItems - 1 : 0;
            SendDlgItemMessageW(hwnd, IDC_SET_GPU, CB_SETCURSEL, gpuSel, 0);
            EnableWindow(GetDlgItem(hwnd, IDC_SET_GPU), c.showGpu);
            CheckDlgButton(hwnd, IDC_SET_FANPCT, c.fanPercent ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_MEMPCT, c.memPercent ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_METRICICONS, c.metricIcons ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hwnd, IDC_SET_AUTORUN, GetAutorunPref() ? BST_CHECKED : BST_UNCHECKED);
            SendDlgItemMessageW(hwnd, IDC_SET_LANGUAGE, CB_SETCURSEL, c.language == L"en" ? 1 : 0, 0);
            if (!g_pendingStatus.empty()) {
                SetDlgItemTextW(hwnd, IDC_SET_STATUS, g_pendingStatus.c_str());
                g_pendingStatus.clear();
            }
            (void)lb;
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_SET_OK) {
                SettingsApply(hwnd, true);
            } else if (id == IDC_SET_APPLY) {
                SettingsApply(hwnd, false);
            } else if (id == IDC_SET_CANCEL) {
                DestroyWindow(hwnd);
            } else if (id == IDC_SET_LOGS) {
                OpenLogFolder();
            } else if (id == IDC_SET_UP) {
                MoveOrderSelection(hwnd, -1);
            } else if (id == IDC_SET_DOWN) {
                MoveOrderSelection(hwnd, +1);
            } else if (((id >= IDC_SET_TEMP && id <= IDC_SET_FAN) || id == IDC_SET_MEM) && code == BN_CLICKED) {
                SyncListWithCheckboxes(hwnd);
            } else if (id == IDC_SET_SHOWGPU && code == BN_CLICKED) {
                EnableWindow(GetDlgItem(hwnd, IDC_SET_GPU),
                             IsDlgButtonChecked(hwnd, IDC_SET_SHOWGPU) == BST_CHECKED);
            } else if (id == IDC_SET_ORDER && code == LBN_DBLCLK) {
                // no-op
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_APP_RELANG_SETTINGS:
            DestroyWindow(hwnd);
            OpenSettingsWindow();
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (g_hSettingsWnd == hwnd) g_hSettingsWnd = nullptr;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
// About window
// ============================================================================
LRESULT CALLBACK AboutWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            HFONT f = g_uiFont ? g_uiFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            HFONT ft = g_uiTitleFont ? g_uiTitleFont : (g_uiBoldFont ? g_uiBoldFont : f);
            HICON big = static_cast<HICON>(LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, S(48), S(48),
                                                     LR_DEFAULTCOLOR));
            g_hAboutIcon = big;
            HWND ic = MakeCtrl(hwnd, 0, L"STATIC", L"", SS_ICON | SS_REALSIZEIMAGE, 24, 22, 48, 48, 0, f);
            if (ic && big) SendMessageW(ic, STM_SETICON, reinterpret_cast<WPARAM>(big), 0);
            HWND title = MakeCtrl(hwnd, 0, L"STATIC", L"Taskbar SysMon", SS_LEFT, 86, 20, 300, 30, 0, ft);
            (void)title;
            wchar_t aboutVer[96];
            swprintf_s(aboutVer, T(L"v%ls  ·  v2 네이티브", L"v%ls  ·  v2 native"), kAppVersion);
            MakeCtrl(hwnd, 0, L"STATIC", aboutVer, SS_LEFT, 88, 52, 320,
                     18, 0, f);
            const wchar_t* body = T(
                L"작업표시줄에 CPU·GPU 상태를 표시하는 경량 시스템 모니터입니다.\r\n"
                L"v2는 자체 에이전트가 explorer.exe에 bootstrap DLL을 주입하고,\r\n"
                L"위젯 DLL이 작업표시줄의 DWM 밴드에 캡슐을 표시합니다.\r\n"
                L"\r\n"
                L"구성 요소\r\n"
                L"· Taskbar SysMon v2 (MIT) — agent / bootstrap / widget\r\n"
                L"· TaskbarSysMonSvc — AMD·Intel CPU 센서 (온도·전력·팬)\r\n"
                L"· GPU 센서 — NVIDIA NVML / AMD ADL / Intel IGCL\r\n"
                L"· PawnIO.Modules (LGPL-2.1+): AMDFamily17, IntelMSR, LpcIO\r\n"
                L"· PawnIO 드라이버 (GPL-2.0, 설치 프로그램에 포함)\r\n"
                L"\r\n"
                L"설치가 필요한 프로그램\r\n"
                L"· PawnIO: https://github.com/namazso/PawnIO.Setup\r\n"
                L"· NVIDIA 드라이버: https://www.nvidia.com/drivers/\r\n"
                L"· AMD 드라이버: https://www.amd.com/en/support\r\n"
                L"· Intel 그래픽 드라이버: https://www.intel.com/content/www/us/en/download-center/home.html\r\n"
                L"\r\n"
                L"GitHub: https://github.com/newclear-ui/taskbar-sysmon",
                L"Lightweight monitor that shows CPU/GPU status in the taskbar.\r\n"
                L"An agent injects a bootstrap DLL into explorer.exe, and the\r\n"
                L"widget DLL draws the capsule in a taskbar DWM band.\r\n"
                L"\r\n"
                L"Components\r\n"
                L"· Taskbar SysMon v2 (MIT) — agent / bootstrap / widget\r\n"
                L"· TaskbarSysMonSvc — AMD/Intel CPU sensors (temp, power, fan)\r\n"
                L"· GPU sensors — NVIDIA NVML / AMD ADL / Intel IGCL\r\n"
                L"· PawnIO.Modules (LGPL-2.1+): AMDFamily17, IntelMSR, LpcIO\r\n"
                L"· PawnIO driver (GPL-2.0, included in the installer)\r\n"
                L"\r\n"
                L"Programs you may need\r\n"
                L"· PawnIO: https://github.com/namazso/PawnIO.Setup\r\n"
                L"· NVIDIA driver: https://www.nvidia.com/drivers/\r\n"
                L"· AMD driver: https://www.amd.com/en/support\r\n"
                L"· Intel graphics driver: https://www.intel.com/content/www/us/en/download-center/home.html\r\n"
                L"\r\n"
                L"GitHub: https://github.com/newclear-ui/taskbar-sysmon");
            MakeCtrl(hwnd, 0, L"STATIC", body, SS_LEFT, 20, 88, 400, 344, 0, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"GitHub 열기", L"Open GitHub"), BS_PUSHBUTTON | WS_TABSTOP, 24, 452, 96, 28,
                     IDC_ABOUT_GITHUB, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"닫기", L"Close"), BS_DEFPUSHBUTTON | WS_TABSTOP, 352, 452, 64, 28,
                     IDC_ABOUT_CLOSE, f);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_ABOUT_CLOSE) {
                DestroyWindow(hwnd);
            } else if (LOWORD(wParam) == IDC_ABOUT_GITHUB) {
                ShellExecuteW(hwnd, L"open", L"https://github.com/newclear-ui/taskbar-sysmon", nullptr, nullptr,
                              SW_SHOWNORMAL);
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (g_hAboutIcon) {
                DestroyIcon(g_hAboutIcon);
                g_hAboutIcon = nullptr;
            }
            if (g_hAboutWnd == hwnd) g_hAboutWnd = nullptr;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void EnsureUiClasses() {
    static bool done = false;
    if (done) return;
    done = true;
    WNDCLASSW wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SettingsWndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kSettingsWndClass;
    wc.hIcon = static_cast<HICON>(LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    RegisterClassW(&wc);
    wc.lpfnWndProc = AboutWndProc;
    wc.lpszClassName = kAboutWndClass;
    RegisterClassW(&wc);
}

HWND CreateFixedWindow(LPCWSTR cls, LPCWSTR title, int clientW, int clientH, HWND owner) {
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    RECT r{0, 0, S(clientW), S(clientH)};
    using AdjustWindowRectExForDpi_t = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static auto pAdjustForDpi = reinterpret_cast<AdjustWindowRectExForDpi_t>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
    if (pAdjustForDpi) pAdjustForDpi(&r, style, FALSE, exStyle, g_uiDpi);
    else AdjustWindowRectEx(&r, style, FALSE, exStyle);
    int w = r.right - r.left, h = r.bottom - r.top;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = wa.left + ((wa.right - wa.left) - w) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - h) / 2;
    return CreateWindowExW(exStyle, cls, title, style, x, y, w, h, owner, nullptr, g_hInst, nullptr);
}

void BringToFront(HWND h) {
    if (!h) return;
    ShowWindow(h, SW_SHOWNORMAL);
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(h);
    SetFocus(h);
}

void OpenSettingsWindow() {
    if (g_hSettingsWnd && IsWindow(g_hSettingsWnd)) {
        BringToFront(g_hSettingsWnd);
        return;
    }
    LoadLanguage();
    EnsureUiClasses();
    HWND h = CreateFixedWindow(kSettingsWndClass, T(L"Taskbar SysMon 설정", L"Taskbar SysMon Settings"), 460, 590,
                               g_hTrayWnd);
    if (!h) {
        Log(L"settings window creation failed gle=%lu", GetLastError());
        return;
    }
    g_hSettingsWnd = h;
    BringToFront(h);
}

void OpenAboutWindow() {
    if (g_hAboutWnd && IsWindow(g_hAboutWnd)) {
        BringToFront(g_hAboutWnd);
        return;
    }
    LoadLanguage();
    EnsureUiClasses();
    HWND h = CreateFixedWindow(kAboutWndClass, T(L"Taskbar SysMon 소개", L"About Taskbar SysMon"), 440, 500, g_hTrayWnd);
    if (!h) {
        Log(L"about window creation failed gle=%lu", GetLastError());
        return;
    }
    g_hAboutWnd = h;
    BringToFront(h);
}

// ============================================================================
// Tray icon + tray window
// ============================================================================
void RemoveTrayIcon() {
    if (g_trayAdded) {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_trayAdded = false;
    }
    if (g_hTrayIcon) {
        DestroyIcon(g_hTrayIcon);
        g_hTrayIcon = nullptr;
    }
}

bool AddTrayIcon() {
    if (g_hTrayIcon) {
        DestroyIcon(g_hTrayIcon);
        g_hTrayIcon = nullptr;
    }
    g_hTrayIcon = static_cast<HICON>(LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                LR_DEFAULTCOLOR));
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hTrayWnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = g_hTrayIcon;
    wcscpy_s(g_nid.szTip, T(L"Taskbar SysMon — CPU/GPU 모니터", L"Taskbar SysMon — CPU/GPU monitor"));
    if (Shell_NotifyIconW(NIM_ADD, &g_nid)) {
        g_trayAdded = true;
        return true;
    }
    g_trayAdded = false;
    Log(L"Shell_NotifyIcon NIM_ADD failed");
    return false;
}

void RefreshTrayIconTip() {
    if (!g_trayAdded) return;
    wcscpy_s(g_nid.szTip, T(L"Taskbar SysMon — CPU/GPU 모니터", L"Taskbar SysMon — CPU/GPU monitor"));
    NOTIFYICONDATAW nid = g_nid;
    nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void ShowTrayMenu(HWND hwnd) {
    LoadLanguage();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, T(L"설정(&S)...", L"Settings(&S)..."));
    AppendMenuW(menu, MF_STRING, IDM_ABOUT, T(L"소개(&A)...", L"About(&A)..."));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_RESTART, T(L"위젯 다시 시작(&R)", L"Restart widget(&R)"));
    AppendMenuW(menu, MF_STRING, IDM_EXIT, T(L"종료(&X)", L"Exit(&X)"));
    SetMenuDefaultItem(menu, IDM_SETTINGS, FALSE);
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void UnloadWidgetNow() {
    DWORD pid = FindShellExplorerPid();
    if (!pid) return;
    if (!EventExists(EvName(L"TaskbarSysMonV2Boot", pid))) return;
    SignalEvent(pid, L"TaskbarSysMonV2Stop");
    WaitEventExists(EvName(L"TaskbarSysMonV2Loaded", pid), false, 3000);
}

void ExitFromTray() {
    if (g_trayExitRequested) return;
    g_trayExitRequested = true;
    Log(L"exit requested from tray");
    if (g_supStopEvent) SetEvent(g_supStopEvent);
    if (g_supervisorThread) WaitForSingleObject(g_supervisorThread, 3000);
    UnloadWidgetNow();
    if (g_hTrayWnd) PostMessageW(g_hTrayWnd, WM_CLOSE, 0, 0);
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == g_msgTaskbarCreated && msg != 0) {
        // Explorer restarted: the old tray icon is gone, add it again.
        Log(L"TaskbarCreated received; re-adding tray icon");
        RemoveTrayIcon();
        AddTrayIcon();
        return 0;
    }
    switch (msg) {
        case WM_APP_SUPERVISOR_STOPPED:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        case WM_APP_TRAY: {
            UINT ev = LOWORD(lParam);
            if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
                ShowTrayMenu(hwnd);
            } else if (ev == WM_LBUTTONDBLCLK) {
                OpenSettingsWindow();
            }
            return 0;
        }
        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case IDM_SETTINGS: OpenSettingsWindow(); break;
                case IDM_ABOUT: OpenAboutWindow(); break;
                case IDM_RESTART: {
                    DWORD pid = FindShellExplorerPid();
                    if (pid && SignalEvent(pid, L"TaskbarSysMonV2Reload")) Log(L"tray: widget restart requested");
                    break;
                }
                case IDM_EXIT: ExitFromTray(); break;
            }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            RemoveTrayIcon();
            if (g_hSettingsWnd) DestroyWindow(g_hSettingsWnd);
            if (g_hAboutWnd) DestroyWindow(g_hAboutWnd);
            g_hTrayWnd = nullptr;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool CreateTrayWindow() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = TrayWndProc;
    wc.hInstance = g_hInst;
    wc.lpszClassName = kTrayWndClass;
    wc.hIcon = static_cast<HICON>(LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_hTrayWnd = CreateWindowExW(0, kTrayWndClass, L"TaskbarSysMonV2Agent", WS_OVERLAPPED, 0, 0, 0, 0, nullptr,
                                 nullptr, g_hInst, nullptr);
    if (!g_hTrayWnd) {
        Log(L"tray window creation failed gle=%lu", GetLastError());
        return false;
    }
    AddTrayIcon();
    return true;
}

// ============================================================================
// Commands
// ============================================================================
int cmdRun() {
    SetProcessDPIAware();
    g_hInst = GetModuleHandleW(nullptr);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kAgentMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }
    g_supStopEvent = CreateEventW(nullptr, TRUE, FALSE, kAgentStopEvent);
    if (!g_supStopEvent) return 1;
    ResetEvent(g_supStopEvent);
    g_trayExitRequested = false;
    InitUiDpiAndFonts();
    LoadLanguage();
    Log(L"supervisor started");

    bool haveTray = CreateTrayWindow();
    g_supervisorThread = CreateThread(nullptr, 0, SupervisorThreadProc, nullptr, 0, nullptr);

    if (haveTray) {
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (g_hSettingsWnd && IsWindow(g_hSettingsWnd) && IsDialogMessageW(g_hSettingsWnd, &msg)) continue;
            if (g_hAboutWnd && IsWindow(g_hAboutWnd) && IsDialogMessageW(g_hAboutWnd, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    } else {
        // Fallback: run without UI if the tray window could not be created.
        if (g_supervisorThread) WaitForSingleObject(g_supervisorThread, INFINITE);
    }

    if (g_supStopEvent) SetEvent(g_supStopEvent);
    if (g_supervisorThread) {
        WaitForSingleObject(g_supervisorThread, 3000);
        CloseHandle(g_supervisorThread);
        g_supervisorThread = nullptr;
    }
    if (g_hTrayWnd && IsWindow(g_hTrayWnd)) DestroyWindow(g_hTrayWnd);
    DestroyUiFonts();
    if (g_supStopEvent) { CloseHandle(g_supStopEvent); g_supStopEvent = nullptr; }
    Log(L"supervisor stopped");
    if (mutex) CloseHandle(mutex);
    return 0;
}

int cmdInject() {
    DWORD pid = FindShellExplorerPid();
    if (!pid) return 1;
    return EnsureInjected(pid) ? 0 : 1;
}

int cmdReload() {
    DWORD pid = FindShellExplorerPid();
    if (!pid) return 1;
    if (!EnsureInjected(pid)) return 1;
    std::wstring loaded = EvName(L"TaskbarSysMonV2Loaded", pid);
    bool hadLoaded = EventExists(loaded);
    if (!SignalEvent(pid, L"TaskbarSysMonV2Reload")) {
        Log(L"reload: no reload event for pid=%lu", pid);
        return 1;
    }
    if (hadLoaded) {
        if (!WaitEventExists(loaded, false, 12000)) {
            Log(L"reload: widget did not stop in time");
            return 1;
        }
    }
    if (!WaitEventExists(loaded, true, 15000)) {
        Log(L"reload: widget did not restart in time");
        return 1;
    }
    Log(L"reload: widget restarted (pid=%lu)", pid);
    return 0;
}

int cmdUnload() {
    DWORD pid = FindShellExplorerPid();
    if (!pid) return 1;
    if (!EventExists(EvName(L"TaskbarSysMonV2Boot", pid))) return 0;
    SignalEvent(pid, L"TaskbarSysMonV2Stop");
    bool gone = WaitEventExists(EvName(L"TaskbarSysMonV2Loaded", pid), false, 12000);
    Log(L"unload: %ls", gone ? L"stopped" : L"timeout");
    return gone ? 0 : 1;
}

int cmdWake() {
    DWORD pid = FindShellExplorerPid();
    if (!pid) return 1;
    if (!EventExists(EvName(L"TaskbarSysMonV2Boot", pid))) return EnsureInjected(pid) ? 0 : 1;
    if (!SignalEvent(pid, L"TaskbarSysMonV2Reload")) return 1;
    bool ok = WaitEventExists(EvName(L"TaskbarSysMonV2Loaded", pid), true, 12000);
    Log(L"wake: %ls", ok ? L"started" : L"timeout");
    return ok ? 0 : 1;
}

int cmdStop() {
    HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, kAgentStopEvent);
    if (h) {
        SetEvent(h);
        CloseHandle(h);
    }
    HWND tray = FindWindowW(kTrayWndClass, nullptr);
    if (tray) PostMessageW(tray, WM_CLOSE, 0, 0);
    return 0;
}

int cmdStatus() {
    DWORD pid = FindShellExplorerPid();
    bool boot = pid && EventExists(EvName(L"TaskbarSysMonV2Boot", pid));
    bool loaded = pid && EventExists(EvName(L"TaskbarSysMonV2Loaded", pid));
    HANDLE agent = OpenMutexW(SYNCHRONIZE, FALSE, kAgentMutex);
    bool supervisor = agent != nullptr;
    if (agent) CloseHandle(agent);
    bool tray = FindWindowW(kTrayWndClass, nullptr) != nullptr;
    bool autorun = GetAutorunPref();
    wchar_t buf[512];
    swprintf_s(buf, L"explorer_pid=%lu bootstrap=%d widget_loaded=%d supervisor=%d tray=%d autorun=%d\n", pid,
               boot ? 1 : 0, loaded ? 1 : 0, supervisor ? 1 : 0, tray ? 1 : 0, autorun ? 1 : 0);
    char abuf[512];
    int n = WideCharToMultiByte(CP_ACP, 0, buf, -1, abuf, sizeof(abuf), nullptr, nullptr);
    if (n > 1) {
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (out && out != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(out, abuf, static_cast<DWORD>(n - 1), &written, nullptr);
        }
    }
    Log(L"status: %ls", buf);
    return loaded ? 0 : 1;
}

int cmdOpenUi(WPARAM cmd) {
    HWND tray = FindWindowW(kTrayWndClass, nullptr);
    if (!tray) return 1;
    PostMessageW(tray, WM_COMMAND, MAKEWPARAM(cmd, 0), 0);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    g_hInst = hInstance;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring cmd = L"run";
    if (argv && argc >= 2) cmd = argv[1];
    if (argv) LocalFree(argv);

    if (cmd == L"run") return cmdRun();
    if (cmd == L"inject") return cmdInject();
    if (cmd == L"reload") return cmdReload();
    if (cmd == L"unload") return cmdUnload();
    if (cmd == L"wake") return cmdWake();
    if (cmd == L"stop") return cmdStop();
    if (cmd == L"status") return cmdStatus();
    if (cmd == L"settings") return cmdOpenUi(IDM_SETTINGS);
    if (cmd == L"about") return cmdOpenUi(IDM_ABOUT);
    return 2;
}

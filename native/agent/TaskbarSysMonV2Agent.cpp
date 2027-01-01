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
#include <map>
#include <memory>
#include <thread>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <cwctype>
#include <winhttp.h>
#include <bcrypt.h>
#include <commctrl.h>
#include "resource.h"
#include "../common/log_util.h"
#include "../common/plugin_ipc.h"

namespace {

const wchar_t* kAgentMutex = L"Local\\TaskbarSysMonV2AgentMutex";
const wchar_t* kAgentStopEvent = L"Local\\TaskbarSysMonV2AgentStop";
const wchar_t* kBootstrapDll = L"TaskbarSysMonV2Bootstrap.dll";
const wchar_t* kTrayWndClass = L"TaskbarSysMonV2AgentTrayWnd";
const wchar_t* kSettingsWndClass = L"TaskbarSysMonV2SettingsWnd";
const wchar_t* kAboutWndClass = L"TaskbarSysMonV2AboutWnd";
const wchar_t* kFeedbackWndClass = L"TaskbarSysMonV2FeedbackWnd";
const wchar_t* kPluginItemsWndClass = L"TaskbarSysMonV2PluginItemsWnd";
const wchar_t* kSettingsRegKey = L"Software\\TaskbarSysMon";
const wchar_t* kRunRegKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValueName = L"TaskbarSysMonV2Agent";
const wchar_t* kAppVersion = L"0.1.7";

const UINT WM_APP_TRAY = WM_APP + 10;
const UINT WM_APP_SUPERVISOR_STOPPED = WM_APP + 11;
const UINT WM_APP_RELANG_SETTINGS = WM_APP + 12;
const UINT IDM_SETTINGS = 41001;
const UINT IDM_ABOUT = 41002;
const UINT IDM_RESTART = 41003;
const UINT IDM_EXIT = 41004;
const UINT IDM_CHECKUPDATE = 41005;
const UINT IDM_SENDLOG = 41006;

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
const int IDC_SET_TAB = 2030;
const int IDC_SET_AUTOUPDATE = 2031;
const int IDC_SET_CHECKUPDATE = 2032;
const int IDC_SET_UPDATESTATUS = 2033;
const int IDC_SET_PLUGINLIST = 2034;
const int IDC_SET_PLUGINOPEN = 2035;
const int IDC_SET_PLUGINREFRESH = 2036;
const int IDC_SET_PLUGINSTATUS = 2037;
const int IDC_SET_UPDATEOPEN = 2038;
const int IDC_SET_PLUGINHELP = 2039;
const int IDC_SET_PLUGINEDITCOMBO = 2040;
const int IDC_SET_PLUGINLABEL = 2041;
const int IDC_SET_PLUGINCOMPACT = 2042;
const int IDC_SET_PLUGINANCHOR = 2043;
const int IDC_SET_PLUGINX = 2044;
const int IDC_SET_PLUGINCOMMUNITY = 2045;
const int IDC_SET_PLUGIN_STACK = 2046;
const int IDC_SET_PLUGINITEMS = 2047;
const int IDC_SET_PLUGIN_GALLERY = 2048;
const int IDC_PLUGINITEM_CHECK0 = 2300;
const int kMaxPluginItemChoices = 16;
const int IDC_SET_PLUGINROW0 = 2100;
const int kMaxPluginRows = 8;
const int IDC_ABOUT_CLOSE = 2020;
const int IDC_ABOUT_GITHUB = 2021;
const int IDC_FEEDBACK_MESSAGE = 2201;
const int IDC_FEEDBACK_SEND_EMAIL = 2202;
const int IDC_FEEDBACK_SEND_GITHUB = 2203;
const wchar_t* kFeedbackEmail = L"newclear@gmail.com";

HINSTANCE g_hInst = nullptr;
HWND g_hTrayWnd = nullptr;
HWND g_hSettingsWnd = nullptr;
HWND g_hAboutWnd = nullptr;
HWND g_hFeedbackWnd = nullptr;
HWND g_hPluginItemsWnd = nullptr;
std::wstring g_itemsDialogPluginId;
std::vector<std::wstring> g_itemsDialogLabels;
std::vector<bool> g_itemsDialogChecked;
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
void OpenFeedbackWindow(HWND owner);
void OpenPluginItemsWindow(HWND owner, const std::wstring& pluginId);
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

// ============================================================================
// Plugin host (external persistent plugin processes)
// ============================================================================
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring UserDataDir() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return std::wstring(buf, n) + L"\\TaskbarSysMon";
    wchar_t tmp[MAX_PATH] = {};
    DWORD t = GetTempPathW(MAX_PATH, tmp);
    return std::wstring(tmp, t) + L"TaskbarSysMon";
}

std::wstring UserPluginDir() {
    std::wstring d = UserDataDir() + L"\\plugins";
    CreateDirectoryW((UserDataDir()).c_str(), nullptr);
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

std::wstring AppPluginDir() { return ExeDir() + L"\\plugins"; }

bool ReadTextFile(const std::wstring& path, std::string& out) {
    out.clear();
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > 1024 * 1024) {
        fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    size_t got = sz > 0 ? fread(out.data(), 1, static_cast<size_t>(sz), f) : 0;
    fclose(f);
    out.resize(got);
    return true;
}

std::map<std::wstring, std::wstring> ParseIni(const std::wstring& path) {
    std::map<std::wstring, std::wstring> kv;
    std::string raw;
    if (!ReadTextFile(path, raw)) return kv;
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
    }
    std::wstring text = Utf8ToWide(raw);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find(L'\n', pos);
        std::wstring line = text.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        line = TrimW(line);
        if (eol == std::wstring::npos) pos = text.size() + 1;
        else pos = eol + 1;
        if (line.empty() || line[0] == L'#' || line[0] == L';' || line[0] == L'[') continue;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring k = TrimW(line.substr(0, eq));
        std::wstring v = TrimW(line.substr(eq + 1));
        for (auto& ch : k) ch = static_cast<wchar_t>(towlower(ch));
        kv[k] = v;
    }
    return kv;
}

struct PluginItem {
    std::wstring icon, tone, label, value;
};

struct PluginConfig {
    std::wstring id, name, anchor, command, args, configPath, configDir;
    std::wstring devices;       // optional model/device names shown in the Settings plugin list
    std::wstring labelOverride; // comma-separated taskbar labels for items, empty = use plugin labels
    int x = 0;
    int order = 100;
    bool enabled = true;
    bool compact = false;
    bool stack = false; // stack item pairs vertically (top = write/upload, bottom = read/download)
    bool hasItemFilter = false;
    std::vector<std::wstring> itemFilter; // labels allowed to be published (empty filter hides all)
};

PluginConfig LoadPluginConfig(const std::wstring& path) {
    PluginConfig c;
    c.configPath = path;
    size_t slash = path.find_last_of(L"\\/");
    c.configDir = slash == std::wstring::npos ? L"." : path.substr(0, slash);
    std::wstring stem = slash == std::wstring::npos ? path : path.substr(slash + 1);
    size_t ext = stem.find_last_of(L'.');
    if (ext != std::wstring::npos) stem = stem.substr(0, ext);
    auto kv = ParseIni(path);
    auto get = [&](const wchar_t* key, const wchar_t* def) -> std::wstring {
        auto it = kv.find(key);
        return (it != kv.end() && !it->second.empty()) ? it->second : std::wstring(def);
    };
    c.id = get(L"id", stem.c_str());
    c.name = get(L"name", c.id.c_str());
    c.devices = get(L"devices", L"");
    c.command = get(L"command", L"");
    c.args = get(L"args", L"");
    c.anchor = get(L"anchor", L"main-right");
    if (c.anchor != L"left" && c.anchor != L"right" && c.anchor != L"main-left" &&
        c.anchor != L"main-right" && c.anchor != L"custom") {
        c.anchor = L"main-right";
    }
    c.x = _wtoi(get(L"x", L"0").c_str());
    c.order = _wtoi(get(L"order", L"100").c_str());
    c.enabled = _wtoi(get(L"enabled", L"1").c_str()) != 0;
    c.stack = _wtoi(get(L"stack", L"0").c_str()) != 0;
    if (c.id.size() > 31) c.id.resize(31);
    if (c.name.size() > 47) c.name.resize(47);
    if (c.devices.size() > 80) c.devices.resize(80);
    if (!c.command.empty()) {
        wchar_t expanded[MAX_PATH * 2] = {};
        if (ExpandEnvironmentStringsW(c.command.c_str(), expanded, MAX_PATH * 2) > 0 && expanded[0]) {
            c.command = expanded;
        }
        bool absolute = (c.command.size() > 1 && c.command[1] == L':') ||
                        (!c.command.empty() && (c.command[0] == L'\\' || c.command[0] == L'/'));
        if (!absolute) {
            c.command = c.configDir + L"\\" + c.command;
        }
    }
    return c;
}

const wchar_t* kPluginOverrideKey = L"Software\\TaskbarSysMon\\Plugins";

bool PluginOverrideValue(const std::wstring& id, bool* out) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kPluginOverrideKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0, data = 0, cb = sizeof(data);
    LONG rc = RegQueryValueExW(key, id.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_DWORD) return false;
    if (out) *out = data != 0;
    return true;
}

bool SetPluginOverride(const std::wstring& id, bool enabled) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kPluginOverrideKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    DWORD data = enabled ? 1u : 0u;
    LONG rc = RegSetValueExW(key, id.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&data), sizeof(data));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

const wchar_t* kPluginNameKey = L"Software\\TaskbarSysMon\\PluginNames";
const wchar_t* kPluginCompactKey = L"Software\\TaskbarSysMon\\PluginCompact";

bool RegistryReadString(const wchar_t* subkey, const std::wstring& name, std::wstring* out) {
    if (out) out->clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0, cb = 0;
    LONG rc = RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &cb);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || cb == 0) {
        RegCloseKey(key);
        return false;
    }
    std::wstring value(cb / sizeof(wchar_t) + 1, L'\0');
    rc = RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(value.data()), &cb);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    if (value.empty()) return false;
    if (out) *out = value;
    return true;
}

bool RegistryWriteString(const wchar_t* subkey, const std::wstring& name, const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    LONG rc = ERROR_SUCCESS;
    if (value.empty()) {
        rc = RegDeleteValueW(key, name.c_str());
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    } else {
        rc = RegSetValueExW(key, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool RegistryReadDword(const wchar_t* subkey, const std::wstring& name, DWORD* out) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0, data = 0, cb = sizeof(data);
    LONG rc = RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_DWORD) return false;
    if (out) *out = data;
    return true;
}

bool RegistryWriteDword(const wchar_t* subkey, const std::wstring& name, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    LONG rc = RegSetValueExW(key, name.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool PluginNameOverride(const std::wstring& id, std::wstring* out) {
    std::wstring value;
    if (!RegistryReadString(kPluginNameKey, id, &value)) return false;
    value = TrimW(value);
    if (value.empty()) return false;
    if (value.size() > 255) value.resize(255);
    if (out) *out = value;
    return true;
}

bool SetPluginNameOverride(const std::wstring& id, const std::wstring& value) {
    return RegistryWriteString(kPluginNameKey, id, TrimW(value));
}

bool PluginCompactValue(const std::wstring& id, bool* out) {
    DWORD value = 0;
    if (!RegistryReadDword(kPluginCompactKey, id, &value)) return false;
    if (out) *out = value != 0;
    return true;
}

bool SetPluginCompactValue(const std::wstring& id, bool compact) {
    return RegistryWriteDword(kPluginCompactKey, id, compact ? 1u : 0u);
}

const wchar_t* kPluginStackKey = L"Software\\TaskbarSysMon\\PluginStack";

bool PluginStackValue(const std::wstring& id, bool* out) {
    DWORD value = 0;
    if (!RegistryReadDword(kPluginStackKey, id, &value)) return false;
    if (out) *out = value != 0;
    return true;
}

bool SetPluginStackValue(const std::wstring& id, bool stack) {
    return RegistryWriteDword(kPluginStackKey, id, stack ? 1u : 0u);
}

const wchar_t* kPluginItemsKey = L"Software\\TaskbarSysMon\\PluginItems";

bool RegistryReadMultiString(const wchar_t* subkey, const std::wstring& name, std::vector<std::wstring>* out) {
    if (out) out->clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0, cb = 0;
    LONG rc = RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &cb);
    if (rc != ERROR_SUCCESS || type != REG_MULTI_SZ || cb < sizeof(wchar_t) * 2) {
        RegCloseKey(key);
        return false;
    }
    std::vector<wchar_t> buffer(cb / sizeof(wchar_t) + 2, L'\0');
    rc = RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(buffer.data()), &cb);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;
    size_t i = 0;
    while (i < buffer.size()) {
        size_t start = i;
        while (i < buffer.size() && buffer[i] != L'\0') ++i;
        if (i == start) break; // double NUL terminator
        if (out) out->push_back(std::wstring(buffer.data() + start, i - start));
        ++i;
    }
    return true;
}

bool RegistryWriteMultiString(const wchar_t* subkey, const std::wstring& name,
                              const std::vector<std::wstring>& values) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    std::vector<wchar_t> buffer;
    for (const auto& v : values) {
        buffer.insert(buffer.end(), v.begin(), v.end());
        buffer.push_back(L'\0');
    }
    buffer.push_back(L'\0');
    if (buffer.size() < 2) buffer.push_back(L'\0');
    LONG rc = RegSetValueExW(key, name.c_str(), 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(buffer.data()),
                             static_cast<DWORD>(buffer.size() * sizeof(wchar_t)));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool RegistryDeleteValue(const wchar_t* subkey, const std::wstring& name) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return true;
    LONG rc = RegDeleteValueW(key, name.c_str());
    RegCloseKey(key);
    return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
}

bool PluginItemsValue(const std::wstring& id, std::vector<std::wstring>* out) {
    return RegistryReadMultiString(kPluginItemsKey, id, out);
}

bool SetPluginItemsValue(const std::wstring& id, const std::vector<std::wstring>& labels) {
    return RegistryWriteMultiString(kPluginItemsKey, id, labels);
}

bool ClearPluginItemsValue(const std::wstring& id) {
    return RegistryDeleteValue(kPluginItemsKey, id);
}

const wchar_t* kPluginAnchorKey = L"Software\\TaskbarSysMon\\PluginAnchor";
const wchar_t* kPluginXKey = L"Software\\TaskbarSysMon\\PluginX";

bool ValidPluginAnchor(const std::wstring& anchor) {
    return anchor == L"left" || anchor == L"right" || anchor == L"main-left" || anchor == L"main-right" ||
           anchor == L"custom";
}

bool PluginAnchorOverride(const std::wstring& id, std::wstring* out) {
    std::wstring value;
    if (!RegistryReadString(kPluginAnchorKey, id, &value)) return false;
    value = TrimW(value);
    if (!ValidPluginAnchor(value)) return false;
    if (out) *out = value;
    return true;
}

bool SetPluginAnchorOverride(const std::wstring& id, const std::wstring& anchor) {
    if (!ValidPluginAnchor(anchor)) return false;
    return RegistryWriteString(kPluginAnchorKey, id, anchor);
}

bool PluginXOverride(const std::wstring& id, int* out) {
    DWORD value = 0;
    if (!RegistryReadDword(kPluginXKey, id, &value)) return false;
    int x = static_cast<int>(static_cast<int32_t>(value));
    if (x < -10000) x = -10000;
    if (x > 10000) x = 10000;
    if (out) *out = x;
    return true;
}

bool SetPluginXOverride(const std::wstring& id, int x) {
    if (x < -10000) x = -10000;
    if (x > 10000) x = 10000;
    DWORD value = static_cast<DWORD>(static_cast<int32_t>(x));
    return RegistryWriteDword(kPluginXKey, id, value);
}

void CollectPluginConfigs(const std::wstring& dir, std::map<std::wstring, PluginConfig>& configs) {
    std::wstring pattern = dir + L"\\*.ini";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring path = dir + L"\\" + fd.cFileName;
        PluginConfig c = LoadPluginConfig(path);
        if (c.id.empty() || c.command.empty()) continue;
        bool overrideValue = true;
        if (PluginOverrideValue(c.id, &overrideValue)) c.enabled = overrideValue;
        std::wstring labelOverride;
        if (PluginNameOverride(c.id, &labelOverride)) c.labelOverride = labelOverride;
        bool compact = false;
        if (PluginCompactValue(c.id, &compact)) c.compact = compact;
        bool stack = false;
        if (PluginStackValue(c.id, &stack)) c.stack = stack;
        std::vector<std::wstring> itemFilter;
        if (PluginItemsValue(c.id, &itemFilter)) {
            c.hasItemFilter = true;
            c.itemFilter = itemFilter;
        }
        std::wstring anchorOverride;
        if (PluginAnchorOverride(c.id, &anchorOverride)) c.anchor = anchorOverride;
        int xOverride = 0;
        if (PluginXOverride(c.id, &xOverride)) c.x = xOverride;
        configs[c.id] = c;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

struct PluginRuntime {
    PluginConfig cfg;
    HANDLE hProcess = nullptr;
    HANDLE hThread = nullptr;
    HANDLE hOutRead = nullptr;
    HANDLE hInWrite = nullptr;
    std::thread reader;
    std::atomic<bool> stopping{false};
    std::mutex mtx;
    std::vector<PluginItem> items;
    ULONGLONG nextStartTick = 0;
    int restarts = 0;
    bool running = false;
};

std::mutex g_pluginMutex;
std::vector<std::shared_ptr<PluginRuntime>> g_pluginRuntimes;
std::thread g_pluginManager;
std::atomic<bool> g_pluginStop{false};

void PluginReaderLoop(std::shared_ptr<PluginRuntime> rt) {
    std::vector<PluginItem> pending;
    std::string buf;
    char chunk[2048];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(rt->hOutRead, chunk, sizeof(chunk), &got, nullptr) || got == 0) break;
        buf.append(chunk, got);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::wstring w = TrimW(Utf8ToWide(line));
            if (w == L"END") {
                {
                    std::lock_guard<std::mutex> lock(rt->mtx);
                    rt->items = pending;
                }
                pending.clear();
            } else if (w.rfind(L"ITEM|", 0) == 0) {
                std::wstring rest = w.substr(5);
                std::vector<std::wstring> fields;
                for (int i = 0; i < 3; ++i) {
                    size_t bar = rest.find(L'|');
                    if (bar == std::wstring::npos) break;
                    fields.push_back(TrimW(rest.substr(0, bar)));
                    rest.erase(0, bar + 1);
                }
                if (fields.size() == 3 && !rest.empty()) {
                    fields.push_back(TrimW(rest));
                }
                if (fields.size() == 4 && pending.size() < tsmplugin::kMaxItems) {
                    PluginItem it;
                    it.icon = fields[0];
                    it.tone = fields[1];
                    it.label = fields[2];
                    it.value = fields[3];
                    if (it.icon.size() > 15) it.icon.resize(15);
                    if (it.tone.size() > 11) it.tone.resize(11);
                    if (it.label.size() > 63) it.label.resize(63);
                    if (it.value.size() > 31) it.value.resize(31);
                    pending.push_back(it);
                }
            }
        }
    }
}

void StopPluginProcess(const std::shared_ptr<PluginRuntime>& rt) {
    rt->stopping.store(true);
    if (rt->hInWrite) {
        const char q[] = "QUIT\n";
        DWORD written = 0;
        WriteFile(rt->hInWrite, q, 5, &written, nullptr);
    }
    if (rt->hProcess) {
        if (WaitForSingleObject(rt->hProcess, 800) != WAIT_OBJECT_0) {
            TerminateProcess(rt->hProcess, 1);
            WaitForSingleObject(rt->hProcess, 1000);
        }
    }
    if (rt->reader.joinable()) rt->reader.join();
    if (rt->hOutRead) { CloseHandle(rt->hOutRead); rt->hOutRead = nullptr; }
    if (rt->hInWrite) { CloseHandle(rt->hInWrite); rt->hInWrite = nullptr; }
    if (rt->hThread) { CloseHandle(rt->hThread); rt->hThread = nullptr; }
    if (rt->hProcess) { CloseHandle(rt->hProcess); rt->hProcess = nullptr; }
    rt->running = false;
    {
        std::lock_guard<std::mutex> lock(rt->mtx);
        rt->items.clear();
    }
}

bool StartPluginProcess(const std::shared_ptr<PluginRuntime>& rt) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE outR = nullptr, outW = nullptr, inR = nullptr, inW = nullptr;
    if (!CreatePipe(&outR, &outW, &sa, 0)) return false;
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    if (!CreatePipe(&inR, &inW, &sa, 0)) {
        CloseHandle(outR);
        CloseHandle(outW);
        return false;
    }
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    std::wstring cmd = L"\"" + rt->cfg.command + L"\"";
    if (!rt->cfg.args.empty()) cmd += L" " + rt->cfg.args;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outW;
    si.hStdError = outW;
    si.hStdInput = inR;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                             nullptr, rt->cfg.configDir.empty() ? nullptr : rt->cfg.configDir.c_str(), &si, &pi);
    CloseHandle(outW);
    CloseHandle(inR);
    if (!ok) {
        CloseHandle(outR);
        CloseHandle(inW);
        rt->nextStartTick = GetTickCount64() + 5000;
        Log(L"plugin: start failed id=%ls gle=%lu", rt->cfg.id.c_str(), GetLastError());
        return false;
    }
    rt->hProcess = pi.hProcess;
    rt->hThread = pi.hThread;
    rt->hOutRead = outR;
    rt->hInWrite = inW;
    rt->stopping.store(false);
    rt->running = true;
    {
        std::lock_guard<std::mutex> lock(rt->mtx);
        rt->items.clear();
    }
    rt->reader = std::thread(PluginReaderLoop, rt);
    Log(L"plugin: started id=%ls anchor=%ls", rt->cfg.id.c_str(), rt->cfg.anchor.c_str());
    return true;
}

std::vector<std::wstring> SplitPluginLabels(const std::wstring& text) {
    std::vector<std::wstring> out;
    if (text.empty()) return out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t comma = text.find(L',', start);
        std::wstring part = text.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start);
        out.push_back(TrimW(part));
        if (comma == std::wstring::npos) break;
        start = comma + 1;
    }
    return out;
}

void PublishPlugins(tsmplugin::StateShm* view) {
    if (!view) return;
    std::vector<tsmplugin::PluginShm> out;
    out.reserve(tsmplugin::kMaxPlugins);
    {
        std::lock_guard<std::mutex> lock(g_pluginMutex);
        std::vector<std::shared_ptr<PluginRuntime>> sorted = g_pluginRuntimes;
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            if (a->cfg.order != b->cfg.order) return a->cfg.order < b->cfg.order;
            return a->cfg.id < b->cfg.id;
        });
        for (const auto& rt : sorted) {
            if (static_cast<int>(out.size()) >= tsmplugin::kMaxPlugins) break;
            tsmplugin::PluginShm p{};
            wcsncpy_s(p.id, rt->cfg.id.c_str(), _TRUNCATE);
            wcsncpy_s(p.name, rt->cfg.name.c_str(), _TRUNCATE);
            wcsncpy_s(p.anchor, rt->cfg.anchor.c_str(), _TRUNCATE);
            p.x = rt->cfg.x;
            p.order = rt->cfg.order;
            p.enabled = rt->cfg.enabled ? 1 : 0;
            p.compact = rt->cfg.compact ? 1 : 0;
            p.stack = rt->cfg.stack ? 1 : 0;
            const std::vector<std::wstring> aliases = SplitPluginLabels(rt->cfg.labelOverride);
            std::lock_guard<std::mutex> lock2(rt->mtx);
            std::vector<const PluginItem*> visible;
            visible.reserve(rt->items.size());
            for (const auto& it : rt->items) {
                if (rt->cfg.hasItemFilter) {
                    bool allowed = false;
                    for (const auto& label : rt->cfg.itemFilter) {
                        if (_wcsicmp(label.c_str(), it.label.c_str()) == 0) {
                            allowed = true;
                            break;
                        }
                    }
                    if (!allowed) continue;
                }
                visible.push_back(&it);
                if (visible.size() >= static_cast<size_t>(tsmplugin::kMaxItems)) break;
            }
            int n = static_cast<int>(visible.size());
            p.itemCount = n;
            for (int i = 0; i < n; ++i) {
                const auto& it = *visible[static_cast<size_t>(i)];
                std::wstring label = it.label;
                size_t index = static_cast<size_t>(i);
                if (index < aliases.size() && !aliases[index].empty()) label = aliases[index];
                wcsncpy_s(p.items[i].icon, it.icon.c_str(), _TRUNCATE);
                wcsncpy_s(p.items[i].tone, it.tone.c_str(), _TRUNCATE);
                wcsncpy_s(p.items[i].label, label.c_str(), _TRUNCATE);
                wcsncpy_s(p.items[i].value, it.value.c_str(), _TRUNCATE);
            }
            out.push_back(p);
        }
    }
    InterlockedIncrement(&view->seq);
    MemoryBarrier();
    view->magic = tsmplugin::kMagic;
    view->version = tsmplugin::kVersion;
    view->count = static_cast<uint32_t>(out.size());
    view->updatedTickMs = GetTickCount64();
    for (size_t i = 0; i < out.size(); ++i) view->plugins[i] = out[i];
    for (size_t i = out.size(); i < tsmplugin::kMaxPlugins; ++i) {
        ZeroMemory(&view->plugins[i], sizeof(view->plugins[i]));
    }
    MemoryBarrier();
    InterlockedIncrement(&view->seq);
}

void ScanAndSyncPlugins() {
    std::map<std::wstring, PluginConfig> configs;
    CollectPluginConfigs(AppPluginDir(), configs);
    CollectPluginConfigs(UserPluginDir(), configs);
    std::lock_guard<std::mutex> lock(g_pluginMutex);
    for (const auto& kv : configs) {
        const PluginConfig& c = kv.second;
        std::shared_ptr<PluginRuntime> found;
        for (const auto& rt : g_pluginRuntimes) {
            if (rt->cfg.id == c.id) { found = rt; break; }
        }
        if (!found) {
            found = std::make_shared<PluginRuntime>();
            found->cfg = c;
            g_pluginRuntimes.push_back(found);
            if (c.enabled) {
                if (StartPluginProcess(found)) {
                    found->restarts = 0;
                    found->nextStartTick = 0;
                } else {
                    found->nextStartTick = GetTickCount64() + 5000;
                }
            }
        } else {
            bool processAffecting = found->cfg.command != c.command || found->cfg.args != c.args ||
                                    found->cfg.configDir != c.configDir || found->cfg.enabled != c.enabled;
            bool placementChanged = found->cfg.anchor != c.anchor || found->cfg.x != c.x ||
                                     found->cfg.order != c.order || found->cfg.name != c.name;
            found->cfg = c;
            if (found->cfg.enabled && !found->running && processAffecting) {
                found->nextStartTick = 0;
                found->restarts = 0;
            } else if (found->cfg.enabled && !found->running && placementChanged) {
                // placement-only change does not require a restart
            } else if (!found->cfg.enabled && found->running) {
                StopPluginProcess(found);
            } else if (found->cfg.enabled && found->running && processAffecting) {
                StopPluginProcess(found);
                found->nextStartTick = 0;
            }
        }
    }
    for (auto it = g_pluginRuntimes.begin(); it != g_pluginRuntimes.end();) {
        if (configs.find((*it)->cfg.id) == configs.end()) {
            StopPluginProcess(*it);
            it = g_pluginRuntimes.erase(it);
        } else {
            ++it;
        }
    }
}

void PluginManagerLoop() {
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                    sizeof(tsmplugin::StateShm), tsmplugin::kShmName);
    tsmplugin::StateShm* view = map ? static_cast<tsmplugin::StateShm*>(
        MapViewOfFile(map, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(tsmplugin::StateShm))) : nullptr;
    if (view) {
        ZeroMemory(view, sizeof(*view));
        view->magic = tsmplugin::kMagic;
        view->version = tsmplugin::kVersion;
    } else {
        Log(L"plugin: shared memory create/map failed gle=%lu", GetLastError());
    }
    ULONGLONG lastScan = 0;
    while (!g_pluginStop.load()) {
        ULONGLONG now = GetTickCount64();
        if (now >= lastScan) {
            ScanAndSyncPlugins();
            lastScan = now + 2000;
        }
        {
            std::lock_guard<std::mutex> lock(g_pluginMutex);
            for (const auto& rt : g_pluginRuntimes) {
                if (!rt->cfg.enabled) continue;
                if (rt->running && rt->hProcess) {
                    if (WaitForSingleObject(rt->hProcess, 0) != WAIT_TIMEOUT) {
                        StopPluginProcess(rt);
                        rt->restarts++;
                        int delay = 2000 << std::min(rt->restarts - 1, 4);
                        if (delay > 30000) delay = 30000;
                        rt->nextStartTick = GetTickCount64() + static_cast<ULONGLONG>(delay);
                        if (rt->restarts <= 3) Log(L"plugin: exited id=%ls restart_in_ms=%d", rt->cfg.id.c_str(), delay);
                    }
                }
                if (!rt->running && GetTickCount64() >= rt->nextStartTick) {
                    if (StartPluginProcess(rt)) rt->restarts = 0;
                }
            }
        }
        PublishPlugins(view);
        for (int i = 0; i < 10 && !g_pluginStop.load(); ++i) Sleep(100);
    }
    {
        std::lock_guard<std::mutex> lock(g_pluginMutex);
        for (const auto& rt : g_pluginRuntimes) StopPluginProcess(rt);
        g_pluginRuntimes.clear();
    }
    if (view) UnmapViewOfFile(view);
    if (map) CloseHandle(map);
}

void StartPluginHost() {
    UserPluginDir();
    g_pluginStop.store(false);
    g_pluginManager = std::thread(PluginManagerLoop);
}

void StopPluginHost() {
    g_pluginStop.store(true);
    if (g_pluginManager.joinable()) g_pluginManager.join();
}

// ============================================================================
// Auto-update (GitHub releases)
// ============================================================================
std::mutex g_updateMutex;
std::wstring g_updateStatusKo;
std::wstring g_updateStatusEn;
std::atomic<bool> g_updateBusy{false};
std::atomic<bool> g_updateStop{false};
std::thread g_updateThread;
std::atomic<bool> g_updateInstalling{false};

void SetUpdateStatus(const std::wstring& ko, const std::wstring& en) {
    std::lock_guard<std::mutex> lock(g_updateMutex);
    g_updateStatusKo = ko;
    g_updateStatusEn = en;
}

std::wstring GetUpdateStatus(bool english) {
    std::lock_guard<std::mutex> lock(g_updateMutex);
    return english ? g_updateStatusEn : g_updateStatusKo;
}

bool ReadAutoUpdateEnabled() {
    HKEY key = nullptr;
    bool enabled = false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsRegKey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD type = 0, data = 0, cb = sizeof(data);
        if (RegQueryValueExW(key, L"autoUpdate", nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            enabled = data != 0;
        }
        RegCloseKey(key);
    }
    return enabled;
}

std::wstring JsonStringAt(const std::wstring& s, size_t pos) {
    size_t q = s.find(L'"', pos);
    if (q == std::wstring::npos) return L"";
    std::wstring out;
    for (size_t i = q + 1; i < s.size(); ++i) {
        wchar_t ch = s[i];
        if (ch == L'\\' && i + 1 < s.size()) {
            wchar_t nx = s[++i];
            if (nx == L'n') out.push_back(L'\n');
            else if (nx == L'r') out.push_back(L'\r');
            else if (nx == L't') out.push_back(L'\t');
            else out.push_back(nx);
            continue;
        }
        if (ch == L'"') break;
        out.push_back(ch);
    }
    return out;
}

bool JsonStringValue(const std::wstring& s, size_t start, const std::wstring& key, std::wstring& out) {
    std::wstring pat = L"\"" + key + L"\"";
    size_t p = s.find(pat, start);
    if (p == std::wstring::npos) return false;
    size_t colon = s.find(L':', p + pat.size());
    if (colon == std::wstring::npos) return false;
    out = JsonStringAt(s, colon + 1);
    return !out.empty();
}

bool HttpGetBytes(const std::wstring& url, std::vector<unsigned char>& out, std::wstring& err) {
    out.clear();
    err.clear();
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        err = L"invalid url";
        return false;
    }
    HINTERNET ses = WinHttpOpen(L"TaskbarSysMon/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) {
        err = L"WinHttpOpen";
        return false;
    }
    WinHttpSetTimeouts(ses, 5000, 5000, 15000, 15000);
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (!con) {
        WinHttpCloseHandle(ses);
        err = L"WinHttpConnect";
        return false;
    }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(con, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       flags);
    if (!req) {
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        err = L"WinHttpOpenRequest";
        return false;
    }
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    WinHttpAddRequestHeaders(req, L"User-Agent: TaskbarSysMon-AutoUpdate\r\nAccept: application/vnd.github+json\r\n",
                             static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    BOOL ok = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) ok = WinHttpReceiveResponse(req, nullptr);
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (ok) WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (!ok || status != 200) {
        err = L"HTTP " + std::to_wstring(status);
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        return false;
    }
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) {
            err = L"QueryDataAvailable";
            break;
        }
        if (avail == 0) break;
        size_t old = out.size();
        if (old + avail > 8 * 1024 * 1024) {
            err = L"response too large";
            break;
        }
        out.resize(old + avail);
        DWORD got = 0;
        if (!WinHttpReadData(req, out.data() + old, avail, &got) || got == 0) {
            err = L"ReadData";
            break;
        }
        out.resize(old + got);
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return err.empty();
}

bool HttpDownloadFile(const std::wstring& url, const std::wstring& dest, std::wstring& err) {
    err.clear();
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        err = L"invalid url";
        return false;
    }
    HINTERNET ses = WinHttpOpen(L"TaskbarSysMon/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) {
        err = L"WinHttpOpen";
        return false;
    }
    WinHttpSetTimeouts(ses, 5000, 5000, 20000, 20000);
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (!con) {
        WinHttpCloseHandle(ses);
        err = L"WinHttpConnect";
        return false;
    }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(con, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       flags);
    if (!req) {
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        err = L"WinHttpOpenRequest";
        return false;
    }
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    WinHttpAddRequestHeaders(req, L"User-Agent: TaskbarSysMon-AutoUpdate\r\n", static_cast<DWORD>(-1),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    BOOL ok = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) ok = WinHttpReceiveResponse(req, nullptr);
    DWORD status = 0, statusSize = sizeof(status);
    if (ok) WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (!ok || status != 200) {
        err = L"HTTP " + std::to_wstring(status);
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        return false;
    }
    HANDLE file = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        err = L"cannot create file";
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        return false;
    }
    std::vector<unsigned char> buf(64 * 1024);
    unsigned long long total = 0;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) {
            err = L"QueryDataAvailable";
            break;
        }
        if (avail == 0) break;
        DWORD want = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
        DWORD got = 0;
        if (!WinHttpReadData(req, buf.data(), want, &got) || got == 0) {
            err = L"ReadData";
            break;
        }
        DWORD written = 0;
        if (!WriteFile(file, buf.data(), got, &written, nullptr) || written != got) {
            err = L"WriteFile";
            break;
        }
        total += got;
        if (total > 100ull * 1024 * 1024) {
            err = L"file too large";
            break;
        }
    }
    CloseHandle(file);
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    if (!err.empty()) {
        DeleteFileW(dest.c_str());
        return false;
    }
    return total > 0;
}

std::wstring Sha256Hex(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return L"";
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::wstring result;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        DWORD objLen = 0, cb = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cb, 0) == 0) {
            std::vector<unsigned char> obj(objLen);
            if (BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0) == 0) {
                std::vector<unsigned char> buf(64 * 1024);
                DWORD got = 0;
                bool ok = true;
                while (ReadFile(file, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got > 0) {
                    if (BCryptHashData(hash, buf.data(), got, 0) != 0) { ok = false; break; }
                }
                unsigned char digest[32] = {};
                if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
                    wchar_t hex[65] = {};
                    for (int i = 0; i < 32; ++i) swprintf_s(hex + i * 2, 3, L"%02x", digest[i]);
                    result = hex;
                }
                BCryptDestroyHash(hash);
            }
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    CloseHandle(file);
    return result;
}

bool ParseVersion(const std::wstring& input, int nums[3], int* suffix) {
    nums[0] = nums[1] = nums[2] = 0;
    *suffix = 0;
    std::wstring s = TrimW(input);
    if (!s.empty() && (s[0] == L'v' || s[0] == L'V')) s.erase(0, 1);
    size_t pos = 0;
    for (int i = 0; i < 3; ++i) {
        int val = 0;
        bool any = false;
        while (pos < s.size() && iswdigit(s[pos])) {
            val = val * 10 + (s[pos] - L'0');
            ++pos;
            any = true;
        }
        if (!any) return false;
        nums[i] = val;
        if (i < 2) {
            if (pos >= s.size() || s[pos] != L'.') return false;
            ++pos;
        }
    }
    if (pos < s.size()) {
        wchar_t c = static_cast<wchar_t>(towlower(s[pos]));
        if (c >= L'a' && c <= L'z') *suffix = (c - L'a') + 1;
    }
    return true;
}

int CompareVersion(const std::wstring& a, const std::wstring& b) {
    int an[3], bn[3], as = 0, bs = 0;
    if (!ParseVersion(a, an, &as) || !ParseVersion(b, bn, &bs)) return 0;
    for (int i = 0; i < 3; ++i) {
        if (an[i] != bn[i]) return an[i] < bn[i] ? -1 : 1;
    }
    if (as != bs) return as < bs ? -1 : 1;
    return 0;
}

bool IsInstalledBuild() {
    return GetFileAttributesW((ExeDir() + L"\\unins000.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
}

void RunUpdateCheck(bool manual, bool notifyTray = false) {
    if (g_updateBusy.exchange(true)) return;
    auto finish = [&]() { g_updateBusy.store(false); };
    auto report = [&](const std::wstring& ko, const std::wstring& en, bool notify) {
        SetUpdateStatus(ko, en);
        if (notifyTray && notify) {
            std::wstring text = g_english ? en : ko;
            MessageBoxW(nullptr, text.c_str(), L"Taskbar SysMon",
                        MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
        }
    };
    SetUpdateStatus(L"업데이트 확인 중...", L"Checking for updates...");
    std::vector<unsigned char> raw;
    std::wstring err;
    if (!HttpGetBytes(L"https://api.github.com/repos/newclear-ui/taskbar-sysmon/releases/latest", raw, err)) {
        Log(L"update: check failed (%ls)", err.c_str());
        report(L"업데이트 확인 실패", L"Update check failed", true);
        finish();
        return;
    }
    std::wstring json = Utf8ToWide(std::string(raw.begin(), raw.end()));
    std::wstring tag;
    if (!JsonStringValue(json, 0, L"tag_name", tag)) {
        report(L"업데이트 정보 해석 실패", L"Failed to parse update info", true);
        finish();
        return;
    }
    std::wstring latest = tag;
    if (!latest.empty() && (latest[0] == L'v' || latest[0] == L'V')) latest.erase(0, 1);
    Log(L"update: latest=%ls current=%ls", latest.c_str(), kAppVersion);
    if (CompareVersion(latest, kAppVersion) <= 0) {
        report(L"최신 버전입니다 (v" + std::wstring(kAppVersion) + L")",
               L"Up to date (v" + std::wstring(kAppVersion) + L")", true);
        finish();
        return;
    }
    std::wstring assetName = L"TaskbarSysMon-Setup-" + latest + L".exe";
    size_t searchPos = json.find(L"\"assets\"");
    if (searchPos == std::wstring::npos) searchPos = 0;
    std::wstring assetUrl, assetDigest;
    for (size_t pos = json.find(L"\"name\"", searchPos); pos != std::wstring::npos;
         pos = json.find(L"\"name\"", pos + 6)) {
        std::wstring name;
        if (!JsonStringValue(json, pos, L"name", name)) continue;
        if (name != assetName) continue;
        std::wstring digest, url;
        if (JsonStringValue(json, pos, L"digest", digest)) assetDigest = digest;
        if (JsonStringValue(json, pos, L"browser_download_url", url)) assetUrl = url;
        break;
    }
    if (assetUrl.empty() || assetDigest.empty()) {
        report(L"새 버전 v" + latest + L" 발견 (다운로드 정보 없음)",
               L"New version v" + latest + L" found (no download info)", true);
        finish();
        return;
    }
    std::wstring digestLower = assetDigest;
    std::transform(digestLower.begin(), digestLower.end(), digestLower.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    const std::wstring prefix = L"sha256:";
    if (digestLower.rfind(prefix, 0) != 0) {
        report(L"업데이트 다이제스트 형식 오류", L"Unsupported update digest", true);
        finish();
        return;
    }
    std::wstring expectedHash = digestLower.substr(prefix.size());
    std::wstring updDir = UserDataDir() + L"\\updates";
    CreateDirectoryW(UserDataDir().c_str(), nullptr);
    CreateDirectoryW(updDir.c_str(), nullptr);
    std::wstring setupPath = updDir + L"\\" + assetName;
    bool haveFile = false;
    if (GetFileAttributesW(setupPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        haveFile = _wcsicmp(Sha256Hex(setupPath).c_str(), expectedHash.c_str()) == 0;
    }
    SetUpdateStatus(L"새 버전 v" + latest + L" 다운로드 중...",
                    L"Downloading v" + latest + L"...");
    if (!haveFile) {
        std::wstring dlErr;
        if (!HttpDownloadFile(assetUrl, setupPath, dlErr)) {
            Log(L"update: download failed (%ls)", dlErr.c_str());
            report(L"업데이트 다운로드 실패", L"Update download failed", true);
            finish();
            return;
        }
        if (_wcsicmp(Sha256Hex(setupPath).c_str(), expectedHash.c_str()) != 0) {
            Log(L"update: sha256 mismatch");
            DeleteFileW(setupPath.c_str());
            report(L"업데이트 검증 실패", L"Update verification failed", true);
            finish();
            return;
        }
    }
    if (!IsInstalledBuild()) {
        Log(L"update: downloaded v%ls (portable build, manual install)", latest.c_str());
        report(L"새 버전 v" + latest + L" 있음 (포터블은 수동 설치)",
               L"v" + latest + L" available (manual install for portable)", true);
        finish();
        return;
    }
    bool doInstall = !manual;
    if (manual) {
        std::wstring body = (g_english ? std::wstring(L"Version v") : std::wstring(L"새 버전 v")) + latest +
                            (g_english ? L" is ready. Install now?"
                                       : L" 이(가) 준비되었습니다. 지금 설치할까요?");
        doInstall = MessageBoxW(nullptr, body.c_str(), L"Taskbar SysMon",
                                MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST) == IDYES;
    }
    if (!doInstall) {
        report(L"새 버전 v" + latest + L" 준비됨", L"v" + latest + L" ready to install", false);
        finish();
        return;
    }
    HINSTANCE hi = ShellExecuteW(nullptr, L"runas", setupPath.c_str(), L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART",
                                 nullptr, SW_HIDE);
    if (reinterpret_cast<INT_PTR>(hi) <= 32) {
        Log(L"update: install launch failed (%lld)", static_cast<long long>(reinterpret_cast<INT_PTR>(hi)));
        report(L"업데이트 설치 시작 실패", L"Failed to start update installer", true);
    } else {
        Log(L"update: installer launched v%ls", latest.c_str());
        report(L"업데이트 설치를 시작했습니다", L"Update installer started", false);
        g_updateInstalling.store(true);
        if (g_supStopEvent) SetEvent(g_supStopEvent);
        HWND tray = FindWindowW(kTrayWndClass, nullptr);
        if (tray) PostMessageW(tray, WM_CLOSE, 0, 0);
    }
    finish();
}

void UpdateLoop() {
    for (int i = 0; i < 450 && !g_updateStop.load(); ++i) Sleep(100);
    while (!g_updateStop.load()) {
        if (ReadAutoUpdateEnabled() && !g_updateInstalling.load()) {
            RunUpdateCheck(false);
        }
        for (int i = 0; i < 6 * 60 * 60 * 10 && !g_updateStop.load(); ++i) Sleep(100);
    }
}

void StartUpdateHost() {
    g_updateStop.store(false);
    if (ReadAutoUpdateEnabled()) {
        SetUpdateStatus(L"자동 업데이트 대기 중", L"Auto-update idle");
    } else {
        SetUpdateStatus(L"자동 업데이트 꺼짐 (수동 확인 가능)", L"Auto-update off (check manually)");
    }
    g_updateThread = std::thread(UpdateLoop);
}

void StopUpdateHost() {
    g_updateStop.store(true);
    if (g_updateThread.joinable()) g_updateThread.join();
}

void TriggerManualUpdateCheck() {
    std::thread([]() { RunUpdateCheck(true); }).detach();
}

void TriggerTrayUpdateCheck(HWND hwnd) {
    if (g_updateBusy.load()) {
        MessageBoxW(hwnd, T(L"업데이트를 확인하는 중입니다.", L"An update check is already in progress."),
                    L"Taskbar SysMon", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
        return;
    }
    std::thread([]() { RunUpdateCheck(true, true); }).detach();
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
    bool autoUpdate = false;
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
        c.autoUpdate = RegGetInt(key, L"autoUpdate", 0) != 0;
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
    ok &= RegSetInt(key, L"autoUpdate", c.autoUpdate ? 1u : 0u);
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
    c.autoUpdate = IsDlgButtonChecked(dlg, IDC_SET_AUTOUPDATE) == BST_CHECKED;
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

bool ApplyPluginDisplaySettings(HWND hwnd);

void SettingsApply(HWND dlg, bool closeAfter) {
    UiConfig c;
    if (!ReadSettingsControls(dlg, c)) return;
    bool ok = SaveUiConfig(c);
    ok = ApplyPluginDisplaySettings(dlg) && ok;
    bool autorun = IsDlgButtonChecked(dlg, IDC_SET_AUTORUN) == BST_CHECKED;
    ok = SetAutorunPref(autorun) && ok;
    if (ok) Log(L"settings saved from UI: placement=%ls lines=%d order=%ls minVisible=%d rotate=%d showGpu=%d gpu=%d fanPct=%d memPct=%d icons=%d autoUpdate=%d autorun=%d shiftLeft=%d language=%ls",
                c.placement.c_str(), c.lines, c.itemOrder.c_str(), c.minVisible, c.rotateSeconds, c.showGpu ? 1 : 0,
                c.gpuIndex, c.fanPercent ? 1 : 0, c.memPercent ? 1 : 0, c.metricIcons ? 1 : 0,
                c.autoUpdate ? 1 : 0, autorun ? 1 : 0, c.shiftTaskbarLeft ? 1 : 0, c.language.c_str());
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

HWND g_hSettingsTab = nullptr;
std::vector<HWND> g_settingsPageCtrls[3];
int g_settingsPage = 0;
const UINT_PTR kSettingsTimerId = 1;
std::wstring g_pluginRowIds[kMaxPluginRows];
std::vector<PluginConfig> g_pluginRowConfigs;
int g_pluginRowCount = 0;

HWND MakePageCtrl(int page, HWND parent, DWORD exStyle, LPCWSTR cls, LPCWSTR text, DWORD style, int x, int y, int w,
                  int h, int id, HFONT font = nullptr) {
    HWND c = MakeCtrl(parent, exStyle, cls, text, style, x, y, w, h, id, font);
    if (c) {
        g_settingsPageCtrls[page].push_back(c);
        ShowWindow(c, page == g_settingsPage ? SW_SHOWNA : SW_HIDE);
    }
    return c;
}

void ShowSettingsPage(HWND hwnd) {
    for (int p = 0; p < 3; ++p) {
        for (HWND c : g_settingsPageCtrls[p]) {
            if (c && IsWindow(c)) ShowWindow(c, p == g_settingsPage ? SW_SHOWNA : SW_HIDE);
        }
    }
    (void)hwnd;
}

void OpenPluginFolder() {
    std::wstring dir = UserPluginDir();
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void LoadPluginEditControls(HWND hwnd) {
    HWND combo = GetDlgItem(hwnd, IDC_SET_PLUGINEDITCOMBO);
    HWND edit = GetDlgItem(hwnd, IDC_SET_PLUGINLABEL);
    HWND chk = GetDlgItem(hwnd, IDC_SET_PLUGINCOMPACT);
    if (!combo || !edit || !chk) return;
    int sel = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    std::wstring id;
    if (sel >= 0 && sel < g_pluginRowCount) id = g_pluginRowIds[static_cast<size_t>(sel)];
    HWND anchorCombo = GetDlgItem(hwnd, IDC_SET_PLUGINANCHOR);
    HWND xEdit = GetDlgItem(hwnd, IDC_SET_PLUGINX);
    HWND stackChk = GetDlgItem(hwnd, IDC_SET_PLUGIN_STACK);
    if (id.empty()) {
        SetWindowTextW(edit, L"");
        CheckDlgButton(hwnd, IDC_SET_PLUGINCOMPACT, BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_SET_PLUGIN_STACK, BST_UNCHECKED);
        if (anchorCombo) SendMessageW(anchorCombo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
        if (xEdit) SetWindowTextW(xEdit, L"");
        EnableWindow(edit, FALSE);
        EnableWindow(chk, FALSE);
        if (anchorCombo) EnableWindow(anchorCombo, FALSE);
        if (xEdit) EnableWindow(xEdit, FALSE);
        if (stackChk) EnableWindow(stackChk, FALSE);
        return;
    }
    std::wstring name;
    PluginNameOverride(id, &name);
    SetWindowTextW(edit, name.c_str());
    bool compact = false;
    PluginCompactValue(id, &compact);
    CheckDlgButton(hwnd, IDC_SET_PLUGINCOMPACT, compact ? BST_CHECKED : BST_UNCHECKED);
    std::wstring anchor = L"main-right";
    int x = 0;
    bool stack = false;
    if (static_cast<size_t>(sel) < g_pluginRowConfigs.size()) {
        anchor = g_pluginRowConfigs[static_cast<size_t>(sel)].anchor;
        x = g_pluginRowConfigs[static_cast<size_t>(sel)].x;
        stack = g_pluginRowConfigs[static_cast<size_t>(sel)].stack;
    }
    bool stackOverride = false;
    if (PluginStackValue(id, &stackOverride)) stack = stackOverride;
    if (stackChk) {
        CheckDlgButton(hwnd, IDC_SET_PLUGIN_STACK, stack ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(stackChk, TRUE);
    }
    int anchorSel = 3;
    if (anchor == L"left") anchorSel = 0;
    else if (anchor == L"right") anchorSel = 1;
    else if (anchor == L"main-left") anchorSel = 2;
    else if (anchor == L"custom") anchorSel = 4;
    if (anchorCombo) SendMessageW(anchorCombo, CB_SETCURSEL, static_cast<WPARAM>(anchorSel), 0);
    if (xEdit) {
        wchar_t xbuf[32];
        swprintf_s(xbuf, L"%d", x);
        SetWindowTextW(xEdit, xbuf);
    }
    EnableWindow(edit, TRUE);
    EnableWindow(chk, TRUE);
    if (anchorCombo) EnableWindow(anchorCombo, TRUE);
    if (xEdit) EnableWindow(xEdit, anchorSel == 4);
}

bool ApplyPluginDisplaySettings(HWND hwnd) {
    HWND combo = GetDlgItem(hwnd, IDC_SET_PLUGINEDITCOMBO);
    if (!combo) return true;
    int sel = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    if (sel < 0 || sel >= g_pluginRowCount) return true;
    const std::wstring id = g_pluginRowIds[static_cast<size_t>(sel)];
    if (id.empty()) return true;
    wchar_t buf[512] = {};
    HWND edit = GetDlgItem(hwnd, IDC_SET_PLUGINLABEL);
    if (edit) GetWindowTextW(edit, buf, 512);
    std::wstring label = TrimW(buf);
    if (label.size() > 255) label.resize(255);
    bool compact = IsDlgButtonChecked(hwnd, IDC_SET_PLUGINCOMPACT) == BST_CHECKED;
    bool stack = IsDlgButtonChecked(hwnd, IDC_SET_PLUGIN_STACK) == BST_CHECKED;
    static const wchar_t* kAnchors[] = {L"left", L"right", L"main-left", L"main-right", L"custom"};
    int anchorSel = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_SET_PLUGINANCHOR, CB_GETCURSEL, 0, 0));
    std::wstring anchor = (anchorSel >= 0 && anchorSel < 5) ? kAnchors[anchorSel] : L"main-right";
    wchar_t xbuf[64] = {};
    GetDlgItemTextW(hwnd, IDC_SET_PLUGINX, xbuf, 64);
    int x = _wtoi(xbuf);
    if (x < -10000) x = -10000;
    if (x > 10000) x = 10000;
    bool ok = SetPluginNameOverride(id, label);
    ok = SetPluginCompactValue(id, compact) && ok;
    ok = SetPluginStackValue(id, stack) && ok;
    ok = SetPluginAnchorOverride(id, anchor) && ok;
    ok = SetPluginXOverride(id, x) && ok;
    Log(L"plugin: display id=%ls label=\"%ls\" compact=%d stack=%d anchor=%ls x=%d", id.c_str(), label.c_str(),
        compact ? 1 : 0, stack ? 1 : 0, anchor.c_str(), x);
    return ok;
}

void RefreshPluginList(HWND hwnd) {
    std::map<std::wstring, PluginConfig> configs;
    CollectPluginConfigs(AppPluginDir(), configs);
    CollectPluginConfigs(UserPluginDir(), configs);
    std::vector<PluginConfig> list;
    for (const auto& kv : configs) list.push_back(kv.second);
    std::sort(list.begin(), list.end(), [](const PluginConfig& a, const PluginConfig& b) {
        if (a.order != b.order) return a.order < b.order;
        return a.id < b.id;
    });
    HWND editCombo = GetDlgItem(hwnd, IDC_SET_PLUGINEDITCOMBO);
    std::wstring oldEditId;
    if (editCombo) {
        int oldSel = static_cast<int>(SendMessageW(editCombo, CB_GETCURSEL, 0, 0));
        if (oldSel >= 0 && oldSel < g_pluginRowCount) oldEditId = g_pluginRowIds[static_cast<size_t>(oldSel)];
    }
    g_pluginRowCount = std::min<int>(static_cast<int>(list.size()), kMaxPluginRows);
    g_pluginRowConfigs.clear();
    for (int i = 0; i < g_pluginRowCount; ++i) g_pluginRowConfigs.push_back(list[static_cast<size_t>(i)]);
    if (editCombo) SendMessageW(editCombo, CB_RESETCONTENT, 0, 0);
    int editSelect = g_pluginRowCount > 0 ? 0 : -1;
    for (int i = 0; i < kMaxPluginRows; ++i) {
        HWND chk = GetDlgItem(hwnd, IDC_SET_PLUGINROW0 + i);
        if (!chk) continue;
        if (i < g_pluginRowCount) {
            const auto& c = list[static_cast<size_t>(i)];
            g_pluginRowIds[i] = c.id;
            wchar_t line[512];
            if (c.anchor == L"custom") {
                swprintf_s(line, L"%ls (%ls)  —  custom x=%d", c.name.c_str(), c.id.c_str(), c.x);
            } else {
                swprintf_s(line, L"%ls (%ls)  —  %ls", c.name.c_str(), c.id.c_str(), c.anchor.c_str());
            }
            if (!c.devices.empty()) {
                std::wstring row(line);
                row += L"  ·  ";
                row += c.devices;
                SetWindowTextW(chk, row.c_str());
            } else {
                SetWindowTextW(chk, line);
            }
            CheckDlgButton(hwnd, IDC_SET_PLUGINROW0 + i, c.enabled ? BST_CHECKED : BST_UNCHECKED);
            ShowWindow(chk, g_settingsPage == 1 ? SW_SHOWNA : SW_HIDE);
            if (editCombo) {
                wchar_t item[160];
                swprintf_s(item, L"%ls (%ls)", c.name.c_str(), c.id.c_str());
                SendMessageW(editCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
                if (!oldEditId.empty() && c.id == oldEditId) editSelect = i;
            }
        } else {
            g_pluginRowIds[i].clear();
            SetWindowTextW(chk, L"");
            CheckDlgButton(hwnd, IDC_SET_PLUGINROW0 + i, BST_UNCHECKED);
            ShowWindow(chk, SW_HIDE);
        }
    }
    if (editCombo) SendMessageW(editCombo, CB_SETCURSEL, editSelect, 0);
    LoadPluginEditControls(hwnd);
    wchar_t st[200];
    swprintf_s(st, T(L"감지된 플러그인: %d개 (체크하면 켜짐)", L"Detected plugins: %d (checked = on)"),
               static_cast<int>(list.size()));
    SetDlgItemTextW(hwnd, IDC_SET_PLUGINSTATUS, st);
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            LoadLanguage();
            HFONT f = g_uiFont ? g_uiFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            for (int p = 0; p < 3; ++p) g_settingsPageCtrls[p].clear();
            g_pluginRowCount = 0;
            for (int i = 0; i < kMaxPluginRows; ++i) g_pluginRowIds[i].clear();
            g_hSettingsTab = MakeCtrl(hwnd, 0, WC_TABCONTROLW, L"", WS_TABSTOP | TCS_HOTTRACK, 12, 8, 436, 30,
                                      IDC_SET_TAB, f);
            if (g_hSettingsTab) {
                const wchar_t* names[3] = {T(L"표시", L"Display"), T(L"플러그인", L"Plugins"),
                                           T(L"업데이트", L"Update")};
                for (int i = 0; i < 3; ++i) {
                    TCITEMW ti{};
                    ti.mask = TCIF_TEXT;
                    ti.pszText = const_cast<LPWSTR>(names[i]);
                    TabCtrl_InsertItem(g_hSettingsTab, i, &ti);
                }
                if (g_settingsPage < 0 || g_settingsPage > 2) g_settingsPage = 0;
                TabCtrl_SetCurSel(g_hSettingsTab, g_settingsPage);
            }

            // ---- Page 0: Display ----
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"작업표시줄", L"Taskbar"), BS_GROUPBOX, 12, 44, 436, 62, 0, f);
            MakePageCtrl(0, hwnd, 0, L"STATIC", T(L"배치:", L"Placement:"), SS_LEFT, 28, 70, 62, 18, 0, f);
            HWND place = MakePageCtrl(0, hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 92, 65,
                                      200, 200, IDC_SET_PLACEMENT, f);
            SendMessageW(place, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"왼쪽 (날씨·위젯 옆)",
                                                                           L"Left (next to weather/widgets)")));
            SendMessageW(place, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"오른쪽 (앱 아이콘·트레이 사이)",
                                                                           L"Right (between apps and tray)")));
            MakePageCtrl(0, hwnd, 0, L"STATIC", T(L"줄 수:", L"Lines:"), SS_LEFT, 302, 70, 36, 18, 0, f);
            HWND lines = MakePageCtrl(0, hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 342, 65,
                                      84, 200, IDC_SET_LINES, f);
            SendMessageW(lines, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"2줄", L"2 lines")));
            SendMessageW(lines, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(L"1줄", L"1 line")));

            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"표시 항목", L"Visible items"), BS_GROUPBOX, 12, 114, 436, 214, 0, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", MetricLabel(0), BS_AUTOCHECKBOX | WS_TABSTOP, 28, 136, 86, 20,
                         IDC_SET_TEMP, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", MetricLabel(1), BS_AUTOCHECKBOX | WS_TABSTOP, 120, 136, 96, 20,
                         IDC_SET_LOAD, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", MetricLabel(2), BS_AUTOCHECKBOX | WS_TABSTOP, 222, 136, 92, 20,
                         IDC_SET_CLOCK, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", MetricLabel(3), BS_AUTOCHECKBOX | WS_TABSTOP, 320, 136, 86, 20,
                         IDC_SET_POWER, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", MetricLabel(4), BS_AUTOCHECKBOX | WS_TABSTOP, 28, 160, 110, 20,
                         IDC_SET_FAN, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", MetricLabel(5), BS_AUTOCHECKBOX | WS_TABSTOP, 150, 160, 240, 20,
                         IDC_SET_MEM, f);
            MakePageCtrl(0, hwnd, 0, L"STATIC", T(L"우선순위 (왼쪽 → 오른쪽)", L"Priority (left → right)"), SS_LEFT,
                         28, 186, 240, 18, 0, f);
            HWND lb = MakePageCtrl(0, hwnd, WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                   LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP | LBS_NOINTEGRALHEIGHT, 28, 206, 240, 96,
                                   IDC_SET_ORDER, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"▲ 위로", L"▲ Up"), BS_PUSHBUTTON | WS_TABSTOP, 284, 206, 64, 26,
                         IDC_SET_UP, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"▼ 아래로", L"▼ Down"), BS_PUSHBUTTON | WS_TABSTOP, 284, 238, 64, 26,
                         IDC_SET_DOWN, f);
            MakePageCtrl(0, hwnd, 0, L"STATIC",
                         T(L"항목을 켜면\r\n목록에 추가,\r\n위/아래로\r\n순서 변경",
                           L"Check to add\r\nto the list;\r\nuse Up/Down\r\nto reorder"),
                         SS_LEFT, 356, 206, 84, 82, 0, f);
            MakePageCtrl(0, hwnd, 0, L"STATIC",
                         T(L"목록 순서가 작업표시줄의 왼쪽 → 오른쪽 우선순위입니다.",
                           L"List order is the left → right priority in the taskbar."),
                         SS_LEFT, 28, 310, 410, 18, 0, f);

            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"좁은 슬롯 · GPU", L"Narrow slot · GPU"), BS_GROUPBOX, 12, 340,
                         436, 104, 0, f);
            MakePageCtrl(0, hwnd, 0, L"STATIC", T(L"최소 고정 열:", L"Min fixed columns:"), SS_LEFT, 28, 366, 100, 18,
                         0, f);
            HWND mv = MakePageCtrl(0, hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 132, 361,
                                   56, 200, IDC_SET_MINVIS, f);
            for (int i = 1; i <= 6; ++i) {
                wchar_t b[8];
                swprintf_s(b, L"%d", i);
                SendMessageW(mv, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
            }
            MakePageCtrl(0, hwnd, 0, L"STATIC", T(L"회전 간격:", L"Rotate interval:"), SS_LEFT, 198, 366, 82, 18, 0, f);
            HWND rs = MakePageCtrl(0, hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 282, 361,
                                   74, 200, IDC_SET_ROTATE, f);
            for (int i = 1; i <= 10; ++i) {
                wchar_t b[16];
                swprintf_s(b, T(L"%d초", L"%d s"), i);
                SendMessageW(rs, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
            }
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"GPU 표시", L"Show GPU"), BS_AUTOCHECKBOX | WS_TABSTOP, 28, 399, 94,
                         22, IDC_SET_SHOWGPU, f);
            MakePageCtrl(0, hwnd, 0, L"STATIC", T(L"GPU 선택:", L"GPU:"), SS_LEFT, 130, 404, 72, 18, 0, f);
            HWND gpu = MakePageCtrl(0, hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 204, 399,
                                    232, 240, IDC_SET_GPU, f);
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

            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"표시 옵션", L"Display options"), BS_GROUPBOX, 12, 452, 436, 78,
                         0, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"팬 속도 %로 표시", L"Show fan as %"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 28, 474, 176, 20, IDC_SET_FANPCT, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"메모리 사용량 %로 표시", L"Show memory as %"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 214, 474, 224, 20, IDC_SET_MEMPCT, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"팬·메모리 아이콘 표시", L"Show fan/memory icons"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 28, 497, 240, 20, IDC_SET_METRICICONS, f);
            MakePageCtrl(0, hwnd, 0, L"BUTTON", T(L"Windows 시작 시 자동 실행", L"Run at Windows startup"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 16, 538, 260, 20, IDC_SET_AUTORUN, f);

            // ---- Page 1: Plugins ----
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"플러그인", L"Plugins"), BS_GROUPBOX, 12, 44, 436, 88, 0, f);
            MakePageCtrl(1, hwnd, 0, L"STATIC", T(L"플러그인 폴더:", L"Plugin folder:"), SS_LEFT, 28, 64, 96, 18, 0,
                         f);
            MakePageCtrl(1, hwnd, 0, L"STATIC", L"%LOCALAPPDATA%\\TaskbarSysMon\\plugins\\*.ini", SS_LEFT, 128, 64,
                         304, 18, 0, f);
            MakePageCtrl(1, hwnd, 0, L"STATIC",
                         T(L"폴더에 .ini 파일을 넣으면 자동으로 감지됩니다.\n"
                           L"배치: anchor = left / right / main-left / main-right / custom (+x)",
                           L"Drop .ini files in the folder; they are detected automatically.\n"
                           L"Placement: left / right / main-left / main-right / custom (+x)"),
                         SS_LEFT, 28, 84, 404, 40, 0, f);

            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"감지된 플러그인", L"Detected plugins"), BS_GROUPBOX, 12, 140, 436,
                         196, 0, f);
            for (int i = 0; i < kMaxPluginRows; ++i) {
                MakePageCtrl(1, hwnd, 0, L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, 28, 160 + i * 19, 404, 18,
                             IDC_SET_PLUGINROW0 + i, f);
            }
            MakePageCtrl(1, hwnd, 0, L"STATIC", L"", SS_LEFT, 28, 314, 404, 18, IDC_SET_PLUGINSTATUS, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"폴더 열기", L"Open folder"),
                         BS_PUSHBUTTON | WS_TABSTOP, 28, 344, 88, 24, IDC_SET_PLUGINOPEN, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"새로고침", L"Refresh"), BS_PUSHBUTTON | WS_TABSTOP, 120, 344, 66,
                         24, IDC_SET_PLUGINREFRESH, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"사용 설명서", L"Guide"),
                         BS_PUSHBUTTON | WS_TABSTOP, 190, 344, 84, 24, IDC_SET_PLUGINHELP, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"갤러리", L"Gallery"),
                         BS_PUSHBUTTON | WS_TABSTOP, 278, 344, 70, 24, IDC_SET_PLUGIN_GALLERY, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"커뮤니티", L"Community"),
                         BS_PUSHBUTTON | WS_TABSTOP, 352, 344, 76, 24, IDC_SET_PLUGINCOMMUNITY, f);

            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"작업표시줄 표시 설정", L"Taskbar display"), BS_GROUPBOX, 12, 376,
                         436, 136, 0, f);
            MakePageCtrl(1, hwnd, 0, L"STATIC", T(L"편집할 플러그인:", L"Plugin:"), SS_LEFT, 28, 397, 96, 18, 0, f);
            HWND editCombo = MakePageCtrl(1, hwnd, 0, L"COMBOBOX", L"",
                                          CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 124, 392, 144, 200,
                                          IDC_SET_PLUGINEDITCOMBO, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"컴팩트", L"Compact"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 274, 395, 82, 22, IDC_SET_PLUGINCOMPACT, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"항목 선택", L"Items..."),
                         BS_PUSHBUTTON | WS_TABSTOP, 362, 392, 78, 24, IDC_SET_PLUGINITEMS, f);
            MakePageCtrl(1, hwnd, 0, L"STATIC", T(L"위치:", L"Position:"), SS_LEFT, 28, 423, 40, 18, 0, f);
            HWND anchorCombo = MakePageCtrl(1, hwnd, 0, L"COMBOBOX", L"",
                                            CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 70, 418, 150, 220,
                                            IDC_SET_PLUGINANCHOR, f);
            if (anchorCombo) {
                SendMessageW(anchorCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(T(L"왼쪽 (날씨 옆)", L"Left (weather side)")));
                SendMessageW(anchorCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(T(L"오른쪽 (트레이 옆)", L"Right (tray side)")));
                SendMessageW(anchorCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(T(L"메인 왼쪽", L"Main left")));
                SendMessageW(anchorCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(T(L"메인 오른쪽", L"Main right")));
                SendMessageW(anchorCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(T(L"직접 지정 (x)", L"Custom (x)")));
            }
            MakePageCtrl(1, hwnd, 0, L"STATIC", T(L"X(px):", L"X(px):"), SS_LEFT, 230, 423, 42, 18, 0, f);
            MakePageCtrl(1, hwnd, WS_EX_CLIENTEDGE, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 274, 418, 56, 22,
                         IDC_SET_PLUGINX, f);
            MakePageCtrl(1, hwnd, 0, L"BUTTON", T(L"2줄 표시", L"2 rows"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 336, 420, 104, 22, IDC_SET_PLUGIN_STACK, f);
            MakePageCtrl(1, hwnd, 0, L"STATIC", T(L"작업표시줄 이름:", L"Taskbar name:"), SS_LEFT, 28, 449, 96, 18, 0,
                         f);
            MakePageCtrl(1, hwnd, WS_EX_CLIENTEDGE, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 128, 444, 312, 22,
                         IDC_SET_PLUGINLABEL, f);
            MakePageCtrl(1, hwnd, 0, L"STATIC",
                         T(L"이름을 비우면 플러그인이 보낸 원래 이름을 사용합니다. 여러 항목은 쉼표로 구분해 순서대로 지정합니다. (예: X11, VXE R1)",
                           L"Leave empty to use the plugin's own labels. Separate multiple items with commas in order (e.g. X11, VXE R1)."),
                         SS_LEFT, 28, 470, 408, 36, 0, f);
            MakePageCtrl(1, hwnd, 0, L"STATIC",
                         T(L"각 플러그인은 별도 프로세스로 실행됩니다. 작성 방법·아이콘·프로토콜은\n"
                           L"`사용 설명서` 버튼에서 GitHub 문서로 확인할 수 있습니다.",
                           L"Each plugin runs as a separate process. See the GitHub guide via\n"
                           L"the Plugin guide button for authoring, icons, and the protocol."),
                         SS_LEFT, 16, 516, 428, 34, 0, f);
            (void)editCombo;
            (void)anchorCombo;

            // ---- Page 2: Update ----
            MakePageCtrl(2, hwnd, 0, L"BUTTON", T(L"업데이트", L"Update"), BS_GROUPBOX, 12, 44, 436, 156, 0, f);
            wchar_t curVer[128];
            swprintf_s(curVer, T(L"현재 버전: v%ls", L"Current version: v%ls"), kAppVersion);
            MakePageCtrl(2, hwnd, 0, L"STATIC", curVer, SS_LEFT, 28, 68, 400, 18, 0, f);
            MakePageCtrl(2, hwnd, 0, L"BUTTON", T(L"자동 업데이트", L"Automatic updates"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 28, 92, 260, 22, IDC_SET_AUTOUPDATE, f);
            MakePageCtrl(2, hwnd, 0, L"BUTTON", T(L"지금 확인", L"Check now"), BS_PUSHBUTTON | WS_TABSTOP, 28, 124,
                         120, 28, IDC_SET_CHECKUPDATE, f);
            MakePageCtrl(2, hwnd, 0, L"STATIC", L"", SS_LEFT, 160, 126, 276, 40, IDC_SET_UPDATESTATUS, f);
            MakePageCtrl(2, hwnd, 0, L"BUTTON", T(L"GitHub 릴리스 열기", L"Open GitHub releases"),
                         BS_PUSHBUTTON | WS_TABSTOP, 28, 160, 150, 26, IDC_SET_UPDATEOPEN, f);
            MakePageCtrl(2, hwnd, 0, L"STATIC",
                         T(L"자동 업데이트는 GitHub 최신 릴리스를 확인하고 설치본을 내려받아 실행합니다. (UAC 승인 필요)\n"
                           L"포터블 빌드는 새 버전 확인만 하고 수동 다운로드 안내를 표시합니다.\n"
                           L"업데이트 파일: %LOCALAPPDATA%\\TaskbarSysMon\\updates",
                           L"Automatic updates check the latest GitHub release, download the installer and run it (UAC approval needed).\n"
                           L"Portable builds only check for new versions and show a manual download hint.\n"
                           L"Update files: %LOCALAPPDATA%\\TaskbarSysMon\\updates"),
                         SS_LEFT, 16, 216, 428, 110, 0, f);

            // ---- Persistent bottom bar ----
            MakeCtrl(hwnd, 0, L"STATIC", L"", SS_LEFT, 16, 566, 428, 18, IDC_SET_STATUS, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"로그 보기", L"View log"), BS_PUSHBUTTON | WS_TABSTOP, 16, 590, 96, 26,
                     IDC_SET_LOGS, f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"언어:", L"Language:"), SS_LEFT, 118, 595, 48, 18, 0, f);
            HWND lang = MakeCtrl(hwnd, 0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 168, 590, 68, 200,
                                 IDC_SET_LANGUAGE, f);
            SendMessageW(lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"한국어"));
            SendMessageW(lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"확인", L"OK"), BS_DEFPUSHBUTTON | WS_TABSTOP, 240, 591, 64, 28,
                     IDC_SET_OK, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"적용", L"Apply"), BS_PUSHBUTTON | WS_TABSTOP, 312, 591, 64, 28,
                     IDC_SET_APPLY, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"취소", L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, 384, 591, 64, 28,
                     IDC_SET_CANCEL, f);
            wchar_t verLabel[96];
            swprintf_s(verLabel, L"Taskbar SysMon v%ls", kAppVersion);
            MakeCtrl(hwnd, 0, L"STATIC", verLabel, SS_LEFT, 16, 624, 220, 16, 0, f);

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
            CheckDlgButton(hwnd, IDC_SET_AUTOUPDATE, c.autoUpdate ? BST_CHECKED : BST_UNCHECKED);
            SendDlgItemMessageW(hwnd, IDC_SET_LANGUAGE, CB_SETCURSEL, c.language == L"en" ? 1 : 0, 0);
            if (!g_pendingStatus.empty()) {
                SetDlgItemTextW(hwnd, IDC_SET_STATUS, g_pendingStatus.c_str());
                g_pendingStatus.clear();
            }
            RefreshPluginList(hwnd);
            SetDlgItemTextW(hwnd, IDC_SET_UPDATESTATUS, GetUpdateStatus(g_english).c_str());
            ShowSettingsPage(hwnd);
            SetTimer(hwnd, kSettingsTimerId, 500, nullptr);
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
            } else if (id == IDC_SET_PLUGINOPEN) {
                OpenPluginFolder();
            } else if (id == IDC_SET_PLUGINREFRESH) {
                RefreshPluginList(hwnd);
            } else if (id == IDC_SET_PLUGINEDITCOMBO && code == CBN_SELCHANGE) {
                LoadPluginEditControls(hwnd);
            } else if (id == IDC_SET_PLUGINANCHOR && code == CBN_SELCHANGE) {
                bool custom = SendDlgItemMessageW(hwnd, IDC_SET_PLUGINANCHOR, CB_GETCURSEL, 0, 0) == 4;
                EnableWindow(GetDlgItem(hwnd, IDC_SET_PLUGINX), custom);
            } else if (id == IDC_SET_PLUGINITEMS) {
                HWND combo = GetDlgItem(hwnd, IDC_SET_PLUGINEDITCOMBO);
                int sel = combo ? static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)) : -1;
                if (sel >= 0 && sel < g_pluginRowCount && !g_pluginRowIds[static_cast<size_t>(sel)].empty()) {
                    OpenPluginItemsWindow(hwnd, g_pluginRowIds[static_cast<size_t>(sel)]);
                }
            } else if (id == IDC_SET_PLUGINHELP) {
                ShellExecuteW(nullptr, L"open",
                              L"https://github.com/newclear-ui/taskbar-sysmon/blob/main/docs/plugins.md", nullptr,
                              nullptr, SW_SHOWNORMAL);
            } else if (id == IDC_SET_PLUGIN_GALLERY) {
                ShellExecuteW(nullptr, L"open",
                              L"https://github.com/newclear-ui/taskbar-sysmon/blob/main/docs/plugin-gallery.md",
                              nullptr, nullptr, SW_SHOWNORMAL);
            } else if (id == IDC_SET_PLUGINCOMMUNITY) {
                ShellExecuteW(nullptr, L"open",
                              L"https://github.com/newclear-ui/taskbar-sysmon/blob/main/community-plugins/README.md",
                              nullptr, nullptr, SW_SHOWNORMAL);
            } else if (id >= IDC_SET_PLUGINROW0 && id < IDC_SET_PLUGINROW0 + kMaxPluginRows && code == BN_CLICKED) {
                int idx = id - IDC_SET_PLUGINROW0;
                if (idx >= 0 && idx < g_pluginRowCount && !g_pluginRowIds[idx].empty()) {
                    bool on = IsDlgButtonChecked(hwnd, id) == BST_CHECKED;
                    SetPluginOverride(g_pluginRowIds[idx], on);
                    Log(L"plugin: override id=%ls enabled=%d", g_pluginRowIds[idx].c_str(), on ? 1 : 0);
                }
            } else if (id == IDC_SET_CHECKUPDATE) {
                TriggerManualUpdateCheck();
            } else if (id == IDC_SET_UPDATEOPEN) {
                ShellExecuteW(nullptr, L"open", L"https://github.com/newclear-ui/taskbar-sysmon/releases", nullptr,
                              nullptr, SW_SHOWNORMAL);
            } else if (id == IDC_SET_ORDER && code == LBN_DBLCLK) {
                // no-op
            }
            return 0;
        }
        case WM_NOTIFY: {
            NMHDR* nh = reinterpret_cast<NMHDR*>(lParam);
            if (nh && nh->hwndFrom == g_hSettingsTab && nh->code == TCN_SELCHANGE) {
                int sel = TabCtrl_GetCurSel(g_hSettingsTab);
                g_settingsPage = (sel >= 0 && sel <= 2) ? sel : 0;
                ShowSettingsPage(hwnd);
                if (g_settingsPage == 1) RefreshPluginList(hwnd);
            }
            return 0;
        }
        case WM_TIMER: {
            if (wParam == kSettingsTimerId) {
                HWND st = GetDlgItem(hwnd, IDC_SET_UPDATESTATUS);
                if (st) SetDlgItemTextW(hwnd, IDC_SET_UPDATESTATUS, GetUpdateStatus(g_english).c_str());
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
            KillTimer(hwnd, kSettingsTimerId);
            g_hSettingsTab = nullptr;
            if (g_hSettingsWnd == hwnd) g_hSettingsWnd = nullptr;
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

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

// ============================================================================
// Feedback dialog (local log report + prefilled GitHub issue link)
// ============================================================================
std::string WideToUtf8String(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring UrlEncodeUtf8(const std::wstring& s) {
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::string bytes = WideToUtf8String(s);
    std::wstring out;
    out.reserve(bytes.size() * 3);
    for (unsigned char c : bytes) {
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                          c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::wstring GetWindowsSummary() {
    std::wstring product, version, build;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0,
                      KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
        auto readStr = [&](const wchar_t* name) -> std::wstring {
            wchar_t buf[256] = {};
            DWORD cb = sizeof(buf), type = 0;
            if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ)) {
                return buf;
            }
            return L"";
        };
        product = readStr(L"ProductName");
        version = readStr(L"DisplayVersion");
        build = readStr(L"CurrentBuildNumber");
        DWORD ubr = 0, cb = sizeof(ubr), type = 0;
        if (RegQueryValueExW(key, L"UBR", nullptr, &type, reinterpret_cast<LPBYTE>(&ubr), &cb) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            if (!build.empty()) build += L"." + std::to_wstring(ubr);
        }
        RegCloseKey(key);
    }
    std::wstring out = product.empty() ? L"Windows" : product;
    if (!version.empty()) out += L" " + version;
    if (!build.empty()) out += L" (build " + build + L")";
    return out;
}

std::wstring GetSettingsSummary() {
    std::wstring out;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsRegKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return L"(none)";
    for (DWORD i = 0;; ++i) {
        wchar_t name[256] = {};
        DWORD nameLen = 256, type = 0, cb = 0;
        LONG rc = RegEnumValueW(key, i, name, &nameLen, nullptr, &type, nullptr, &cb);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;
        if (type == REG_DWORD && cb == sizeof(DWORD)) {
            DWORD value = 0;
            DWORD size = sizeof(value);
            if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS) {
                out += std::wstring(name) + L"=" + std::to_wstring(value) + L"\r\n";
            }
        } else if ((type == REG_SZ || type == REG_EXPAND_SZ) && cb > 0 && cb <= 2048) {
            std::wstring value(cb / sizeof(wchar_t) + 1, L'\0');
            DWORD size = cb;
            if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(value.data()), &size) ==
                ERROR_SUCCESS) {
                while (!value.empty() && value.back() == L'\0') value.pop_back();
                if (value.size() > 200) value.resize(200);
                out += std::wstring(name) + L"=" + value + L"\r\n";
            }
        }
        if (out.size() > 4000) break;
    }
    RegCloseKey(key);
    return out.empty() ? L"(none)" : out;
}

std::wstring ReadLogTail(const std::wstring& path, size_t maxBytes) {
    std::string raw;
    if (!ReadTextFile(path, raw) || raw.empty()) return L"";
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
    }
    if (raw.size() > maxBytes) raw.erase(0, raw.size() - maxBytes);
    return Utf8ToWide(raw);
}

bool CreateFeedbackReport(const std::wstring& message, std::wstring* outPath, std::wstring* outName) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[96] = {};
    swprintf_s(name, L"TaskbarSysMon-feedback-%04d%02d%02d-%02d%02d%02d.txt", st.wYear, st.wMonth, st.wDay, st.wHour,
               st.wMinute, st.wSecond);
    std::wstring dir = UserDataDir() + L"\\feedback";
    CreateDirectoryW(UserDataDir().c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path = dir + L"\\" + name;

    std::wstring text;
    text += L"Taskbar SysMon feedback report\r\n";
    text += L"================================\r\n";
    text += L"App version: " + std::wstring(kAppVersion) + L"\r\n";
    text += L"Windows: " + GetWindowsSummary() + L"\r\n";
    wchar_t when[64] = {};
    swprintf_s(when, L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    text += L"Generated: " + std::wstring(when) + L"\r\n\r\n";
    text += L"Message:\r\n" + (message.empty() ? std::wstring(L"(none)") : message) + L"\r\n\r\n";
    text += L"Settings:\r\n" + GetSettingsSummary() + L"\r\n";

    std::wstring logDir = LogFolderPath();
    if (!logDir.empty()) {
        const wchar_t* logNames[] = {L"v2-agent.log", L"v2-agent.log.old", L"v2-widget.log",
                                     L"v2-widget.log.old", L"v2-bootstrap.log", L"v2-bootstrap.log.old"};
        for (const wchar_t* logName : logNames) {
            std::wstring tail = ReadLogTail(logDir + L"\\" + logName, 128 * 1024);
            if (tail.empty()) continue;
            text += L"\r\n--- " + std::wstring(logName) + L" ---\r\n";
            text += tail;
            if (!tail.empty() && tail.back() != L'\n') text += L"\r\n";
        }
    }
    wchar_t programData[MAX_PATH] = {};
    DWORD pn = GetEnvironmentVariableW(L"ProgramData", programData, MAX_PATH);
    if (pn > 0 && pn < MAX_PATH) {
        std::wstring serviceTail = ReadLogTail(std::wstring(programData) + L"\\TaskbarSysMon\\service.log", 64 * 1024);
        if (!serviceTail.empty()) {
            text += L"\r\n--- service.log ---\r\n";
            text += serviceTail;
            if (serviceTail.back() != L'\n') text += L"\r\n";
        }
    }

    std::string utf8 = "\xEF\xBB\xBF" + WideToUtf8String(text);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    size_t written = fwrite(utf8.data(), 1, utf8.size(), f);
    fclose(f);
    if (written != utf8.size()) return false;
    if (outPath) *outPath = path;
    if (outName) *outName = name;
    return true;
}

bool CopyTextToClipboard(const std::wstring& text) {
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* p = GlobalLock(mem);
        if (p) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(mem);
        }
        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
    return true;
}

std::wstring BuildFeedbackBody(const std::wstring& message, const std::wstring& fileName) {
    std::wstring body;
    if (g_english) {
        body += L"### Description\r\n" + (message.empty() ? std::wstring(L"(none)") : message) + L"\r\n\r\n";
        body += L"### Environment\r\n";
        body += L"- Taskbar SysMon v" + std::wstring(kAppVersion) + L"\r\n";
        body += L"- " + GetWindowsSummary() + L"\r\n";
        body += L"- Log file: " + fileName + L" (please attach it below)\r\n\r\n";
        body += L"<!-- The log file was created locally by Taskbar SysMon and is only uploaded when you attach it. -->";
    } else {
        body += L"### 설명\r\n" + (message.empty() ? std::wstring(L"(없음)") : message) + L"\r\n\r\n";
        body += L"### 환경\r\n";
        body += L"- Taskbar SysMon v" + std::wstring(kAppVersion) + L"\r\n";
        body += L"- " + GetWindowsSummary() + L"\r\n";
        body += L"- 로그 파일: " + fileName + L" (아래에 첨부해 주세요)\r\n\r\n";
        body += L"<!-- 로그 파일은 Taskbar SysMon이 로컬에서 생성했으며, 첨부하기 전까지 GitHub에 업로드되지 않습니다. -->";
    }
    return body;
}

std::wstring BuildEmailBody(const std::wstring& message, const std::wstring& fileName) {
    std::wstring body;
    if (g_english) {
        body += L"Description:\r\n" + (message.empty() ? std::wstring(L"(none)") : message) + L"\r\n\r\n";
        body += L"Taskbar SysMon v" + std::wstring(kAppVersion) + L"\r\n";
        body += GetWindowsSummary() + L"\r\n\r\n";
        body += L"Log file: " + fileName +
                L" (please attach the log file created in %LOCALAPPDATA%\\TaskbarSysMon\\feedback)\r\n";
    } else {
        body += L"설명:\r\n" + (message.empty() ? std::wstring(L"(없음)") : message) + L"\r\n\r\n";
        body += L"Taskbar SysMon v" + std::wstring(kAppVersion) + L"\r\n";
        body += GetWindowsSummary() + L"\r\n\r\n";
        body += L"로그 파일: " + fileName +
                L" (%LOCALAPPDATA%\\TaskbarSysMon\\feedback 폴더의 파일을 첨부해 주세요)\r\n";
    }
    return body;
}

std::wstring FeedbackMessageFromDialog(HWND hwnd) {
    std::wstring message;
    if (HWND edit = GetDlgItem(hwnd, IDC_FEEDBACK_MESSAGE)) {
        int len = GetWindowTextLengthW(edit);
        if (len > 0) {
            std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
            GetWindowTextW(edit, buf.data(), len + 1);
            message = TrimW(buf.c_str());
        }
    }
    if (message.size() > 500) message.resize(500);
    return message;
}

bool PrepareFeedbackReport(HWND hwnd, std::wstring* path, std::wstring* fileName, std::wstring* message) {
    *message = FeedbackMessageFromDialog(hwnd);
    if (!CreateFeedbackReport(*message, path, fileName)) {
        MessageBoxW(hwnd, T(L"로그 파일을 만들지 못했습니다.", L"Failed to create the log file."),
                    L"Taskbar SysMon", MB_OK | MB_ICONERROR);
        return false;
    }
    Log(L"feedback: report created %ls", path->c_str());
    return true;
}

void SendFeedbackToGitHub(HWND hwnd) {
    std::wstring path, fileName, message;
    if (!PrepareFeedbackReport(hwnd, &path, &fileName, &message)) return;
    std::wstring body = BuildFeedbackBody(message, fileName);
    std::wstring title = L"[Feedback] Taskbar SysMon v" + std::wstring(kAppVersion);
    std::wstring url = L"https://github.com/newclear-ui/taskbar-sysmon/issues/new?title=" + UrlEncodeUtf8(title) +
                       L"&body=" + UrlEncodeUtf8(body);
    DestroyWindow(hwnd);
    HINSTANCE hi = ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(hi) <= 32) {
        CopyTextToClipboard(url);
        std::wstring text =
            T(L"GitHub 페이지를 열지 못했습니다. 주소를 클립보드에 복사했습니다.\n브라우저에서 열어 주세요.\n\n",
              L"Could not open the GitHub page. The address was copied to the clipboard.\nOpen it in your browser.\n\n") +
            url + L"\n\n" + T(L"로그 파일: ", L"Log file: ") + path;
        MessageBoxW(nullptr, text.c_str(), L"Taskbar SysMon", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
    } else {
        CopyTextToClipboard(path);
        std::wstring text =
            T(L"로그 파일을 만들었습니다.\n\n", L"The log file has been created.\n\n") + path +
            T(L"\n\n파일 경로를 클립보드에 복사했습니다.\n열린 GitHub 페이지에 이 파일을 첨부해 주세요.",
              L"\n\nThe file path was copied to the clipboard.\nAttach this file on the GitHub page that just opened.");
        MessageBoxW(nullptr, text.c_str(), L"Taskbar SysMon", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
    }
}

void SendFeedbackByEmail(HWND hwnd) {
    std::wstring path, fileName, message;
    if (!PrepareFeedbackReport(hwnd, &path, &fileName, &message)) return;
    std::wstring subject = L"[Feedback] Taskbar SysMon v" + std::wstring(kAppVersion);
    std::wstring body = BuildEmailBody(message, fileName);
    std::wstring mailto = L"mailto:" + std::wstring(kFeedbackEmail) + L"?subject=" + UrlEncodeUtf8(subject) +
                          L"&body=" + UrlEncodeUtf8(body);
    DestroyWindow(hwnd);
    HINSTANCE hi = ShellExecuteW(nullptr, L"open", mailto.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    CopyTextToClipboard(path);
    if (reinterpret_cast<INT_PTR>(hi) <= 32) {
        CopyTextToClipboard(std::wstring(kFeedbackEmail));
        std::wstring text =
            T(L"메일 앱을 열지 못했습니다. 받는 주소를 클립보드에 복사했습니다.\n\n",
              L"Could not open the mail app. The recipient address was copied to the clipboard.\n\n") +
            std::wstring(kFeedbackEmail) + L"\n\n" + T(L"로그 파일: ", L"Log file: ") + path;
        MessageBoxW(nullptr, text.c_str(), L"Taskbar SysMon", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
    } else {
        std::wstring text =
            T(L"메일 앱을 열었습니다.\n\n받는 사람: ", L"The mail app has opened.\n\nTo: ") + std::wstring(kFeedbackEmail) +
            T(L"\n로그 파일을 만들었고 경로를 클립보드에 복사했습니다.\n\n",
              L"\nThe log file has been created and its path copied to the clipboard.\n\n") +
            path + T(L"\n\n메일에 이 로그 파일을 첨부해 주세요.", L"\n\nPlease attach this log file to the email.");
        MessageBoxW(nullptr, text.c_str(), L"Taskbar SysMon", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
    }
}

LRESULT CALLBACK FeedbackWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            HFONT f = g_uiFont ? g_uiFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            MakeCtrl(hwnd, 0, L"STATIC",
                     T(L"설명을 입력하고 로그 파일을 만든 뒤 이메일 또는 GitHub로 보내 주세요.\n로그 파일은 로컬에만 생성되며 보내기 전에 직접 첨부해야 합니다.",
                       L"Enter a description, create a log file, then send it by email or GitHub.\nThe log file stays local and must be attached by you."),
                     SS_LEFT, 16, 16, 408, 44, 0, f);
            MakeCtrl(hwnd, 0, L"STATIC", T(L"설명 (선택):", L"Description (optional):"), SS_LEFT, 16, 68, 408, 18,
                     0, f);
            MakeCtrl(hwnd, WS_EX_CLIENTEDGE, L"EDIT", L"",
                     ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP, 16, 90, 408, 84,
                     IDC_FEEDBACK_MESSAGE, f);
            MakeCtrl(hwnd, 0, L"STATIC",
                     T(L"로그 파일: %LOCALAPPDATA%\\TaskbarSysMon\\feedback\n이메일: newclear@gmail.com  ·  GitHub: newclear-ui/taskbar-sysmon",
                       L"Log file: %LOCALAPPDATA%\\TaskbarSysMon\\feedback\nEmail: newclear@gmail.com  ·  GitHub: newclear-ui/taskbar-sysmon"),
                     SS_LEFT, 16, 184, 408, 38, 0, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"이메일로 보내기", L"Send via email"),
                     BS_PUSHBUTTON | WS_TABSTOP, 84, 244, 124, 28, IDC_FEEDBACK_SEND_EMAIL, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"GitHub로 보내기", L"Send via GitHub"),
                     BS_DEFPUSHBUTTON | WS_TABSTOP, 214, 244, 124, 28, IDC_FEEDBACK_SEND_GITHUB, f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"취소", L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, 344, 244, 80, 28, IDCANCEL,
                     f);
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_FEEDBACK_SEND_EMAIL) {
                SendFeedbackByEmail(hwnd);
            } else if (id == IDC_FEEDBACK_SEND_GITHUB) {
                SendFeedbackToGitHub(hwnd);
            } else if (id == IDCANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (g_hFeedbackWnd == hwnd) g_hFeedbackWnd = nullptr;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
// Per-plugin item selector (choose which disks / adapters / devices to show)
// ============================================================================
std::vector<std::wstring> CollectPluginItemLabels(const std::wstring& pluginId) {
    std::vector<std::wstring> labels;
    std::lock_guard<std::mutex> lock(g_pluginMutex);
    for (const auto& rt : g_pluginRuntimes) {
        if (rt->cfg.id != pluginId) continue;
        std::lock_guard<std::mutex> lock2(rt->mtx);
        for (const auto& it : rt->items) {
            if (it.label.empty()) continue;
            bool exists = false;
            for (const auto& existing : labels) {
                if (_wcsicmp(existing.c_str(), it.label.c_str()) == 0) {
                    exists = true;
                    break;
                }
            }
            if (!exists) labels.push_back(it.label);
            if (labels.size() >= static_cast<size_t>(kMaxPluginItemChoices)) break;
        }
        break;
    }
    return labels;
}

bool LabelInList(const std::vector<std::wstring>& list, const std::wstring& label) {
    for (const auto& item : list) {
        if (_wcsicmp(item.c_str(), label.c_str()) == 0) return true;
    }
    return false;
}

LRESULT CALLBACK PluginItemsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            HFONT f = g_uiFont ? g_uiFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            MakeCtrl(hwnd, 0, L"STATIC",
                     T(L"작업표시줄에 표시할 항목을 체크하세요.\n체크한 항목만 표시됩니다.",
                       L"Check the items to show on the taskbar.\nOnly checked items are displayed."),
                     SS_LEFT, 16, 14, 388, 36, 0, f);
            int count = static_cast<int>(g_itemsDialogLabels.size());
            for (int i = 0; i < count && i < kMaxPluginItemChoices; ++i) {
                HWND chk = MakeCtrl(hwnd, 0, L"BUTTON", g_itemsDialogLabels[static_cast<size_t>(i)].c_str(),
                                    BS_AUTOCHECKBOX | WS_TABSTOP, 24, 54 + i * 24, 372, 22,
                                    IDC_PLUGINITEM_CHECK0 + i, f);
                if (chk && i < static_cast<int>(g_itemsDialogChecked.size()) &&
                    g_itemsDialogChecked[static_cast<size_t>(i)]) {
                    CheckDlgButton(hwnd, IDC_PLUGINITEM_CHECK0 + i, BST_CHECKED);
                }
            }
            int buttonY = 64 + count * 24;
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"확인", L"OK"), BS_DEFPUSHBUTTON | WS_TABSTOP, 238, buttonY, 80, 28, IDOK,
                     f);
            MakeCtrl(hwnd, 0, L"BUTTON", T(L"취소", L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, 324, buttonY, 80, 28,
                     IDCANCEL, f);
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDOK && !g_itemsDialogPluginId.empty()) {
                std::vector<std::wstring> selected;
                int total = static_cast<int>(g_itemsDialogLabels.size());
                for (int i = 0; i < total && i < kMaxPluginItemChoices; ++i) {
                    if (IsDlgButtonChecked(hwnd, IDC_PLUGINITEM_CHECK0 + i) == BST_CHECKED) {
                        selected.push_back(g_itemsDialogLabels[static_cast<size_t>(i)]);
                    }
                }
                bool ok = true;
                if (static_cast<int>(selected.size()) == total) {
                    ok = ClearPluginItemsValue(g_itemsDialogPluginId);
                } else {
                    ok = SetPluginItemsValue(g_itemsDialogPluginId, selected);
                }
                Log(L"plugin: items id=%ls shown=%d/%d ok=%d", g_itemsDialogPluginId.c_str(),
                    static_cast<int>(selected.size()), total, ok ? 1 : 0);
                DestroyWindow(hwnd);
            } else if (id == IDCANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (g_hPluginItemsWnd == hwnd) {
                g_hPluginItemsWnd = nullptr;
                g_itemsDialogPluginId.clear();
                g_itemsDialogLabels.clear();
                g_itemsDialogChecked.clear();
            }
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
    wc.lpfnWndProc = FeedbackWndProc;
    wc.lpszClassName = kFeedbackWndClass;
    RegisterClassW(&wc);
    wc.lpfnWndProc = PluginItemsWndProc;
    wc.lpszClassName = kPluginItemsWndClass;
    RegisterClassW(&wc);
}

HWND CreateFixedWindow(LPCWSTR cls, LPCWSTR title, int clientW, int clientH, HWND owner) {
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    bool isSettings = (cls == kSettingsWndClass);
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    HWND actualOwner = owner;
    if (isSettings) {
        // Settings is a regular app window: show a taskbar button and allow
        // minimizing/restoring from the taskbar.
        exStyle |= WS_EX_APPWINDOW;
        actualOwner = nullptr;
    } else {
        // About is a transient dialog: keep it off the taskbar.
        exStyle |= WS_EX_TOOLWINDOW;
    }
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
    return CreateWindowExW(exStyle, cls, title, style, x, y, w, h, actualOwner, nullptr, g_hInst, nullptr);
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
    HWND h = CreateFixedWindow(kSettingsWndClass, T(L"Taskbar SysMon Settings", L"Taskbar SysMon Settings"), 460, 648,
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

void OpenFeedbackWindow(HWND owner) {
    if (g_hFeedbackWnd && IsWindow(g_hFeedbackWnd)) {
        BringToFront(g_hFeedbackWnd);
        return;
    }
    LoadLanguage();
    EnsureUiClasses();
    HWND h = CreateFixedWindow(kFeedbackWndClass, T(L"Taskbar SysMon - 로그 보내기", L"Taskbar SysMon - Send log"),
                               440, 300, owner ? owner : g_hTrayWnd);
    if (!h) {
        Log(L"feedback window creation failed gle=%lu", GetLastError());
        return;
    }
    g_hFeedbackWnd = h;
    BringToFront(h);
    if (HWND edit = GetDlgItem(h, IDC_FEEDBACK_MESSAGE)) SetFocus(edit);
}

void OpenPluginItemsWindow(HWND owner, const std::wstring& pluginId) {
    if (g_hPluginItemsWnd && IsWindow(g_hPluginItemsWnd)) {
        BringToFront(g_hPluginItemsWnd);
        return;
    }
    LoadLanguage();
    EnsureUiClasses();
    std::vector<std::wstring> labels = CollectPluginItemLabels(pluginId);
    if (labels.empty()) {
        MessageBoxW(owner ? owner : g_hTrayWnd,
                    T(L"표시할 항목이 아직 없습니다.\n설정 → 플러그인에서 플러그인을 먼저 체크한 뒤 약 2초 후 다시 눌러 주세요.",
                      L"No items are available yet.\nEnable the plugin in Settings → Plugins, wait about 2 seconds, then try again."),
                    L"Taskbar SysMon", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (labels.size() > static_cast<size_t>(kMaxPluginItemChoices)) labels.resize(kMaxPluginItemChoices);
    std::vector<std::wstring> filter;
    bool hasFilter = PluginItemsValue(pluginId, &filter);
    g_itemsDialogPluginId = pluginId;
    g_itemsDialogLabels = labels;
    g_itemsDialogChecked.clear();
    for (const auto& label : labels) {
        g_itemsDialogChecked.push_back(!hasFilter || LabelInList(filter, label));
    }
    int count = static_cast<int>(labels.size());
    int clientH = 64 + count * 24 + 28 + 16;
    HWND h = CreateFixedWindow(kPluginItemsWndClass, T(L"표시할 항목 선택", L"Select items"), 420, clientH,
                               owner ? owner : g_hTrayWnd);
    if (!h) {
        Log(L"plugin items window creation failed gle=%lu", GetLastError());
        return;
    }
    g_hPluginItemsWnd = h;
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
    AppendMenuW(menu, MF_STRING, IDM_CHECKUPDATE, T(L"업데이트 확인(&U)", L"Check for updates(&U)"));
    AppendMenuW(menu, MF_STRING, IDM_SENDLOG, T(L"로그 보내기(&L)...", L"Send log(&L)..."));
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
                case IDM_CHECKUPDATE: TriggerTrayUpdateCheck(hwnd); break;
                case IDM_SENDLOG: OpenFeedbackWindow(hwnd); break;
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
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_TAB_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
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
    StartPluginHost();
    StartUpdateHost();
    g_supervisorThread = CreateThread(nullptr, 0, SupervisorThreadProc, nullptr, 0, nullptr);

    if (haveTray) {
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (g_hSettingsWnd && IsWindow(g_hSettingsWnd) && IsDialogMessageW(g_hSettingsWnd, &msg)) continue;
            if (g_hAboutWnd && IsWindow(g_hAboutWnd) && IsDialogMessageW(g_hAboutWnd, &msg)) continue;
            if (g_hFeedbackWnd && IsWindow(g_hFeedbackWnd) && IsDialogMessageW(g_hFeedbackWnd, &msg)) continue;
            if (g_hPluginItemsWnd && IsWindow(g_hPluginItemsWnd) && IsDialogMessageW(g_hPluginItemsWnd, &msg)) continue;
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
    StopUpdateHost();
    StopPluginHost();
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

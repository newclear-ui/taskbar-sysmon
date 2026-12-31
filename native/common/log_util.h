// Shared debug-log helpers.
// - Installed builds (Program Files, not writable by the per-user agent) log to
//   %LOCALAPPDATA%\TaskbarSysMon.
// - Portable builds (writable folder next to the binaries) log to <app>\logs.
// - Each log is capped at 256 KiB with one .old rotation file.
#pragma once

#include <windows.h>
#include <string>

inline std::wstring TsmModuleDirFromAddress(const void* addr) {
    HMODULE mod = nullptr;
    if (!addr || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                     GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     reinterpret_cast<LPCWSTR>(addr), &mod) || !mod) {
        return L"";
    }
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(mod, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring s(path, n);
    size_t p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? std::wstring() : s.substr(0, p);
}

inline std::wstring TsmResolveLogDir(const void* moduleAddr, const wchar_t* logName) {
    // Prefer <module dir>\logs when the app folder is writable (portable).
    std::wstring dir = TsmModuleDirFromAddress(moduleAddr);
    if (!dir.empty()) {
        std::wstring logs = dir + L"\\logs";
        DWORD attr = GetFileAttributesW(logs.c_str());
        bool okDir = (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
        if (!okDir) okDir = CreateDirectoryW(logs.c_str(), nullptr) != FALSE;
        if (okDir) {
            std::wstring probe = logs + L"\\" + logName;
            HANDLE h = CreateFileW(probe.c_str(), FILE_APPEND_DATA,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
                return logs;
            }
        }
    }
    // Installed build (or read-only portable folder): per-user local app data.
    wchar_t env[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", env, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring base = std::wstring(env) + L"\\TaskbarSysMon";
    CreateDirectoryW(base.c_str(), nullptr);
    return base;
}

inline void TsmRotateLogIfNeeded(const std::wstring& path, ULONGLONG maxBytes = 256ULL * 1024ULL) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return;
    ULARGE_INTEGER sz{};
    sz.LowPart = fad.nFileSizeLow;
    sz.HighPart = fad.nFileSizeHigh;
    if (sz.QuadPart < maxBytes) return;
    std::wstring old = path + L".old";
    MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
}

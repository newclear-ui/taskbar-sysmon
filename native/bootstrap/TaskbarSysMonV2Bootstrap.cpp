// Taskbar SysMon v2 — TaskbarSysMonV2Bootstrap.dll
//
// Small, stable DLL injected into the shell's explorer.exe by
// TaskbarSysMonV2Agent.exe. It hosts TaskbarSysMonV2Widget.dll, watches for
// updates (.new file / reload event) and restarts the widget without
// requiring an explorer restart.
//
// Events (all per explorer PID, session-local):
//   Local\TaskbarSysMonV2Boot_<pid>     exists while bootstrap thread is alive
//   Local\TaskbarSysMonV2Reload_<pid>   signal to reload the widget DLL
//   Local\TaskbarSysMonV2Stop_<pid>     stop the widget (bootstrap goes idle)
//   Local\TaskbarSysMonV2Quit_<pid>     widget quit signal (created here too)
//   Local\TaskbarSysMonV2Stopped_<pid>  widget stopped / bootstrap idle

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>

namespace {

HINSTANCE g_hInst = nullptr;
const wchar_t* kWidgetDll = L"TaskbarSysMonV2Widget.dll";
const wchar_t* kWidgetNewSuffix = L".new";

std::wstring LogFilePath() {
    wchar_t dir[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring base = std::wstring(dir) + L"\\TaskbarSysMon";
    CreateDirectoryW(base.c_str(), nullptr);
    return base + L"\\v2-bootstrap.log";
}

void Log(const wchar_t* fmt, ...) {
    std::wstring path = LogFilePath();
    if (path.empty()) return;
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

std::wstring ModuleDir() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(g_hInst, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L".";
    std::wstring s(path);
    size_t p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : s.substr(0, p);
}

std::wstring EventName(const wchar_t* base) {
    return std::wstring(L"Local\\") + base + L"_" + std::to_wstring(GetCurrentProcessId());
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

struct WidgetState {
    HMODULE mod = nullptr;
    HANDLE thread = nullptr;
    FILETIME mtime{};
    ULONGLONG size = 0;
};

bool FileInfo(const std::wstring& path, FILETIME* mt, ULONGLONG* sz) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
    if (mt) *mt = fad.ftLastWriteTime;
    if (sz) *sz = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    return true;
}

void StopWidget(WidgetState& st, HANDLE quitEvent) {
    if (!st.thread) return;
    SetEvent(quitEvent);
    DWORD wr = WaitForSingleObject(st.thread, 10000);
    if (wr == WAIT_OBJECT_0) {
        CloseHandle(st.thread);
        st.thread = nullptr;
        if (st.mod) {
            FreeLibrary(st.mod);
            st.mod = nullptr;
        }
        Log(L"widget stopped");
    } else {
        Log(L"widget did not stop within 10s (leaving loaded)");
    }
}

bool StartWidget(WidgetState& st, HANDLE quitEvent, const std::wstring& dllPath) {
    if (st.thread) return true;
    ResetEvent(quitEvent);
    HMODULE mod = LoadLibraryW(dllPath.c_str());
    if (!mod) {
        Log(L"LoadLibraryW failed gle=%lu path=%ls", GetLastError(), dllPath.c_str());
        return false;
    }
    auto fn = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        reinterpret_cast<void*>(GetProcAddress(mod, "TaskbarSysMonWidgetThread")));
    if (!fn) {
        Log(L"TaskbarSysMonWidgetThread export missing in %ls", dllPath.c_str());
        FreeLibrary(mod);
        return false;
    }
    HANDLE th = CreateThread(nullptr, 0, fn, nullptr, 0, nullptr);
    if (!th) {
        Log(L"CreateThread failed gle=%lu", GetLastError());
        FreeLibrary(mod);
        return false;
    }
    st.mod = mod;
    st.thread = th;
    FileInfo(dllPath, &st.mtime, &st.size);
    Log(L"widget started (%ls)", dllPath.c_str());
    return true;
}

DWORD WINAPI BootstrapMain(LPVOID) {
    // Only one bootstrap thread per process.
    wchar_t mutexName[128];
    swprintf_s(mutexName, L"Local\\TaskbarSysMonV2BootMutex_%lu", GetCurrentProcessId());
    HANDLE mutex = CreateMutexW(nullptr, FALSE, mutexName);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        Log(L"bootstrap already running in this process");
        CloseHandle(mutex);
        return 0;
    }

    HANDLE activeEvent = CreateEventW(nullptr, TRUE, FALSE, EventName(L"TaskbarSysMonV2Boot").c_str());
    HANDLE reloadEvent = CreateEventW(nullptr, TRUE, FALSE, EventName(L"TaskbarSysMonV2Reload").c_str());
    HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, EventName(L"TaskbarSysMonV2Stop").c_str());
    HANDLE quitEvent = CreateEventW(nullptr, TRUE, FALSE, EventName(L"TaskbarSysMonV2Quit").c_str());
    HANDLE stoppedEvent = CreateEventW(nullptr, TRUE, FALSE, EventName(L"TaskbarSysMonV2Stopped").c_str());
    if (!activeEvent || !reloadEvent || !stopEvent || !quitEvent || !stoppedEvent) {
        Log(L"event creation failed gle=%lu", GetLastError());
        return 0;
    }
    SetEvent(activeEvent);
    Log(L"bootstrap active");

    const std::wstring dir = ModuleDir();
    const std::wstring dllPath = dir + L"\\" + kWidgetDll;
    const std::wstring dllNew = dllPath + kWidgetNewSuffix;

    WidgetState st;
    StartWidget(st, quitEvent, dllPath);

    bool idle = false;
    for (;;) {
        HANDLE waits[2] = {stopEvent, reloadEvent};
        DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 1000);
        bool doStop = (wr == WAIT_OBJECT_0);
        bool doReload = (wr == WAIT_OBJECT_0 + 1) || Exists(dllNew);

        if (doStop) {
            StopWidget(st, quitEvent);
            ResetEvent(stopEvent);
            ResetEvent(reloadEvent);
            SetEvent(stoppedEvent);
            Log(L"stop requested; bootstrap idle");
            idle = true;
            // Keep the Boot event signaled so the agent does not reinject.
            // Stay alive until explorer exits.
            for (;;) {
                if (WaitForSingleObject(reloadEvent, 1000) == WAIT_OBJECT_0) {
                    ResetEvent(reloadEvent);
                    // Reload from idle (agent can wake us by signaling reload).
                    if (Exists(dllNew)) {
                        MoveFileExW(dllNew.c_str(), dllPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                    }
                    if (StartWidget(st, quitEvent, dllPath)) {
                        ResetEvent(stoppedEvent);
                        ResetEvent(stopEvent);
                        idle = false;
                        break;
                    }
                }
            }
            continue;
        }

        if (doReload) {
            ResetEvent(reloadEvent);
            StopWidget(st, quitEvent);
            if (!st.thread) {
                if (Exists(dllNew)) {
                    if (MoveFileExW(dllNew.c_str(), dllPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        Log(L"installed updated widget dll");
                    } else {
                        Log(L"MoveFileEx failed gle=%lu", GetLastError());
                    }
                }
                if (!StartWidget(st, quitEvent, dllPath)) {
                    // Retry periodically until the file is valid.
                    Sleep(1000);
                }
            }
            continue;
        }

        // Auto-restart if the widget thread exited unexpectedly.
        if (!idle && st.thread && WaitForSingleObject(st.thread, 0) == WAIT_OBJECT_0) {
            Log(L"widget thread exited unexpectedly; restarting");
            CloseHandle(st.thread);
            st.thread = nullptr;
            if (st.mod) {
                FreeLibrary(st.mod);
                st.mod = nullptr;
            }
            Sleep(300);
            StartWidget(st, quitEvent, dllPath);
        }
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const wchar_t* base = wcsrchr(exe, L'\\');
        base = base ? base + 1 : exe;
        if (_wcsicmp(base, L"explorer.exe") == 0) {
            g_hInst = hModule;
            DisableThreadLibraryCalls(hModule);
            HANDLE th = CreateThread(nullptr, 0, BootstrapMain, nullptr, 0, nullptr);
            if (th) CloseHandle(th);
        }
    }
    return TRUE;
}

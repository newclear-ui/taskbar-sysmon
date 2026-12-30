// Taskbar SysMon v2 — TaskbarSysMonV2Agent.exe
//
// Per-user agent for the native (non-Windhawk) Taskbar SysMon v2.
// Finds the explorer.exe process that owns the taskbar (Shell_TrayWnd) and
// injects TaskbarSysMonV2Bootstrap.dll into it with CreateRemoteThread +
// LoadLibraryW. Watches for explorer restarts and re-injects automatically.
//
// Commands:
//   run      supervisor loop (started at logon via HKCU Run)
//   inject   inject once and verify
//   reload   tell the bootstrap to reload the widget DLL (pairs with .new file)
//   unload   stop the widget inside explorer (bootstrap stays idle)
//   wake     wake an idle bootstrap to start the widget again
//   stop     stop the supervisor loop
//   status   write/print current state

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>

namespace {

const wchar_t* kAgentMutex = L"Local\\TaskbarSysMonV2AgentMutex";
const wchar_t* kAgentStopEvent = L"Local\\TaskbarSysMonV2AgentStop";
const wchar_t* kBootstrapDll = L"TaskbarSysMonV2Bootstrap.dll";

std::wstring LogFilePath() {
    wchar_t dir[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring base = std::wstring(dir) + L"\\TaskbarSysMon";
    CreateDirectoryW(base.c_str(), nullptr);
    return base + L"\\v2-agent.log";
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

std::wstring ExeDir() {
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path, n);
    size_t p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : s.substr(0, p);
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
        Log(L"bootstrap dll missing: %ls", dll.c_str());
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

int cmdRun() {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kAgentMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }
    HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, kAgentStopEvent);
    if (!stopEvent) return 1;
    ResetEvent(stopEvent);
    Log(L"supervisor started (dir=%ls)", ExeDir().c_str());

    DWORD lastTriedPid = 0;
    ULONGLONG lastTryTick = 0;
    DWORD wakePid = 0;
    ULONGLONG lastWakeTick = 0;
    for (;;) {
        if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) break;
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
        WaitForSingleObject(stopEvent, 1000);
    }
    Log(L"supervisor stopped");
    CloseHandle(stopEvent);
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
        // Bootstrap might be idle after unload; wake it via reload event created at startup.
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
    if (!h) return 0;
    SetEvent(h);
    CloseHandle(h);
    return 0;
}

int cmdStatus() {
    DWORD pid = FindShellExplorerPid();
    bool boot = pid && EventExists(EvName(L"TaskbarSysMonV2Boot", pid));
    bool loaded = pid && EventExists(EvName(L"TaskbarSysMonV2Loaded", pid));
    HANDLE agent = OpenMutexW(SYNCHRONIZE, FALSE, kAgentMutex);
    bool supervisor = agent != nullptr;
    if (agent) CloseHandle(agent);
    wchar_t buf[512];
    swprintf_s(buf, L"explorer_pid=%lu bootstrap=%d widget_loaded=%d supervisor=%d\n",
               pid, boot ? 1 : 0, loaded ? 1 : 0, supervisor ? 1 : 0);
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

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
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
    return 2;
}

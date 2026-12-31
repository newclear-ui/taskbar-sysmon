// Taskbar SysMon v2 — Taskbar XAML reservation helper (runs inside explorer.exe)
//
// Right placement on a centered Windows 11 taskbar needs free space between the
// app list and the system tray. Instead of changing the taskbar alignment, this
// increases the right margin of the taskbar's app list repeater (XAML
// "TaskbarFrameRepeater") by just enough to make room. Because the taskbar
// centers Start/Search/TaskView + app list as one group, growing the repeater's
// right margin shifts Start and the app list left by the needed amount while
// leaving the rest of the taskbar (weather, tray) in place.
//
// The taskbar XAML tree is reached through taskbar.dll's CTaskBand host object.
// The few required symbols are resolved from the Microsoft symbol server's PDB
// (cached in %LOCALAPPDATA%\TaskbarSysMon\symbols) with dbghelp, and all XAML
// calls are dispatched onto the taskbar's UI thread.

#include "TaskbarXaml.h"

#include <dbghelp.h>
#include <urlmon.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <string>
#include <vector>

namespace tsxaml {
namespace {

using winrt::Windows::UI::Xaml::DependencyObject;
using winrt::Windows::UI::Xaml::FrameworkElement;
using winrt::Windows::UI::Xaml::Thickness;
using winrt::Windows::UI::Xaml::XamlRoot;
namespace Media = winrt::Windows::UI::Xaml::Media;

const wchar_t* kOurRegKey = L"Software\\TaskbarSysMon";
const wchar_t* kBaseL = L"XamlMarginL";
const wchar_t* kBaseT = L"XamlMarginT";
const wchar_t* kBaseR = L"XamlMarginR";
const wchar_t* kBaseB = L"XamlMarginB";
const wchar_t* kTrayBaseL = L"XamlTrayMarginL";
const wchar_t* kTrayBaseT = L"XamlTrayMarginT";
const wchar_t* kTrayBaseR = L"XamlTrayMarginR";
const wchar_t* kTrayBaseB = L"XamlTrayMarginB";

std::atomic<bool> g_initStarted{false};
std::atomic<bool> g_ready{false};
std::atomic<int> g_appliedPhys{0};
std::atomic<bool> g_marginActive{false};

void LogX(const wchar_t* fmt, ...) {
    wchar_t dir[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    std::wstring path = std::wstring(dir) + L"\\TaskbarSysMon";
    CreateDirectoryW(path.c_str(), nullptr);
    path += L"\\v2-widget.log";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"a, ccs=UTF-8") != 0 || !f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d.%03d [pid=%lu] [xaml] ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
             GetCurrentProcessId());
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fputws(L"\n", f);
    fclose(f);
}

// ----------------------------------------------------------------------------
// PE debug directory -> PDB identity
// ----------------------------------------------------------------------------
struct PdbInfo {
    std::wstring pdbName;
    GUID guid{};
    DWORD age = 0;
};

bool RvaToFileOffset(const std::vector<unsigned char>& d, DWORD rva, DWORD* out) {
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(d.data());
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(d.data() + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        DWORD va = sec[i].VirtualAddress;
        DWORD sz = std::max(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
        if (rva >= va && rva < va + sz) {
            *out = sec[i].PointerToRawData + (rva - va);
            return true;
        }
    }
    return false;
}

bool ReadPdbInfo(const std::wstring& dllPath, PdbInfo& info) {
    HANDLE f = CreateFileW(dllPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0x400 || sz.QuadPart > 128 * 1024 * 1024) {
        CloseHandle(f);
        return false;
    }
    std::vector<unsigned char> d(static_cast<size_t>(sz.QuadPart));
    DWORD read = 0;
    BOOL ok = ReadFile(f, d.data(), static_cast<DWORD>(d.size()), &read, nullptr);
    CloseHandle(f);
    if (!ok || read != d.size()) return false;
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(d.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    if (dos->e_lfanew <= 0 || static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > d.size()) return false;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(d.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    DWORD ddRva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG].VirtualAddress;
    DWORD ddSize = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG].Size;
    if (!ddRva || ddSize < sizeof(IMAGE_DEBUG_DIRECTORY)) return false;
    DWORD off = 0;
    if (!RvaToFileOffset(d, ddRva, &off)) return false;
    DWORD count = ddSize / sizeof(IMAGE_DEBUG_DIRECTORY);
    for (DWORD i = 0; i < count; ++i) {
        if (off + (i + 1) * sizeof(IMAGE_DEBUG_DIRECTORY) > d.size()) break;
        auto* dir = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(d.data() + off + i * sizeof(IMAGE_DEBUG_DIRECTORY));
        if (dir->Type != IMAGE_DEBUG_TYPE_CODEVIEW) continue;
        if (dir->SizeOfData < 24 || static_cast<size_t>(dir->PointerToRawData) + dir->SizeOfData > d.size()) continue;
        const unsigned char* cv = d.data() + dir->PointerToRawData;
        if (memcmp(cv, "RSDS", 4) != 0) continue;
        memcpy(&info.guid, cv + 4, sizeof(GUID));
        memcpy(&info.age, cv + 20, sizeof(DWORD));
        const char* nameA = reinterpret_cast<const char*>(cv + 24);
        size_t maxLen = dir->SizeOfData - 24;
        size_t len = 0;
        while (len < maxLen && nameA[len]) ++len;
        wchar_t nameW[260] = {};
        MultiByteToWideChar(CP_UTF8, 0, nameA, static_cast<int>(len), nameW, 259);
        // Only the base file name is used for the local cache.
        const wchar_t* base = wcsrchr(nameW, L'\\');
        info.pdbName = base ? base + 1 : nameW;
        return !info.pdbName.empty();
    }
    return false;
}

std::wstring GuidAgeString(const PdbInfo& info) {
    wchar_t b[80];
    swprintf_s(b, L"%08X%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%X",
               info.guid.Data1, info.guid.Data2, info.guid.Data3,
               info.guid.Data4[0], info.guid.Data4[1], info.guid.Data4[2], info.guid.Data4[3],
               info.guid.Data4[4], info.guid.Data4[5], info.guid.Data4[6], info.guid.Data4[7], info.age);
    return b;
}

bool EnsurePdbFile(const std::wstring& localAppData, const PdbInfo& info, std::wstring* outDir) {
    std::wstring base = localAppData + L"\\TaskbarSysMon";
    CreateDirectoryW(base.c_str(), nullptr);
    std::wstring symRoot = base + L"\\symbols";
    CreateDirectoryW(symRoot.c_str(), nullptr);
    std::wstring dir = symRoot + L"\\" + GuidAgeString(info);
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring pdbPath = dir + L"\\" + info.pdbName;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(pdbPath.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 1024) {
        *outDir = dir;
        return true;
    }
    std::wstring url = L"https://msdl.microsoft.com/download/symbols/" + info.pdbName + L"/" +
                       GuidAgeString(info) + L"/" + info.pdbName;
    std::wstring tmp = pdbPath + L".tmp";
    HRESULT hr = URLDownloadToFileW(nullptr, url.c_str(), tmp.c_str(), 0, nullptr);
    if (FAILED(hr)) {
        LogX(L"PDB download failed hr=0x%08lX (%ls)", static_cast<unsigned long>(hr), url.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), pdbPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        LogX(L"PDB move failed gle=%lu", GetLastError());
        return false;
    }
    *outDir = dir;
    return true;
}

// ----------------------------------------------------------------------------
// Symbol resolution (dbghelp)
// ----------------------------------------------------------------------------
const ULONG64 kSymBase = 0x180000000ULL;

struct ResolveCtx {
    const wchar_t* exact;
    ULONG64 rva = 0;
    bool found = false;
};

BOOL CALLBACK EnumSymProc(PSYMBOL_INFOW sym, ULONG, PVOID ctxPtr) {
    auto* ctx = static_cast<ResolveCtx*>(ctxPtr);
    if (sym && sym->Name && _wcsicmp(sym->Name, ctx->exact) == 0) {
        ctx->rva = sym->Address - kSymBase;
        ctx->found = true;
        return FALSE;
    }
    return TRUE;
}

bool ResolveOne(HANDLE hProc, const wchar_t* mask, const wchar_t* exact, ULONG64* outRva) {
    ResolveCtx ctx{exact};
    SymEnumSymbolsW(hProc, kSymBase, mask, EnumSymProc, &ctx);
    if (!ctx.found || ctx.rva == 0) return false;
    *outRva = ctx.rva;
    return true;
}

BYTE* g_taskbarBase = nullptr;
void* g_vtTaskBand = nullptr;
void* g_vtSecondary = nullptr;
void* (*g_getHostTaskBand)(void*, void**) = nullptr;
void* (*g_getHostSecondary)(void*, void**) = nullptr;
int (*g_frameHeight)(void*) = nullptr;
void (*g_decref)(void*) = nullptr;
size_t g_elementOffset = 0x10;

bool ResolveSymbols(std::wstring* err) {
    HMODULE mod = GetModuleHandleW(L"taskbar.dll");
    if (!mod) mod = LoadLibraryExW(L"C:\\Windows\\System32\\taskbar.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) {
        *err = L"taskbar.dll not loaded";
        return false;
    }
    wchar_t modPath[MAX_PATH] = {};
    if (!GetModuleFileNameW(mod, modPath, MAX_PATH)) {
        *err = L"GetModuleFileName failed";
        return false;
    }
    PdbInfo pdb;
    if (!ReadPdbInfo(modPath, pdb)) {
        *err = L"PDB info not found in taskbar.dll";
        return false;
    }
    wchar_t localAppData[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH)) {
        *err = L"LOCALAPPDATA missing";
        return false;
    }
    std::wstring symDir;
    if (!EnsurePdbFile(localAppData, pdb, &symDir)) {
        *err = L"PDB unavailable";
        return false;
    }

    HANDLE hProc = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(GetCurrentProcessId() | 0x10000000));
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_FLAT_DIRECTORY);
    if (!SymInitializeW(hProc, symDir.c_str(), FALSE)) {
        *err = L"SymInitialize failed: " + std::to_wstring(GetLastError());
        return false;
    }
    ULONG64 loaded = SymLoadModuleExW(hProc, nullptr, modPath, L"taskbar.dll", kSymBase, 0, nullptr, 0);
    if (!loaded) {
        *err = L"SymLoadModuleEx failed: " + std::to_wstring(GetLastError());
        SymCleanup(hProc);
        return false;
    }
    ULONG64 rVa = 0, rVb = 0, rGetA = 0, rGetS = 0, rFh = 0, rDec = 0;
    bool ok = true;
    ok &= ResolveOne(hProc, L"*7CTaskBand@@6BITaskListWndSite*", L"??_7CTaskBand@@6BITaskListWndSite@@@", &rVa);
    ok &= ResolveOne(hProc, L"*7CSecondaryTaskBand@@6BITaskListWndSite*", L"??_7CSecondaryTaskBand@@6BITaskListWndSite@@@", &rVb);
    ok &= ResolveOne(hProc, L"*GetTaskbarHost@CTaskBand@@*",
                     L"?GetTaskbarHost@CTaskBand@@UEBA?AV?$shared_ptr@VTaskbarHost@@@std@@XZ", &rGetA);
    ok &= ResolveOne(hProc, L"*GetTaskbarHost@CSecondaryTaskBand@@*",
                     L"?GetTaskbarHost@CSecondaryTaskBand@@UEBA?AV?$shared_ptr@VTaskbarHost@@@std@@XZ", &rGetS);
    ok &= ResolveOne(hProc, L"*FrameHeight@TaskbarHost@@*", L"?FrameHeight@TaskbarHost@@QEBAHXZ", &rFh);
    ok &= ResolveOne(hProc, L"*_Decref@_Ref_count_base@std@@*", L"?_Decref@_Ref_count_base@std@@QEAAXXZ", &rDec);
    SymCleanup(hProc);
    if (!ok) {
        *err = L"symbol lookup failed (" + std::to_wstring(rVa) + L"," + std::to_wstring(rVb) + L"," +
               std::to_wstring(rGetA) + L"," + std::to_wstring(rGetS) + L"," + std::to_wstring(rFh) + L"," +
               std::to_wstring(rDec) + L")";
        return false;
    }
    g_taskbarBase = reinterpret_cast<BYTE*>(mod);
    g_vtTaskBand = g_taskbarBase + rVa;
    g_vtSecondary = g_taskbarBase + rVb;
    g_getHostTaskBand = reinterpret_cast<void* (*)(void*, void**)>(g_taskbarBase + rGetA);
    g_getHostSecondary = reinterpret_cast<void* (*)(void*, void**)>(g_taskbarBase + rGetS);
    g_frameHeight = reinterpret_cast<int (*)(void*)>(g_taskbarBase + rFh);
    g_decref = reinterpret_cast<void (*)(void*)>(g_taskbarBase + rDec);

    // TaskbarHost stores the XAML element's IUnknown at a small offset; probe
    // the same instruction pattern used to locate it in TaskbarHost::FrameHeight.
    g_elementOffset = 0x10;
    const BYTE* b = reinterpret_cast<const BYTE*>(g_frameHeight);
    if (b[0] == 0x48 && b[1] == 0x83 && b[2] == 0xEC && b[4] == 0x48 && b[5] == 0x83 && b[6] == 0xC1 &&
        b[7] <= 0x7F) {
        g_elementOffset = b[7];
    } else {
        LogX(L"unexpected TaskbarHost::FrameHeight prologue; using offset 0x10");
    }
    LogX(L"symbols resolved (vt=%p/%p host=%p/%p fh=%p offset=0x%X)", g_vtTaskBand, g_vtSecondary,
         g_getHostTaskBand, g_getHostSecondary, g_frameHeight, static_cast<unsigned>(g_elementOffset));
    return true;
}

DWORD WINAPI InitThreadProc(LPVOID) {
    for (;;) {
        std::wstring err;
        if (ResolveSymbols(&err)) {
            g_ready.store(true);
            return 0;
        }
        LogX(L"symbol init failed: %ls", err.c_str());
        Sleep(15000);
    }
}

// ----------------------------------------------------------------------------
// Run code on the taskbar UI thread (WH_CALLWNDPROC hook + registered message)
// ----------------------------------------------------------------------------
UINT g_runMsg = 0;

struct RunParam {
    void (*fn)(void*);
    void* param;
};

bool RunOnWindowThread(HWND hWnd, void (*fn)(void*), void* param) {
    if (!g_runMsg) g_runMsg = RegisterWindowMessageW(L"TaskbarSysMon_RunOnTaskbarThread");
    DWORD tid = GetWindowThreadProcessId(hWnd, nullptr);
    if (!tid) return false;
    if (tid == GetCurrentThreadId()) {
        fn(param);
        return true;
    }
    HHOOK hook = SetWindowsHookExW(
        WH_CALLWNDPROC,
        [](int code, WPARAM wParam, LPARAM lParam) -> LRESULT {
            if (code == HC_ACTION) {
                auto* cwp = reinterpret_cast<const CWPSTRUCT*>(lParam);
                if (cwp->message == g_runMsg) {
                    auto* rp = reinterpret_cast<RunParam*>(cwp->lParam);
                    rp->fn(rp->param);
                }
            }
            return CallNextHookEx(nullptr, code, wParam, lParam);
        },
        nullptr, tid);
    if (!hook) {
        LogX(L"SetWindowsHookEx failed gle=%lu", GetLastError());
        return false;
    }
    RunParam rp{fn, param};
    SendMessageW(hWnd, g_runMsg, 0, reinterpret_cast<LPARAM>(&rp));
    UnhookWindowsHookEx(hook);
    return true;
}

// ----------------------------------------------------------------------------
// XAML tree access (taskbar thread only)
// ----------------------------------------------------------------------------
XamlRoot GetTaskbarRoot(HWND hTaskbar) {
    if (!g_vtTaskBand || !g_getHostTaskBand) return nullptr;
    HWND hTaskSw = static_cast<HWND>(GetPropW(hTaskbar, L"TaskbandHWND"));
    if (!hTaskSw) return nullptr;
    void* taskBand = reinterpret_cast<void*>(GetWindowLongPtrW(hTaskSw, 0));
    if (!taskBand) return nullptr;
    void* site = nullptr;
    for (int i = 0; i < 20; ++i) {
        auto* slot = reinterpret_cast<BYTE*>(taskBand) + static_cast<size_t>(i) * sizeof(void*);
        if (*reinterpret_cast<void**>(slot) == g_vtTaskBand) {
            site = slot;
            break;
        }
    }
    if (!site) return nullptr;
    void* host[2] = {nullptr, nullptr};
    g_getHostTaskBand(site, host);
    if (!host[0]) {
        if (host[1]) g_decref(host[1]);
        return nullptr;
    }
    XamlRoot root = nullptr;
    try {
        auto* iunk = *reinterpret_cast<IUnknown**>(reinterpret_cast<BYTE*>(host[0]) + g_elementOffset);
        if (iunk) {
            FrameworkElement fe = nullptr;
            if (SUCCEEDED(iunk->QueryInterface(winrt::guid_of<FrameworkElement>(), winrt::put_abi(fe))) && fe) {
                root = fe.XamlRoot();
            }
        }
    } catch (const winrt::hresult_error& ex) {
        LogX(L"GetTaskbarRoot error 0x%08lX", static_cast<unsigned long>(ex.code()));
    }
    if (host[1]) g_decref(host[1]);
    return root;
}

FrameworkElement FindByName(FrameworkElement el, const wchar_t* name, int depth = 0) {
    if (!el || depth > 32) return nullptr;
    if (el.Name() == name) return el;
    int n = 0;
    try {
        n = Media::VisualTreeHelper::GetChildrenCount(el);
    } catch (...) {
        return nullptr;
    }
    for (int i = 0; i < n; ++i) {
        try {
            auto child = Media::VisualTreeHelper::GetChild(el, i).try_as<FrameworkElement>();
            if (child) {
                auto found = FindByName(child, name, depth + 1);
                if (found) return found;
            }
        } catch (...) {
        }
    }
    return nullptr;
}

FrameworkElement FindByClassName(FrameworkElement el, const wchar_t* className, int depth = 0) {
    if (!el || depth > 16) return nullptr;
    try {
        if (winrt::get_class_name(el) == className) return el;
    } catch (...) {
        return nullptr;
    }
    int n = 0;
    try {
        n = Media::VisualTreeHelper::GetChildrenCount(el);
    } catch (...) {
        return nullptr;
    }
    for (int i = 0; i < n; ++i) {
        try {
            auto child = Media::VisualTreeHelper::GetChild(el, i).try_as<FrameworkElement>();
            if (child) {
                auto found = FindByClassName(child, className, depth + 1);
                if (found) return found;
            }
        } catch (...) {
        }
    }
    return nullptr;
}

bool IsDescendantOf(FrameworkElement node, FrameworkElement ancestor) {
    if (!node || !ancestor) return false;
    DependencyObject cur = node;
    const DependencyObject anc = ancestor;
    auto* ancAbi = winrt::get_abi(anc);
    for (int depth = 0; depth < 128 && cur; ++depth) {
        if (winrt::get_abi(cur) == ancAbi) return true;
        try {
            cur = Media::VisualTreeHelper::GetParent(cur);
        } catch (...) {
            return false;
        }
    }
    return false;
}

// Registry baseline (original app-list margin) so an unclean restart does not
// accumulate margins.
bool ReadRegDouble(HKEY root, const wchar_t* sub, const wchar_t* name, double* out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    wchar_t buf[64] = {};
    DWORD cb = sizeof(buf), type = 0;
    LONG rc = RegQueryValueExW(k, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb);
    RegCloseKey(k);
    if (rc != ERROR_SUCCESS || type != REG_SZ) return false;
    buf[63] = 0;
    *out = wcstod(buf, nullptr);
    return true;
}

bool LoadBaseline(Thickness& t) {
    double l = 0, tp = 0, r = 0, b = 0;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseL, &l)) return false;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseT, &tp)) return false;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseR, &r)) return false;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseB, &b)) return false;
    t = Thickness{static_cast<float>(l), static_cast<float>(tp), static_cast<float>(r), static_cast<float>(b)};
    return true;
}

void WriteRegDouble(HKEY root, const wchar_t* sub, const wchar_t* name, double v) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    wchar_t buf[64];
    swprintf_s(buf, L"%.4f", v);
    RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(buf),
                   static_cast<DWORD>((wcslen(buf) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
}

void SaveBaseline(const Thickness& t) {
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseL, t.Left);
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseT, t.Top);
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseR, t.Right);
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseB, t.Bottom);
}

void DeleteBaseline() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kOurRegKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, kBaseL);
    RegDeleteValueW(k, kBaseT);
    RegDeleteValueW(k, kBaseR);
    RegDeleteValueW(k, kBaseB);
    RegDeleteValueW(k, kTrayBaseL);
    RegDeleteValueW(k, kTrayBaseT);
    RegDeleteValueW(k, kTrayBaseR);
    RegDeleteValueW(k, kTrayBaseB);
    RegCloseKey(k);
}

bool LoadTrayBaseline(Thickness& t) {
    double l = 0, tp = 0, r = 0, b = 0;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseL, &l)) return false;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseT, &tp)) return false;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseR, &r)) return false;
    if (!ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseB, &b)) return false;
    t = Thickness{static_cast<float>(l), static_cast<float>(tp), static_cast<float>(r), static_cast<float>(b)};
    return true;
}

void SaveTrayBaseline(const Thickness& t) {
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseL, t.Left);
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseT, t.Top);
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseR, t.Right);
    WriteRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseB, t.Bottom);
}

struct ApplyCtx {
    HWND hTaskbar = nullptr;
    int physPx = 0;
    bool ok = false;
    bool changed = false;
    std::wstring error;
};

DWORD g_lastFailLog = 0;

void ApplyOnTaskbarThread(void* paramPtr) {
    auto* ctx = static_cast<ApplyCtx*>(paramPtr);
    ctx->ok = false;
    try {
        XamlRoot root = GetTaskbarRoot(ctx->hTaskbar);
        if (!root) {
            ctx->error = L"taskbar XamlRoot unavailable";
            return;
        }
        FrameworkElement content = root.Content().try_as<FrameworkElement>();
        if (!content) {
            ctx->error = L"taskbar XAML content unavailable";
            return;
        }
        FrameworkElement appList = FindByName(content, L"TaskbarFrameRepeater");
        if (!appList) {
            ctx->error = L"TaskbarFrameRepeater not found";
            return;
        }
        // On build 26300 the system tray is also an item of TaskbarFrameRepeater,
        // so the repeater's right margin moves the tray left as well. Compensate
        // with a negative right margin on the tray frame to keep it in place.
        FrameworkElement trayFrame = FindByClassName(content, L"SystemTray.SystemTrayFrame");
        if (ctx->physPx <= 0) {
            Thickness base{};
            if (LoadBaseline(base)) {
                Thickness cur = appList.Margin();
                if (cur.Right != base.Right || cur.Left != base.Left || cur.Top != base.Top || cur.Bottom != base.Bottom) {
                    appList.Margin(base);
                    ctx->changed = true;
                }
                Thickness trayBase{};
                if (trayFrame && LoadTrayBaseline(trayBase)) {
                    Thickness tc = trayFrame.Margin();
                    if (tc.Right != trayBase.Right || tc.Left != trayBase.Left || tc.Top != trayBase.Top || tc.Bottom != trayBase.Bottom) {
                        trayFrame.Margin(trayBase);
                        ctx->changed = true;
                    }
                }
                DeleteBaseline();
                g_appliedPhys.store(0);
                g_marginActive.store(false);
                LogX(L"taskbar app-list margin restored (right=%.2f)", base.Right);
            }
            ctx->ok = true;
            return;
        }
        double scale = root.RasterizationScale();
        if (scale <= 0.1) scale = 1.0;
        Thickness base{};
        if (!LoadBaseline(base)) {
            base = appList.Margin();
            SaveBaseline(base);
            LogX(L"original app-list margin L=%.2f T=%.2f R=%.2f B=%.2f", base.Left, base.Top, base.Right, base.Bottom);
        }
        Thickness target = base;
        target.Right = base.Right + static_cast<float>(static_cast<double>(ctx->physPx) / scale);
        Thickness cur = appList.Margin();
        if (cur.Right != target.Right || cur.Left != target.Left || cur.Top != target.Top || cur.Bottom != target.Bottom) {
            appList.Margin(target);
            ctx->changed = true;
        }
        bool trayCompensated = false;
        if (trayFrame) {
            Thickness trayBase{};
            if (!LoadTrayBaseline(trayBase)) {
                trayBase = trayFrame.Margin();
                SaveTrayBaseline(trayBase);
                LogX(L"original tray margin L=%.2f T=%.2f R=%.2f B=%.2f", trayBase.Left, trayBase.Top, trayBase.Right, trayBase.Bottom);
            }
            // Only builds where the system tray is an item of TaskbarFrameRepeater
            // move the tray along with the app list margin. On older builds the tray
            // is a sibling; applying the negative margin there pushes the tray
            // (including the clock/date) off the right edge of the taskbar.
            trayCompensated = IsDescendantOf(trayFrame, appList);
            Thickness trayTarget = trayBase;
            if (trayCompensated) {
                trayTarget.Right = trayBase.Right - static_cast<float>(static_cast<double>(ctx->physPx) / scale);
            }
            Thickness tc = trayFrame.Margin();
            if (tc.Right != trayTarget.Right || tc.Left != trayTarget.Left || tc.Top != trayTarget.Top || tc.Bottom != trayTarget.Bottom) {
                trayFrame.Margin(trayTarget);
                ctx->changed = true;
                if (!trayCompensated) {
                    LogX(L"tray frame is not inside TaskbarFrameRepeater; tray margin restored to %.2f", trayTarget.Right);
                }
            }
        } else {
            LogX(L"SystemTray.SystemTrayFrame not found");
        }
        g_appliedPhys.store(ctx->physPx);
        g_marginActive.store(true);
        LogX(L"taskbar app-list right margin set to %.2f DIP (%d px, scale=%.2f, trayComp=%d)",
             target.Right, ctx->physPx, scale, trayCompensated ? 1 : 0);
        ctx->ok = true;
    } catch (const winrt::hresult_error& ex) {
        ctx->error = L"hresult_error 0x" + std::to_wstring(static_cast<unsigned long>(ex.code()));
    } catch (...) {
        ctx->error = L"unknown exception";
    }
}

void LogFailThrottled(const std::wstring& msg) {
    DWORD now = GetTickCount();
    if (now - g_lastFailLog > 10000) {
        g_lastFailLog = now;
        LogX(L"XAML margin apply failed: %ls", msg.c_str());
    }
}

} // namespace

void StartInit() {
    if (!g_initStarted.exchange(true)) {
        HANDLE th = CreateThread(nullptr, 0, InitThreadProc, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    }
}

bool IsReady() { return g_ready.load(); }

int AppliedRightMarginPx() { return g_appliedPhys.load(); }

bool IsApplied() { return g_marginActive.load(); }

bool HasStoredBaseline() {
    double v = 0;
    return ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kBaseR, &v) ||
           ReadRegDouble(HKEY_CURRENT_USER, kOurRegKey, kTrayBaseR, &v);
}

bool ApplyRightMarginPx(HWND hTaskbar, int marginPhysPx) {
    if (!g_ready.load() || !hTaskbar) return false;
    if (marginPhysPx < 0) marginPhysPx = 0;
    ApplyCtx ctx;
    ctx.hTaskbar = hTaskbar;
    ctx.physPx = marginPhysPx;
    if (!RunOnWindowThread(hTaskbar, ApplyOnTaskbarThread, &ctx)) {
        LogFailThrottled(L"RunOnWindowThread failed");
        return false;
    }
    if (!ctx.ok) {
        LogFailThrottled(ctx.error);
        return false;
    }
    return true;
}

void ResetRightMargin(HWND hTaskbar) {
    if (!hTaskbar) return;
    if (!g_ready.load() && !HasStoredBaseline()) {
        g_appliedPhys.store(0);
        g_marginActive.store(false);
        return;
    }
    if (!g_ready.load()) return; // symbols not ready yet; retried later via HasStoredBaseline
    ApplyCtx ctx;
    ctx.hTaskbar = hTaskbar;
    ctx.physPx = 0;
    if (RunOnWindowThread(hTaskbar, ApplyOnTaskbarThread, &ctx) && ctx.ok) {
        g_appliedPhys.store(0);
        g_marginActive.store(false);
    } else if (!ctx.error.empty()) {
        LogFailThrottled(ctx.error);
    }
}

} // namespace tsxaml

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdarg>

#include "resource.h"
#include "config.h"
#include "sensors.h"
#include "taskbar.h"
#include "render.h"

namespace {

const wchar_t* kAppName = L"Taskbar SysMon";
const wchar_t* kAppVersion = L"0.1.0";
const UINT WM_TRAY = WM_APP + 1;
const UINT WM_APP_FOREGROUND = WM_APP + 2;
const UINT_PTR TIMER_POLL = 1;
const UINT_PTR TIMER_TOPCHECK = 2;
const UINT_PTR TIMER_TOPBOOST = 3;

class App;
App* g_appForEvents = nullptr;

bool g_logEnabled = false;

void LogFmt(const wchar_t* fmt, ...) {
    if (!g_logEnabled) return;
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    wchar_t dir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, dir);
    std::wstring path = std::wstring(dir) + L"TaskbarSysMon-debug.log";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"a, ccs=UTF-8") == 0 && f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fwprintf(f, L"%02d:%02d:%02d.%03d %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);
        fclose(f);
    }
}

std::wstring WindowDesc(HWND h) {
    wchar_t cls[128] = {};
    GetClassNameW(h, cls, 128);
    RECT r{};
    if (h) GetWindowRect(h, &r);
    wchar_t buf[320];
    swprintf(buf, 320, L"%s[%d,%d-%d,%d] vis=%d", cls, r.left, r.top, r.right, r.bottom, h ? (IsWindowVisible(h) ? 1 : 0) : 0);
    return buf;
}

enum : UINT {
    IDM_LEFT = 100, IDM_RIGHT, IDM_LINES2, IDM_LINES1,
    IDM_TEMP = 110, IDM_LOAD, IDM_CLOCK, IDM_POWER, IDM_FAN,
    IDM_STARTUP = 120, IDM_INFO, IDM_EXIT,
    IDM_GPU_BASE = 200
};

void EnableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
    auto fn = user32 ? reinterpret_cast<SetDpiCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
    if (fn) {
        fn(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4))); // PER_MONITOR_AWARE_V2
    } else {
        SetProcessDPIAware();
    }
}

bool IsStartupEnabled() {
    wchar_t buf[1024] = {};
    DWORD sz = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                        L"TaskbarSysMon", RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS;
}

void SetStartupEnabled(bool on) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS)
        return;
    if (on) {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring val = L"\"" + std::wstring(path) + L"\"";
        RegSetValueExW(k, L"TaskbarSysMon", 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, L"TaskbarSysMon");
    }
    RegCloseKey(k);
}

class App {
public:
    explicit App(HINSTANCE hInst) : hInst_(hInst) { g_appForEvents = this; }
    ~App() {
        if (winEventHook_) UnhookWinEvent(winEventHook_);
        if (g_appForEvents == this) g_appForEvents = nullptr;
        if (gdiToken_) Gdiplus::GdiplusShutdown(gdiToken_);
    }

    bool Init();
    int Run();

private:
    HINSTANCE hInst_;
    ULONG_PTR gdiToken_ = 0;
    Config config_;
    SensorEngine engine_;
    CapsuleRenderer renderer_;

    HWND host_ = nullptr;
    HWND overlay_ = nullptr;
    bool overlayShown_ = false;
    bool menuOpen_ = false;
    HWINEVENTHOOK winEventHook_ = nullptr;
    ULONGLONG boostUntil_ = 0;
    UINT taskbarCreatedMsg_ = 0;
    std::wstring lastTip_;

    TaskbarAnchor lastAnchor_{};

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD thread, DWORD time);
    LRESULT HostMsg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT OverlayMsg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void AddTrayIcon();
    void RemoveTrayIcon();
    void UpdateTooltip();
    void Tick();
    void EnsureOnTop();
    void ShowMenu();
    void ShowInfo();
    void HandleMenu(UINT cmd);
    void HideOverlay();
};

bool App::Init() {
    {
        wchar_t flag[8] = {};
        g_logEnabled = GetEnvironmentVariableW(L"SYSMON_LOG", flag, 8) > 0 && flag[0] == L'1';
    }
    LogFmt(L"Init start");
    Gdiplus::GdiplusStartupInput gi{};
    if (Gdiplus::GdiplusStartup(&gdiToken_, &gi, nullptr) != Gdiplus::Ok) return false;

    config_.Load();
    engine_.Init();
    engine_.SelectGpu(config_.gpuKey, config_.gpuIndex);
    if (engine_.SelectedGpuIndex() >= 0 && engine_.SelectedGpuIndex() < static_cast<int>(engine_.Gpus().size())) {
        config_.gpuKey = engine_.Gpus()[engine_.SelectedGpuIndex()].key;
        config_.gpuIndex = engine_.SelectedGpuIndex();
    }
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostProc;
    wc.hInstance = hInst_;
    wc.lpszClassName = L"TaskbarSysMonHost";
    wc.hIcon = LoadIconW(hInst_, MAKEINTRESOURCEW(IDI_APP));
    if (!RegisterClassExW(&wc)) return false;

    WNDCLASSEXW oc{};
    oc.cbSize = sizeof(oc);
    oc.lpfnWndProc = OverlayProc;
    oc.hInstance = hInst_;
    oc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    oc.lpszClassName = L"TaskbarSysMonOverlay";
    if (!RegisterClassExW(&oc)) return false;

    host_ = CreateWindowExW(0, L"TaskbarSysMonHost", L"TaskbarSysMonHost", WS_OVERLAPPED,
                            0, 0, 0, 0, nullptr, nullptr, hInst_, this);
    if (!host_) return false;

    overlay_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                               L"TaskbarSysMonOverlay", L"TaskbarSysMonOverlay", WS_POPUP,
                               0, 0, 1, 1, nullptr, nullptr, hInst_, this);
    if (!overlay_) return false;

    AddTrayIcon();
    UpdateTooltip();
    SetTimer(host_, TIMER_POLL, 1000, nullptr);
    SetTimer(host_, TIMER_TOPCHECK, 200, nullptr);
    winEventHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                    WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    Tick();
    return true;
}

void CALLBACK App::WinEventProc(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD) {
    // A foreground change (Start menu, app switch...) can make Windows raise the taskbar
    // above our layered window. Re-assert z-order immediately and poll fast briefly.
    if (g_appForEvents && event == EVENT_SYSTEM_FOREGROUND && g_appForEvents->host_) {
        PostMessageW(g_appForEvents->host_, WM_APP_FOREGROUND, 0, 0);
    }
}

int App::Run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void App::AddTrayIcon() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = host_;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = LoadIconW(hInst_, MAKEINTRESOURCEW(IDI_APP));
    wcscpy_s(nid.szTip, L"Taskbar SysMon");
    Shell_NotifyIconW(NIM_ADD, &nid);
    lastTip_.clear();
}

void App::RemoveTrayIcon() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = host_;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

void App::HideOverlay() {
    if (overlay_ && overlayShown_) {
        LogFmt(L"HideOverlay");
        ShowWindow(overlay_, SW_HIDE);
        overlayShown_ = false;
    }
}

void App::UpdateTooltip() {
    if (!host_) return;
    const DeviceMetrics& c = engine_.Cpu();
    const DeviceMetrics& g = engine_.Gpu();
    auto f0 = [](bool has, double v, const wchar_t* unit, const wchar_t* miss) -> std::wstring {
        if (!has) return miss;
        wchar_t b[48];
        swprintf(b, 48, L"%.0f%s", v, unit);
        return b;
    };
    auto fclk = [](bool has, double v) -> std::wstring {
        if (!has) return L"—";
        wchar_t b[48];
        swprintf(b, 48, L"%.2fGHz", v);
        return b;
    };
    std::wstring tip = L"Taskbar SysMon\nCPU ";
    tip += f0(c.hasTemp, c.temp, L"°C", L"—");
    tip += L" " + f0(c.hasLoad, c.load, L"%", L"—");
    tip += L" " + fclk(c.hasClock, c.clockGHz);
    tip += L" " + f0(c.hasPower, c.power, L"W", L"—");
    tip += L"\nGPU ";
    if (!g.present) {
        tip += L"—";
    } else {
        tip += f0(g.hasTemp, g.temp, L"°C", L"—");
        tip += L" " + f0(g.hasLoad, g.load, L"%", L"—");
        tip += L" " + fclk(g.hasClock, g.clockGHz);
        tip += L" " + f0(g.hasPower, g.power, L"W", L"—");
        tip += L" Fan " + f0(g.hasFan, g.fan, L"%", L"—");
    }
    if (tip.size() >= 128) tip.resize(127);
    if (tip == lastTip_) return;
    lastTip_ = tip;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = host_;
    nid.uID = 1;
    nid.uFlags = NIF_TIP;
    wcscpy_s(nid.szTip, tip.c_str());
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void App::Tick() {
    if (!host_ || !overlay_) return;
    engine_.Poll();
    UpdateTooltip();

    TaskbarAnchor anchor = QueryTaskbar(config_.placement == 0);
    lastAnchor_ = anchor;
    bool fullscreen = false;
    if (anchor.valid) {
        fullscreen = IsFullscreenAppOnTaskbarMonitor(anchor);
        if (fullscreen) {
            HWND fg = GetForegroundWindow();
            LogFmt(L"Tick fullscreen-block fg=%s", WindowDesc(fg).c_str());
        }
    }
    if (!anchor.valid || fullscreen) {
        HideOverlay();
        return;
    }

    RenderData rd;
    rd.cfg = config_;
    rd.cpu = engine_.Cpu();
    rd.gpu = engine_.Gpu();
    rd.gpuCount = static_cast<int>(engine_.Gpus().size());
    rd.gpuSelected = std::max(0, engine_.SelectedGpuIndex());
    rd.scale = anchor.dpiScale;

    int pw = 0, ph = 0;
    renderer_.Measure(rd, &pw, &ph);
    int x = 0, y = 0;
    bool placed = false;
    const double kMinLeftFit = 0.50;
    const int gapPx = std::max(4, static_cast<int>(std::lround(8.0 * anchor.dpiScale)));
    const int edgePx = std::max(4, static_cast<int>(std::lround(6.0 * anchor.dpiScale)));

    if (config_.placement == 0) {
        // Left placement = between the Windows widgets/weather area and the Start button.
        int leftX = 0, rightLim = 0;
        if (GetLeftSlot(anchor, &leftX, &rightLim)) {
            const int avail = rightLim - leftX;
            bool tooNarrow = false;
            if (pw > avail) {
                double fit = static_cast<double>(avail) / static_cast<double>(pw);
                if (fit >= kMinLeftFit) {
                    rd.scale = anchor.dpiScale * fit;
                    renderer_.Measure(rd, &pw, &ph);
                    if (pw > avail) {
                        rd.scale *= (static_cast<double>(avail) / static_cast<double>(pw)) * 0.995;
                        renderer_.Measure(rd, &pw, &ph);
                    }
                } else {
                    tooNarrow = true;
                }
            }
            if (!tooNarrow) {
                x = leftX;
                y = anchor.taskbar.top + (anchor.taskbar.bottom - anchor.taskbar.top - ph) / 2;
                if (y < anchor.taskbar.top) y = anchor.taskbar.top;
                placed = true;
            }
        }
        // No room left of Start (or too narrow) -> fall through to the right slot.
    }
    if (!placed) {
        // Right placement = between the app icon group and the system tray.
        // If the gap is tighter than the capsule, shrink uniformly so running app icons
        // and the tray are never covered.
        int leftLim = anchor.taskbar.left + edgePx;
        if (anchor.hasApps) leftLim = std::max(leftLim, static_cast<int>(anchor.apps.right) + gapPx);
        int rightLim = anchor.hasTray ? static_cast<int>(anchor.tray.left) - gapPx
                                      : static_cast<int>(anchor.taskbar.right) - edgePx;
        const int avail = rightLim - leftLim;
        if (avail > 0 && pw > avail) {
            double fit = static_cast<double>(avail) / static_cast<double>(pw);
            rd.scale = anchor.dpiScale * fit;
            renderer_.Measure(rd, &pw, &ph);
            if (pw > avail) {
                rd.scale *= (static_cast<double>(avail) / static_cast<double>(pw)) * 0.995;
                renderer_.Measure(rd, &pw, &ph);
            }
        }
        x = rightLim - pw;
        if (x < leftLim) x = leftLim;
        y = anchor.taskbar.top + (anchor.taskbar.bottom - anchor.taskbar.top - ph) / 2;
        if (y < anchor.taskbar.top) y = anchor.taskbar.top;
        placed = true;
    }
    bool ok = renderer_.Present(overlay_, rd, x, y);
    LogFmt(L"Tick present ok=%d x=%d y=%d size=%dx%d scale=%.3f shown=%d", ok ? 1 : 0, x, y, pw, ph, rd.scale, overlayShown_ ? 1 : 0);
    if (ok && !overlayShown_) {
        ShowWindow(overlay_, SW_SHOWNOACTIVATE);
        overlayShown_ = true;
        LogFmt(L"ShowWindow overlay");
    }
    if (ok) EnsureOnTop();
}

// The Windows taskbar (Shell_TrayWnd) is itself topmost and can re-raise above our
// layered window after shell interactions. Re-assert our z-order only when needed.
void App::EnsureOnTop() {
    if (!overlay_ || !overlayShown_ || menuOpen_) return;
    HWND hTb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!hTb) return;
    bool tbAbove = false;
    HWND h = GetWindow(overlay_, GW_HWNDPREV);
    int guard = 0;
    while (h && guard++ < 64) {
        if (h == hTb) { tbAbove = true; break; }
        h = GetWindow(h, GW_HWNDPREV);
    }
    if (tbAbove) {
        LogFmt(L"EnsureOnTop raise overlay");
        SetWindowPos(overlay_, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
}

void App::ShowInfo() {
    std::wstring text = L"Taskbar SysMon v";
    text += kAppVersion;
    text += L"\r\n\r\n";
    text += engine_.SensorStatus();
    text += L"\r\nSelected GPU: ";
    const int idx = engine_.SelectedGpuIndex();
    if (idx >= 0 && idx < static_cast<int>(engine_.Gpus().size())) {
        text += engine_.Gpus()[idx].name;
    } else {
        text += L"(none)";
    }
    text += L"\r\nCore Temp shared memory: ";
    text += engine_.CoreTempConnected() ? L"connected" : L"not connected";
    text += L"\r\n\r\nNote: CPU fan and standalone CPU temperature/power (without Core Temp) require a signed sensor driver, planned for a later build.";
    MessageBoxW(host_, text.c_str(), L"Taskbar SysMon 정보", MB_OK | MB_ICONINFORMATION);
}

void App::ShowMenu() {
    if (!host_) return;
    // Refresh GPU list when the menu is opened (low overhead)
    engine_.RefreshGpuList();
    engine_.SelectGpu(config_.gpuKey, config_.gpuIndex);
    if (engine_.SelectedGpuIndex() >= 0 && engine_.SelectedGpuIndex() < static_cast<int>(engine_.Gpus().size())) {
        config_.gpuKey = engine_.Gpus()[engine_.SelectedGpuIndex()].key;
        config_.gpuIndex = engine_.SelectedGpuIndex();
    }

    HMENU root = CreatePopupMenu();
    HMENU pos = CreatePopupMenu();
    AppendMenuW(pos, MF_STRING | (config_.placement == 0 ? MF_CHECKED : 0), IDM_LEFT, L"왼쪽 (앱 아이콘 뒤)");
    AppendMenuW(pos, MF_STRING | (config_.placement == 1 ? MF_CHECKED : 0), IDM_RIGHT, L"오른쪽 (트레이 왼쪽)");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(pos), L"위치");

    HMENU lines = CreatePopupMenu();
    AppendMenuW(lines, MF_STRING | (config_.lines == 2 ? MF_CHECKED : 0), IDM_LINES2, L"2줄");
    AppendMenuW(lines, MF_STRING | (config_.lines == 1 ? MF_CHECKED : 0), IDM_LINES1, L"1줄");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(lines), L"표시 줄");

    HMENU items = CreatePopupMenu();
    AppendMenuW(items, MF_STRING | (config_.showTemp ? MF_CHECKED : 0), IDM_TEMP, L"온도");
    AppendMenuW(items, MF_STRING | (config_.showLoad ? MF_CHECKED : 0), IDM_LOAD, L"사용률");
    AppendMenuW(items, MF_STRING | (config_.showClock ? MF_CHECKED : 0), IDM_CLOCK, L"클럭");
    AppendMenuW(items, MF_STRING | (config_.showPower ? MF_CHECKED : 0), IDM_POWER, L"전력");
    AppendMenuW(items, MF_STRING | (config_.showFan ? MF_CHECKED : 0), IDM_FAN, L"팬");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(items), L"표시 항목");

    HMENU gpu = CreatePopupMenu();
    const auto& gpus = engine_.Gpus();
    if (gpus.empty()) {
        AppendMenuW(gpu, MF_STRING | MF_GRAYED, 0, L"감지된 GPU 없음");
    } else {
        for (int i = 0; i < static_cast<int>(gpus.size()); ++i) {
            std::wstring label = gpus[i].name;
            if (!gpus[i].vendor.empty()) label += L"  [" + gpus[i].vendor + L"]";
            if (gpus.size() > 1) label += (i == engine_.SelectedGpuIndex()) ? L"  ●" : L"";
            AppendMenuW(gpu, MF_STRING | (i == engine_.SelectedGpuIndex() ? MF_CHECKED : 0),
                        IDM_GPU_BASE + i, label.c_str());
        }
    }
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(gpu), L"GPU 선택");

    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(root, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : 0), IDM_STARTUP, L"시작 프로그램에 등록");
    AppendMenuW(root, MF_STRING, IDM_INFO, L"정보…");
    AppendMenuW(root, MF_STRING, IDM_EXIT, L"종료");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(host_);
    menuOpen_ = true;
    LogFmt(L"Menu open");
    UINT cmd = static_cast<UINT>(TrackPopupMenu(root, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                                pt.x, pt.y, 0, host_, nullptr));
    menuOpen_ = false;
    LogFmt(L"Menu close cmd=%u", cmd);
    PostMessageW(host_, WM_NULL, 0, 0);
    DestroyMenu(root);
    EnsureOnTop();
    if (cmd) HandleMenu(cmd);
}

void App::HandleMenu(UINT cmd) {
    bool changed = false;
    bool repaint = true;
    if (cmd == IDM_LEFT) { config_.placement = 0; changed = true; }
    else if (cmd == IDM_RIGHT) { config_.placement = 1; changed = true; }
    else if (cmd == IDM_LINES2) { config_.lines = 2; changed = true; }
    else if (cmd == IDM_LINES1) { config_.lines = 1; changed = true; }
    else if (cmd == IDM_TEMP || cmd == IDM_LOAD || cmd == IDM_CLOCK || cmd == IDM_POWER || cmd == IDM_FAN) {
        bool* flag = nullptr;
        if (cmd == IDM_TEMP) flag = &config_.showTemp;
        else if (cmd == IDM_LOAD) flag = &config_.showLoad;
        else if (cmd == IDM_CLOCK) flag = &config_.showClock;
        else if (cmd == IDM_POWER) flag = &config_.showPower;
        else if (cmd == IDM_FAN) flag = &config_.showFan;
        if (flag) {
            if (*flag && config_.MetricCount() <= 1) {
                // Keep at least one metric enabled
                MessageBeep(MB_OK);
            } else {
                *flag = !*flag;
                changed = true;
            }
        }
    } else if (cmd >= IDM_GPU_BASE && cmd < IDM_GPU_BASE + 64) {
        int idx = static_cast<int>(cmd - IDM_GPU_BASE);
        if (idx >= 0 && idx < static_cast<int>(engine_.Gpus().size())) {
            config_.gpuKey = engine_.Gpus()[idx].key;
            config_.gpuIndex = idx;
            engine_.SelectGpu(config_.gpuKey, config_.gpuIndex);
            changed = true;
        }
    } else if (cmd == IDM_STARTUP) {
        SetStartupEnabled(!IsStartupEnabled());
        repaint = false;
    } else if (cmd == IDM_INFO) {
        ShowInfo();
        repaint = false;
    } else if (cmd == IDM_EXIT) {
        DestroyWindow(host_);
        return;
    }
    if (changed) config_.Save();
    if (repaint) Tick();
}

LRESULT CALLBACK App::HostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* app = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        app = static_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    } else {
        app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!app) return DefWindowProcW(hwnd, msg, wp, lp);
    return app->HostMsg(hwnd, msg, wp, lp);
}

LRESULT App::HostMsg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_ != 0) {
        AddTrayIcon();
        UpdateTooltip();
        Tick();
        return 0;
    }
    switch (msg) {
        case WM_TIMER:
            if (wp == TIMER_POLL) {
                Tick();
            } else if (wp == TIMER_TOPCHECK) {
                EnsureOnTop();
            } else if (wp == TIMER_TOPBOOST) {
                EnsureOnTop();
                if (GetTickCount64() >= boostUntil_) KillTimer(hwnd, TIMER_TOPBOOST);
            }
            return 0;
        case WM_APP_FOREGROUND:
            boostUntil_ = GetTickCount64() + 1200;
            EnsureOnTop();
            SetTimer(host_, TIMER_TOPBOOST, 16, nullptr);
            return 0;
        case WM_TRAY: {
            UINT ev = static_cast<UINT>(lp);
            if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU || ev == WM_LBUTTONUP) {
                ShowMenu();
            } else if (ev == WM_LBUTTONDBLCLK) {
                ShowInfo();
            }
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            Tick();
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, TIMER_POLL);
            KillTimer(hwnd, TIMER_TOPCHECK);
            KillTimer(hwnd, TIMER_TOPBOOST);
            RemoveTrayIcon();
            if (overlay_) DestroyWindow(overlay_);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK App::OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* app = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        app = static_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    } else {
        app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!app) return DefWindowProcW(hwnd, msg, wp, lp);
    return app->OverlayMsg(hwnd, msg, wp, lp);
}

LRESULT App::OverlayMsg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_RBUTTONUP:
            ShowMenu();
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            // The capsule is fixed in place: ignore left clicks (no drag, no menu).
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

int APIENTRY wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    EnableDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\TaskbarSysMonSingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        CoUninitialize();
        return 0;
    }

    int rc = 0;
    {
        App app(hInst);
        if (!app.Init()) {
            if (mutex) CloseHandle(mutex);
            CoUninitialize();
            return 1;
        }
        rc = app.Run();
    }
    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    return rc;
}

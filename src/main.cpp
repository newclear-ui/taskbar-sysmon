#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "resource.h"
#include "config.h"
#include "sensors.h"
#include "taskbar.h"
#include "render.h"

namespace {

const wchar_t* kAppName = L"Taskbar SysMon";
const wchar_t* kAppVersion = L"0.1.0";
const UINT WM_TRAY = WM_APP + 1;
const UINT_PTR TIMER_POLL = 1;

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
    explicit App(HINSTANCE hInst) : hInst_(hInst) {}
    ~App() { if (gdiToken_) Gdiplus::GdiplusShutdown(gdiToken_); }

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
    UINT taskbarCreatedMsg_ = 0;
    std::wstring lastTip_;

    bool dragging_ = false;
    bool dragMoved_ = false;
    POINT dragStart_{};
    POINT dragOffset_{};
    TaskbarAnchor lastAnchor_{};

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HostMsg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT OverlayMsg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void AddTrayIcon();
    void RemoveTrayIcon();
    void UpdateTooltip();
    void Tick();
    void ShowMenu();
    void ShowInfo();
    void HandleMenu(UINT cmd);
    void HideOverlay();
};

bool App::Init() {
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
    Tick();
    return true;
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
    if (!anchor.valid || IsFullscreenAppOnTaskbarMonitor(anchor)) {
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
    if (config_.placement == 0) {
        // Left placement = between the Windows widgets/weather area and the Start button.
        int leftX = 0, rightLim = 0;
        if (GetLeftSlot(anchor, &leftX, &rightLim)) {
            const int avail = rightLim - leftX;
            bool tooNarrow = false;
            if (pw > avail) {
                double fit = static_cast<double>(avail) / static_cast<double>(pw);
                if (fit >= 0.70) {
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
            } else {
                // Even scaled down it cannot fit between widgets and Start: fall back to right side.
                ComputeWidgetPosition(anchor, pw, ph, 1, &x, &y);
                placed = true;
            }
        }
        // If there is no slot left of Start (e.g. left-aligned taskbar), use after-apps fallback.
    }
    if (!placed) {
        ComputeWidgetPosition(anchor, pw, ph, config_.placement, &x, &y);
    }
    bool ok = renderer_.Present(overlay_, rd, x, y);
    if (ok && !overlayShown_) {
        ShowWindow(overlay_, SW_SHOWNOACTIVATE);
        overlayShown_ = true;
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
    UINT cmd = static_cast<UINT>(TrackPopupMenu(root, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                                pt.x, pt.y, 0, host_, nullptr));
    PostMessageW(host_, WM_NULL, 0, 0);
    DestroyMenu(root);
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
            if (wp == TIMER_POLL) Tick();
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
        case WM_LBUTTONDOWN: {
            dragging_ = true;
            dragMoved_ = false;
            GetCursorPos(&dragStart_);
            RECT wr{};
            GetWindowRect(hwnd, &wr);
            dragOffset_.x = dragStart_.x - wr.left;
            dragOffset_.y = dragStart_.y - wr.top;
            SetCapture(hwnd);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (dragging_ && (wp & MK_LBUTTON) && lastAnchor_.valid) {
                POINT cur{};
                GetCursorPos(&cur);
                if (std::abs(cur.x - dragStart_.x) > 4) dragMoved_ = true;
                if (dragMoved_) {
                    RECT wr{};
                    GetWindowRect(hwnd, &wr);
                    int w = wr.right - wr.left;
                    int minX = lastAnchor_.taskbar.left + 4;
                    int maxX = lastAnchor_.taskbar.right - w - 4;
                    if (maxX < minX) maxX = minX;
                    int nx = std::clamp(static_cast<int>(cur.x - dragOffset_.x), minX, maxX);
                    int ny = lastAnchor_.taskbar.top + (lastAnchor_.taskbar.bottom - lastAnchor_.taskbar.top - (wr.bottom - wr.top)) / 2;
                    SetWindowPos(hwnd, HWND_TOPMOST, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (dragging_) {
                dragging_ = false;
                ReleaseCapture();
                if (dragMoved_ && lastAnchor_.valid) {
                    POINT cur{};
                    GetCursorPos(&cur);
                    int mid = lastAnchor_.taskbar.left + (lastAnchor_.taskbar.right - lastAnchor_.taskbar.left) / 2;
                    int newPlacement = (cur.x < mid) ? 0 : 1;
                    if (newPlacement != config_.placement) {
                        config_.placement = newPlacement;
                        config_.Save();
                    }
                    Tick();
                } else {
                    ShowMenu();
                }
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            dragging_ = false;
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

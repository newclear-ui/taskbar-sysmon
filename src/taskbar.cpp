#include "taskbar.h"
#include <algorithm>
#include <cmath>

namespace {

using GetDpiForWindowFn = UINT(WINAPI*)(HWND);

double QueryDpiScale(HWND hwnd) {
    static GetDpiForWindowFn fn = []() -> GetDpiForWindowFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow")) : nullptr;
    }();
    if (fn && hwnd) {
        UINT dpi = fn(hwnd);
        if (dpi >= 72 && dpi <= 480) return static_cast<double>(dpi) / 96.0;
    }
    return 1.0;
}

bool GetClassNameStr(HWND hwnd, wchar_t* buf, int cap) {
    buf[0] = 0;
    if (!hwnd) return false;
    return GetClassNameW(hwnd, buf, cap) > 0;
}

} // namespace

TaskbarAnchor QueryTaskbar() {
    TaskbarAnchor a;
    HWND hTb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!hTb || !IsWindowVisible(hTb)) return a;
    RECT tb{};
    if (!GetWindowRect(hTb, &tb)) return a;
    int tbW = tb.right - tb.left, tbH = tb.bottom - tb.top;
    if (tbW < 100 || tbH < 12) return a;

    // Auto-hide: taskbar sits off-screen (above top / below bottom / beside monitor)
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR hMon = MonitorFromWindow(hTb, MONITOR_DEFAULTTOPRIMARY);
    if (!hMon || !GetMonitorInfoW(hMon, &mi)) return a;
    RECT vis{};
    if (!IntersectRect(&vis, &tb, &mi.rcMonitor)) return a;
    if ((vis.right - vis.left) < 100 || (vis.bottom - vis.top) < 12) return a;

    a.valid = true;
    a.taskbar = vis; // clipped to monitor, in case taskbar is partially hidden
    // use actual taskbar rect when fully visible
    if (tb.top >= mi.rcMonitor.top && tb.bottom <= mi.rcMonitor.bottom) a.taskbar = tb;
    a.dpiScale = QueryDpiScale(hTb);

    HWND hStart = FindWindowExW(hTb, nullptr, L"Start", nullptr);
    if (hStart) {
        RECT r{};
        if (GetWindowRect(hStart, &r) && r.right > r.left && r.left >= tb.left && r.right <= tb.right) {
            a.start = r;
            a.hasStart = true;
        }
    }
    HWND hRebar = FindWindowExW(hTb, nullptr, L"ReBarWindow32", nullptr);
    if (hRebar && IsWindowVisible(hRebar)) {
        RECT r{};
        if (GetWindowRect(hRebar, &r) && r.right > r.left) {
            a.apps = r;
            a.hasApps = true;
        }
    }
    HWND hTray = FindWindowExW(hTb, nullptr, L"TrayNotifyWnd", nullptr);
    if (hTray && IsWindowVisible(hTray)) {
        RECT r{};
        if (GetWindowRect(hTray, &r) && r.right > r.left) {
            a.tray = r;
            a.hasTray = true;
        }
    }
    return a;
}

bool IsFullscreenAppOnTaskbarMonitor(const TaskbarAnchor& anchor) {
    if (!anchor.valid) return false;
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg)) return false;
    wchar_t cls[128] = {};
    if (!GetClassNameStr(fg, cls, 128)) return false;
    // shell / desktop / our own windows are not fullscreen apps
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") ||
        !wcscmp(cls, L"Shell_SecondaryTrayWnd") || !wcscmp(cls, L"MultitaskingViewFrame") ||
        !wcscmp(cls, L"TaskbarSysMonHost") || !wcscmp(cls, L"TaskbarSysMonOverlay")) {
        return false;
    }
    RECT fr{};
    if (!GetWindowRect(fg, &fr)) return false;
    HMONITOR hMon = MonitorFromPoint(POINT{anchor.taskbar.left + 10, anchor.taskbar.top + 10}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!hMon || !GetMonitorInfoW(hMon, &mi)) return false;
    const RECT& mr = mi.rcMonitor;
    const int tol = 2;
    bool covers = fr.left <= mr.left + tol && fr.top <= mr.top + tol &&
                  fr.right >= mr.right - tol && fr.bottom >= mr.bottom - tol;
    return covers;
}

void ComputeWidgetPosition(const TaskbarAnchor& a, int w, int h, int placement, int* outX, int* outY) {
    int x = a.taskbar.left + 8;
    int y = a.taskbar.top + (a.taskbar.bottom - a.taskbar.top - h) / 2;
    if (y < a.taskbar.top) y = a.taskbar.top;
    const int gap = std::max(4, static_cast<int>(std::lround(8.0 * a.dpiScale)));
    const int edge = std::max(4, static_cast<int>(std::lround(6.0 * a.dpiScale)));

    if (placement == 1) {
        // Right: immediately left of the system tray (clock)
        if (a.hasTray) {
            x = a.tray.left - w - gap;
        } else {
            x = a.taskbar.right - w - gap;
        }
        if (a.hasTray && x < a.taskbar.left + edge) x = a.taskbar.left + edge;
    } else {
        // Left placement = left of the Start button.
        // If there is no room on the left (e.g. left-aligned taskbar), fall back to
        // immediately after the app icon group so the widget stays on the left side.
        int startLeft = -1;
        if (a.hasStart) startLeft = a.start.left;
        else if (a.hasApps) startLeft = a.apps.left;
        if (startLeft >= 0) {
            int leftOfStart = startLeft - gap - w;
            if (leftOfStart >= a.taskbar.left + edge) {
                x = leftOfStart;
            } else if (a.hasApps) {
                x = a.apps.right + gap;
            } else {
                x = a.taskbar.left + edge;
            }
        } else {
            x = a.taskbar.left + edge;
        }
    }
    if (a.hasTray && placement == 0 && x + w > a.tray.left - gap) x = a.tray.left - gap - w;
    if (x + w > a.taskbar.right - edge) x = a.taskbar.right - edge - w;
    if (x < a.taskbar.left + edge) x = a.taskbar.left + edge;
    *outX = x;
    *outY = y;
}

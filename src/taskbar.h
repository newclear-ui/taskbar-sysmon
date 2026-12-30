#pragma once
#include <windows.h>

struct TaskbarAnchor {
    bool valid = false;
    RECT taskbar{};
    RECT apps{};
    RECT tray{};
    RECT start{};
    bool hasApps = false;
    bool hasTray = false;
    bool hasStart = false;
    double dpiScale = 1.0;
};

// Finds the primary taskbar and its anchors (app group / tray) in physical pixels.
TaskbarAnchor QueryTaskbar();

// True if a fullscreen foreground app covers the monitor that hosts the taskbar.
bool IsFullscreenAppOnTaskbarMonitor(const TaskbarAnchor& anchor);

// Computes widget top-left position in physical pixels.
// placement: 0 = left (after app icon group), 1 = right (left of system tray).
void ComputeWidgetPosition(const TaskbarAnchor& anchor, int widthPx, int heightPx, int placement, int* outX, int* outY);

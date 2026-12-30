#pragma once
#include <windows.h>

struct TaskbarAnchor {
    bool valid = false;
    RECT taskbar{};
    RECT apps{};
    RECT tray{};
    RECT start{};
    RECT widgets{};
    bool hasApps = false;
    bool hasTray = false;
    bool hasStart = false;
    bool hasWidgets = false;
    double dpiScale = 1.0;
};

// Finds the primary taskbar and its anchors (app group / tray / Start / widgets) in physical pixels.
// includeWidgets queries the WidgetsButton (weather/widgets area) via UI Automation (cached briefly).
TaskbarAnchor QueryTaskbar(bool includeWidgets = true);

// Left slot = between the Windows widgets/weather area and the Start button.
// Returns false when there is no usable room left of Start.
bool GetLeftSlot(const TaskbarAnchor& anchor, int* leftX, int* rightLimit);

// True if a fullscreen foreground app covers the monitor that hosts the taskbar.
bool IsFullscreenAppOnTaskbarMonitor(const TaskbarAnchor& anchor);

// Computes widget top-left position in physical pixels.
// placement: 0 = left (after app icon group), 1 = right (left of system tray).
void ComputeWidgetPosition(const TaskbarAnchor& anchor, int widthPx, int heightPx, int placement, int* outX, int* outY);

#pragma once
#include <windows.h>

namespace tsxaml {

// Starts background preparation (PDB download + taskbar.dll symbol resolution).
void StartInit();
bool IsReady();

// Applies/updates the right margin (physical pixels) on the taskbar app list
// repeater so the centered Start + app list group shifts left to make room on
// the right. marginPhysPx == 0 restores the original margin.
bool ApplyRightMarginPx(HWND hTaskbar, int marginPhysPx);
void ResetRightMargin(HWND hTaskbar);

int AppliedRightMarginPx();
bool IsApplied();
bool HasStoredBaseline();

} // namespace tsxaml

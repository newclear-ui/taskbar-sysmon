#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "config.h"
#include "sensors.h"

enum class Level { Neutral, Good, Warn, High, Critical };

struct RenderData {
    Config cfg;
    DeviceMetrics cpu;
    DeviceMetrics gpu;
    int gpuCount = 0;
    int gpuSelected = 0;
    double scale = 1.0;
};

class CapsuleRenderer {
public:
    CapsuleRenderer();
    ~CapsuleRenderer();

    // Computes physical pixel size of the capsule for the given data.
    void Measure(const RenderData& d, int* pw, int* ph);
    // Draws if content/size changed and positions the layered window at (x, y).
    bool Present(HWND hwnd, const RenderData& d, int x, int y);
    void Invalidate();
    void Destroy();

private:
    struct Impl;
    Impl* impl_;
};

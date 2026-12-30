#pragma once
#include <string>

struct Config {
    int placement = 1;      // 0 = left, 1 = right
    int lines = 2;          // 1 or 2
    bool showTemp = true;
    bool showLoad = true;
    bool showClock = true;
    bool showPower = true;
    bool showFan = true;
    int gpuIndex = 0;
    std::wstring gpuKey;

    int MetricCount() const {
        return (showTemp ? 1 : 0) + (showLoad ? 1 : 0) + (showClock ? 1 : 0) +
               (showPower ? 1 : 0) + (showFan ? 1 : 0);
    }
    bool AnyMetric() const { return MetricCount() > 0; }

    void Load();
    void Save() const;

    static std::wstring SettingsPath();
};

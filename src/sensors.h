#pragma once
#include <string>
#include <vector>

struct DeviceMetrics {
    bool present = false;
    std::wstring name;
    bool hasTemp = false;
    double temp = 0.0;
    double tempLimit = 85.0;
    bool tempLimitKnown = false;
    bool hasLoad = false;
    double load = 0.0;
    bool hasClock = false;
    double clockGHz = 0.0;
    bool hasPower = false;
    double power = 0.0;
    double powerLimit = 0.0;
    bool powerLimitKnown = false;
    bool hasFan = false;
    double fan = 0.0;
    bool fanIsPercent = false;
};

struct GpuSummary {
    std::wstring name;
    std::wstring key;
    std::wstring vendor;
};

class SensorEngine {
public:
    SensorEngine();
    ~SensorEngine();

    void Init();
    void Poll();

    const DeviceMetrics& Cpu() const;
    const DeviceMetrics& Gpu() const;
    const std::vector<GpuSummary>& Gpus() const;

    void SelectGpu(const std::wstring& key, int fallbackIndex);
    int SelectedGpuIndex() const;
    void RefreshGpuList();
    bool CoreTempConnected() const;
    bool NvmlLoaded() const;
    std::wstring SensorStatus() const;

private:
    struct Impl;
    Impl* impl_;
};

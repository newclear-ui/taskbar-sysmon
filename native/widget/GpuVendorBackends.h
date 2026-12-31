// Optional AMD (ADL) and Intel (IGCL) GPU telemetry backends.
// Vendor DLLs are loaded dynamically only when present (installed by the
// graphics driver); nothing is bundled or required at build time.
#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace gpuvendor {

struct Telemetry {
    bool hasTemp = false;
    double temp = 0.0;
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
    double tempLimit = 0.0;
    bool tempLimitKnown = false;
};

struct AmdAdapterInfo {
    int adlIndex = -1;
    uint32_t deviceId = 0;
    int busNumber = 0;
    int deviceNumber = 0;
    int functionNumber = 0;
    std::wstring name;
    std::wstring pnp;
};

class AmdBackend {
public:
    AmdBackend() = default;
    ~AmdBackend();
    AmdBackend(const AmdBackend&) = delete;
    AmdBackend& operator=(const AmdBackend&) = delete;

    bool Refresh();
    void Shutdown();
    bool Loaded() const { return ctx_ != nullptr; }
    bool Available() const { return ctx_ != nullptr || initTried_ == false; }
    const std::vector<AmdAdapterInfo>& Adapters() const { return adapters_; }
    bool Poll(int adlIndex, Telemetry& out);

private:
    bool Init();
    bool Resolve(const char* name, void** out);

    HMODULE mod_ = nullptr;
    void* ctx_ = nullptr;
    bool initTried_ = false;
    std::vector<AmdAdapterInfo> adapters_;

    int(__cdecl* create_)(void* (*)(int), int, void**) = nullptr;
    int(__cdecl* destroy_)(void*) = nullptr;
    int(__cdecl* numAdapters_)(void*, int*) = nullptr;
    int(__cdecl* adapterInfo_)(void*, void*, int) = nullptr;
    int(__cdecl* activeGet_)(void*, int, int*) = nullptr;
    int(__cdecl* pmLogGet_)(void*, int, void*) = nullptr;
    int(__cdecl* od5Temp_)(void*, int, int, void*) = nullptr;
    int(__cdecl* od5Activity_)(void*, int, void*) = nullptr;
    int(__cdecl* od5Fan_)(void*, int, int, void*) = nullptr;
    int(__cdecl* odNTemp_)(void*, int, int, int*) = nullptr;
    int(__cdecl* odNPerf_)(void*, int, void*) = nullptr;
    int(__cdecl* od6Power_)(void*, int, int, int*) = nullptr;
    int(__cdecl* gcnInfo_)(void*, int, void*) = nullptr;
    struct FamilyInfo {
        int adlIndex = -1;
        int family = 0;
    };
    std::vector<FamilyInfo> families_;
};

struct IntelAdapterInfo {
    void* handle = nullptr;
    uint32_t deviceId = 0;
    uint32_t vendorId = 0;
    uint32_t subsysId = 0;
    uint8_t bus = 0;
    uint8_t device = 0;
    uint8_t function = 0;
    bool integrated = false;
    std::wstring name;
};

class IntelBackend {
public:
    IntelBackend() = default;
    ~IntelBackend();
    IntelBackend(const IntelBackend&) = delete;
    IntelBackend& operator=(const IntelBackend&) = delete;

    bool Refresh();
    void Shutdown();
    bool Loaded() const { return api_ != nullptr; }
    const std::vector<IntelAdapterInfo>& Adapters() const { return adapters_; }
    // handle is one of Adapters()[i].handle
    bool Poll(void* handle, Telemetry& out);

private:
    bool Init();
    bool Resolve(const char* name, void** out);

    HMODULE mod_ = nullptr;
    void* api_ = nullptr;
    bool initTried_ = false;
    struct Fn;
    Fn* fn_ = nullptr;
    std::vector<IntelAdapterInfo> adapters_;

    struct HandleState {
        bool hasEnergy = false;
        double lastEnergy = 0.0;
        bool hasActivity = false;
        double lastActivity = 0.0;
        double lastTime = 0.0;
        bool hasPwrDomain = false;
        bool hasPwrEnergy = false;
        uint64_t lastPwrEnergy = 0;
        uint64_t lastPwrTime = 0;
        void* powerDomain = nullptr;
        bool hasFrequency = false;
        bool hasEngine = false;
        void* engine = nullptr;
        bool hasEnginePrev = false;
        uint64_t lastEngineActive = 0;
        uint64_t lastEngineTime = 0;
    };
    std::vector<HandleState> states_;
};

} // namespace gpuvendor

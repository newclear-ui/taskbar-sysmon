#include "sensors.h"
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;

namespace {

// ---------------------------------------------------------------- NVML
typedef int nvmlReturn_t;
typedef void* nvmlDevice_t;
struct nvmlUtilization_t {
    unsigned int gpu;
    unsigned int memory;
};
const int NVML_SUCCESS = 0;
const int NVML_TEMPERATURE_GPU = 0;
const int NVML_CLOCK_GRAPHICS = 0;
const int NVML_TEMP_THRESHOLD_SLOWDOWN = 1;
const int NVML_TEMP_THRESHOLD_MAX_OPERATING = 3;

struct NvmlApi {
    HMODULE mod = nullptr;
    bool ok = false;
    nvmlReturn_t (*init)() = nullptr;
    nvmlReturn_t (*shutdown)() = nullptr;
    nvmlReturn_t (*getCount)(unsigned int*) = nullptr;
    nvmlReturn_t (*getHandleByIndex)(unsigned int, nvmlDevice_t*) = nullptr;
    nvmlReturn_t (*getName)(nvmlDevice_t, char*, unsigned int) = nullptr;
    nvmlReturn_t (*getUUID)(nvmlDevice_t, char*, unsigned int) = nullptr;
    nvmlReturn_t (*getTemperature)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*getUtilization)(nvmlDevice_t, nvmlUtilization_t*) = nullptr;
    nvmlReturn_t (*getClockInfo)(nvmlDevice_t, int, unsigned int*) = nullptr;
    nvmlReturn_t (*getPowerUsage)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*getEnforcedPowerLimit)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*getPowerManagementLimit)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*getFanSpeed)(nvmlDevice_t, unsigned int*) = nullptr;
    nvmlReturn_t (*getTempThreshold)(nvmlDevice_t, int, unsigned int*) = nullptr;

    template <typename T>
    bool Resolve(const char* name, T& fn) {
        fn = reinterpret_cast<T>(GetProcAddress(mod, name));
        return fn != nullptr;
    }

    bool Load() {
        if (ok) return true;
        mod = LoadLibraryW(L"nvml.dll");
        if (!mod) mod = LoadLibraryW(L"C:\\Windows\\System32\\nvml.dll");
        if (!mod) return false;
        bool all = true;
        all &= Resolve("nvmlInit_v2", init);
        all &= Resolve("nvmlShutdown", shutdown);
        all &= Resolve("nvmlDeviceGetCount_v2", getCount);
        all &= Resolve("nvmlDeviceGetHandleByIndex_v2", getHandleByIndex);
        all &= Resolve("nvmlDeviceGetName", getName);
        Resolve("nvmlDeviceGetUUID", getUUID);
        all &= Resolve("nvmlDeviceGetTemperature", getTemperature);
        all &= Resolve("nvmlDeviceGetUtilizationRates", getUtilization);
        all &= Resolve("nvmlDeviceGetClockInfo", getClockInfo);
        all &= Resolve("nvmlDeviceGetPowerUsage", getPowerUsage);
        Resolve("nvmlDeviceGetEnforcedPowerLimit", getEnforcedPowerLimit);
        Resolve("nvmlDeviceGetPowerManagementLimit", getPowerManagementLimit);
        Resolve("nvmlDeviceGetFanSpeed", getFanSpeed);
        Resolve("nvmlDeviceGetTemperatureThreshold", getTempThreshold);
        all &= getEnforcedPowerLimit || getPowerManagementLimit;
        all &= getFanSpeed && getTempThreshold;
        if (!all || !init || init() != NVML_SUCCESS) {
            if (mod) { FreeLibrary(mod); mod = nullptr; }
            return false;
        }
        ok = true;
        return true;
    }

    void Unload() {
        if (ok && shutdown) shutdown();
        ok = false;
        if (mod) { FreeLibrary(mod); mod = nullptr; }
    }
};

std::wstring FromAnsi(const char* s) {
    wchar_t w[512] = {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 512);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, s, -1, w, 512);
    if (n <= 0) return L"GPU";
    return std::wstring(w);
}

inline float ReadF32(const unsigned char* p, size_t off) {
    float v = 0;
    memcpy(&v, p + off, sizeof(v));
    return v;
}

struct ProcPowerInfo {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};
typedef LONG(WINAPI* CallNtPowerInformationFn)(ULONG, PVOID, ULONG, PVOID, ULONG);

CallNtPowerInformationFn GetPowerInfoFn() {
    static CallNtPowerInformationFn fn = []() -> CallNtPowerInformationFn {
        HMODULE mod = LoadLibraryW(L"powrprof.dll");
        return mod ? reinterpret_cast<CallNtPowerInformationFn>(GetProcAddress(mod, "CallNtPowerInformation")) : nullptr;
    }();
    return fn;
}
inline uint32_t ReadU32(const unsigned char* p, size_t off) {
    uint32_t v = 0;
    memcpy(&v, p + off, sizeof(v));
    return v;
}

} // namespace

// ---------------------------------------------------------------- Impl
struct SensorEngine::Impl {
    // CPU
    DeviceMetrics cpu;
    ULONGLONG prevIdle = 0, prevKernel = 0, prevUser = 0;
    bool haveSysTimes = false;
    PDH_HQUERY pdhQuery = nullptr;
    PDH_HCOUNTER pdhPerf = nullptr;
    double baseMhz = 0.0;
    std::string clockSource = "none";
    HANDLE ctMap = nullptr;
    const unsigned char* ctPtr = nullptr;
    unsigned tick = 0;

    // GPU
    DeviceMetrics gpu;
    NvmlApi nvml;
    std::vector<GpuSummary> gpus;
    std::vector<nvmlDevice_t> handles;
    int selected = -1;

    ~Impl() {
        if (pdhQuery) PdhCloseQuery(pdhQuery);
        if (ctPtr) UnmapViewOfFile(ctPtr);
        if (ctMap) CloseHandle(ctMap);
        nvml.Unload();
    }

    // ---------------- Core Temp shared memory
    bool OpenCoreTemp() {
        if (ctPtr) return true;
        {
            // Test/override switch: SYSMON_DISABLE_CORETEMP=1 simulates a machine without Core Temp.
            wchar_t flag[8] = {};
            if (GetEnvironmentVariableW(L"SYSMON_DISABLE_CORETEMP", flag, 8) > 0 && flag[0] == L'1') return false;
        }
        HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, L"CoreTempMappingObjectEx");
        if (!h) return false;
        void* v = MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
        if (!v) { CloseHandle(h); return false; }
        ctMap = h;
        ctPtr = static_cast<const unsigned char*>(v);
        return true;
    }

    void InitCpu() {
        FILETIME idle, kernel, user;
        if (GetSystemTimes(&idle, &kernel, &user)) {
            prevIdle = (static_cast<ULONGLONG>(idle.dwHighDateTime) << 32) | idle.dwLowDateTime;
            prevKernel = (static_cast<ULONGLONG>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime;
            prevUser = (static_cast<ULONGLONG>(user.dwHighDateTime) << 32) | user.dwLowDateTime;
            haveSysTimes = true;
        }
        if (PdhOpenQueryW(nullptr, 0, &pdhQuery) == ERROR_SUCCESS) {
            if (PdhAddEnglishCounterW(pdhQuery, L"\\Processor Information(_Total)\\% Processor Performance", 0, &pdhPerf) == ERROR_SUCCESS) {
                PdhCollectQueryData(pdhQuery);
            } else {
                PdhCloseQuery(pdhQuery);
                pdhQuery = nullptr;
                pdhPerf = nullptr;
            }
        }
        // Base (nominal) clock for PDH % performance -> MHz
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        UINT n = std::min<UINT>(si.dwNumberOfProcessors, 256);
        auto fn = GetPowerInfoFn();
        if (n > 0 && fn) {
            ULONG sz = n * sizeof(ProcPowerInfo);
            std::vector<ProcPowerInfo> pn(n);
            if (fn(11 /*ProcessorInformation*/, nullptr, 0, pn.data(), sz) == 0 && pn[0].MaxMhz > 0) {
                baseMhz = static_cast<double>(pn[0].MaxMhz);
            }
        }
        if (baseMhz <= 0.0) baseMhz = 3000.0;
        OpenCoreTemp();
    }

    void PollCpu() {
        cpu.present = true;
        // Load
        FILETIME idle, kernel, user;
        if (GetSystemTimes(&idle, &kernel, &user)) {
            ULONGLONG i = (static_cast<ULONGLONG>(idle.dwHighDateTime) << 32) | idle.dwLowDateTime;
            ULONGLONG k = (static_cast<ULONGLONG>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime;
            ULONGLONG u = (static_cast<ULONGLONG>(user.dwHighDateTime) << 32) | user.dwLowDateTime;
            if (haveSysTimes) {
                ULONGLONG di = i - prevIdle, dk = k - prevKernel, du = u - prevUser;
                ULONGLONG total = dk + du;
                double pct = total > 0 ? (100.0 * static_cast<double>(total - di) / static_cast<double>(total)) : 0.0;
                if (pct < 0.0) pct = 0.0;
                if (pct > 100.0) pct = 100.0;
                cpu.load = pct;
                cpu.hasLoad = true;
            }
            prevIdle = i; prevKernel = k; prevUser = u;
            haveSysTimes = true;
        }

        // Core Temp mapping (retry every 5 ticks if not connected)
        if (!ctPtr && (tick % 5 == 0)) OpenCoreTemp();

        cpu.hasTemp = false;
        cpu.tempLimitKnown = false;
        cpu.hasPower = false;
        cpu.powerLimitKnown = false;
        double ctFreqMhz = 0.0;

        if (ctPtr) {
            uint32_t coreCnt = ReadU32(ctPtr, 1536);
            if (coreCnt >= 1 && coreCnt <= 64) {
                float maxT = -1000.0f;
                bool tempsOk = true;
                for (uint32_t c = 0; c < coreCnt; ++c) {
                    float t = ReadF32(ctPtr, 1544 + c * 4);
                    if (t < -40.0f || t > 150.0f) { tempsOk = false; break; }
                    if (t > maxT) maxT = t;
                }
                if (tempsOk) {
                    cpu.hasTemp = true;
                    cpu.temp = maxT;
                }
            }
            uint32_t tj = ReadU32(ctPtr, 1024);
            if (tj >= 40 && tj <= 125) {
                cpu.tempLimit = static_cast<double>(tj);
                cpu.tempLimitKnown = true;
            }
            float f = ReadF32(ctPtr, 2572);
            if (f > 200.0f && f < 8000.0f) ctFreqMhz = f;
            float p = ReadF32(ctPtr, 3204);
            if (p > 0.5f && p < 1000.0f) {
                cpu.hasPower = true;
                cpu.power = p;
            }
        }
        if (!cpu.tempLimitKnown) cpu.tempLimit = 90.0;
        cpu.hasFan = false; // CPU fan requires Super I/O driver (not in this build)
        cpu.fanIsPercent = false;

        // Clock: Core Temp actual frequency first, otherwise PDH % performance * base
        cpu.hasClock = false;
        if (ctFreqMhz > 0.0) {
            cpu.clockGHz = ctFreqMhz / 1000.0;
            cpu.hasClock = true;
            clockSource = "CoreTemp";
        } else if (pdhQuery && pdhPerf) {
            if (PdhCollectQueryData(pdhQuery) == ERROR_SUCCESS) {
                PDH_FMT_COUNTERVALUE v{};
                if (PdhGetFormattedCounterValue(pdhPerf, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) == ERROR_SUCCESS &&
                    v.CStatus == PDH_CSTATUS_VALID_DATA) {
                    double pct = v.doubleValue;
                    if (pct > 0.0 && pct < 400.0) {
                        cpu.clockGHz = baseMhz * pct / 100.0 / 1000.0;
                        cpu.hasClock = true;
                        clockSource = "PDH";
                    }
                }
            }
        }
        if (!cpu.hasClock) {
            if (auto fn = GetPowerInfoFn()) {
                ProcPowerInfo pi{};
                if (fn(11 /*ProcessorInformation*/, nullptr, 0, &pi, sizeof(pi)) == 0 && pi.CurrentMhz > 0) {
                    cpu.clockGHz = pi.CurrentMhz / 1000.0;
                    cpu.hasClock = true;
                    clockSource = "NtPower";
                }
            }
        }
    }

    // ---------------- GPU
    void RefreshGpus() {
        std::wstring preserve;
        if (selected >= 0 && selected < static_cast<int>(gpus.size())) preserve = gpus[selected].key;
        int oldIdx = selected;

        gpus.clear();
        handles.clear();

        if (nvml.Load()) {
            unsigned int count = 0;
            if (nvml.getCount(&count) == NVML_SUCCESS) {
                for (unsigned int i = 0; i < count; ++i) {
                    nvmlDevice_t h = nullptr;
                    if (nvml.getHandleByIndex(i, &h) != NVML_SUCCESS || !h) continue;
                    GpuSummary g;
                    char name[128] = {};
                    if (nvml.getName(h, name, sizeof(name)) == NVML_SUCCESS && name[0]) g.name = FromAnsi(name);
                    else g.name = L"NVIDIA GPU";
                    char uuid[128] = {};
                    wchar_t key[160];
                    if (nvml.getUUID && nvml.getUUID(h, uuid, sizeof(uuid)) == NVML_SUCCESS && uuid[0]) {
                        swprintf(key, 160, L"nvml:%hs", uuid);
                    } else {
                        swprintf(key, 160, L"nvml:%u", i);
                    }
                    g.key = key;
                    g.vendor = L"NVIDIA";
                    gpus.push_back(g);
                    handles.push_back(h);
                }
            }
        }

        // DXGI adapters for non-NVIDIA GPUs (AMD / Intel / other)
        ComPtr<IDXGIFactory1> factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            for (UINT i = 0;; ++i) {
                ComPtr<IDXGIAdapter1> ad;
                if (factory->EnumAdapters1(i, &ad) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_ADAPTER_DESC1 d{};
                if (FAILED(ad->GetDesc1(&d))) continue;
                if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
                if (d.VendorId == 0x1414) continue; // Microsoft Basic Render
                if (d.VendorId == 0x10DE && !handles.empty()) continue; // already covered by NVML
                GpuSummary g;
                g.name = d.Description;
                wchar_t key[64];
                swprintf(key, 64, L"dxgi:%08X:%08X", d.AdapterLuid.HighPart, d.AdapterLuid.LowPart);
                g.key = key;
                if (d.VendorId == 0x1002) g.vendor = L"AMD";
                else if (d.VendorId == 0x8086) g.vendor = L"Intel";
                else g.vendor = L"Other";
                gpus.push_back(g);
                handles.push_back(nullptr);
            }
        }

        if (gpus.empty()) {
            selected = -1;
            return;
        }
        int chosen = -1;
        if (!preserve.empty()) {
            for (int i = 0; i < static_cast<int>(gpus.size()); ++i) {
                if (gpus[i].key == preserve) { chosen = i; break; }
            }
        }
        if (chosen < 0 && oldIdx >= 0 && oldIdx < static_cast<int>(gpus.size())) chosen = oldIdx;
        if (chosen < 0) chosen = 0;
        selected = chosen;
    }

    void SelectGpu(const std::wstring& key, int fallbackIndex) {
        int chosen = -1;
        if (!key.empty()) {
            for (int i = 0; i < static_cast<int>(gpus.size()); ++i) {
                if (gpus[i].key == key) { chosen = i; break; }
            }
        }
        if (chosen < 0 && fallbackIndex >= 0 && fallbackIndex < static_cast<int>(gpus.size())) chosen = fallbackIndex;
        if (chosen < 0 && !gpus.empty()) chosen = 0;
        selected = chosen;
    }

    void PollGpu() {
        gpu = DeviceMetrics{};
        if (selected < 0 || selected >= static_cast<int>(gpus.size())) return;
        gpu.present = true;
        gpu.name = gpus[selected].name;
        gpu.fanIsPercent = true;
        gpu.tempLimit = 85.0;
        nvmlDevice_t h = handles[selected];
        if (!h) {
            // Non-NVML adapter: metrics not implemented yet (shown as —)
            return;
        }
        unsigned int t = 0;
        if (nvml.getTemperature(h, NVML_TEMPERATURE_GPU, &t) == NVML_SUCCESS && t < 200) {
            gpu.hasTemp = true;
            gpu.temp = t;
        }
        nvmlUtilization_t u{};
        if (nvml.getUtilization(h, &u) == NVML_SUCCESS) {
            gpu.hasLoad = true;
            gpu.load = u.gpu;
        }
        unsigned int mhz = 0;
        if (nvml.getClockInfo(h, NVML_CLOCK_GRAPHICS, &mhz) == NVML_SUCCESS) {
            gpu.hasClock = true;
            gpu.clockGHz = mhz / 1000.0;
        }
        unsigned int mw = 0;
        if (nvml.getPowerUsage(h, &mw) == NVML_SUCCESS && mw > 0) {
            gpu.hasPower = true;
            gpu.power = mw / 1000.0;
            unsigned int lim = 0;
            bool limOk = nvml.getEnforcedPowerLimit && nvml.getEnforcedPowerLimit(h, &lim) == NVML_SUCCESS;
            if (!limOk && nvml.getPowerManagementLimit) limOk = nvml.getPowerManagementLimit(h, &lim) == NVML_SUCCESS;
            if (limOk && lim > 0) {
                gpu.powerLimit = lim / 1000.0;
                gpu.powerLimitKnown = true;
            }
        }
        unsigned int fan = 0;
        if (nvml.getFanSpeed(h, &fan) == NVML_SUCCESS) {
            gpu.hasFan = true;
            gpu.fan = fan;
        }
        unsigned int th = 0;
        if (nvml.getTempThreshold(h, NVML_TEMP_THRESHOLD_MAX_OPERATING, &th) == NVML_SUCCESS && th >= 40 && th <= 120) {
            gpu.tempLimit = th;
            gpu.tempLimitKnown = true;
        } else if (nvml.getTempThreshold(h, NVML_TEMP_THRESHOLD_SLOWDOWN, &th) == NVML_SUCCESS && th >= 40 && th <= 120) {
            gpu.tempLimit = th;
            gpu.tempLimitKnown = true;
        }
    }
};

// ---------------------------------------------------------------- facade
SensorEngine::SensorEngine() : impl_(new Impl()) {}
SensorEngine::~SensorEngine() { delete impl_; }

void SensorEngine::Init() {
    impl_->InitCpu();
    impl_->RefreshGpus();
}

void SensorEngine::Poll() {
    impl_->PollCpu();
    impl_->PollGpu();
    impl_->tick++;
}

const DeviceMetrics& SensorEngine::Cpu() const { return impl_->cpu; }
const DeviceMetrics& SensorEngine::Gpu() const { return impl_->gpu; }
const std::vector<GpuSummary>& SensorEngine::Gpus() const { return impl_->gpus; }
void SensorEngine::SelectGpu(const std::wstring& key, int fallbackIndex) { impl_->SelectGpu(key, fallbackIndex); }
int SensorEngine::SelectedGpuIndex() const { return impl_->selected; }
void SensorEngine::RefreshGpuList() { impl_->RefreshGpus(); }
bool SensorEngine::CoreTempConnected() const { return impl_->ctPtr != nullptr; }
bool SensorEngine::NvmlLoaded() const { return impl_->nvml.ok; }

std::wstring SensorEngine::SensorStatus() const {
    const Impl& m = *impl_;
    std::wstring s;
    s += L"Core Temp shared memory: ";
    s += m.ctPtr ? L"connected" : L"not available (start Core Temp to read CPU temp/power)";
    s += L"\r\nCPU clock source: ";
    s += (m.clockSource == "CoreTemp") ? L"Core Temp" : (m.clockSource == "PDH" ? L"Windows PDH" : (m.clockSource == "NtPower" ? L"NtPowerInformation" : L"none"));
    s += L"\r\nCPU fan: requires Super I/O driver (not in this build)\r\n";
    s += L"NVML: ";
    s += m.nvml.ok ? L"loaded" : L"not loaded";
    wchar_t buf[128];
    swprintf(buf, 128, L" (%d GPU detected)\r\n", static_cast<int>(m.gpus.size()));
    s += buf;
    for (size_t i = 0; i < m.gpus.size(); ++i) {
        s += (static_cast<int>(i) == m.selected) ? L"  * " : L"    ";
        s += m.gpus[i].name + L" [" + m.gpus[i].vendor + L"]";
        if (!m.handles[i]) s += L" (metrics: —, not implemented)";
        s += L"\r\n";
    }
    s += L"Settings: " + std::wstring(L"settings.ini");
    return s;
}

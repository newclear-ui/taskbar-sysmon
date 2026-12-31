// Optional AMD (ADL) and Intel (IGCL) GPU telemetry backends.
#include "GpuVendorBackends.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "third_party/igcl/igcl_api.h"

namespace gpuvendor {

namespace {

std::wstring Widen(const char* s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, nullptr, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) {
        cp = CP_ACP;
        n = MultiByteToWideChar(cp, 0, s, -1, nullptr, 0);
    }
    if (n <= 0) return L"";
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(cp, 0, s, -1, &w[0], n);
    while (!w.empty() && w.back() == L'\0') w.pop_back();
    return w;
}

bool ContainsNoCase(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (const char* p = haystack; *p; ++p) {
        if (_strnicmp(p, needle, nl) == 0) return true;
    }
    return false;
}

uint32_t ParseHexAfter(const char* s, const char* prefix) {
    if (!s || !prefix) return 0;
    const char* p = s;
    size_t pl = strlen(prefix);
    while (*p) {
        if (_strnicmp(p, prefix, pl) == 0) {
            char* end = nullptr;
            unsigned long v = strtoul(p + pl, &end, 16);
            return static_cast<uint32_t>(v & 0xFFFF);
        }
        ++p;
    }
    return 0;
}

// ============================================================================
// AMD ADL
// ============================================================================
struct AdlAdapterInfo {
    int iSize;
    int iAdapterIndex;
    char strUDID[256];
    int iBusNumber;
    int iDeviceNumber;
    int iFunctionNumber;
    int iVendorID;
    char strAdapterName[256];
    char strDisplayName[256];
    int iPresent;
    int iExist;
    char strDriverPath[256];
    char strDriverPathExt[256];
    char strPNPString[256];
    int iOSDisplayIndex;
};

struct AdlSingleSensorData {
    int supported;
    int value;
};

struct AdlPMLogDataOutput {
    int size;
    AdlSingleSensorData sensors[256];
};

struct AdlTemperature {
    int iSize;
    int iTemperature;
};

struct AdlFanSpeedValue {
    int iSize;
    int iSpeedType;
    int iFanSpeed;
    int iFlags;
};

struct AdlPMActivity {
    int iSize;
    int iEngineClock;
    int iMemoryClock;
    int iVddc;
    int iActivityPercent;
    int iCurrentPerformanceLevel;
    int iCurrentBusSpeed;
    int iCurrentBusLanes;
    int iMaximumBusLanes;
    int iReserved;
};

struct AdlOdnPerformanceStatus {
    int iCoreClock;
    int iMemoryClock;
    int iDCEFClock;
    int iGFXClock;
    int iUVDClock;
    int iVCEClock;
    int iGPUActivityPercent;
    int iCurrentCorePerformanceLevel;
    int iCurrentMemoryPerformanceLevel;
    int iCurrentDCEFPerformanceLevel;
    int iCurrentGFXPerformanceLevel;
    int iUVDPerformanceLevel;
    int iVCEPerformanceLevel;
    int iCurrentBusSpeed;
    int iCurrentBusLanes;
    int iMaximumBusLanes;
    int iVDDC;
    int iVDDCI;
};

struct AdlGcnInfo {
    int CuCount;
    int TexCount;
    int RopCount;
    int ASICFamilyId;
    int ASICRevisionId;
};

void* __stdcall AdlAlloc(int size) {
    return std::malloc(static_cast<size_t>(size > 0 ? size : 1));
}

const int ADL_OK = 0;

// ADL PMLog sensor ids
const int PM_CLK_GFXCLK = 1;
const int PM_TEMP_EDGE = 8;
const int PM_FAN_RPM = 14;
const int PM_FAN_PERCENT = 15;
const int PM_SOC_POWER = 17;
const int PM_ACTIVITY_GFX = 19;
const int PM_ASIC_POWER = 23;
const int PM_TEMP_HOTSPOT = 27;
const int PM_TEMP_GFX = 28;
const int PM_GFX_POWER = 30;
const int PM_BOARD_POWER = 73;

// ============================================================================
// Intel IGCL
// ============================================================================
template <typename T>
bool ResolveFn(HMODULE mod, const char* name, T& fn) {
    fn = reinterpret_cast<T>(GetProcAddress(mod, name));
    return fn != nullptr;
}

double TelemetryValue(const ctl_oc_telemetry_item_t& item, bool* ok) {
    if (ok) *ok = false;
    if (!item.bSupported) return 0.0;
    double v = 0.0;
    switch (item.type) {
        case CTL_DATA_TYPE_INT8: v = item.value.data8; break;
        case CTL_DATA_TYPE_UINT8: v = item.value.datau8; break;
        case CTL_DATA_TYPE_INT16: v = item.value.data16; break;
        case CTL_DATA_TYPE_UINT16: v = item.value.datau16; break;
        case CTL_DATA_TYPE_INT32: v = item.value.data32; break;
        case CTL_DATA_TYPE_UINT32: v = item.value.datau32; break;
        case CTL_DATA_TYPE_INT64: v = static_cast<double>(item.value.data64); break;
        case CTL_DATA_TYPE_UINT64: v = static_cast<double>(item.value.datau64); break;
        case CTL_DATA_TYPE_FLOAT: v = item.value.datafloat; break;
        case CTL_DATA_TYPE_DOUBLE: v = item.value.datadouble; break;
        default: return 0.0;
    }
    if (!std::isfinite(v)) return 0.0;
    if (ok) *ok = true;
    return v;
}

} // namespace

// ============================================================================
// AmdBackend
// ============================================================================
AmdBackend::~AmdBackend() {
    Shutdown();
}

bool AmdBackend::Resolve(const char* name, void** out) {
    *out = reinterpret_cast<void*>(GetProcAddress(mod_, name));
    return *out != nullptr;
}

bool AmdBackend::Init() {
    if (initTried_) return ctx_ != nullptr;
    initTried_ = true;
    mod_ = LoadLibraryW(L"atiadlxx.dll");
    if (!mod_) mod_ = LoadLibraryW(L"C:\\Windows\\System32\\atiadlxx.dll");
    if (!mod_) return false;

    void* p = nullptr;
    if (!Resolve("ADL2_Main_Control_Create", &p)) return false;
    create_ = reinterpret_cast<int(__cdecl*)(void* (*)(int), int, void**)>(p);
    if (!Resolve("ADL2_Main_Control_Destroy", &p)) return false;
    destroy_ = reinterpret_cast<int(__cdecl*)(void*)>(p);
    if (!Resolve("ADL2_Adapter_NumberOfAdapters_Get", &p)) return false;
    numAdapters_ = reinterpret_cast<int(__cdecl*)(void*, int*)>(p);
    if (!Resolve("ADL2_Adapter_AdapterInfo_Get", &p)) return false;
    adapterInfo_ = reinterpret_cast<int(__cdecl*)(void*, void*, int)>(p);
    if (!Resolve("ADL2_Adapter_Active_Get", &p)) activeGet_ = nullptr;
    else activeGet_ = reinterpret_cast<int(__cdecl*)(void*, int, int*)>(p);
    if (Resolve("ADL2_New_QueryPMLogData_Get", &p))
        pmLogGet_ = reinterpret_cast<int(__cdecl*)(void*, int, void*)>(p);
    if (Resolve("ADL2_Overdrive5_Temperature_Get", &p))
        od5Temp_ = reinterpret_cast<int(__cdecl*)(void*, int, int, void*)>(p);
    if (Resolve("ADL2_Overdrive5_CurrentActivity_Get", &p))
        od5Activity_ = reinterpret_cast<int(__cdecl*)(void*, int, void*)>(p);
    if (Resolve("ADL2_Overdrive5_FanSpeed_Get", &p))
        od5Fan_ = reinterpret_cast<int(__cdecl*)(void*, int, int, void*)>(p);
    if (Resolve("ADL2_OverdriveN_Temperature_Get", &p))
        odNTemp_ = reinterpret_cast<int(__cdecl*)(void*, int, int, int*)>(p);
    if (Resolve("ADL2_OverdriveN_PerformanceStatus_Get", &p))
        odNPerf_ = reinterpret_cast<int(__cdecl*)(void*, int, void*)>(p);
    if (Resolve("ADL2_Overdrive6_CurrentPower_Get", &p))
        od6Power_ = reinterpret_cast<int(__cdecl*)(void*, int, int, int*)>(p);
    if (Resolve("ADL2_GcnAsicInfo_Get", &p))
        gcnInfo_ = reinterpret_cast<int(__cdecl*)(void*, int, void*)>(p);

    void* ctx = nullptr;
    if (create_(AdlAlloc, 1, &ctx) != ADL_OK || !ctx) {
        ctx_ = nullptr;
        return false;
    }
    ctx_ = ctx;
    return true;
}

void AmdBackend::Shutdown() {
    adapters_.clear();
    families_.clear();
    if (ctx_ && destroy_) {
        destroy_(ctx_);
    }
    ctx_ = nullptr;
    if (mod_) {
        FreeLibrary(mod_);
        mod_ = nullptr;
    }
    create_ = nullptr;
    destroy_ = nullptr;
    numAdapters_ = nullptr;
    adapterInfo_ = nullptr;
    activeGet_ = nullptr;
    pmLogGet_ = nullptr;
    od5Temp_ = nullptr;
    od5Activity_ = nullptr;
    od5Fan_ = nullptr;
    odNTemp_ = nullptr;
    odNPerf_ = nullptr;
    od6Power_ = nullptr;
    gcnInfo_ = nullptr;
    // allow a later retry if the driver is installed after the widget starts
    initTried_ = false;
}

bool AmdBackend::Refresh() {
    adapters_.clear();
    families_.clear();
    if (!ctx_ && !Init()) return false;

    int n = 0;
    if (numAdapters_(ctx_, &n) != ADL_OK || n <= 0) return false;
    if (n > 64) n = 64;
    std::vector<AdlAdapterInfo> infos(static_cast<size_t>(n));
    for (auto& a : infos) {
        std::memset(&a, 0, sizeof(a));
        a.iSize = sizeof(AdlAdapterInfo);
    }
    if (adapterInfo_(ctx_, infos.data(), n * static_cast<int>(sizeof(AdlAdapterInfo))) != ADL_OK) return false;

    for (int i = 0; i < n; ++i) {
        const AdlAdapterInfo& a = infos[static_cast<size_t>(i)];
        bool isAmd = ContainsNoCase(a.strPNPString, "VEN_1002") || ContainsNoCase(a.strUDID, "VEN_1002");
        if (!isAmd && a.iVendorID == 0x1002) isAmd = true;
        if (!isAmd) continue;
        if (a.strUDID[0] == 0 && a.strPNPString[0] == 0) continue;

        // ADL can list multiple logical adapter entries for one physical GPU.
        bool duplicate = false;
        for (const auto& existing : adapters_) {
            if (existing.busNumber == a.iBusNumber && existing.deviceNumber == a.iDeviceNumber) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;

        AmdAdapterInfo info;
        info.adlIndex = a.iAdapterIndex;
        info.busNumber = a.iBusNumber;
        info.deviceNumber = a.iDeviceNumber;
        info.functionNumber = a.iFunctionNumber;
        info.pnp = Widen(a.strPNPString);
        info.name = Widen(a.strAdapterName);
        info.deviceId = ParseHexAfter(a.strPNPString, "DEV_");
        if (!info.deviceId) info.deviceId = ParseHexAfter(a.strUDID, "DEV_");
        adapters_.push_back(info);

        FamilyInfo fi;
        fi.adlIndex = a.iAdapterIndex;
        if (gcnInfo_) {
            AdlGcnInfo g{};
            if (gcnInfo_(ctx_, a.iAdapterIndex, &g) == ADL_OK) fi.family = g.ASICFamilyId;
        }
        families_.push_back(fi);
    }
    return !adapters_.empty();
}

bool AmdBackend::Poll(int adlIndex, Telemetry& out) {
    out = Telemetry{};
    if (!ctx_ || adlIndex < 0) return false;

    bool any = false;
    int family = 0;
    for (const auto& fi : families_) {
        if (fi.adlIndex == adlIndex) {
            family = fi.family;
            break;
        }
    }

    auto sensorInt = [](const AdlPMLogDataOutput& d, int id, int* v) -> bool {
        if (id <= 0 || id >= 256) return false;
        if (!d.sensors[id].supported) return false;
        *v = d.sensors[id].value;
        return true;
    };

    if (pmLogGet_) {
        AdlPMLogDataOutput d{};
        if (pmLogGet_(ctx_, adlIndex, &d) == ADL_OK) {
            int v = 0;
            int temp = 0;
            if ((sensorInt(d, PM_TEMP_EDGE, &temp) || sensorInt(d, PM_TEMP_GFX, &temp) ||
                 sensorInt(d, PM_TEMP_HOTSPOT, &temp)) &&
                temp > -40 && temp < 200) {
                out.hasTemp = true;
                out.temp = temp;
                any = true;
            }
            if (sensorInt(d, PM_ACTIVITY_GFX, &v) && v >= 0 && v <= 100) {
                out.hasLoad = true;
                out.load = v;
                any = true;
            }
            if (sensorInt(d, PM_CLK_GFXCLK, &v) && v > 0 && v < 20000) {
                out.hasClock = true;
                out.clockGHz = v / 1000.0;
                any = true;
            }
            int pw = 0;
            bool pwOk = false;
            if (family >= 145) {
                if (sensorInt(d, PM_BOARD_POWER, &pw)) pwOk = true;
                else if (sensorInt(d, PM_ASIC_POWER, &pw)) pwOk = true;
            } else {
                if (sensorInt(d, PM_ASIC_POWER, &pw)) pwOk = true;
                else if (sensorInt(d, PM_BOARD_POWER, &pw)) pwOk = true;
            }
            if (!pwOk) {
                if (sensorInt(d, PM_GFX_POWER, &pw)) pwOk = true;
                else if (sensorInt(d, PM_SOC_POWER, &pw)) pwOk = true;
            }
            if (pwOk && pw > 0 && pw < 2000) {
                out.hasPower = true;
                out.power = pw;
                any = true;
            }
            if (sensorInt(d, PM_FAN_PERCENT, &v) && v >= 0 && v <= 100) {
                out.hasFan = true;
                out.fan = v;
                out.fanIsPercent = true;
                any = true;
            } else if (sensorInt(d, PM_FAN_RPM, &v) && v >= 0 && v < 20000) {
                out.hasFan = true;
                out.fan = v;
                out.fanIsPercent = false;
                any = true;
            }
        }
    }

    // Fallbacks for sensors not present in PMLog (older drivers / APUs without fans etc.)
    if (!out.hasTemp && odNTemp_) {
        int v = 0;
        if (odNTemp_(ctx_, adlIndex, 1 /* EDGE */, &v) == ADL_OK) {
            double c = (v >= 1000) ? (v / 1000.0) : static_cast<double>(v);
            if (c > -40 && c < 200) {
                out.hasTemp = true;
                out.temp = c;
                any = true;
            }
        }
    }
    if (!out.hasTemp && od5Temp_) {
        AdlTemperature t{};
        t.iSize = sizeof(t);
        if (od5Temp_(ctx_, adlIndex, 0, &t) != ADL_OK) {
            t.iSize = 0;
            if (od5Temp_(ctx_, adlIndex, 0, &t) != ADL_OK) t.iTemperature = 0;
        }
        double c = t.iTemperature / 1000.0;
        if (c > -40 && c < 200) {
            out.hasTemp = true;
            out.temp = c;
            any = true;
        }
    }
    if (od5Activity_) {
        AdlPMActivity a{};
        a.iSize = sizeof(a);
        int rc = od5Activity_(ctx_, adlIndex, &a);
        if (rc != ADL_OK) {
            a.iSize = 0;
            rc = od5Activity_(ctx_, adlIndex, &a);
        }
        if (rc == ADL_OK) {
            if (!out.hasLoad && a.iActivityPercent >= 0 && a.iActivityPercent <= 100) {
                out.hasLoad = true;
                out.load = a.iActivityPercent;
                any = true;
            }
            if (!out.hasClock && a.iEngineClock > 0) {
                double ghz = a.iEngineClock * 0.01 / 1000.0;
                if (ghz > 0.0 && ghz < 10.0) {
                    out.hasClock = true;
                    out.clockGHz = ghz;
                    any = true;
                }
            }
        }
    }
    if (!out.hasClock && odNPerf_) {
        AdlOdnPerformanceStatus p{};
        if (odNPerf_(ctx_, adlIndex, &p) == ADL_OK) {
            int clk = p.iCoreClock > 0 ? p.iCoreClock : p.iGFXClock;
            if (clk > 0) {
                double ghz = clk >= 100000 ? (clk / 100000.0) : (clk / 1000.0);
                if (ghz > 0.0 && ghz < 10.0) {
                    out.hasClock = true;
                    out.clockGHz = ghz;
                    any = true;
                }
            }
            if (!out.hasLoad && p.iGPUActivityPercent >= 0 && p.iGPUActivityPercent <= 100) {
                out.hasLoad = true;
                out.load = p.iGPUActivityPercent;
                any = true;
            }
        }
    }
    if (!out.hasFan && od5Fan_) {
        auto readFan = [&](int speedType, int* speed) -> bool {
            AdlFanSpeedValue f{};
            f.iSpeedType = speedType;
            f.iSize = sizeof(f);
            int rc = od5Fan_(ctx_, adlIndex, 0, &f);
            if (rc != ADL_OK) {
                f.iSize = 0;
                f.iFanSpeed = 0;
                rc = od5Fan_(ctx_, adlIndex, 0, &f);
            }
            if (rc != ADL_OK) return false;
            *speed = f.iFanSpeed;
            return true;
        };
        int sp = 0;
        if (readFan(1 /* percent */, &sp) && sp >= 0 && sp <= 100) {
            out.hasFan = true;
            out.fan = sp;
            out.fanIsPercent = true;
            any = true;
        } else if (readFan(2 /* rpm */, &sp) && sp >= 0 && sp < 20000) {
            out.hasFan = true;
            out.fan = sp;
            out.fanIsPercent = false;
            any = true;
        }
    }
    if (!out.hasPower && od6Power_) {
        for (int type = 0; type < 4 && !out.hasPower; ++type) {
            int raw = 0;
            if (od6Power_(ctx_, adlIndex, type, &raw) == ADL_OK) {
                int watts = raw >> 8;
                if (watts > 0 && watts < 2000) {
                    out.hasPower = true;
                    out.power = watts;
                    any = true;
                }
            }
        }
    }
    return any;
}

// ============================================================================
// IntelBackend
// ============================================================================
struct IntelBackend::Fn {
    HMODULE mod = nullptr;
    void* api = nullptr;
    ctl_pfnInit_t init = nullptr;
    ctl_pfnClose_t close = nullptr;
    ctl_pfnEnumerateDevices_t enumerateDevices = nullptr;
    ctl_pfnGetDeviceProperties_t getDeviceProperties = nullptr;
    ctl_pfnPowerTelemetryGet_t powerTelemetryGet = nullptr;
    ctl_pfnEnumFans_t enumFans = nullptr;
    ctl_pfnFanGetProperties_t fanGetProperties = nullptr;
    ctl_pfnFanGetState_t fanGetState = nullptr;
    ctl_pfnEnumTemperatureSensors_t enumTemperatureSensors = nullptr;
    ctl_pfnTemperatureGetProperties_t temperatureGetProperties = nullptr;
    ctl_pfnTemperatureGetState_t temperatureGetState = nullptr;
    ctl_pfnEnumPowerDomains_t enumPowerDomains = nullptr;
    ctl_pfnPowerGetEnergyCounter_t powerGetEnergyCounter = nullptr;
    ctl_pfnEnumEngineGroups_t enumEngineGroups = nullptr;
    ctl_pfnEngineGetActivity_t engineGetActivity = nullptr;
    ctl_pfnEnumFrequencyDomains_t enumFrequencyDomains = nullptr;
    ctl_pfnFrequencyGetProperties_t frequencyGetProperties = nullptr;
    ctl_pfnFrequencyGetState_t frequencyGetState = nullptr;
};

IntelBackend::~IntelBackend() {
    Shutdown();
}

bool IntelBackend::Resolve(const char* name, void** out) {
    if (!mod_) {
        *out = nullptr;
        return false;
    }
    *out = reinterpret_cast<void*>(GetProcAddress(mod_, name));
    return *out != nullptr;
}

bool IntelBackend::Init() {
    if (initTried_) return api_ != nullptr;
    initTried_ = true;
    HMODULE mod = LoadLibraryW(L"ControlLib.dll");
    if (!mod) mod = LoadLibraryW(L"controlLib.dll");
    if (!mod) return false;
    Fn* f = new Fn();
    f->mod = mod;
    bool req = true;
    req &= ResolveFn(mod, "ctlInit", f->init);
    req &= ResolveFn(mod, "ctlClose", f->close);
    req &= ResolveFn(mod, "ctlEnumerateDevices", f->enumerateDevices);
    req &= ResolveFn(mod, "ctlGetDeviceProperties", f->getDeviceProperties);
    req &= ResolveFn(mod, "ctlPowerTelemetryGet", f->powerTelemetryGet);
    ResolveFn(mod, "ctlEnumFans", f->enumFans);
    ResolveFn(mod, "ctlFanGetProperties", f->fanGetProperties);
    ResolveFn(mod, "ctlFanGetState", f->fanGetState);
    ResolveFn(mod, "ctlEnumTemperatureSensors", f->enumTemperatureSensors);
    ResolveFn(mod, "ctlTemperatureGetProperties", f->temperatureGetProperties);
    ResolveFn(mod, "ctlTemperatureGetState", f->temperatureGetState);
    ResolveFn(mod, "ctlEnumPowerDomains", f->enumPowerDomains);
    ResolveFn(mod, "ctlPowerGetEnergyCounter", f->powerGetEnergyCounter);
    ResolveFn(mod, "ctlEnumEngineGroups", f->enumEngineGroups);
    ResolveFn(mod, "ctlEngineGetActivity", f->engineGetActivity);
    ResolveFn(mod, "ctlEnumFrequencyDomains", f->enumFrequencyDomains);
    ResolveFn(mod, "ctlFrequencyGetProperties", f->frequencyGetProperties);
    ResolveFn(mod, "ctlFrequencyGetState", f->frequencyGetState);
    if (!req) {
        delete f;
        return false;
    }

    ctl_init_args_t args{};
    args.Size = sizeof(args);
    args.Version = 0;
    args.AppVersion = CTL_IMPL_VERSION;
    args.flags = CTL_INIT_FLAG_USE_LEVEL_ZERO;
    ctl_api_handle_t h = nullptr;
    ctl_result_t rc = f->init(&args, &h);
    if (rc != CTL_RESULT_SUCCESS || !h) {
        args = ctl_init_args_t{};
        args.Size = sizeof(args);
        args.Version = 0;
        args.AppVersion = CTL_IMPL_VERSION;
        args.flags = 0;
        rc = f->init(&args, &h);
    }
    if (rc != CTL_RESULT_SUCCESS || !h) {
        delete f;
        return false;
    }
    mod_ = mod;
    fn_ = f;
    api_ = h;
    fn_->api = h;
    return true;
}

void IntelBackend::Shutdown() {
    adapters_.clear();
    states_.clear();
    if (fn_) {
        if (api_ && fn_->close) fn_->close(reinterpret_cast<ctl_api_handle_t>(api_));
        if (fn_->mod) FreeLibrary(fn_->mod);
        delete fn_;
        fn_ = nullptr;
    } else if (mod_) {
        FreeLibrary(mod_);
    }
    mod_ = nullptr;
    api_ = nullptr;
    initTried_ = false;
}

bool IntelBackend::Refresh() {
    adapters_.clear();
    states_.clear();
    if (!api_ && !Init()) return false;
    if (!fn_) return false;

    ctl_api_handle_t api = reinterpret_cast<ctl_api_handle_t>(api_);
    uint32_t count = 0;
    if (fn_->enumerateDevices(api, &count, nullptr) != CTL_RESULT_SUCCESS || count == 0) return false;
    if (count > 64) count = 64;
    std::vector<ctl_device_adapter_handle_t> handles(count);
    if (fn_->enumerateDevices(api, &count, handles.data()) != CTL_RESULT_SUCCESS) return false;

    for (uint32_t i = 0; i < count; ++i) {
        ctl_device_adapter_handle_t h = handles[i];
        if (!h) continue;
        ctl_device_adapter_properties_t props{};
        props.Size = sizeof(props);
        props.Version = 2;
        ctl_result_t rc = fn_->getDeviceProperties(h, &props);
        if (rc != CTL_RESULT_SUCCESS) {
            props = ctl_device_adapter_properties_t{};
            props.Size = sizeof(props);
            props.Version = 1;
            rc = fn_->getDeviceProperties(h, &props);
        }
        if (rc != CTL_RESULT_SUCCESS) {
            props = ctl_device_adapter_properties_t{};
            props.Size = sizeof(props);
            props.Version = 0;
            rc = fn_->getDeviceProperties(h, &props);
        }
        if (rc != CTL_RESULT_SUCCESS) continue;
        if (props.device_type != CTL_DEVICE_TYPE_GRAPHICS) continue;
        if (props.pci_vendor_id != 0 && props.pci_vendor_id != 0x8086) continue;

        IntelAdapterInfo info;
        info.handle = h;
        info.deviceId = props.pci_device_id;
        info.vendorId = props.pci_vendor_id;
        info.subsysId = (static_cast<uint32_t>(props.pci_subsys_vendor_id) << 16) | props.pci_subsys_id;
        info.bus = props.adapter_bdf.bus;
        info.device = props.adapter_bdf.device;
        info.function = props.adapter_bdf.function;
        info.integrated = (props.graphics_adapter_properties & CTL_ADAPTER_PROPERTIES_FLAG_INTEGRATED) != 0;
        info.name = Widen(props.name);
        adapters_.push_back(info);
    }
    states_.resize(adapters_.size());
    return !adapters_.empty();
}

bool IntelBackend::Poll(void* handle, Telemetry& out) {
    out = Telemetry{};
    if (!api_ || !fn_ || !handle) return false;
    size_t idx = static_cast<size_t>(-1);
    for (size_t i = 0; i < adapters_.size(); ++i) {
        if (adapters_[i].handle == handle) {
            idx = i;
            break;
        }
    }
    if (idx == static_cast<size_t>(-1)) return false;
    HandleState& st = states_[idx];
    ctl_device_adapter_handle_t h = reinterpret_cast<ctl_device_adapter_handle_t>(handle);
    bool any = false;

    ctl_power_telemetry_t tel{};
    tel.Size = sizeof(tel);
    tel.Version = 1;
    bool telOk = fn_->powerTelemetryGet(h, &tel) == CTL_RESULT_SUCCESS;

    static thread_local LARGE_INTEGER qpcFreq{};
    if (qpcFreq.QuadPart == 0) QueryPerformanceFrequency(&qpcFreq);
    auto SteadySeconds = [&]() -> double {
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        return qpcFreq.QuadPart > 0 ? static_cast<double>(c.QuadPart) / static_cast<double>(qpcFreq.QuadPart) : 0.0;
    };

    double now = 0.0;
    bool haveNow = false;
    if (telOk) {
        bool tsOk = false;
        double ts = TelemetryValue(tel.timeStamp, &tsOk);
        if (tsOk && ts > 0.0) {
            now = ts;
            haveNow = true;
        }
    }
    if (!haveNow) {
        now = SteadySeconds();
        haveNow = true;
    }
    double dt = (st.lastTime > 0.0 && now > st.lastTime) ? (now - st.lastTime) : 0.0;

    if (telOk) {
        bool ok = false;
        double v = TelemetryValue(tel.gpuCurrentTemperature, &ok);
        if (ok && v > -40.0 && v < 200.0) {
            out.hasTemp = true;
            out.temp = v;
            any = true;
        }
        v = TelemetryValue(tel.gpuCurrentClockFrequency, &ok);
        if (ok && v > 0.0 && v < 20000.0) {
            out.hasClock = true;
            out.clockGHz = v / 1000.0;
            any = true;
        }
        v = TelemetryValue(tel.renderComputeActivityCounter, &ok);
        if (!ok) v = TelemetryValue(tel.globalActivityCounter, &ok);
        if (ok) {
            if (st.hasActivity && dt > 0.001) {
                double da = v - st.lastActivity;
                if (da >= 0.0) {
                    double pct = (da / dt) * 100.0;
                    if (pct >= 0.0 && pct < 1000.0) {
                        out.hasLoad = true;
                        out.load = std::min(100.0, std::max(0.0, pct));
                        any = true;
                    }
                }
            }
            st.hasActivity = true;
            st.lastActivity = v;
        }
        v = TelemetryValue(tel.gpuEnergyCounter, &ok);
        if (ok) {
            if (st.hasEnergy && dt > 0.001) {
                double de = v - st.lastEnergy;
                if (de >= 0.0) {
                    double watts = de / dt;
                    if (watts >= 0.0 && watts < 2000.0) {
                        out.hasPower = true;
                        out.power = watts;
                        any = true;
                    }
                }
            }
            st.hasEnergy = true;
            st.lastEnergy = v;
        }
    }

    if (!out.hasTemp && fn_->enumTemperatureSensors && fn_->temperatureGetState) {
        uint32_t cnt = 0;
        if (fn_->enumTemperatureSensors(h, &cnt, nullptr) == CTL_RESULT_SUCCESS && cnt > 0) {
            if (cnt > 16) cnt = 16;
            std::vector<ctl_temp_handle_t> hs(cnt);
            if (fn_->enumTemperatureSensors(h, &cnt, hs.data()) == CTL_RESULT_SUCCESS) {
                double best = 0.0;
                bool found = false;
                bool bestGpu = false;
                for (uint32_t i = 0; i < cnt; ++i) {
                    if (!hs[i]) continue;
                    ctl_temp_properties_t tp{};
                    tp.Size = sizeof(tp);
                    tp.Version = 0;
                    bool isGpu = false;
                    if (fn_->temperatureGetProperties && fn_->temperatureGetProperties(hs[i], &tp) == CTL_RESULT_SUCCESS) {
                        isGpu = (tp.type == CTL_TEMP_SENSORS_GPU);
                    }
                    double tv = 0.0;
                    if (fn_->temperatureGetState(hs[i], &tv) == CTL_RESULT_SUCCESS && tv > -40.0 && tv < 200.0) {
                        if (!found || (isGpu && !bestGpu)) {
                            found = true;
                            best = tv;
                            bestGpu = isGpu;
                        }
                    }
                }
                if (found) {
                    out.hasTemp = true;
                    out.temp = best;
                    any = true;
                }
            }
        }
    }

    if (!out.hasClock && fn_->enumFrequencyDomains && fn_->frequencyGetProperties && fn_->frequencyGetState) {
        uint32_t cnt = 0;
        if (fn_->enumFrequencyDomains(h, &cnt, nullptr) == CTL_RESULT_SUCCESS && cnt > 0) {
            if (cnt > 16) cnt = 16;
            std::vector<ctl_freq_handle_t> hs(cnt);
            if (fn_->enumFrequencyDomains(h, &cnt, hs.data()) == CTL_RESULT_SUCCESS) {
                for (uint32_t i = 0; i < cnt; ++i) {
                    if (!hs[i]) continue;
                    ctl_freq_properties_t fp{};
                    fp.Size = sizeof(fp);
                    fp.Version = 0;
                    if (fn_->frequencyGetProperties(hs[i], &fp) != CTL_RESULT_SUCCESS) continue;
                    if (fp.type != CTL_FREQ_DOMAIN_GPU) continue;
                    ctl_freq_state_t fs{};
                    fs.Size = sizeof(fs);
                    fs.Version = 0;
                    if (fn_->frequencyGetState(hs[i], &fs) == CTL_RESULT_SUCCESS && fs.actual > 0.0 && fs.actual < 20000.0) {
                        out.hasClock = true;
                        out.clockGHz = fs.actual / 1000.0;
                        any = true;
                        break;
                    }
                }
            }
        }
    }

    if (!out.hasPower && fn_->enumPowerDomains && fn_->powerGetEnergyCounter) {
        if (!st.powerDomain) {
            uint32_t cnt = 0;
            if (fn_->enumPowerDomains(h, &cnt, nullptr) == CTL_RESULT_SUCCESS && cnt > 0) {
                std::vector<ctl_pwr_handle_t> hs(cnt);
                if (fn_->enumPowerDomains(h, &cnt, hs.data()) == CTL_RESULT_SUCCESS && cnt > 0) {
                    st.powerDomain = hs[0];
                }
            }
        }
        if (st.powerDomain) {
            ctl_power_energy_counter_t pe{};
            pe.Size = sizeof(pe);
            pe.Version = 0;
            if (fn_->powerGetEnergyCounter(reinterpret_cast<ctl_pwr_handle_t>(st.powerDomain), &pe) == CTL_RESULT_SUCCESS) {
                if (st.hasPwrEnergy && pe.timestamp > st.lastPwrTime) {
                    uint64_t de = pe.energy >= st.lastPwrEnergy ? pe.energy - st.lastPwrEnergy : 0;
                    uint64_t dt2 = pe.timestamp - st.lastPwrTime;
                    if (dt2 > 0) {
                        double w = static_cast<double>(de) / static_cast<double>(dt2);
                        if (w >= 0.0 && w < 2000.0) {
                            out.hasPower = true;
                            out.power = w;
                            any = true;
                        }
                    }
                }
                st.hasPwrEnergy = true;
                st.lastPwrEnergy = pe.energy;
                st.lastPwrTime = pe.timestamp;
            }
        }
    }

    if (!out.hasLoad && fn_->enumEngineGroups && fn_->engineGetActivity) {
        if (!st.engine) {
            uint32_t cnt = 0;
            if (fn_->enumEngineGroups(h, &cnt, nullptr) == CTL_RESULT_SUCCESS && cnt > 0) {
                std::vector<ctl_engine_handle_t> hs(cnt);
                if (fn_->enumEngineGroups(h, &cnt, hs.data()) == CTL_RESULT_SUCCESS && cnt > 0) {
                    st.engine = hs[0];
                }
            }
        }
        if (st.engine) {
            ctl_engine_stats_t es{};
            es.Size = sizeof(es);
            es.Version = 0;
            if (fn_->engineGetActivity(reinterpret_cast<ctl_engine_handle_t>(st.engine), &es) == CTL_RESULT_SUCCESS) {
                if (st.lastEngineTime != 0 && es.timestamp > st.lastEngineTime && es.activeTime >= st.lastEngineActive) {
                    uint64_t da = es.activeTime - st.lastEngineActive;
                    uint64_t dtime = es.timestamp - st.lastEngineTime;
                    if (dtime > 0) {
                        double pct = (static_cast<double>(da) / static_cast<double>(dtime)) * 100.0;
                        if (pct >= 0.0 && pct < 1000.0) {
                            out.hasLoad = true;
                            out.load = std::min(100.0, std::max(0.0, pct));
                            any = true;
                        }
                    }
                }
                st.lastEngineActive = es.activeTime;
                st.lastEngineTime = es.timestamp;
            }
        }
    }

    if (fn_->enumFans && fn_->fanGetState) {
        uint32_t cnt = 0;
        if (fn_->enumFans(h, &cnt, nullptr) == CTL_RESULT_SUCCESS && cnt > 0) {
            if (cnt > 8) cnt = 8;
            std::vector<ctl_fan_handle_t> hs(cnt);
            if (fn_->enumFans(h, &cnt, hs.data()) == CTL_RESULT_SUCCESS) {
                for (uint32_t i = 0; i < cnt && !out.hasFan; ++i) {
                    ctl_fan_handle_t fh = hs[i];
                    if (!fh) continue;
                    uint32_t supportedUnits = 0;
                    if (fn_->fanGetProperties) {
                        ctl_fan_properties_t fp{};
                        fp.Size = sizeof(fp);
                        fp.Version = 0;
                        if (fn_->fanGetProperties(fh, &fp) == CTL_RESULT_SUCCESS) supportedUnits = fp.supportedUnits;
                    }
                    auto tryUnits = [&](ctl_fan_speed_units_t units, int32_t* speed) -> bool {
                        int32_t sp = -1;
                        if (fn_->fanGetState(fh, units, &sp) != CTL_RESULT_SUCCESS) return false;
                        if (sp < 0) return false;
                        *speed = sp;
                        return true;
                    };
                    int32_t sp = 0;
                    bool okPct = (supportedUnits == 0 || (supportedUnits & (1u << CTL_FAN_SPEED_UNITS_PERCENT)));
                    bool okRpm = (supportedUnits == 0 || (supportedUnits & (1u << CTL_FAN_SPEED_UNITS_RPM)));
                    if (okPct && tryUnits(CTL_FAN_SPEED_UNITS_PERCENT, &sp) && sp <= 100) {
                        out.hasFan = true;
                        out.fan = sp;
                        out.fanIsPercent = true;
                        any = true;
                    } else if (okRpm && tryUnits(CTL_FAN_SPEED_UNITS_RPM, &sp)) {
                        out.hasFan = true;
                        out.fan = sp;
                        out.fanIsPercent = false;
                        any = true;
                    }
                }
            }
        }
    }

    if (haveNow) st.lastTime = now;
    return any;
}

} // namespace gpuvendor

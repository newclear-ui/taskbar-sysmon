// TaskbarSysMonSvc - elevated sensor helper for Taskbar SysMon.
// Runs as LocalSystem (PawnIO device requires Administrators/SYSTEM), reads
// CPU temperature / package power / CPU fan RPM through PawnIO modules
// (AMD: AMDFamily17.bin, Intel: IntelMSR.bin, both: LpcIO.bin) and publishes
// them to a shared memory section read by the widget.

#include <windows.h>
#include <sddl.h>
#include <intrin.h>
#include <wbemcli.h>
#include <ole2.h>
#include <cstdarg>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")

namespace {

const wchar_t* kServiceName = L"TaskbarSysMonSvc";
const wchar_t* kShmName = L"Global\\TaskbarSysMonSensors_v1";
const wchar_t* kLogPath = L"C:\\ProgramData\\TaskbarSysMon\\service.log";

const uint32_t kShmMagic = 0x54534D31; // 'TSM1'
const uint32_t kShmVersion = 1;
const uint32_t kFlagTemp = 1u << 0;
const uint32_t kFlagPower = 1u << 1;
const uint32_t kFlagFan = 1u << 2;

struct SharedSensors {
    volatile LONG seq;
    uint32_t magic;
    uint32_t version;
    uint32_t flags;
    float cpuTemp;
    float cpuTempLimit;
    float cpuPower;
    float cpuFanRpm;
    uint32_t fanIndex;
    uint32_t reserved;
    uint64_t updatedTickMs;
};

// ---- PawnIO API
typedef HRESULT(STDAPICALLTYPE* pawnio_open_t)(PHANDLE);
typedef HRESULT(STDAPICALLTYPE* pawnio_load_t)(HANDLE, const UCHAR*, SIZE_T);
typedef HRESULT(STDAPICALLTYPE* pawnio_execute_t)(HANDLE, PCSTR, const ULONG64*, SIZE_T, PULONG64, SIZE_T, PSIZE_T);
typedef HRESULT(STDAPICALLTYPE* pawnio_close_t)(HANDLE);

pawnio_open_t p_pawnio_open = nullptr;
pawnio_load_t p_pawnio_load = nullptr;
pawnio_execute_t p_pawnio_execute = nullptr;
pawnio_close_t p_pawnio_close = nullptr;

HMODULE g_pawnioLib = nullptr;

SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
SERVICE_STATUS g_status{};
HANDLE g_stopEvent = nullptr;
HANDLE g_workerThread = nullptr;
HANDLE g_shmHandle = nullptr;
SharedSensors* g_shm = nullptr;
wchar_t g_exeDir[MAX_PATH] = {};

void Log(const char* fmt, ...) {
    FILE* f = nullptr;
    if (fopen_s(&f, "C:\\ProgramData\\TaskbarSysMon\\service.log", "a") != 0 || !f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fprintf(f, "\n");
    fclose(f);
}

void LogW(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    Log("%ls", buf);
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path);
    size_t p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : s.substr(0, p);
}

struct PawnHandle {
    HANDLE h = nullptr;
    bool Open(const std::vector<unsigned char>& blob) {
        if (!p_pawnio_open) return false;
        HRESULT hr = p_pawnio_open(&h);
        if (FAILED(hr) || !h) { Log("pawnio_open failed hr=0x%08lX", (unsigned long)hr); h = nullptr; return false; }
        hr = p_pawnio_load(h, blob.data(), blob.size());
        if (FAILED(hr)) { Log("pawnio_load failed hr=0x%08lX", (unsigned long)hr); CloseHandle(h); h = nullptr; return false; }
        return true;
    }
    void Close() {
        if (h && p_pawnio_close) p_pawnio_close(h);
        h = nullptr;
    }
    HRESULT Exec(const char* fn, const ULONG64* in, SIZE_T inN, ULONG64* out, SIZE_T outN, SIZE_T* retN = nullptr) const {
        if (!h || !p_pawnio_execute) return E_FAIL;
        SIZE_T localRet = 0;
        HRESULT hr = p_pawnio_execute(h, fn, in, inN, out, outN, &localRet);
        if (retN) *retN = localRet;
        return hr;
    }
};

bool LoadFileBytes(const std::wstring& path, std::vector<unsigned char>& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 4 * 1024 * 1024) { CloseHandle(f); return false; }
    out.resize((size_t)sz.QuadPart);
    DWORD read = 0;
    BOOL ok = ReadFile(f, out.data(), (DWORD)out.size(), &read, nullptr);
    CloseHandle(f);
    return ok && read == out.size();
}

// ---- Mutex helpers (optional; LHM acquires these for SMN/LPC bus access)
HANDLE g_pciMutex = nullptr;
HANDLE g_lpcMutex = nullptr;

HANDLE OpenNamedMutex(const wchar_t* name) {
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, name);
    if (!h) {
        std::wstring g = std::wstring(L"Global\\") + name;
        h = OpenMutexW(SYNCHRONIZE, FALSE, g.c_str());
    }
    return h;
}

struct ScopedLock {
    HANDLE h = nullptr;
    explicit ScopedLock(HANDLE m) : h(m) {
        if (h) WaitForSingleObject(h, 100);
    }
    ~ScopedLock() { if (h) ReleaseMutex(h); }
};

// ---- Sensor state
bool g_pawnReady = false;
PawnHandle g_amd;
PawnHandle g_intel;
PawnHandle g_lpc;
PawnHandle g_tpEc;
PawnHandle g_dellSmm;
bool g_laptopFanReady = false;
std::wstring g_laptopProvider;
std::wstring g_laptopVendor;
std::wstring g_laptopProduct;
HANDLE g_tpEcMutex = nullptr;
int g_tpEcCtrlPort = 0;
int g_tpEcDataPort = 0;
IWbemServices* g_wmiSvc = nullptr;
std::wstring g_wmiClass;
std::wstring g_wmiPath;
std::wstring g_wmiMethod;
int g_wmiParamId = 0;

enum class CpuVendor { Unknown, Amd, Intel };
CpuVendor g_cpuVendor = CpuVendor::Unknown;

CpuVendor DetectCpuVendor() {
    int regs[4] = {};
    __cpuid(regs, 0);
    char vendor[13] = {};
    memcpy(vendor, &regs[1], 4);
    memcpy(vendor + 4, &regs[3], 4);
    memcpy(vendor + 8, &regs[2], 4);
    if (strcmp(vendor, "GenuineIntel") == 0) return CpuVendor::Intel;
    if (strcmp(vendor, "AuthenticAMD") == 0) return CpuVendor::Amd;
    return CpuVendor::Unknown;
}

// AMD RAPL
double g_energyUnit = 0.0;
bool g_haveEnergyUnit = false;
uint32_t g_lastEnergy = 0;
ULONGLONG g_lastEnergyTick = 0;
bool g_haveLastEnergy = false;

// Super I/O
bool g_sioReady = false;
int g_sioIndexPort = 0;
int g_sioDataPort = 0;
uint8_t g_sioChipId = 0;
uint8_t g_sioChipRev = 0;
bool g_sioIsIte = false;
bool g_sioIsFintek = false;
int g_sioFanCount = 7;
uint16_t g_sioIteChipId = 0;
uint16_t g_sioBase = 0;
int g_sioSlot = -1;
int g_sioCfgPort = 0;
int g_cpuFanIndex = 1;
int g_lastFanIndex = -1;
float g_tempLimit = 90.0f;

struct Consts {
    static const uint32_t kMsrPwrUnit = 0xC0010299;
    static const uint32_t kMsrPkgEnergy = 0xC001029B;
    static const uint32_t kSmnCurTmp = 0x00059800;
};

bool InitAmd() {
    std::vector<unsigned char> blob;
    if (!LoadFileBytes(std::wstring(g_exeDir) + L"\\modules\\AMDFamily17.bin", blob)) {
        Log("AMDFamily17.bin not found");
        return false;
    }
    if (!g_amd.Open(blob)) return false;
    g_haveEnergyUnit = false;
    g_haveLastEnergy = false;
    ULONG64 in[1] = {Consts::kMsrPwrUnit};
    ULONG64 out[1] = {};
    HRESULT hr = g_amd.Exec("ioctl_read_msr", in, 1, out, 1);
    if (SUCCEEDED(hr)) {
        uint32_t eax = (uint32_t)(out[0] & 0xFFFFFFFFULL);
        int esu = (int)((eax >> 8) & 0x1F);
        g_energyUnit = std::pow(0.5, esu);
        g_haveEnergyUnit = true;
        Log("AMD power unit loaded (ESU=%d, unit=%g J)", esu, g_energyUnit);
    } else {
        Log("AMD PWR_UNIT MSR read failed hr=0x%08lX", (unsigned long)hr);
    }
    // Test SMN read
    ULONG64 smnIn[1] = {Consts::kSmnCurTmp};
    ULONG64 smnOut[1] = {};
    hr = g_amd.Exec("ioctl_read_smn", smnIn, 1, smnOut, 1);
    Log("AMD SMN temp read hr=0x%08lX raw=0x%08llX", (unsigned long)hr, (unsigned long long)smnOut[0]);
    return SUCCEEDED(hr);
}

// TjMax (used only for the color threshold) from CPUID family/model.
// Zen 3 Vermeer (model 0x21, e.g. 5800X3D) = 90 C; Zen 3 Cezanne APUs
// (model 0x50, e.g. 5600G) = 95 C; other recent Ryzen = 95 C.
float DetectCpuTempLimit() {
    int regs[4] = {};
    __cpuid(regs, 1);
    int baseFamily = (regs[0] >> 8) & 0xF;
    if (baseFamily == 0xF) baseFamily += (regs[0] >> 20) & 0xFF;
    int baseModel = (regs[0] >> 4) & 0xF;
    int extModel = (regs[0] >> 16) & 0xF;
    int model = baseModel;
    if (baseFamily == 0x6 || baseFamily == 0xF || baseFamily == 0x17 || baseFamily == 0x19 || baseFamily == 0x1A)
        model |= (extModel << 4);
    float limit = 95.0f;
    if (g_cpuVendor == CpuVendor::Intel) {
        // Standard Intel TjMax fallback; refined from IA32_TEMPERATURE_TARGET
        // once IntelMSR.bin is loaded.
        limit = 100.0f;
    } else if (baseFamily == 0x19 && model == 0x21) {
        limit = 90.0f;
    }
    Log("CPU vendor=%s family=0x%X model=0x%X -> temp limit %.0fC",
        g_cpuVendor == CpuVendor::Intel ? "Intel" : (g_cpuVendor == CpuVendor::Amd ? "AMD" : "Unknown"),
        baseFamily, model, limit);
    return limit;
}

// ---- Intel native CPU sensors (IntelMSR.bin)
// Temperature: IA32_PACKAGE_THERM_STATUS (0x1B1) / per-core IA32_THERM_STATUS
// (0x19C) digital readout (bits 22:16) relative to TjMax from
// IA32_TEMPERATURE_TARGET (0x1A2, bits 23:16).
// Package power: RAPL PKG_ENERGY_STATUS (0x611) scaled by the unit in
// RAPL_POWER_UNIT (0x606, bits 12:8). No Core Temp or other utility is used.
namespace IntelMsr {
const uint32_t kTempTarget = 0x1A2;
const uint32_t kPackageTherm = 0x1B1;
const uint32_t kCoreTherm = 0x19C;
const uint32_t kRaplPowerUnit = 0x606;
const uint32_t kPkgEnergyStatus = 0x611;
} // namespace IntelMsr

bool IntelReadMsr(uint32_t msr, uint64_t* out) {
    if (!g_intel.h || !out) return false;
    ULONG64 in[1] = {msr};
    ULONG64 o[1] = {};
    HRESULT hr = g_intel.Exec("ioctl_read_msr", in, 1, o, 1);
    if (FAILED(hr)) return false;
    *out = o[0];
    return true;
}

bool InitIntel() {
    std::vector<unsigned char> blob;
    if (!LoadFileBytes(std::wstring(g_exeDir) + L"\\modules\\IntelMSR.bin", blob)) {
        Log("IntelMSR.bin not found");
        return false;
    }
    if (!g_intel.Open(blob)) return false;
    g_haveEnergyUnit = false;
    g_haveLastEnergy = false;

    uint64_t v = 0;
    if (IntelReadMsr(IntelMsr::kTempTarget, &v)) {
        int tjmax = static_cast<int>((v >> 16) & 0xFF);
        if (tjmax >= 50 && tjmax <= 130) {
            g_tempLimit = static_cast<float>(tjmax);
            Log("Intel TjMax=%d C", tjmax);
        } else {
            Log("Intel IA32_TEMPERATURE_TARGET returned %d; using %.0f C", tjmax, g_tempLimit);
        }
    } else {
        Log("Intel IA32_TEMPERATURE_TARGET read failed; using %.0f C", g_tempLimit);
    }

    if (IntelReadMsr(IntelMsr::kRaplPowerUnit, &v)) {
        int esu = static_cast<int>((v >> 8) & 0x1F);
        if (esu >= 0 && esu <= 31) {
            g_energyUnit = std::pow(0.5, esu);
            g_haveEnergyUnit = true;
            Log("Intel power unit loaded (ESU=%d, unit=%g J)", esu, g_energyUnit);
        }
    } else {
        Log("Intel RAPL_POWER_UNIT read failed");
    }

    uint64_t therm = 0;
    if (IntelReadMsr(IntelMsr::kPackageTherm, &therm))
        Log("Intel package therm raw=0x%llX", static_cast<unsigned long long>(therm));
    else
        Log("Intel package therm read failed");
    return true;
}

bool ReadIntelTemp(float* outTemp) {
    if (!g_intel.h || !outTemp) return false;
    const double tjmax = g_tempLimit > 0.0f ? g_tempLimit : 100.0;
    uint64_t v = 0;
    if (IntelReadMsr(IntelMsr::kPackageTherm, &v) && (v & 0x80000000ULL)) {
        int delta = static_cast<int>((v >> 16) & 0x7F);
        double t = tjmax - delta;
        if (t > 5.0 && t < 130.0) {
            *outTemp = static_cast<float>(t);
            return true;
        }
    }
    // Per-core fallback (older Intel CPUs without package thermal status).
    bool any = false;
    double best = -1e9;
    HANDLE th = GetCurrentThread();
    GROUP_AFFINITY prev{};
    bool havePrev = GetThreadGroupAffinity(th, &prev) != FALSE;
    WORD groups = GetActiveProcessorGroupCount();
    if (groups == 0) groups = 1;
    for (WORD g = 0; g < groups; ++g) {
        DWORD n = GetActiveProcessorCount(g);
        if (n > 64) n = 64;
        for (DWORD i = 0; i < n; ++i) {
            GROUP_AFFINITY ga{};
            ga.Group = g;
            ga.Mask = static_cast<KAFFINITY>(1ULL << i);
            if (!SetThreadGroupAffinity(th, &ga, nullptr)) continue;
            if (IntelReadMsr(IntelMsr::kCoreTherm, &v) && (v & 0x80000000ULL)) {
                int delta = static_cast<int>((v >> 16) & 0x7F);
                double t = tjmax - delta;
                if (t > 5.0 && t < 130.0 && t > best) {
                    best = t;
                    any = true;
                }
            }
        }
    }
    if (havePrev) SetThreadGroupAffinity(th, &prev, nullptr);
    if (!any) return false;
    *outTemp = static_cast<float>(best);
    return true;
}

// ITE IT87xx (IT8689E on Gigabyte AM5 etc.) uses a different config entry
// sequence and fan register layout than Nuvoton NCT679x.
void IteExitConfig(int slot, ULONG64 cfgPort) {
    // The secondary ITE chip behind the eSPI bridge (port 0x4E) must stay in
    // configuration mode, otherwise it becomes inaccessible until reboot.
    if (slot == 1) return;
    ULONG64 in[2] = {cfgPort, 0x02};
    g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
}

bool TryInitIteSuperIo(int slot) {
    const ULONG64 cfgPort = (slot == 0) ? 0x2E : 0x4E;
    ULONG64 in[2];
    in[0] = (ULONG64)slot;
    g_lpc.Exec("ioctl_select_slot", in, 1, nullptr, 0);
    auto wrCfg = [&](uint8_t v) {
        in[0] = cfgPort; in[1] = v;
        return SUCCEEDED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0));
    };
    if (!wrCfg(0x87) || !wrCfg(0x01) || !wrCfg(0x55) || !wrCfg(cfgPort == 0x4E ? 0xAA : 0x55)) {
        Log("ITE slot %d: enter config failed", slot);
        return false;
    }
    auto readWord = [&](uint8_t reg, uint16_t* outv) -> bool {
        ULONG64 rin[2] = {reg};
        ULONG64 rout[2] = {};
        if (FAILED(g_lpc.Exec("ioctl_superio_inw", rin, 1, rout, 1))) return false;
        *outv = (uint16_t)(rout[0] & 0xFFFF);
        return true;
    };
    auto writeByte = [&](uint8_t reg, uint8_t val) -> bool {
        ULONG64 sin[2] = {reg, val};
        return SUCCEEDED(g_lpc.Exec("ioctl_superio_outb", sin, 2, nullptr, 0));
    };
    uint16_t chipId = 0;
    if (!readWord(0x20, &chipId)) {
        Log("ITE slot %d: chip id read failed", slot);
        IteExitConfig(slot, cfgPort);
        return false;
    }
    // Gigabyte AM5: IT8883 eSPI-to-LPC bridge answers 0x8883 on 0x4E and hides
    // the chip behind it. Writing 0x80 to its register 0x22 makes it transparent.
    if (cfgPort == 0x4E && chipId == 0x8883) {
        writeByte(0x22, 0x80);
        Sleep(1);
        readWord(0x20, &chipId);
    }
    Log("LpcIO slot %d (port 0x%02llX): ITE chip id=0x%04X", slot, (unsigned long long)cfgPort, chipId);
    bool supported = (chipId == 0x8689) || (chipId == 0x8688) || (chipId == 0x8686) || (chipId == 0x8696);
    if (!supported) {
        IteExitConfig(slot, cfgPort);
        return false;
    }
    // Environment Controller logical device 0x04.
    writeByte(0x07, 0x04);
    uint16_t base = 0, verify = 0;
    if (!readWord(0x60, &base)) {
        Log("ITE slot %d: base read failed", slot);
        IteExitConfig(slot, cfgPort);
        return false;
    }
    Sleep(1);
    readWord(0x60, &verify);
    HRESULT hrb = g_lpc.Exec("ioctl_find_bars", nullptr, 0, nullptr, 0);
    IteExitConfig(slot, cfgPort);
    Log("ITE slot %d: HM base=0x%04X verify=0x%04X find_bars hr=0x%08lX", slot, base, verify, (unsigned long)hrb);
    if (base != verify || base < 0x100 || FAILED(hrb)) return false;
    g_sioIsIte = true;
    g_sioIteChipId = chipId;
    g_sioChipId = (uint8_t)(chipId >> 8);
    g_sioChipRev = (uint8_t)(chipId & 0xFF);
    g_sioBase = base;
    g_sioSlot = slot;
    g_sioCfgPort = (int)cfgPort;
    g_sioIndexPort = base + 5;
    g_sioDataPort = base + 6;
    g_cpuFanIndex = 0; // IT8689E: fan 0 = CPU Fan
    g_sioReady = true;
    Log("Super I/O fan reader ready (ITE chip=0x%04X slot=%d index=0x%04X data=0x%04X)",
        chipId, slot, g_sioIndexPort, g_sioDataPort);
    return true;
}

// Probe Super I/O config slots 0 (0x2E/0x2F) and 1 (0x4E/0x4F) for a
// supported Nuvoton NCT679x or ITE IT87xx hardware monitor.
bool InitSuperIo() {
    std::vector<unsigned char> blob;
    if (!LoadFileBytes(std::wstring(g_exeDir) + L"\\modules\\LpcIO.bin", blob)) {
        Log("LpcIO.bin not found");
        return false;
    }
    if (!g_lpc.Open(blob)) return false;
    g_sioReady = false;
    g_sioIsIte = false;
    g_sioIsFintek = false;
    g_sioFanCount = 7;
    g_lpcMutex = OpenNamedMutex(L"Access_ISABUS.HTP.Method");
    {
        ScopedLock lock(g_lpcMutex);
        ULONG64 in[2];
        ULONG64 out[2];
        for (int slot = 0; slot < 2 && !g_sioReady; ++slot) {
            const ULONG64 cfgPort = (slot == 0) ? 0x2E : 0x4E;
            in[0] = (ULONG64)slot;
            g_lpc.Exec("ioctl_select_slot", in, 1, nullptr, 0);
            in[0] = cfgPort; in[1] = 0x87;
            HRESULT h1 = g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
            HRESULT h2 = g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
            if (FAILED(h1) || FAILED(h2)) {
                Log("LpcIO slot %d: enter config failed", slot);
                continue;
            }
            in[0] = 0x20;
            if (FAILED(g_lpc.Exec("ioctl_superio_inb", in, 1, out, 1))) {
                Log("LpcIO slot %d: chip id read failed", slot);
                in[0] = cfgPort; in[1] = 0xAA;
                g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
                continue;
            }
            uint8_t id = (uint8_t)out[0];
            in[0] = 0x21;
            g_lpc.Exec("ioctl_superio_inb", in, 1, out, 1);
            uint8_t rev = (uint8_t)out[0];
            Log("LpcIO slot %d (port 0x%02llX): chip id=0x%02X rev=0x%02X", slot, (unsigned long long)cfgPort, id, rev);
            // Fintek F718xx shares the Winbond/Nuvoton config entry sequence but uses
            // its own chip ID/revision pairs, vendor ID 0x1934, LDN 0x04 (0x02 for
            // F71858) and 16-bit fan tach pairs at 0xA0/0xB0/0xC0/0xD0.
            const char* fintekName = nullptr;
            int fintekLdn = 0x04;
            int fintekFans = 3;
            if (id == 0x05 && rev == 0x07) { fintekName = "F71858"; fintekLdn = 0x02; fintekFans = 4; }
            else if (id == 0x05 && rev == 0x41) { fintekName = "F71882"; fintekFans = 4; }
            else if (id == 0x06 && rev == 0x01) { fintekName = "F71862"; }
            else if (id == 0x07 && rev == 0x23) { fintekName = "F71889F"; }
            else if (id == 0x08 && rev == 0x14) { fintekName = "F71869"; }
            else if (id == 0x09 && rev == 0x01) { fintekName = "F71808E"; }
            else if (id == 0x09 && rev == 0x09) { fintekName = "F71889ED"; }
            else if (id == 0x10 && rev == 0x05) { fintekName = "F71889AD"; }
            else if (id == 0x10 && rev == 0x07) { fintekName = "F71869A"; }
            else if (id == 0x11 && rev == 0x06) { fintekName = "F71878AD"; }
            if (fintekName) {
                ULONG64 vin[2] = {0x23};
                ULONG64 vout[2] = {};
                bool vidOk = SUCCEEDED(g_lpc.Exec("ioctl_superio_inw", vin, 1, vout, 1)) &&
                             ((uint16_t)(vout[0] & 0xFFFF) == 0x1934);
                if (vidOk) {
                    Log("LpcIO slot %d: Fintek %s vendor id ok", slot, fintekName);
                    in[0] = 0x07; in[1] = (ULONG64)fintekLdn;
                    g_lpc.Exec("ioctl_superio_outb", in, 2, nullptr, 0);
                    in[0] = 0x60;
                    if (SUCCEEDED(g_lpc.Exec("ioctl_superio_inw", in, 1, out, 1))) {
                        uint16_t base = (uint16_t)(out[0] & 0xFFFF);
                        HRESULT hrb = g_lpc.Exec("ioctl_find_bars", nullptr, 0, nullptr, 0);
                        in[0] = cfgPort; in[1] = 0xAA;
                        g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
                        Log("LpcIO slot %d: Fintek %s HM base=0x%04X find_bars hr=0x%08lX", slot, fintekName, base,
                            (unsigned long)hrb);
                        if (base >= 0x100 && SUCCEEDED(hrb)) {
                            g_sioIsFintek = true;
                            g_sioFanCount = fintekFans;
                            g_sioChipId = id;
                            g_sioChipRev = rev;
                            g_sioBase = base;
                            g_sioSlot = slot;
                            g_sioCfgPort = (int)cfgPort;
                            g_sioIndexPort = base + 5;
                            g_sioDataPort = base + 6;
                            g_cpuFanIndex = 0;
                            g_sioReady = true;
                            Log("Super I/O fan reader ready (Fintek %s slot=%d index=0x%04X data=0x%04X)",
                                fintekName, slot, g_sioIndexPort, g_sioDataPort);
                            continue;
                        }
                    } else {
                        in[0] = cfgPort; in[1] = 0xAA;
                        g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
                    }
                    continue;
                }
            }
            bool supported = (id == 0xD4) || (id == 0xD3) || (id == 0xD8) || (id == 0xD5);
            if (!supported) {
                in[0] = cfgPort; in[1] = 0xAA;
                g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
                if (!g_sioReady) TryInitIteSuperIo(slot);
                continue;
            }
            // Select hardware monitor logical device 0x0B
            in[0] = 0x07; in[1] = 0x0B;
            g_lpc.Exec("ioctl_superio_outb", in, 2, nullptr, 0);
            in[0] = 0x60;
            if (FAILED(g_lpc.Exec("ioctl_superio_inw", in, 1, out, 1))) {
                Log("LpcIO slot %d: base read failed", slot);
                in[0] = cfgPort; in[1] = 0xAA;
                g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
                continue;
            }
            uint16_t base = (uint16_t)(out[0] & 0xFFFF);
            HRESULT hrb = g_lpc.Exec("ioctl_find_bars", nullptr, 0, nullptr, 0);
            in[0] = cfgPort; in[1] = 0xAA;
            g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
            Log("LpcIO slot %d: HM base=0x%04X find_bars hr=0x%08lX", slot, base, (unsigned long)hrb);
            if (base >= 0x100 && SUCCEEDED(hrb)) {
                g_sioChipId = id;
                g_sioChipRev = rev;
                g_sioBase = base;
                g_sioSlot = slot;
                g_sioCfgPort = (int)cfgPort;
                g_sioIndexPort = base + 5;
                g_sioDataPort = base + 6;
                g_sioReady = true;
                Log("Super I/O fan reader ready (slot=%d chip=0x%02X rev=0x%02X index=0x%04X data=0x%04X)",
                    slot, id, rev, g_sioIndexPort, g_sioDataPort);
            }
        }
        if (!g_sioReady) Log("LpcIO: no supported Nuvoton NCT679x/ITE IT87xx chip found on slots 0/1");
    }
    return g_sioReady;
}

// ---- Laptop vendor/model detection + read-only fan providers ----------------
std::wstring TrimWide(std::wstring s) {
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r' || s.back() == L'\n' || s.back() == 0))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == L' ' || s[i] == L'\t')) ++i;
    return s.substr(i);
}

std::wstring UpperWide(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towupper(c);
    return s;
}

std::wstring RegReadStrVal(HKEY root, const wchar_t* sub, const wchar_t* name) {
    wchar_t buf[512] = {};
    DWORD cb = sizeof(buf), type = 0;
    if (RegGetValueW(root, sub, name, RRF_RT_REG_SZ, &type, buf, &cb) != ERROR_SUCCESS) return L"";
    buf[511] = 0;
    return TrimWide(buf);
}

void RegWriteStrVal(HKEY root, const wchar_t* sub, const wchar_t* name, const std::wstring& value) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                   static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
}

void RegDeleteVal(HKEY root, const wchar_t* sub, const wchar_t* name) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, sub, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, name);
    RegCloseKey(k);
}

const wchar_t* kLaptopCacheKey = L"SOFTWARE\\TaskbarSysMon";

struct LaptopInfo {
    std::wstring vendor;
    std::wstring product;
    std::wstring version;
    std::wstring sku;
    std::wstring boardVendor;
    std::wstring boardProduct;
};

LaptopInfo DetectLaptopInfo() {
    const wchar_t* biosKey = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    LaptopInfo i;
    i.vendor = RegReadStrVal(HKEY_LOCAL_MACHINE, biosKey, L"SystemManufacturer");
    i.product = RegReadStrVal(HKEY_LOCAL_MACHINE, biosKey, L"SystemProductName");
    i.version = RegReadStrVal(HKEY_LOCAL_MACHINE, biosKey, L"SystemVersion");
    i.sku = RegReadStrVal(HKEY_LOCAL_MACHINE, biosKey, L"SystemSKU");
    i.boardVendor = RegReadStrVal(HKEY_LOCAL_MACHINE, biosKey, L"BaseBoardManufacturer");
    i.boardProduct = RegReadStrVal(HKEY_LOCAL_MACHINE, biosKey, L"BaseBoardProduct");
    return i;
}

// PawnIO LpcThinkpadEC / LpcACPIEC expose ioctl_pio_read / ioctl_pio_write.
bool TpEcPioRead(uint16_t port, uint8_t* val) {
    ULONG64 in[1] = {port};
    ULONG64 out[1] = {};
    if (FAILED(g_tpEc.Exec("ioctl_pio_read", in, 1, out, 1))) return false;
    *val = (uint8_t)(out[0] & 0xFF);
    return true;
}

bool TpEcPioWrite(uint16_t port, uint8_t val) {
    ULONG64 in[2] = {port, val};
    return SUCCEEDED(g_tpEc.Exec("ioctl_pio_write", in, 2, nullptr, 0));
}

bool TpEcWaitClear(uint16_t ctrl, uint8_t flags, int timeoutMs) {
    DWORD start = GetTickCount();
    for (;;) {
        uint8_t st = 0;
        if (!TpEcPioRead(ctrl, &st)) return false;
        if ((st & flags) == 0) return true;
        if ((int)(GetTickCount() - start) >= timeoutMs) return false;
        Sleep(1);
    }
}

bool TpEcWaitSet(uint16_t ctrl, uint8_t flags, int timeoutMs) {
    DWORD start = GetTickCount();
    for (;;) {
        uint8_t st = 0;
        if (!TpEcPioRead(ctrl, &st)) return false;
        if ((st & flags) != 0) return true;
        if ((int)(GetTickCount() - start) >= timeoutMs) return false;
        Sleep(1);
    }
}

bool TpEcReadByteLocked(uint8_t offset, uint8_t* out) {
    const uint16_t ctrl = (uint16_t)g_tpEcCtrlPort;
    const uint16_t data = (uint16_t)g_tpEcDataPort;
    // Wait for controller ready; drain a stale output byte if present.
    DWORD start = GetTickCount();
    for (;;) {
        uint8_t st = 0;
        if (!TpEcPioRead(ctrl, &st)) return false;
        if (st & 0x01) {
            uint8_t dummy = 0;
            TpEcPioRead(data, &dummy);
        } else if ((st & 0x02) == 0) {
            break;
        }
        if ((int)(GetTickCount() - start) >= 60) return false;
        Sleep(1);
    }
    if (!TpEcPioWrite(ctrl, 0x80)) return false; // ACPI EC read command
    if (!TpEcWaitClear(ctrl, 0x02, 60)) return false;
    if (!TpEcPioWrite(data, offset)) return false;
    if (!TpEcWaitClear(ctrl, 0x02, 60)) return false;
    if (!TpEcWaitSet(ctrl, 0x01, 60)) return false;
    return TpEcPioRead(data, out);
}

bool TryInitThinkPadEc() {
    struct Layout {
        const wchar_t* file;
        const char* name;
        int ctrl;
        int data;
    };
    static const Layout layouts[] = {
        {L"LpcThinkpadEC.bin", "ThinkPadEC/0x1600", 0x1604, 0x1600},
        {L"LpcACPIEC.bin", "ThinkPadEC/0x62", 0x66, 0x62},
    };
    if (!g_tpEcMutex) g_tpEcMutex = OpenNamedMutex(L"Access_EC");
    for (const auto& layout : layouts) {
        std::vector<unsigned char> blob;
        if (!LoadFileBytes(std::wstring(g_exeDir) + L"\\modules\\" + layout.file, blob)) {
            Log("laptop: module %ls missing", layout.file);
            continue;
        }
        if (!g_tpEc.Open(blob)) {
            Log("laptop: could not open %s", layout.name);
            continue;
        }
        g_tpEcCtrlPort = layout.ctrl;
        g_tpEcDataPort = layout.data;
        bool ok = false;
        int rpm = -1;
        {
            ScopedLock lock(g_tpEcMutex);
            uint8_t lo = 0, hi = 0;
            if (TpEcReadByteLocked(0x84, &lo) && TpEcReadByteLocked(0x85, &hi)) {
                int v = (int)lo | ((int)hi << 8);
                if (v >= 0 && v <= 0x1FFF) {
                    ok = true;
                    rpm = v;
                }
            }
        }
        if (ok) {
            g_laptopProvider = L"ThinkPadEc";
            Log("laptop provider=ThinkPadEc layout=%s fan=%dRPM", layout.name, rpm);
            return true;
        }
        g_tpEc.Close();
    }
    Log("laptop: ThinkPadEc probe failed");
    return false;
}

// ---- Optional WMI-based laptop providers (Lenovo Legion / ASUS ATK) --------
bool WmiEnsureCom() {
    static bool initialized = false;
    if (!initialized) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized = true;
    }
    return true;
}

bool WmiConnect(IWbemServices** out) {
    WmiEnsureCom();
    if (!out) return false;
    *out = nullptr;
    IWbemLocator* loc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                reinterpret_cast<void**>(&loc))) ||
        !loc) {
        return false;
    }
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    IWbemServices* svc = nullptr;
    HRESULT hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0L, nullptr, nullptr, &svc);
    SysFreeString(ns);
    loc->Release();
    if (FAILED(hr) || !svc) return false;
    hr = CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                           RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    if (FAILED(hr)) {
        svc->Release();
        return false;
    }
    *out = svc;
    return true;
}

void WmiDisconnect() {
    if (g_wmiSvc) {
        g_wmiSvc->Release();
        g_wmiSvc = nullptr;
    }
    g_wmiClass.clear();
    g_wmiPath.clear();
    g_wmiMethod.clear();
}

bool WmiFindInstance(IWbemServices* svc, const wchar_t* className, std::wstring* path) {
    if (!svc || !path) return false;
    std::wstring q = std::wstring(L"SELECT * FROM ") + className;
    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(q.c_str());
    IEnumWbemClassObject* en = nullptr;
    HRESULT hr = svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
    SysFreeString(lang);
    SysFreeString(query);
    if (FAILED(hr) || !en) return false;
    IWbemClassObject* obj = nullptr;
    ULONG ret = 0;
    hr = en->Next(2000, 1, &obj, &ret);
    en->Release();
    if (FAILED(hr) || ret == 0 || !obj) return false;
    VARIANT v;
    VariantInit(&v);
    hr = obj->Get(L"__PATH", 0, &v, nullptr, nullptr);
    bool ok = SUCCEEDED(hr) && v.vt == VT_BSTR && v.bstrVal != nullptr;
    if (ok) *path = v.bstrVal;
    VariantClear(&v);
    obj->Release();
    return ok;
}

bool WmiInvokeFirstInt(IWbemServices* svc, const std::wstring& className, const std::wstring& path,
                       const std::wstring& method, LONG inputValue, const wchar_t* preferredOut,
                       LONG* outputValue) {
    if (!svc || !outputValue) return false;
    IWbemClassObject* cls = nullptr;
    BSTR clsName = SysAllocString(className.c_str());
    HRESULT hr = svc->GetObject(clsName, 0, nullptr, &cls, nullptr);
    SysFreeString(clsName);
    if (FAILED(hr) || !cls) return false;
    IWbemClassObject* inDef = nullptr;
    hr = cls->GetMethod(method.c_str(), 0, &inDef, nullptr);
    cls->Release();
    if (FAILED(hr) || !inDef) return false;
    IWbemClassObject* inInst = nullptr;
    hr = inDef->SpawnInstance(0, &inInst);
    if (SUCCEEDED(hr) && inInst) {
        inDef->BeginEnumeration(WBEM_FLAG_LOCAL_ONLY);
        BSTR name = nullptr;
        VARIANT pv;
        VariantInit(&pv);
        LONG type = 0;
        LONG flavor = 0;
        while (SUCCEEDED(inDef->Next(0, &name, &pv, &type, &flavor)) && name) {
            bool system = (name[0] == L'_');
            if (!system) {
                VARIANT val;
                VariantInit(&val);
                val.vt = VT_I4;
                val.lVal = inputValue;
                inInst->Put(name, 0, &val, type);
                VariantClear(&val);
                SysFreeString(name);
                break;
            }
            SysFreeString(name);
            VariantClear(&pv);
        }
        inDef->EndEnumeration();
    }
    inDef->Release();
    if (FAILED(hr) || !inInst) return false;

    IWbemClassObject* outParams = nullptr;
    BSTR pathB = SysAllocString(path.c_str());
    BSTR methodB = SysAllocString(method.c_str());
    hr = svc->ExecMethod(pathB, methodB, 0, nullptr, inInst, &outParams, nullptr);
    SysFreeString(pathB);
    SysFreeString(methodB);
    inInst->Release();
    if (FAILED(hr) || !outParams) return false;

    bool found = false;
    LONG fallback = 0;
    bool haveFallback = false;
    outParams->BeginEnumeration(WBEM_FLAG_LOCAL_ONLY);
    BSTR oname = nullptr;
    VARIANT ov;
    VariantInit(&ov);
    LONG otype = 0;
    LONG oflavor = 0;
    while (SUCCEEDED(outParams->Next(0, &oname, &ov, &otype, &oflavor)) && oname) {
        bool system = (oname[0] == L'_');
        if (!system) {
            LONG val = 0;
            bool numeric = false;
            if (ov.vt == VT_I4) { val = ov.lVal; numeric = true; }
            else if (ov.vt == VT_UI4) { val = (LONG)ov.ulVal; numeric = true; }
            else if (ov.vt == VT_INT) { val = ov.intVal; numeric = true; }
            else if (ov.vt == VT_UINT) { val = (LONG)ov.uintVal; numeric = true; }
            if (numeric) {
                if (preferredOut && _wcsicmp(oname, preferredOut) == 0) {
                    *outputValue = val;
                    found = true;
                } else if (!haveFallback) {
                    fallback = val;
                    haveFallback = true;
                }
            }
        }
        SysFreeString(oname);
        VariantClear(&ov);
        if (found) break;
    }
    outParams->EndEnumeration();
    outParams->Release();
    if (!found && haveFallback) {
        *outputValue = fallback;
        found = true;
    }
    return found;
}

bool TryInitLenovoLegionWmi() {
    WmiDisconnect();
    if (!WmiConnect(&g_wmiSvc)) {
        Log("laptop: WMI connect failed (LenovoLegionWmi)");
        return false;
    }
    g_wmiClass = L"LENOVO_FAN_METHOD";
    g_wmiMethod = L"Fan_GetCurrentFanSpeed";
    if (!WmiFindInstance(g_wmiSvc, g_wmiClass.c_str(), &g_wmiPath)) {
        Log("laptop: LENOVO_FAN_METHOD not found");
        WmiDisconnect();
        return false;
    }
    LONG value = 0;
    if (!WmiInvokeFirstInt(g_wmiSvc, g_wmiClass, g_wmiPath, g_wmiMethod, 0, L"CurrentFanSpeed", &value) ||
        value < 0 || value > 20000) {
        Log("laptop: LENOVO_FAN_METHOD Fan_GetCurrentFanSpeed failed");
        WmiDisconnect();
        return false;
    }
    g_wmiParamId = 0;
    g_laptopProvider = L"LenovoLegionWmi";
    Log("laptop provider=LenovoLegionWmi fan=%ldRPM", value);
    return true;
}

int AsusFanStatusRpm(LONG status) {
    uint32_t s = (uint32_t)status;
    if ((s & 0x10000u) == 0) return -1;
    int rpm = (int)(s & 0xFFFFu) * 100;
    if (rpm < 0 || rpm > 20000) return -1;
    return rpm;
}

bool TryInitAsusWmi() {
    WmiDisconnect();
    if (!WmiConnect(&g_wmiSvc)) {
        Log("laptop: WMI connect failed (AsusWmi)");
        return false;
    }
    g_wmiClass = L"AsusAtkWmi_WMNB";
    g_wmiMethod = L"DSTS";
    if (!WmiFindInstance(g_wmiSvc, g_wmiClass.c_str(), &g_wmiPath)) {
        Log("laptop: AsusAtkWmi_WMNB not found");
        WmiDisconnect();
        return false;
    }
    static const LONG ids[] = {0x00110013, 0x00110014}; // CPU fan, GPU fan
    int rpm = -1;
    LONG chosen = 0;
    for (LONG id : ids) {
        LONG status = 0;
        if (WmiInvokeFirstInt(g_wmiSvc, g_wmiClass, g_wmiPath, g_wmiMethod, id, L"device_status", &status)) {
            rpm = AsusFanStatusRpm(status);
            if (rpm >= 0) {
                chosen = id;
                break;
            }
        }
    }
    if (rpm < 0) {
        Log("laptop: AsusAtkWmi_WMNB DSTS fan not present");
        WmiDisconnect();
        return false;
    }
    g_wmiParamId = chosen;
    g_laptopProvider = L"AsusWmi";
    Log("laptop provider=AsusWmi id=0x%08lX fan=%dRPM", (unsigned long)chosen, rpm);
    return true;
}

// ---- Dell SMM provider (i8k-compatible) ------------------------------------
bool DellSmmFanRpm(int fan, int* outRpm) {
    if (!g_dellSmm.h || !outRpm) return false;
    ULONG64 in[6] = {0x02a3, 0, 0, (ULONG64)fan, 0, 0}; // eax=GET_SPEED, ebx=fan
    ULONG64 out[6] = {};
    if (FAILED(g_dellSmm.Exec("ioctl_query_smm", in, 6, out, 6))) return false;
    uint32_t raw = (uint32_t)(out[0] & 0xFFFF);
    if (raw > 20000) return false;
    *outRpm = (int)raw;
    return true;
}

bool TryInitDellSmm() {
    std::vector<unsigned char> blob;
    if (!LoadFileBytes(std::wstring(g_exeDir) + L"\\modules\\DellSMM.bin", blob)) {
        Log("laptop: DellSMM.bin missing");
        return false;
    }
    if (!g_dellSmm.Open(blob)) {
        Log("laptop: DellSMM module open failed");
        return false;
    }
    for (int fan = 0; fan < 2; ++fan) {
        int rpm = -1;
        if (DellSmmFanRpm(fan, &rpm)) {
            g_laptopProvider = L"DellSmm";
            Log("laptop provider=DellSmm fan=%d id=%dRPM", fan, rpm);
            return true;
        }
    }
    g_dellSmm.Close();
    Log("laptop: DellSmm probe failed");
    return false;
}

// ---- HP Omen / Victus ACPI EC provider ------------------------------------
bool TryInitHpOmenEc() {
    if (!g_tpEcMutex) g_tpEcMutex = OpenNamedMutex(L"Access_EC");
    if (!g_tpEc.h) {
        std::vector<unsigned char> blob;
        if (!LoadFileBytes(std::wstring(g_exeDir) + L"\\modules\\LpcACPIEC.bin", blob)) {
            Log("laptop: LpcACPIEC.bin missing");
            return false;
        }
        if (!g_tpEc.Open(blob)) {
            Log("laptop: could not open LpcACPIEC.bin");
            return false;
        }
    }
    g_tpEcCtrlPort = 0x66;
    g_tpEcDataPort = 0x62;
    uint8_t b0 = 0, b1 = 0;
    bool ok = false;
    {
        ScopedLock lock(g_tpEcMutex);
        ok = TpEcReadByteLocked(0xB0, &b0) && TpEcReadByteLocked(0xB1, &b1);
    }
    if (!ok) {
        Log("laptop: HpOmenEc EC read failed");
        g_tpEc.Close();
        return false;
    }
    int rpm = (int)b0 | ((int)b1 << 8);
    if (rpm > 20000) rpm = ((int)b0 << 8) | (int)b1;
    if (rpm < 0 || rpm > 20000) {
        Log("laptop: HpOmenEc invalid RPM (%d,%d)", b0, b1);
        g_tpEc.Close();
        return false;
    }
    g_laptopProvider = L"HpOmenEc";
    Log("laptop provider=HpOmenEc fan=%dRPM", rpm);
    return true;
}

int ReadLaptopFanRpm(int* outIndex) {
    if (!g_laptopFanReady) return -1;
    if (g_laptopProvider == L"ThinkPadEc") {
        if (!g_tpEc.h) return -1;
        uint8_t lo = 0, hi = 0;
        bool ok = false;
        {
            ScopedLock lock(g_tpEcMutex);
            ok = TpEcReadByteLocked(0x84, &lo) && TpEcReadByteLocked(0x85, &hi);
        }
        if (!ok) return -1;
        int v = (int)lo | ((int)hi << 8);
        if (v < 0 || v > 0x1FFF) return -1;
        if (outIndex) *outIndex = 0;
        return v;
    }
    if (g_laptopProvider == L"DellSmm") {
        if (!g_dellSmm.h) return -1;
        int r0 = -1, r1 = -1;
        bool ok0 = DellSmmFanRpm(0, &r0);
        bool ok1 = DellSmmFanRpm(1, &r1);
        if (!ok0 && !ok1) return -1;
        if (ok0 && r0 > 0) { if (outIndex) *outIndex = 0; return r0; }
        if (ok1 && r1 > 0) { if (outIndex) *outIndex = 1; return r1; }
        if (outIndex) *outIndex = ok0 ? 0 : 1;
        return 0;
    }
    if (g_laptopProvider == L"HpOmenEc") {
        if (!g_tpEc.h) return -1;
        uint8_t b0 = 0, b1 = 0;
        bool ok = false;
        {
            ScopedLock lock(g_tpEcMutex);
            ok = TpEcReadByteLocked(0xB0, &b0) && TpEcReadByteLocked(0xB1, &b1);
        }
        if (!ok) return -1;
        int rpm = (int)b0 | ((int)b1 << 8);
        if (rpm > 20000) rpm = ((int)b0 << 8) | (int)b1;
        if (rpm < 0 || rpm > 20000) return -1;
        if (outIndex) *outIndex = 0;
        return rpm;
    }
    if (g_laptopProvider == L"LenovoLegionWmi" || g_laptopProvider == L"AsusWmi") {
        if (!g_wmiSvc) return -1;
        LONG value = 0;
        if (!WmiInvokeFirstInt(g_wmiSvc, g_wmiClass, g_wmiPath, g_wmiMethod, g_wmiParamId,
                               (g_laptopProvider == L"AsusWmi") ? L"device_status" : L"CurrentFanSpeed", &value)) {
            return -1;
        }
        int rpm = (g_laptopProvider == L"AsusWmi") ? AsusFanStatusRpm(value) : (int)value;
        if (rpm < 0 || rpm > 20000) return -1;
        if (outIndex) *outIndex = 0;
        return rpm;
    }
    return -1;
}

void InitLaptopFanProvider() {
    g_laptopFanReady = false;
    g_laptopProvider.clear();
    LaptopInfo info = DetectLaptopInfo();
    g_laptopVendor = info.vendor;
    g_laptopProduct = info.product.empty() ? info.version : info.product;
    Log("laptop detect: vendor=%ls product=%ls version=%ls sku=%ls board=%ls",
        info.vendor.c_str(), info.product.c_str(), info.version.c_str(), info.sku.c_str(), info.boardProduct.c_str());

    std::wstring all = UpperWide(info.vendor + L" " + info.product + L" " + info.version + L" " + info.sku + L" " +
                                 info.boardVendor + L" " + info.boardProduct);
    bool lenovo = all.find(L"LENOVO") != std::wstring::npos;
    bool thinkpad = lenovo && all.find(L"THINKPAD") != std::wstring::npos;
    bool asus = all.find(L"ASUS") != std::wstring::npos || all.find(L"ASUSTEK") != std::wstring::npos;
    bool dell = all.find(L"DELL") != std::wstring::npos;
    bool hp = (all.find(L"HEWLETT") != std::wstring::npos || all.find(L" HP") != std::wstring::npos ||
               all.find(L"HP ") != std::wstring::npos) &&
              (all.find(L"OMEN") != std::wstring::npos || all.find(L"VICTUS") != std::wstring::npos);

    auto tryByName = [&](const std::wstring& name) -> bool {
        if (name == L"ThinkPadEc" && thinkpad) return TryInitThinkPadEc();
        if (name == L"LenovoLegionWmi" && lenovo && !thinkpad) return TryInitLenovoLegionWmi();
        if (name == L"AsusWmi" && asus) return TryInitAsusWmi();
        if (name == L"DellSmm" && dell) return TryInitDellSmm();
        if (name == L"HpOmenEc" && hp) return TryInitHpOmenEc();
        return false;
    };
    auto saveCache = [&]() {
        g_laptopFanReady = true;
        RegWriteStrVal(HKEY_LOCAL_MACHINE, kLaptopCacheKey, L"LaptopVendor", g_laptopVendor);
        RegWriteStrVal(HKEY_LOCAL_MACHINE, kLaptopCacheKey, L"LaptopProduct", g_laptopProduct);
        RegWriteStrVal(HKEY_LOCAL_MACHINE, kLaptopCacheKey, L"LaptopFanProvider", g_laptopProvider);
    };

    // Remember the provider that worked for this vendor/model.
    std::wstring cachedVendor = RegReadStrVal(HKEY_LOCAL_MACHINE, kLaptopCacheKey, L"LaptopVendor");
    std::wstring cachedProduct = RegReadStrVal(HKEY_LOCAL_MACHINE, kLaptopCacheKey, L"LaptopProduct");
    std::wstring cachedProvider = RegReadStrVal(HKEY_LOCAL_MACHINE, kLaptopCacheKey, L"LaptopFanProvider");
    if (!cachedVendor.empty() && !cachedProduct.empty() && !cachedProvider.empty() &&
        _wcsicmp(cachedVendor.c_str(), g_laptopVendor.c_str()) == 0 &&
        _wcsicmp(cachedProduct.c_str(), g_laptopProduct.c_str()) == 0) {
        if (tryByName(cachedProvider)) {
            g_laptopFanReady = true;
            Log("laptop provider=%ls (cached)", g_laptopProvider.c_str());
            return;
        }
        Log("laptop: cached provider=%ls failed; re-detecting", cachedProvider.c_str());
        RegDeleteVal(HKEY_LOCAL_MACHINE, kLaptopCacheKey, L"LaptopFanProvider");
    }

    // Probe matching providers in priority order.
    if (thinkpad && TryInitThinkPadEc()) { saveCache(); Log("laptop provider=ThinkPadEc (detected and saved)"); return; }
    if (lenovo && !thinkpad && TryInitLenovoLegionWmi()) { saveCache(); Log("laptop provider=LenovoLegionWmi (detected and saved)"); return; }
    if (asus && TryInitAsusWmi()) { saveCache(); Log("laptop provider=AsusWmi (detected and saved)"); return; }
    if (dell && TryInitDellSmm()) { saveCache(); Log("laptop provider=DellSmm (detected and saved)"); return; }
    if (hp && TryInitHpOmenEc()) { saveCache(); Log("laptop provider=HpOmenEc (detected and saved)"); return; }

    Log("laptop provider=none (vendor=%ls product=%ls)", info.vendor.c_str(), info.product.c_str());
}

int ReadFanRpm(int* outIndex) {
    if (g_laptopFanReady) return ReadLaptopFanRpm(outIndex);
    if (!g_sioReady) return -1;
    int rpms[7] = {};
    ScopedLock lock(g_lpcMutex);
    ULONG64 in[2];
    ULONG64 out[1];
    bool anyOk = false;
    if (g_sioIsIte) {
        auto readReg = [&](uint8_t reg, uint8_t* val) -> bool {
            in[0] = (ULONG64)g_sioIndexPort; in[1] = reg;
            if (FAILED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0))) return false;
            in[0] = (ULONG64)g_sioDataPort;
            if (FAILED(g_lpc.Exec("ioctl_pio_inb", in, 1, out, 1))) return false;
            *val = (uint8_t)out[0];
            return true;
        };
        auto writeReg = [&](uint8_t reg, uint8_t val) -> bool {
            in[0] = (ULONG64)g_sioIndexPort; in[1] = reg;
            if (FAILED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0))) return false;
            in[0] = (ULONG64)g_sioDataPort; in[1] = val;
            return SUCCEEDED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0));
        };
        // IT8689E/IT8696E need bank 0 selected explicitly (bank bits in 0x06).
        uint8_t bank = 0;
        if (readReg(0x06, &bank)) {
            uint8_t b0 = bank & 0x9F;
            if (b0 != bank) writeReg(0x06, b0);
        }
        static const uint8_t kLo[6] = {0x0D, 0x0E, 0x0F, 0x80, 0x82, 0x4C};
        static const uint8_t kHi[6] = {0x18, 0x19, 0x1A, 0x81, 0x83, 0x4D};
        uint8_t modes = 0;
        bool haveModes = readReg(0x0C, &modes);
        for (int i = 0; i < 6; ++i) {
            if (i == 3 && !(haveModes && (modes & (1 << 4)))) continue;
            if (i == 4 && !(haveModes && (modes & (1 << 5)))) continue;
            if (i == 5 && !(haveModes && (modes & (1 << 2)))) continue;
            uint8_t lo = 0, hi = 0;
            if (!readReg(kLo[i], &lo) || !readReg(kHi[i], &hi)) continue;
            anyOk = true;
            int count = (int)lo | ((int)hi << 8);
            if (count > 0x3F && count < 0xFFFF) rpms[i] = (int)(1.35e6 / (count * 2.0) + 0.5);
        }
    } else if (g_sioIsFintek) {
        static const uint8_t kFanRegs[4] = {0xA0, 0xB0, 0xC0, 0xD0};
        int nf = g_sioFanCount > 4 ? 4 : g_sioFanCount;
        for (int i = 0; i < nf; ++i) {
            in[0] = (ULONG64)g_sioIndexPort; in[1] = (ULONG64)kFanRegs[i];
            if (FAILED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0))) continue;
            in[0] = (ULONG64)g_sioDataPort;
            if (FAILED(g_lpc.Exec("ioctl_pio_inb", in, 1, out, 1))) continue;
            uint32_t hi = (uint32_t)out[0];
            in[0] = (ULONG64)g_sioIndexPort; in[1] = (ULONG64)(kFanRegs[i] + 1);
            if (FAILED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0))) continue;
            in[0] = (ULONG64)g_sioDataPort;
            if (FAILED(g_lpc.Exec("ioctl_pio_inb", in, 1, out, 1))) continue;
            uint32_t lo = (uint32_t)out[0];
            anyOk = true;
            int count = (int)((hi << 8) | lo);
            if (count > 0 && count < 0x0FFF) rpms[i] = (int)(1.5e6 / count + 0.5);
        }
    } else {
        static const int kFanRegs[7] = {0xB0, 0xB2, 0xB4, 0xB6, 0xB8, 0xBA, 0xCC};
        // bank 4
        in[0] = (ULONG64)g_sioIndexPort; in[1] = 0x4E;
        if (FAILED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0))) return -1;
        in[1] = 4;
        g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0);
        for (int i = 0; i < 7; ++i) {
            in[0] = (ULONG64)g_sioIndexPort; in[1] = (ULONG64)kFanRegs[i];
            if (FAILED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0))) continue;
            in[0] = (ULONG64)g_sioDataPort;
            if (FAILED(g_lpc.Exec("ioctl_pio_inb", in, 1, out, 1))) continue;
            uint32_t hi = (uint32_t)out[0];
            in[0] = (ULONG64)g_sioIndexPort; in[1] = (ULONG64)(kFanRegs[i] + 1);
            if (FAILED(g_lpc.Exec("ioctl_pio_outb", in, 2, nullptr, 0))) continue;
            in[0] = (ULONG64)g_sioDataPort;
            if (FAILED(g_lpc.Exec("ioctl_pio_inb", in, 1, out, 1))) continue;
            uint32_t lo = (uint32_t)out[0];
            anyOk = true;
            int count = (int)(((hi << 5) | (lo & 0x1F)) & 0x1FFF);
            if (count >= 0x15 && count < 0x1FFF) rpms[i] = (int)(1.35e6 / count + 0.5);
        }
    }
    if (!anyOk) return -1;
    int chosen = -1;
    if (rpms[g_cpuFanIndex] > 0) chosen = g_cpuFanIndex;
    else {
        for (int i = 0; i < 7; ++i) {
            if (rpms[i] > 0) { chosen = i; break; }
        }
    }
    static bool firstLog = true;
    if (firstLog) {
        firstLog = false;
        Log("Fans RPM: %d %d %d %d %d %d %d (chosen index %d)", rpms[0], rpms[1], rpms[2], rpms[3], rpms[4], rpms[5], rpms[6], chosen);
    }
    if (outIndex) *outIndex = chosen;
    return chosen >= 0 ? rpms[chosen] : 0;
}

void Publish(uint32_t flags, float temp, float tempLimit, float power, float fan, int fanIndex) {
    if (!g_shm) return;
    LONG seq = g_shm->seq;
    InterlockedIncrement(&g_shm->seq); // odd = writing
    MemoryBarrier();
    g_shm->magic = kShmMagic;
    g_shm->version = kShmVersion;
    g_shm->flags = flags;
    g_shm->cpuTemp = temp;
    g_shm->cpuTempLimit = tempLimit;
    g_shm->cpuPower = power;
    g_shm->cpuFanRpm = fan;
    g_shm->fanIndex = (uint32_t)(fanIndex < 0 ? 0xFFFFFFFFu : (uint32_t)fanIndex);
    g_shm->updatedTickMs = GetTickCount64();
    MemoryBarrier();
    InterlockedIncrement(&g_shm->seq); // even = stable
    (void)seq;
}

bool InitPawnIo() {
    if (!g_pawnioLib) {
        g_pawnioLib = LoadLibraryW(L"C:\\Program Files\\PawnIO\\PawnIOLib.dll");
        if (!g_pawnioLib) g_pawnioLib = LoadLibraryW(L"PawnIOLib.dll");
        if (!g_pawnioLib) { Log("PawnIOLib.dll not found (PawnIO not installed?)"); return false; }
        p_pawnio_open = (pawnio_open_t)GetProcAddress(g_pawnioLib, "pawnio_open");
        p_pawnio_load = (pawnio_load_t)GetProcAddress(g_pawnioLib, "pawnio_load");
        p_pawnio_execute = (pawnio_execute_t)GetProcAddress(g_pawnioLib, "pawnio_execute");
        p_pawnio_close = (pawnio_close_t)GetProcAddress(g_pawnioLib, "pawnio_close");
        if (!p_pawnio_open || !p_pawnio_load || !p_pawnio_execute || !p_pawnio_close) {
            Log("PawnIOLib exports missing");
            return false;
        }
    }
    g_pciMutex = OpenNamedMutex(L"Access_PCI");
    bool amdOk = false, intelOk = false;
    if (g_cpuVendor == CpuVendor::Intel) {
        intelOk = InitIntel();
    } else if (g_cpuVendor == CpuVendor::Amd) {
        amdOk = InitAmd();
    } else {
        amdOk = InitAmd();
        if (!amdOk) intelOk = InitIntel();
    }
    bool lpcOk = InitSuperIo();
    InitLaptopFanProvider();
    bool laptopOk = g_laptopFanReady;
    g_pawnReady = amdOk || intelOk || lpcOk || laptopOk;
    Log("PawnIO init: vendor=%s amd=%d intel=%d lpc=%d laptop=%d",
        g_cpuVendor == CpuVendor::Intel ? "Intel" : (g_cpuVendor == CpuVendor::Amd ? "AMD" : "Unknown"),
        amdOk ? 1 : 0, intelOk ? 1 : 0, lpcOk ? 1 : 0, laptopOk ? 1 : 0);
    return g_pawnReady;
}

void PollOnce() {
    uint32_t flags = 0;
    float temp = 0, tempLimit = g_tempLimit, power = 0, fan = 0;
    int fanIdx = -1;

    if (g_intel.h) {
        ScopedLock lock(g_pciMutex);
        float t = 0;
        if (ReadIntelTemp(&t)) {
            flags |= kFlagTemp;
            temp = t;
        }
        if (g_haveEnergyUnit) {
            uint64_t raw = 0;
            if (IntelReadMsr(IntelMsr::kPkgEnergyStatus, &raw)) {
                uint32_t cur = static_cast<uint32_t>(raw & 0xFFFFFFFFULL);
                ULONGLONG now = GetTickCount64();
                if (g_haveLastEnergy && now > g_lastEnergyTick) {
                    uint32_t delta = cur >= g_lastEnergy ? (cur - g_lastEnergy) : (0xFFFFFFFFu - g_lastEnergy + cur);
                    double dt = static_cast<double>(now - g_lastEnergyTick) / 1000.0;
                    double w = g_energyUnit * static_cast<double>(delta) / dt;
                    if (w >= 0.0 && w < 800.0) {
                        flags |= kFlagPower;
                        power = static_cast<float>(w);
                    }
                }
                g_lastEnergy = cur;
                g_lastEnergyTick = now;
                g_haveLastEnergy = true;
            }
        }
    }
    if (g_amd.h) {
        ScopedLock lock(g_pciMutex);
        ULONG64 in[1] = {Consts::kSmnCurTmp};
        ULONG64 out[1] = {};
        if (SUCCEEDED(g_amd.Exec("ioctl_read_smn", in, 1, out, 1))) {
            uint32_t raw = (uint32_t)out[0];
            bool offsetFlag = (raw & 0x80000u) != 0 || (raw & 0x30000u) == 0x30000u;
            double t = ((raw >> 21) * 125) * 0.001;
            if (offsetFlag) t -= 49.0;
            if (t > 5.0 && t < 125.0) { flags |= kFlagTemp; temp = (float)t; }
        }
        if (g_haveEnergyUnit) {
            ULONG64 eIn[1] = {Consts::kMsrPkgEnergy};
            ULONG64 eOut[1] = {};
            if (SUCCEEDED(g_amd.Exec("ioctl_read_msr", eIn, 1, eOut, 1))) {
                uint32_t cur = (uint32_t)(eOut[0] & 0xFFFFFFFFULL);
                ULONGLONG now = GetTickCount64();
                if (g_haveLastEnergy && now > g_lastEnergyTick) {
                    uint32_t delta = cur >= g_lastEnergy ? (cur - g_lastEnergy) : (0xFFFFFFFFu - g_lastEnergy + cur);
                    double dt = (double)(now - g_lastEnergyTick) / 1000.0;
                    double w = g_energyUnit * (double)delta / dt;
                    if (w >= 0.0 && w < 800.0) { flags |= kFlagPower; power = (float)w; }
                }
                g_lastEnergy = cur;
                g_lastEnergyTick = now;
                g_haveLastEnergy = true;
            }
        }
    }
    if (g_sioReady) {
        int idx = -1;
        int rpm = ReadFanRpm(&idx);
        if (rpm >= 0) {
            flags |= kFlagFan;
            fan = (float)rpm;
            fanIdx = idx;
        }
    }
    Publish(flags, temp, tempLimit, power, fan, fanIdx);
}

DWORD WINAPI WorkerProc(LPVOID) {
    Log("Worker started");
    int tick = 0;
    while (WaitForSingleObject(g_stopEvent, 0) != WAIT_OBJECT_0) {
        if (!g_pawnReady) {
            if (!InitPawnIo()) {
                if (WaitForSingleObject(g_stopEvent, 5000) == WAIT_OBJECT_0) break;
                continue;
            }
        }
        PollOnce();
        if ((tick % 30) == 0 && g_shm) {
            Log("State: flags=0x%X temp=%.1fC power=%.1fW fan=%.0fRPM(idx=%u)", g_shm->flags, g_shm->cpuTemp, g_shm->cpuPower, g_shm->cpuFanRpm, g_shm->fanIndex);
        }
        tick++;
        if (WaitForSingleObject(g_stopEvent, 1000) == WAIT_OBJECT_0) break;
    }
    Log("Worker stopped");
    return 0;
}

bool CreateSharedMemory() {
    SECURITY_DESCRIPTOR* sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;AU)", SDDL_REVISION_1, (PSECURITY_DESCRIPTOR*)&sd, nullptr)) {
        Log("ConvertStringSecurityDescriptor failed err=%lu", GetLastError());
        return false;
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;
    g_shmHandle = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(SharedSensors), kShmName);
    LocalFree(sd);
    if (!g_shmHandle) {
        Log("CreateFileMapping failed err=%lu", GetLastError());
        return false;
    }
    g_shm = (SharedSensors*)MapViewOfFile(g_shmHandle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedSensors));
    if (!g_shm) {
        Log("MapViewOfFile failed err=%lu", GetLastError());
        return false;
    }
    ZeroMemory(g_shm, sizeof(SharedSensors));
    g_shm->magic = kShmMagic;
    g_shm->version = kShmVersion;
    return true;
}

void WINAPI ServiceCtrlHandler(DWORD control) {
    switch (control) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            g_status.dwCurrentState = SERVICE_STOP_PENDING;
            SetServiceStatus(g_statusHandle, &g_status);
            if (g_stopEvent) SetEvent(g_stopEvent);
            break;
        case SERVICE_CONTROL_INTERROGATE:
        default:
            SetServiceStatus(g_statusHandle, &g_status);
            break;
    }
}

void WINAPI ServiceMain(DWORD, LPWSTR*) {
    g_statusHandle = RegisterServiceCtrlHandlerW(kServiceName, ServiceCtrlHandler);
    if (!g_statusHandle) return;
    ZeroMemory(&g_status, sizeof(g_status));
    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status.dwCurrentState = SERVICE_START_PENDING;
    g_status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    SetServiceStatus(g_statusHandle, &g_status);

    CreateDirectoryW(L"C:\\ProgramData\\TaskbarSysMon", nullptr);
    g_exeDir[0] = 0;
    GetModuleFileNameW(nullptr, g_exeDir, MAX_PATH);
    {
        wchar_t* slash = wcsrchr(g_exeDir, L'\\');
        if (slash) *slash = 0;
    }
    Log("Service starting (dir=%ls)", g_exeDir);

    if (!CreateSharedMemory()) {
        Log("Shared memory creation failed; stopping");
        g_status.dwCurrentState = SERVICE_STOPPED;
        g_status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
        g_status.dwServiceSpecificExitCode = 1;
        SetServiceStatus(g_statusHandle, &g_status);
        return;
    }
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_cpuVendor = DetectCpuVendor();
    g_tempLimit = DetectCpuTempLimit();
    g_status.dwCurrentState = SERVICE_RUNNING;
    SetServiceStatus(g_statusHandle, &g_status);

    g_workerThread = CreateThread(nullptr, 0, WorkerProc, nullptr, 0, nullptr);
    if (g_workerThread) WaitForSingleObject(g_workerThread, INFINITE);
    if (g_workerThread) CloseHandle(g_workerThread);
    g_workerThread = nullptr;

    if (g_amd.h) g_amd.Close();
    if (g_intel.h) g_intel.Close();
    if (g_lpc.h) g_lpc.Close();
    if (g_tpEc.h) g_tpEc.Close();
    if (g_dellSmm.h) g_dellSmm.Close();
    WmiDisconnect();
    if (g_tpEcMutex) { CloseHandle(g_tpEcMutex); g_tpEcMutex = nullptr; }
    if (g_shm) UnmapViewOfFile(g_shm);
    if (g_shmHandle) CloseHandle(g_shmHandle);
    if (g_stopEvent) CloseHandle(g_stopEvent);
    Log("Service stopped");

    g_status.dwCurrentState = SERVICE_STOPPED;
    g_status.dwWin32ExitCode = 0;
    SetServiceStatus(g_statusHandle, &g_status);
}

} // namespace

int wmain() {
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(kServiceName), ServiceMain},
        {nullptr, nullptr}
    };
    if (!StartServiceCtrlDispatcherW(table)) {
        // Launched from a console: keep it simple for manual debugging.
        CreateDirectoryW(L"C:\\ProgramData\\TaskbarSysMon", nullptr);
        g_exeDir[0] = 0;
        GetModuleFileNameW(nullptr, g_exeDir, MAX_PATH);
        wchar_t* slash = wcsrchr(g_exeDir, L'\\');
        if (slash) *slash = 0;
        Log("Run standalone (not via SCM)");
        if (!CreateSharedMemory()) return 1;
        g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        g_cpuVendor = DetectCpuVendor();
        g_tempLimit = DetectCpuTempLimit();
        WorkerProc(nullptr);
        return 0;
    }
    return 0;
}

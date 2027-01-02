// Taskbar SysMon v2 — TaskbarSysMonV2Widget.dll
//
// Native port of the Windhawk mod `windhawk/taskbar-sysmon.wh.cpp` (v1). It is
// loaded by TaskbarSysMonV2Bootstrap.dll inside the shell's explorer.exe process
// (no Windhawk involved) and creates the same layered capsule in the taskbar's
// DWM immersive band via CreateWindowInBand(ZBID_IMMERSIVE_NOTIFICATION).
//
// Differences from v1:
//  - Settings come from HKCU\Software\TaskbarSysMon (polled every second, applied live).
//  - Logging goes to %LOCALAPPDATA%\TaskbarSysMon\v2-widget.log.
//  - CPU temp/power/fan RPM still come from TaskbarSysMonSvc via shared memory
//    (Global\TaskbarSysMonSensors_v1); Core Temp remains a fallback.
//  - Started via exported TaskbarSysMonWidgetThread() instead of Windhawk entry points.
//
// Based on the MIT-licensed Windhawk mod "Taskbar Network Speed Indicator" by Narayan
// for the "mods as tools" launcher pattern and CreateWindowInBand usage.

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <oleauto.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <dxgi.h>
#include <oleacc.h>
#include <uiautomationclient.h>
#include <tlhelp32.h>
#include "TaskbarXaml.h"
#include "GpuVendorBackends.h"
#include "../common/log_util.h"
#include "../common/plugin_ipc.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace Gdiplus;

namespace {

// ============================================================================
// GUIDs (defined locally so the mod does not depend on ole32/uuid import libs)
// ============================================================================
const GUID kIID_IDXGIFactory1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
const GUID kCLSID_CUIAutomation = {0xff48dba4, 0x60ef, 0x4201, {0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e}};
const GUID kIID_IUIAutomation = {0x30cbe57d, 0xd9d0, 0x452a, {0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee}};

// ============================================================================
// v2 native logging (independent of Windhawk)
// ============================================================================
std::wstring V2LogFilePath() {
    std::wstring base = TsmResolveLogDir(reinterpret_cast<const void*>(&V2LogFilePath), L"v2-widget.log");
    return base.empty() ? base : base + L"\\v2-widget.log";
}

void V2Log(const wchar_t* fmt, ...) {
    std::wstring path = V2LogFilePath();
    if (path.empty()) return;
    TsmRotateLogIfNeeded(path);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"a, ccs=UTF-8") != 0 || !f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d.%03d [pid=%lu] ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
             GetCurrentProcessId());
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fputws(L"\n", f);
    fclose(f);
}

// ============================================================================
// Settings
// ============================================================================
const int kMetricCount = 6;          // temp, load, clock, power, fan, mem
const int kRotateColumn = kMetricCount; // sentinel column for the rotating cell

struct Settings {
    std::wstring placement = L"left";
    int lines = 2;
    bool showTemp = true;
    bool showLoad = true;
    bool showClock = true;
    bool showPower = true;
    bool showFan = true;
    bool showMem = true;
    bool fanPercent = false;
    bool memPercent = false;
    bool metricIcons = true;
    bool showGpu = true;
    int gpuIndex = 0;
    std::wstring itemOrder = L"temp,load,clock,power,fan,mem";
    int minVisible = 2;
    int rotateSeconds = 2;
    bool shiftTaskbarLeft = true; // right placement: left-align taskbar (Start/apps) to free the right slot
};

struct Config {
    int placement = 1; // 0 = left, 1 = right
    int lines = 2;
    bool showTemp = true;
    bool showLoad = true;
    bool showClock = true;
    bool showPower = true;
    bool showFan = true;
    bool showMem = true;
    bool fanPercent = false;
    bool memPercent = false;
    bool metricIcons = true;
    bool showGpu = true;
    int gpuIndex = 0;
    std::wstring itemOrder;
    int minVisible = 2;
    int rotateSeconds = 2;
    bool shiftTaskbarLeft = true;
};

std::mutex g_settingsMutex;
Settings g_settings;

Settings GetSettings() {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    return g_settings;
}

void LoadSettings() {
    Settings s;
    HKEY key = nullptr;
    bool haveKey = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\TaskbarSysMon", 0, KEY_READ, &key) == ERROR_SUCCESS;
    auto readInt = [&](const wchar_t* name, int def) -> int {
        if (!haveKey) return def;
        DWORD type = 0, data = 0, cb = sizeof(data);
        LONG rc = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb);
        if (rc == ERROR_SUCCESS && type == REG_DWORD) return static_cast<int>(data);
        if (rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
            wchar_t buf[64] = {};
            DWORD bcb = sizeof(buf), btype = 0;
            if (RegQueryValueExW(key, name, nullptr, &btype, reinterpret_cast<LPBYTE>(buf), &bcb) == ERROR_SUCCESS)
                return _wtoi(buf);
        }
        return def;
    };
    auto readStr = [&](const wchar_t* name, const wchar_t* def) -> std::wstring {
        if (!haveKey) return def;
        wchar_t buf[1024] = {};
        DWORD bcb = sizeof(buf), type = 0;
        if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bcb) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ)) {
            buf[ARRAYSIZE(buf) - 1] = 0;
            return buf;
        }
        return def;
    };
    s.placement = readStr(L"placement", L"left");
    if (s.placement != L"left") s.placement = L"right";
    s.lines = readInt(L"lines", 2) == 1 ? 1 : 2;
    s.showTemp = readInt(L"showTemp", 1) != 0;
    s.showLoad = readInt(L"showLoad", 1) != 0;
    s.showClock = readInt(L"showClock", 1) != 0;
    s.showPower = readInt(L"showPower", 1) != 0;
    s.showFan = readInt(L"showFan", 1) != 0;
    s.showMem = readInt(L"showMem", 1) != 0;
    s.fanPercent = readInt(L"fanPercent", 0) != 0;
    s.memPercent = readInt(L"memPercent", 0) != 0;
    s.metricIcons = readInt(L"metricIcons", 1) != 0;
    if (!(s.showTemp || s.showLoad || s.showClock || s.showPower || s.showFan || s.showMem)) s.showTemp = true;
    s.showGpu = readInt(L"showGpu", 1) != 0;
    s.gpuIndex = std::max(0, readInt(L"gpuIndex", 0));
    s.itemOrder = readStr(L"itemOrder", L"temp,load,clock,power,fan,mem");
    if (s.itemOrder.empty()) s.itemOrder = L"temp,load,clock,power,fan,mem";
    int mv = readInt(L"minVisible", 2);
    s.minVisible = (mv <= 0) ? 2 : std::clamp(mv, 1, kMetricCount);
    int rs = readInt(L"rotateSeconds", 2);
    s.rotateSeconds = (rs <= 0) ? 2 : std::clamp(rs, 1, 10);
    s.shiftTaskbarLeft = readInt(L"shiftTaskbarLeft", 1) != 0;
    if (haveKey) RegCloseKey(key);
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    g_settings = s;
}

std::vector<int> BuildOrder(const Config& cfg) {
    struct Entry { const wchar_t* name; int idx; bool enabled; };
    const Entry all[kMetricCount] = {
        {L"temp", 0, cfg.showTemp},
        {L"load", 1, cfg.showLoad},
        {L"clock", 2, cfg.showClock},
        {L"power", 3, cfg.showPower},
        {L"fan", 4, cfg.showFan},
        {L"mem", 5, cfg.showMem},
    };
    std::vector<int> order;
    auto addToken = [&](const std::wstring& tok) {
        if (tok.empty()) return;
        for (const auto& a : all) {
            if (a.enabled && _wcsicmp(tok.c_str(), a.name) == 0 &&
                std::find(order.begin(), order.end(), a.idx) == order.end()) {
                order.push_back(a.idx);
                break;
            }
        }
    };
    std::wstring tok;
    for (wchar_t ch : cfg.itemOrder) {
        if (ch == L',' || ch == L';' || iswspace(ch)) {
            addToken(tok);
            tok.clear();
        } else {
            tok.push_back(ch);
        }
    }
    addToken(tok);
    for (const auto& a : all) {
        if (a.enabled && std::find(order.begin(), order.end(), a.idx) == order.end()) order.push_back(a.idx);
    }
    if (order.empty()) order.push_back(0);
    return order;
}

// ============================================================================
// Metrics model
// ============================================================================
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
    bool hasMem = false;
    double memGB = 0.0;
    bool hasMemPercent = false;
    double memPercent = 0.0;
};

// ============================================================================
// Renderer (same capsule design as the standalone build)
// ============================================================================
enum class Level { Neutral, Good, Warn, High, Critical };

struct RenderData {
    Config cfg;
    DeviceMetrics cpu;
    DeviceMetrics gpu;
    int gpuCount = 0;
    int gpuSelected = 0;
    double scale = 1.0;
    bool lightTaskbar = false;
    std::vector<int> cols; // display columns: 0..5 = metric, kRotateColumn = rotating lower-priority cell
    int rotateMetric = 0;
    int rotateWidth = 60;
    int colW[kMetricCount] = {38, 30, 52, 40, 36, 56}; // temp, load, clock, power, fan, mem (logical px)
};

// The fan metric is hidden per device when that device exposes no fan sensor:
// if neither CPU nor GPU provides a fan reading, the column is removed from
// the layout; if only one row has a fan, the other row leaves the cell blank.
bool RowMetricAvailable(const RenderData& d, bool isCpu, int metric) {
    if (metric != 4) return true;
    if (isCpu) return d.cpu.hasFan;
    return d.gpu.present && d.gpu.hasFan;
}

const int kPadL2 = 4, kPadR2 = 4, kLabelW = 44, kGap2 = 5;
const int kPadL1 = 4, kPadR1 = 4;
const int kHeight2 = 44;
const int kHeight1 = 32;

struct Rgb { BYTE r, g, b; };
struct Palette {
    Rgb mint, amber, orange, red, neutral, dim, label, cpuLab, gpuLab;
    BYTE unitAlpha;
};
const Palette kPaletteDark{
    {0x46, 0xE3, 0xB7}, {0xFF, 0xCB, 0x61}, {0xFF, 0x9A, 0x62}, {0xFF, 0x61, 0x88},
    {0xF2, 0xF6, 0xFF}, {0x9A, 0xA6, 0xB8}, {0xF5, 0xF8, 0xFF},
    {0x8F, 0xD3, 0xFF}, {0xC9, 0xB8, 0xFF}, 178
};
const Palette kPaletteLight{
    {0x0B, 0x8F, 0x6F}, {0xA8, 0x62, 0x00}, {0xC2, 0x41, 0x0C}, {0xC8, 0x1E, 0x4F},
    {0x1F, 0x29, 0x37}, {0x6B, 0x72, 0x80}, {0x14, 0x1A, 0x22},
    {0x0B, 0x67, 0xB2}, {0x6D, 0x28, 0xD9}, 173
};

Rgb LevelRgb(Level l, const Palette& pal) {
    switch (l) {
        case Level::Good: return pal.mint;
        case Level::Warn: return pal.amber;
        case Level::High: return pal.orange;
        case Level::Critical: return pal.red;
        default: return pal.neutral;
    }
}

Color MakeColor(const Rgb& c, BYTE a = 255) { return Color(a, c.r, c.g, c.b); }

struct Cell {
    std::wstring num;
    std::wstring unit;
    Level level = Level::Neutral;
    bool missing = true;
};

double TempRatio(const DeviceMetrics& m) {
    if (!m.hasTemp) return 0.0;
    double limit = (m.tempLimitKnown && m.tempLimit > 0.0) ? m.tempLimit : (m.fanIsPercent ? 85.0 : 90.0);
    return m.temp / limit;
}

Level TempLevel(const DeviceMetrics& m) {
    if (!m.hasTemp) return Level::Neutral;
    double r = TempRatio(m);
    if (r > 0.92) return Level::Critical;
    if (r >= 0.85) return Level::High;
    if (r >= 0.75) return Level::Warn;
    return Level::Good;
}

Level LoadLevel(const DeviceMetrics& m) {
    if (!m.hasLoad) return Level::Neutral;
    if (m.load >= 90.0) return Level::Critical;
    if (m.load >= 70.0) return Level::Warn;
    return Level::Good;
}

Level PowerLevel(const DeviceMetrics& m) {
    if (!m.hasPower || !m.powerLimitKnown || m.powerLimit <= 0.0) return Level::Neutral;
    double r = m.power / m.powerLimit;
    if (r >= 0.90) return Level::Critical;
    if (r >= 0.70) return Level::Warn;
    return Level::Good;
}

Level FanLevel(const DeviceMetrics& m) {
    if (!m.hasFan) return Level::Neutral;
    if (m.hasTemp && TempRatio(m) >= 0.85 && m.fan < 0.5) return Level::Critical;
    return Level::Neutral;
}

std::wstring FmtInt(double v) {
    wchar_t b[32];
    swprintf(b, 32, L"%d", static_cast<int>(std::llround(v)));
    return b;
}

std::wstring FmtClock(double ghz) {
    wchar_t b[32];
    swprintf(b, 32, L"%.2f", ghz);
    return b;
}

std::wstring FmtMem(double gb) {
    wchar_t b[32];
    swprintf(b, 32, L"%.1f", gb);
    return b;
}

// Fan tach readings are RPM only for desktop Super I/O / laptop EC providers.
// The percentage view is a reference conversion (3000 RPM = 100%).
const double kFanMaxRpm = 3000.0;

double FanDisplayPercent(const DeviceMetrics& m) {
    double p = m.fanIsPercent ? m.fan : (m.fan / kFanMaxRpm * 100.0);
    if (p < 0.0) p = 0.0;
    if (p > 100.0) p = 100.0;
    return p;
}

void BuildCells(const DeviceMetrics& m, const Config& cfg, Cell out[kMetricCount]) {
    if (m.hasTemp && m.temp > -40.0 && m.temp < 200.0) {
        out[0] = {FmtInt(m.temp), L"°C", TempLevel(m), false};
    } else {
        out[0] = {L"—", L"", Level::Neutral, true};
    }
    if (m.hasLoad) {
        out[1] = {FmtInt(m.load), L"%", LoadLevel(m), false};
    } else {
        out[1] = {L"—", L"", Level::Neutral, true};
    }
    if (m.hasClock && m.clockGHz > 0.0) {
        out[2] = {FmtClock(m.clockGHz), L"GHz", Level::Neutral, false};
    } else {
        out[2] = {L"—", L"", Level::Neutral, true};
    }
    if (m.hasPower && m.power > 0.0) {
        out[3] = {FmtInt(m.power), L"W", PowerLevel(m), false};
    } else {
        out[3] = {L"—", L"", Level::Neutral, true};
    }
    if (m.hasFan) {
        if (m.fanIsPercent || cfg.fanPercent) {
            out[4] = {FmtInt(FanDisplayPercent(m)), L"%", FanLevel(m), false};
        } else {
            out[4] = {FmtInt(m.fan), L"RPM", FanLevel(m), false};
        }
    } else {
        out[4] = {L"—", L"", Level::Neutral, true};
    }
    if (m.hasMem && m.memGB >= 0.0) {
        if (cfg.memPercent && m.hasMemPercent) {
            out[5] = {FmtInt(m.memPercent), L"%", Level::Neutral, false};
        } else {
            out[5] = {FmtMem(m.memGB), L"GB", Level::Neutral, false};
        }
    } else {
        out[5] = {L"—", L"", Level::Neutral, true};
    }
}

struct Layout {
    int pw = 0, ph = 0;
    int logicalW = 0, logicalH = 0;
    bool twoLine = true;
    std::vector<int> cols; // 0..5 metric, kRotateColumn rotating cell
    std::vector<int> colW; // logical column widths (2-line)
    int rotMetric = 0;
    struct Seg { float x = 0, w = 0; };
    std::vector<Seg> g1, g2;
    float sepX = 0;
};

float AscentPx(Font& f) {
    FontFamily fam;
    if (f.GetFamily(&fam) != Ok) return f.GetSize() * 0.8f;
    UINT16 em = fam.GetEmHeight(f.GetStyle());
    UINT16 asc = fam.GetCellAscent(f.GetStyle());
    if (em == 0) return f.GetSize() * 0.8f;
    return f.GetSize() * static_cast<float>(asc) / static_cast<float>(em);
}

float MeasureW(Graphics& g, const std::wstring& s, Font& f) {
    if (s.empty()) return 0.0f;
    RectF r;
    g.MeasureString(s.c_str(), static_cast<INT>(s.size()), &f, PointF(0, 0), StringFormat::GenericTypographic(), &r);
    return r.Width;
}

void DrawTextBaseline(Graphics& g, const std::wstring& s, Font& f, const Color& col, float x, float baselineY) {
    if (s.empty()) return;
    SolidBrush br(col);
    g.DrawString(s.c_str(), static_cast<INT>(s.size()), &f, PointF(x, baselineY - AscentPx(f)),
                 StringFormat::GenericTypographic(), &br);
}

void AddRoundRect(GraphicsPath& path, float x, float y, float w, float h, float r) {
    if (r > h / 2) r = h / 2;
    if (r > w / 2) r = w / 2;
    float d = r * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

void DrawCpuIcon(Graphics& g, float x, float y, float size, const Rgb& rgb) {
    float u = size / 16.0f;
    Pen pen(MakeColor(rgb), 1.35f * u);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    GraphicsPath rect;
    AddRoundRect(rect, x + 3.2f * u, y + 3.2f * u, 9.6f * u, 9.6f * u, 1.6f * u);
    g.DrawPath(&pen, &rect);
    SolidBrush fill(MakeColor(rgb));
    GraphicsPath inner;
    AddRoundRect(inner, x + 6.0f * u, y + 6.0f * u, 4.0f * u, 4.0f * u, 0.7f * u);
    g.FillPath(&fill, &inner);
    const float pins[][4] = {
        {6, 1.6f, 6, 3.2f}, {10, 1.6f, 10, 3.2f},
        {6, 12.8f, 6, 14.4f}, {10, 12.8f, 10, 14.4f},
        {1.6f, 6, 3.2f, 6}, {1.6f, 10, 3.2f, 10},
        {12.8f, 6, 14.4f, 6}, {12.8f, 10, 14.4f, 10}
    };
    for (auto& p : pins) g.DrawLine(&pen, x + p[0] * u, y + p[1] * u, x + p[2] * u, y + p[3] * u);
}

void DrawGpuIcon(Graphics& g, float x, float y, float w, float h, const Rgb& rgb) {
    float ux = w / 18.0f, uy = h / 14.0f;
    float u = std::min(ux, uy);
    Pen pen(MakeColor(rgb), 1.35f * u);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    GraphicsPath rect;
    AddRoundRect(rect, x + 2.0f * ux, y + 2.4f * uy, 14.0f * ux, 9.2f * uy, 1.8f * u);
    g.DrawPath(&pen, &rect);
    g.DrawEllipse(&pen, x + 4.6f * ux, y + 4.8f * uy, 4.4f * u, 4.4f * u);
    g.DrawLine(&pen, x + 11.6f * ux, y + 5.2f * uy, x + 14.2f * ux, y + 5.2f * uy);
    g.DrawLine(&pen, x + 11.6f * ux, y + 7.0f * uy, x + 14.2f * ux, y + 7.0f * uy);
    g.DrawLine(&pen, x + 11.6f * ux, y + 8.8f * uy, x + 14.2f * ux, y + 8.8f * uy);
    g.DrawLine(&pen, x + 5.0f * ux, y + 11.6f * uy, x + 5.0f * ux, y + 13.0f * uy);
    g.DrawLine(&pen, x + 9.2f * ux, y + 11.6f * uy, x + 9.2f * ux, y + 13.0f * uy);
    g.DrawLine(&pen, x + 13.0f * ux, y + 11.6f * uy, x + 13.0f * ux, y + 13.0f * uy);
}

// Tiny metric-type icons: square fan (fan blades) and memory (RAM stick).
const float kMetricIconSize = 15.0f; // logical px (fan)
const float kMemoryIconW = 10.0f;   // logical px (RAM stick)
const float kMemoryIconH = 8.0f;
const float kMetricIconGap = 1.0f;
const int kFanIconPad = 16;
const int kMemoryIconPad = 12;
bool MetricIconEnabled(const Config& cfg, int metricIdx) {
    return cfg.metricIcons && (metricIdx == 4 || metricIdx == 5);
}

float MetricIconWidth(int metricIdx, float s) {
    if (metricIdx == 5) return kMemoryIconW * s;
    if (metricIdx == 4) return kMetricIconSize * s;
    return 0.0f;
}

float MetricPrefixWidth(int metricIdx, float s) {
    if (metricIdx == 5) return (kMemoryIconW + kMetricIconGap) * s;
    if (metricIdx == 4) return (kMetricIconSize + kMetricIconGap) * s;
    return 0.0f;
}

void DrawMemoryIcon(Graphics& g, float x, float centerY, float w, float h, const Color& col) {
    // Simplified RAM stick: rounded body + 3 chip blocks + 4 bottom pins.
    float ux = w / 30.0f, uy = h / 24.0f;
    float u = std::min(ux, uy);
    float y = centerY - h / 2.0f;
    Pen pen(col, 2.5f * u);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    GraphicsPath body;
    AddRoundRect(body, x + 3.0f * ux, y + 4.0f * uy, 24.0f * ux, 16.0f * uy, 2.5f * u);
    g.DrawPath(&pen, &body);
    SolidBrush br(col);
    for (int i = 0; i < 3; ++i) {
        float bx = x + (7.3f + i * 5.7f) * ux;
        GraphicsPath chip;
        AddRoundRect(chip, bx, y + 8.0f * uy, 3.6f * ux, 4.0f * uy, 0.5f * u);
        g.FillPath(&br, &chip);
    }
    for (int i = 0; i < 4; ++i) {
        float px = x + (7.3f + i * 4.85f) * ux;
        g.DrawLine(&pen, px, y + 20.0f * uy, px, y + 22.2f * uy);
    }
}

void DrawFanIcon(Graphics& g, float x, float y, float size, const Color& col) {
    // Simplified square ventilation fan from the reference: rounded square
    // housing + 4 corner screws + 4 solid teardrop blades + solid hub.
    float u = size / 24.0f;
    float cx = x + 12.0f * u, cy = y + 12.0f * u;
    Pen pen(col, 2.0f * u);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    GraphicsPath frame;
    AddRoundRect(frame, x + 2.5f * u, y + 2.5f * u, 19.0f * u, 19.0f * u, 3.5f * u);
    g.DrawPath(&pen, &frame);
    SolidBrush br(col);
    const float screw = 1.45f * u;
    g.FillEllipse(&br, x + 5.0f * u - screw, y + 5.0f * u - screw, screw * 2, screw * 2);
    g.FillEllipse(&br, x + 19.0f * u - screw, y + 5.0f * u - screw, screw * 2, screw * 2);
    g.FillEllipse(&br, x + 5.0f * u - screw, y + 19.0f * u - screw, screw * 2, screw * 2);
    g.FillEllipse(&br, x + 19.0f * u - screw, y + 19.0f * u - screw, screw * 2, screw * 2);
    for (int i = 0; i < 4; ++i) {
        GraphicsState st = g.Save();
        g.TranslateTransform(cx, cy);
        g.RotateTransform(static_cast<float>(45 + i * 90));
        GraphicsPath blade;
        blade.AddBezier(0.0f, -1.7f * u, 0.0f, -4.6f * u, 1.5f * u, -6.8f * u, 3.8f * u, -6.8f * u);
        blade.AddBezier(3.8f * u, -6.8f * u, 5.2f * u, -4.8f * u, 4.2f * u, -2.1f * u, 1.6f * u, -1.3f * u);
        blade.CloseFigure();
        g.FillPath(&br, &blade);
        g.Restore(st);
    }
    g.FillEllipse(&br, cx - 2.1f * u, cy - 2.1f * u, 4.2f * u, 4.2f * u);
}

void DrawMetricIcon(Graphics& g, int metricIdx, bool isCpu, float x, float centerY, float s, const Color& col) {
    if (metricIdx == 4) {
        float size = kMetricIconSize * s;
        DrawFanIcon(g, x, centerY - size / 2.0f, size, col);
    } else if (metricIdx == 5) {
        DrawMemoryIcon(g, x, centerY, kMemoryIconW * s, kMemoryIconH * s, col);
    }
}



class CapsuleRenderer {
public:
    CapsuleRenderer() {}
    ~CapsuleRenderer() { Destroy(); }

    void Measure(const RenderData& d, int* pw, int* ph) {
        Prepare(d);
        if (pw) *pw = layout_.pw;
        if (ph) *ph = layout_.ph;
    }

    bool Present(HWND hwnd, const RenderData& d, int x, int y) {
        Prepare(d);
        const int pw = layout_.pw, ph = layout_.ph;
        if (pw <= 0 || ph <= 0) return false;
        bool needScale = (sig_ != drawnSig_) || !bmp_ || surfW_ != pw || surfH_ != ph;
        if (needScale) {
            if (!EnsureSurface(pw, ph)) return false;
            Draw(d);
            drawnSig_ = sig_;
        }
        if (!needScale && presented_ && lastX_ == x && lastY_ == y) return true;
        if (!memDC_) return false;
        POINT ptDst{x, y};
        SIZE sz{pw, ph};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        BOOL ok = UpdateLayeredWindow(hwnd, nullptr, &ptDst, &sz, memDC_, &ptSrc, 0, &bf, ULW_ALPHA);
        if (ok) {
            presented_ = true;
            lastX_ = x;
            lastY_ = y;
        }
        return ok != FALSE;
    }

    void Destroy() {
        delete bmp_;
        bmp_ = nullptr;
        if (memDC_ && hOld_) { SelectObject(memDC_, hOld_); hOld_ = nullptr; }
        if (hDib_) { DeleteObject(hDib_); hDib_ = nullptr; }
        if (memDC_) { DeleteDC(memDC_); memDC_ = nullptr; }
        surfW_ = surfH_ = 0;
        presented_ = false;
        drawnSig_.clear();
        lastX_ = lastY_ = INT_MIN;
    }

private:
    HDC memDC_ = nullptr;
    HBITMAP hDib_ = nullptr;
    HGDIOBJ hOld_ = nullptr;
    Gdiplus::Bitmap* bmp_ = nullptr;
    int surfW_ = 0, surfH_ = 0;
    int lastX_ = INT_MIN, lastY_ = INT_MIN;
    bool presented_ = false;
    std::wstring drawnSig_;

    Cell cellsCpu_[kMetricCount], cellsGpu_[kMetricCount];
    std::wstring labelCpu_ = L"CPU", labelGpu_ = L"GPU";
    Layout layout_;
    std::wstring sig_;

    bool EnsureSurface(int w, int h) {
        if (bmp_ && surfW_ == w && surfH_ == h) return true;
        Destroy();
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC screen = GetDC(nullptr);
        memDC_ = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!memDC_) return false;
        void* bits = nullptr;
        hDib_ = CreateDIBSection(memDC_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!hDib_ || !bits) { Destroy(); return false; }
        hOld_ = SelectObject(memDC_, hDib_);
        bmp_ = new Gdiplus::Bitmap(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
        if (!bmp_ || bmp_->GetLastStatus() != Ok) { Destroy(); return false; }
        surfW_ = w;
        surfH_ = h;
        presented_ = false;
        return true;
    }

    void Prepare(const RenderData& d) {
        BuildCells(d.cpu, d.cfg, cellsCpu_);
        BuildCells(d.gpu, d.cfg, cellsGpu_);
        labelCpu_ = L"CPU";
        if (d.gpuCount > 1 && d.gpuSelected >= 0) {
            wchar_t b[16];
            swprintf(b, 16, L"GPU%d", d.gpuSelected + 1);
            labelGpu_ = b;
        } else {
            labelGpu_ = L"GPU";
        }

        Layout lo;
        lo.twoLine = (d.cfg.lines != 1);
        lo.cols = d.cols;
        if (lo.cols.empty()) lo.cols.push_back(0);
        lo.rotMetric = std::clamp(d.rotateMetric, 0, kMetricCount - 1);

        double s = d.scale > 0.25 ? d.scale : 1.0;

        if (lo.twoLine) {
            lo.logicalH = kHeight2;
            int w = kPadL2 + kLabelW + kGap2;
            lo.colW.clear();
            for (size_t i = 0; i < lo.cols.size(); ++i) {
                int ci = lo.cols[i];
                int cw = (ci < kMetricCount) ? d.colW[ci] : d.rotateWidth;
                lo.colW.push_back(cw);
                w += cw;
                if (i + 1 < lo.cols.size()) w += kGap2;
            }
            w += kPadR2;
            lo.logicalW = w;
            lo.pw = static_cast<int>(std::lround(w * s));
            lo.ph = static_cast<int>(std::lround(lo.logicalH * s));
        } else {
            lo.logicalH = kHeight1;
            Bitmap scratch(1, 1, PixelFormat32bppPARGB);
            Graphics g(&scratch);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            FontFamily fam(L"Segoe UI");
            const float fTemp = 16.0f * (float)s, fLoad = 14.5f * (float)s, fClock = 13.0f * (float)s,
                        fPower = 13.5f * (float)s, fFan = 12.5f * (float)s, fMem = 13.5f * (float)s,
                        fUnit = 8.0f * (float)s, fLabel = 9.0f * (float)s;
            Font numFonts[kMetricCount] = {
                Font(&fam, fTemp, FontStyleBold, UnitPixel),
                Font(&fam, fLoad, FontStyleBold, UnitPixel),
                Font(&fam, fClock, FontStyleBold, UnitPixel),
                Font(&fam, fPower, FontStyleBold, UnitPixel),
                Font(&fam, fFan, FontStyleBold, UnitPixel),
                Font(&fam, fMem, FontStyleBold, UnitPixel)
            };
            Font unitFont(&fam, fUnit, FontStyleBold, UnitPixel);
            Font labelFont(&fam, fLabel, FontStyleBold, UnitPixel);
            float unitGap = 1.4f * (float)s;
            float innerGap = 4.0f * (float)s;
            float iconW = 13.0f * (float)s;
            float iconGap = 2.5f * (float)s;
            const float rotCellW = d.rotateWidth * (float)s;

            auto buildGroup = [&](bool isCpu, const std::wstring& label, const Cell* cells,
                                  std::vector<Layout::Seg>& segs, float startX) -> float {
                segs.clear();
                float lw = iconW + iconGap + MeasureW(g, label, labelFont);
                segs.push_back({startX, lw});
                float cur = startX + lw;
                for (size_t i = 0; i < lo.cols.size(); ++i) {
                    int ci = lo.cols[i];
                    int cellIdx = (ci < kMetricCount) ? ci : lo.rotMetric;
                    if (!RowMetricAvailable(d, isCpu, cellIdx)) {
                        segs.push_back({cur, 0.0f});
                        continue;
                    }
                    const Cell& c = cells[cellIdx];
                    float w;
                    if (ci < kMetricCount) {
                        w = MeasureW(g, c.num, numFonts[ci]);
                        if (!c.unit.empty()) w += unitGap + MeasureW(g, c.unit, unitFont);
                        if (!c.missing && MetricIconEnabled(d.cfg, ci)) {
                            w += MetricPrefixWidth(ci, (float)s);
                        }
                    } else {
                        w = rotCellW;
                    }
                    cur += innerGap;
                    segs.push_back({cur, w});
                    cur += w;
                }
                return cur - startX;
            };

            float padL = kPadL1 * (float)s, padR = kPadR1 * (float)s, sepGap = 8.0f * (float)s;
            std::vector<Layout::Seg> g1, g2;
            const bool showGpu = d.gpu.present;
            float w1 = buildGroup(true, labelCpu_, cellsCpu_, g1, 0.0f);
            float w2 = 0.0f;
            if (showGpu) w2 = buildGroup(false, labelGpu_, cellsGpu_, g2, 0.0f);
            float total = padL + w1 + (showGpu ? sepGap + 1.0f * (float)s + sepGap + w2 : 0.0f) + padR;
            lo.pw = static_cast<int>(std::ceil(total));
            lo.ph = static_cast<int>(std::lround(lo.logicalH * s));
            lo.sepX = padL + w1 + sepGap;
            buildGroup(true, labelCpu_, cellsCpu_, lo.g1, padL);
            if (showGpu) buildGroup(false, labelGpu_, cellsGpu_, lo.g2, lo.sepX + 1.0f * (float)s + sepGap);
            lo.logicalW = static_cast<int>(std::lround(lo.pw / s));
        }
        layout_ = lo;

        std::wstring sg;
        sg.reserve(256);
        auto addCell = [&](const Cell& c) {
            sg += c.num; sg += L'|'; sg += c.unit; sg += L'|';
            sg += static_cast<wchar_t>(L'0' + static_cast<int>(c.level));
            sg += c.missing ? L'1' : L'0';
        };
        sg += labelCpu_; sg += L'/'; sg += labelGpu_; sg += L'#';
        for (int i = 0; i < kMetricCount; ++i) addCell(cellsCpu_[i]);
        sg += L'#';
        for (int i = 0; i < kMetricCount; ++i) addCell(cellsGpu_[i]);
        wchar_t tail[224];
        std::wstring colSig;
        for (int ci : lo.cols) { colSig += std::to_wstring(ci); colSig += L','; }
        swprintf(tail, 224, L"#%d.%d.%d.%d.%d.%d.%d.%d|%d|%d|%d|%d|%d|%d|%d|%d|%d",
                 d.cfg.lines, d.cfg.showTemp ? 1 : 0, d.cfg.showLoad ? 1 : 0, d.cfg.showClock ? 1 : 0,
                 d.cfg.showPower ? 1 : 0, d.cfg.showFan ? 1 : 0, d.cfg.showMem ? 1 : 0, d.gpuCount > 1 ? 1 : 0,
                 static_cast<int>(std::lround(s * 1000.0)), lo.pw, lo.ph, static_cast<int>(lo.cols.size()),
                 d.gpuSelected, lo.rotMetric, d.rotateWidth, d.lightTaskbar ? 1 : 0, d.gpu.present ? 1 : 0);
        sg += tail;
        sg += L'@';
        sg += colSig;
        sig_ = sg;
    }

    void DrawValue2(Graphics& g, int metricIdx, bool isCpu, Font& numFont, Font& unitFont, const Cell& c,
                    float colLeft, float colRight, float baseline, float unitGap, const Palette& pal, float s,
                    const Config& cfg) {
        Rgb rgb = c.missing ? pal.dim : LevelRgb(c.level, pal);
        float wNum = MeasureW(g, c.num, numFont);
        float wUnit = c.unit.empty() ? 0.0f : MeasureW(g, c.unit, unitFont);
        bool showIcon = !c.missing && MetricIconEnabled(cfg, metricIdx);
        float tx = 0.0f;
        if (showIcon) {
            // Fixed icon column for CPU/GPU alignment, with the number directly
            // after the icon (left-aligned group) so they stay visually paired.
            DrawMetricIcon(g, metricIdx, isCpu, colLeft, baseline - 5.25f * s, s, MakeColor(rgb, 225));
            tx = colLeft + MetricIconWidth(metricIdx, s) + kMetricIconGap * s;
        } else {
            float total = wNum + (c.unit.empty() ? 0.0f : unitGap + wUnit);
            tx = colRight - total;
        }
        DrawTextBaseline(g, c.num, numFont, MakeColor(rgb), tx, baseline);
        if (!c.unit.empty()) {
            DrawTextBaseline(g, c.unit, unitFont, MakeColor(rgb, pal.unitAlpha), tx + wNum + unitGap, baseline);
        }
    }

    void DrawValueInline(Graphics& g, int metricIdx, bool isCpu, Font& numFont, Font& unitFont, const Cell& c,
                         float x, float baseline, float unitGap, const Palette& pal, float s, const Config& cfg) {
        Rgb rgb = c.missing ? pal.dim : LevelRgb(c.level, pal);
        bool showIcon = !c.missing && MetricIconEnabled(cfg, metricIdx);
        float tx = x;
        if (showIcon) {
            DrawMetricIcon(g, metricIdx, isCpu, x, baseline - 5.25f * s, s, MakeColor(rgb, 225));
            tx = x + MetricIconWidth(metricIdx, s) + kMetricIconGap * s;
        }
        DrawTextBaseline(g, c.num, numFont, MakeColor(rgb), tx, baseline);
        if (!c.unit.empty()) {
            float wNum = MeasureW(g, c.num, numFont);
            DrawTextBaseline(g, c.unit, unitFont, MakeColor(rgb, pal.unitAlpha), tx + wNum + unitGap, baseline);
        }
    }

    void Draw(const RenderData& d) {
        const int pw = layout_.pw, ph = layout_.ph;
        if (!bmp_) return;
        Graphics g(bmp_);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.Clear(Color(0, 0, 0, 0));

        const float s = (d.scale > 0.25 ? static_cast<float>(d.scale) : 1.0f);
        const Palette& pal = d.lightTaskbar ? kPaletteLight : kPaletteDark;

        // No background pill or border: the metrics sit directly on the taskbar
        // surface, with the same text color / theme as native taskbar items.

        FontFamily fam(L"Segoe UI");

        if (layout_.twoLine) {
            Font fTemp(&fam, 17.0f * s, FontStyleBold, UnitPixel);
            Font fLoad(&fam, 15.0f * s, FontStyleBold, UnitPixel);
            Font fClock(&fam, 13.5f * s, FontStyleBold, UnitPixel);
            Font fPower(&fam, 14.5f * s, FontStyleBold, UnitPixel);
            Font fFan(&fam, 13.5f * s, FontStyleBold, UnitPixel);
            Font fMem(&fam, 13.5f * s, FontStyleBold, UnitPixel);
            Font fUnit(&fam, 9.0f * s, FontStyleBold, UnitPixel);
            Font fTempUnit(&fam, 9.5f * s, FontStyleBold, UnitPixel);
            Font fLabel(&fam, 9.5f * s, FontStyleBold, UnitPixel);
            Font* numFonts[kMetricCount] = {&fTemp, &fLoad, &fClock, &fPower, &fFan, &fMem};
            Font* unitFonts[kMetricCount] = {&fTempUnit, &fUnit, &fUnit, &fUnit, &fUnit, &fUnit};
            const float unitGap = 1.6f * s;

            const bool showGpu = d.gpu.present;
            const int rowCount = showGpu ? 2 : 1;
            for (int row = 0; row < rowCount; ++row) {
                const bool isCpu = (row == 0);
                const Cell* cells = isCpu ? cellsCpu_ : cellsGpu_;
                float rowCenter = (showGpu ? (row == 0 ? 12.25f : 31.75f) : 22.0f) * s;
                float baseline = rowCenter + 5.85f * s;

                float lx = kPadL2 * s;
                float iconSize = 14.0f * s;
                float iy = rowCenter - iconSize / 2.0f;
                const Rgb& labRgb = isCpu ? pal.cpuLab : pal.gpuLab;
                if (isCpu) DrawCpuIcon(g, lx, iy, iconSize, labRgb);
                else DrawGpuIcon(g, lx - 0.5f * s, rowCenter - 6.75f * s, 15.5f * s, 13.5f * s, labRgb);
                float labelX = lx + 15.5f * s + 2.5f * s;
                DrawTextBaseline(g, isCpu ? labelCpu_ : labelGpu_, fLabel, MakeColor(pal.label), labelX, baseline);

                float cx = (kPadL2 + kLabelW + kGap2) * s;
                for (size_t i = 0; i < layout_.cols.size(); ++i) {
                    int ci = layout_.cols[i];
                    int cellIdx = (ci < kMetricCount) ? ci : layout_.rotMetric;
                    float cw = layout_.colW[i] * s;
                    if (RowMetricAvailable(d, isCpu, cellIdx)) {
                        DrawValue2(g, cellIdx, isCpu, *numFonts[cellIdx], *unitFonts[cellIdx], cells[cellIdx],
                                   cx, cx + cw, baseline, unitGap, pal, s, d.cfg);
                    }
                    cx += cw + kGap2 * s;
                }
            }
        } else {
            Font fTemp(&fam, 16.0f * s, FontStyleBold, UnitPixel);
            Font fLoad(&fam, 14.5f * s, FontStyleBold, UnitPixel);
            Font fClock(&fam, 13.0f * s, FontStyleBold, UnitPixel);
            Font fPower(&fam, 13.5f * s, FontStyleBold, UnitPixel);
            Font fFan(&fam, 12.5f * s, FontStyleBold, UnitPixel);
            Font fMem(&fam, 13.0f * s, FontStyleBold, UnitPixel);
            Font fUnit(&fam, 8.0f * s, FontStyleBold, UnitPixel);
            Font fLabel(&fam, 9.0f * s, FontStyleBold, UnitPixel);
            Font* numFonts[kMetricCount] = {&fTemp, &fLoad, &fClock, &fPower, &fFan, &fMem};
            const float unitGap = 1.4f * s;
            const float centerY = 16.0f * s;
            const float baseline = centerY + 5.6f * s;

            auto drawGroup = [&](bool isCpu, const std::vector<Layout::Seg>& segs) {
                const Cell* cells = isCpu ? cellsCpu_ : cellsGpu_;
                const Rgb& labRgb = isCpu ? pal.cpuLab : pal.gpuLab;
                float iconSize = 13.0f * s;
                float iy = centerY - iconSize / 2.0f;
                if (!segs.empty()) {
                    if (isCpu) DrawCpuIcon(g, segs[0].x, iy, iconSize, labRgb);
                    else DrawGpuIcon(g, segs[0].x - 0.5f * s, centerY - 6.5f * s, 15.0f * s, 13.0f * s, labRgb);
                    float labelX = segs[0].x + 13.0f * s + 3.0f * s;
                    DrawTextBaseline(g, isCpu ? labelCpu_ : labelGpu_, fLabel, MakeColor(pal.label), labelX, baseline);
                }
                for (size_t i = 0; i < layout_.cols.size() && i + 1 < segs.size(); ++i) {
                    int ci = layout_.cols[i];
                    int cellIdx = (ci < kMetricCount) ? ci : layout_.rotMetric;
                    if (!RowMetricAvailable(d, isCpu, cellIdx)) continue;
                    DrawValueInline(g, cellIdx, isCpu, *numFonts[cellIdx], fUnit, cells[cellIdx],
                                    segs[i + 1].x, baseline, unitGap, pal, s, d.cfg);
                }
            };
            drawGroup(true, layout_.g1);
            if (d.gpu.present) {
                Pen sepPen(MakeColor(pal.dim, 140), std::max(1.0f, 1.0f * s));
                g.DrawLine(&sepPen, layout_.sepX + 0.5f * s, centerY - 8.5f * s, layout_.sepX + 0.5f * s, centerY + 8.5f * s);
                drawGroup(false, layout_.g2);
            }
        }
    }
};

// ============================================================================
// Sensors (CPU: Win32 + PDH + Core Temp shared memory; GPU: NVML + DXGI list)
// ============================================================================
struct GpuSummary {
    std::wstring name;
    std::wstring key;
    std::wstring vendor;
    double memTotalGB = 0.0;
};

namespace sensors {

// ---- NVML
typedef int nvmlReturn_t;
typedef void* nvmlDevice_t;
struct nvmlUtilization_t { unsigned int gpu; unsigned int memory; };
struct nvmlMemory_t { unsigned long long total; unsigned long long free; unsigned long long used; };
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
    nvmlReturn_t (*getMemoryInfo)(nvmlDevice_t, nvmlMemory_t*) = nullptr;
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
        Resolve("nvmlDeviceGetMemoryInfo", getMemoryInfo);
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
inline uint32_t ReadU32(const unsigned char* p, size_t off) {
    uint32_t v = 0;
    memcpy(&v, p + off, sizeof(v));
    return v;
}

// Vendor-neutral fallback GPU utilization using Windows' GPU Engine PDH
// counters (works for AMD / Intel / NVIDIA with WDDM 2.0+ drivers). Used only
// when the selected vendor backend does not provide a load value.
class GpuUsagePdh {
public:
    ~GpuUsagePdh() { Unload(); }

    void Unload() {
        if (query_) {
            PdhCloseQuery(query_);
            query_ = nullptr;
        }
        counter_ = nullptr;
        initialized_ = false;
    }

    bool Poll(uint64_t luidKey, double* outLoad) {
        if (!Ensure()) return false;
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) return false;

        for (int attempt = 0; attempt < 3; ++attempt) {
            DWORD size = 0;
            DWORD count = 0;
            PDH_STATUS st = PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE, &size, &count, nullptr);
            if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || size == 0 || count == 0) return false;
            std::vector<BYTE> buf(size);
            PDH_FMT_COUNTERVALUE_ITEM_W* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
            st = PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE, &size, &count, items);
            if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA)) continue;
            if (st != ERROR_SUCCESS) return false;

            std::map<std::wstring, double> perEngine;
            for (DWORD i = 0; i < count; ++i) {
                PDH_FMT_COUNTERVALUE& fv = items[i].FmtValue;
                if (fv.CStatus != PDH_CSTATUS_VALID_DATA && fv.CStatus != PDH_CSTATUS_NEW_DATA) continue;
                const wchar_t* name = items[i].szName;
                if (!name) continue;
                const wchar_t* p = wcsstr(name, L"luid_0x");
                if (!p) continue;
                unsigned int hi = 0, lo = 0;
                if (swscanf_s(p, L"luid_0x%x_0x%x", &hi, &lo) != 2) continue;
                uint64_t key = (static_cast<uint64_t>(hi) << 32) | static_cast<uint64_t>(lo);
                if (key != luidKey) continue;
                double v = fv.doubleValue;
                if (!std::isfinite(v) || v < 0.0) continue;
                perEngine[std::wstring(p)] += v;
            }
            if (perEngine.empty()) return false;
            double best = 0.0;
            for (const auto& kv : perEngine) {
                if (kv.second > best) best = kv.second;
            }
            if (outLoad) *outLoad = std::min(100.0, std::max(0.0, best));
            return true;
        }
        return false;
    }

private:
    bool Ensure() {
        if (initialized_) return counter_ != nullptr;
        initialized_ = true;
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) {
            query_ = nullptr;
            return false;
        }
        if (PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter_) != ERROR_SUCCESS) {
            PdhCloseQuery(query_);
            query_ = nullptr;
            counter_ = nullptr;
            return false;
        }
        return true;
    }

    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    bool initialized_ = false;
};

// GPU dedicated/shared memory usage from Windows' GPU Adapter Memory counters.
// Dedicated Usage is VRAM; Shared Usage covers UMA/iGPU memory. Used when the
// vendor API path (NVIDIA NVML) does not provide memory usage.
class GpuMemoryPdh {
public:
    ~GpuMemoryPdh() { Unload(); }

    void Unload() {
        if (query_) {
            PdhCloseQuery(query_);
            query_ = nullptr;
        }
        dedicated_ = nullptr;
        shared_ = nullptr;
        initialized_ = false;
    }

    bool Poll(uint64_t luidKey, double* outGB) {
        if (!Ensure()) return false;
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) return false;
        double bytes = 0.0;
        bool any = false;
        double v = 0.0;
        if (dedicated_ && ReadCounter(dedicated_, luidKey, &v)) {
            bytes += v;
            any = true;
        }
        if (shared_ && ReadCounter(shared_, luidKey, &v)) {
            bytes += v;
            any = true;
        }
        if (!any) return false;
        if (outGB) *outGB = bytes / (1024.0 * 1024.0 * 1024.0);
        return true;
    }

private:
    static bool ReadCounter(PDH_HCOUNTER counter, uint64_t luidKey, double* outBytes) {
        for (int attempt = 0; attempt < 3; ++attempt) {
            DWORD size = 0;
            DWORD count = 0;
            PDH_STATUS st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, nullptr);
            if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || size == 0 || count == 0) return false;
            std::vector<BYTE> buf(size);
            PDH_FMT_COUNTERVALUE_ITEM_W* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
            st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, items);
            if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA)) continue;
            if (st != ERROR_SUCCESS) return false;
            double sum = 0.0;
            bool found = false;
            for (DWORD i = 0; i < count; ++i) {
                PDH_FMT_COUNTERVALUE& fv = items[i].FmtValue;
                if (fv.CStatus != PDH_CSTATUS_VALID_DATA && fv.CStatus != PDH_CSTATUS_NEW_DATA) continue;
                const wchar_t* name = items[i].szName;
                if (!name) continue;
                const wchar_t* p = wcsstr(name, L"luid_0x");
                if (!p) continue;
                unsigned int hi = 0, lo = 0;
                if (swscanf_s(p, L"luid_0x%x_0x%x", &hi, &lo) != 2) continue;
                uint64_t key = (static_cast<uint64_t>(hi) << 32) | static_cast<uint64_t>(lo);
                if (key != luidKey) continue;
                double v = fv.doubleValue;
                if (!std::isfinite(v) || v < 0.0) continue;
                sum += v;
                found = true;
            }
            if (!found) return false;
            if (outBytes) *outBytes = sum;
            return true;
        }
        return false;
    }

    bool Ensure() {
        if (initialized_) return query_ != nullptr;
        initialized_ = true;
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) {
            query_ = nullptr;
            return false;
        }
        if (PdhAddEnglishCounterW(query_, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &dedicated_) != ERROR_SUCCESS) {
            dedicated_ = nullptr;
        }
        if (PdhAddEnglishCounterW(query_, L"\\GPU Adapter Memory(*)\\Shared Usage", 0, &shared_) != ERROR_SUCCESS) {
            shared_ = nullptr;
        }
        if (!dedicated_ && !shared_) {
            PdhCloseQuery(query_);
            query_ = nullptr;
            return false;
        }
        return true;
    }

    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER dedicated_ = nullptr;
    PDH_HCOUNTER shared_ = nullptr;
    bool initialized_ = false;
};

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

} // namespace sensors

class SensorEngine {
public:
    SensorEngine() : m_(new Impl()) {}
    ~SensorEngine() { delete m_; }
    void Init() { m_->InitCpu(); m_->RefreshGpus(); }
    void Poll() { m_->PollCpu(); m_->PollGpu(); m_->tick++; }
    const DeviceMetrics& Cpu() const { return m_->cpu; }
    const DeviceMetrics& Gpu() const { return m_->gpu; }
    const std::vector<GpuSummary>& Gpus() const { return m_->gpus; }
    int SelectedGpuIndex() const { return m_->selected; }
    void SelectGpu(const std::wstring& key, int fallbackIndex) { m_->SelectGpu(key, fallbackIndex); }

private:
    struct Impl {
        DeviceMetrics cpu;
        ULONGLONG prevIdle = 0, prevKernel = 0, prevUser = 0;
        bool haveSysTimes = false;
        PDH_HQUERY pdhQuery = nullptr;
        PDH_HCOUNTER pdhPerf = nullptr;
        double baseMhz = 0.0;
        HANDLE ctMap = nullptr;
        const unsigned char* ctPtr = nullptr;
        DWORD lastCtCheckTick = 0;
        unsigned tick = 0;

        DeviceMetrics gpu;
        sensors::NvmlApi nvml;
        gpuvendor::AmdBackend amd;
        gpuvendor::IntelBackend intel;
        sensors::GpuUsagePdh gpuUsage;
        sensors::GpuMemoryPdh gpuMemory;
        std::vector<GpuSummary> gpus;
        std::vector<sensors::nvmlDevice_t> handles;
        std::vector<int> amdIndices;
        std::vector<void*> intelHandles;
        std::vector<uint64_t> adapterLuidKeys;
        int selected = -1;
        bool gpuMetricsLogged = false;

        ~Impl() {
            if (pdhQuery) PdhCloseQuery(pdhQuery);
            ReleaseCoreTemp();
            nvml.Unload();
            amd.Shutdown();
            intel.Shutdown();
            gpuUsage.Unload();
            gpuMemory.Unload();
        }

        void ReleaseCoreTemp() {
            if (ctPtr) UnmapViewOfFile(ctPtr);
            if (ctMap) CloseHandle(ctMap);
            ctPtr = nullptr;
            ctMap = nullptr;
        }

        static bool IsCoreTempRunning() {
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap == INVALID_HANDLE_VALUE) return false;
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            bool found = false;
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (_wcsicmp(pe.szExeFile, L"CoreTemp.exe") == 0 ||
                        _wcsicmp(pe.szExeFile, L"Core Temp.exe") == 0 ||
                        _wcsicmp(pe.szExeFile, L"CoreTemp64.exe") == 0) {
                        found = true;
                        break;
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
            return found;
        }

        bool OpenCoreTemp() {
            if (ctPtr) return true;
            HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, L"CoreTempMappingObjectEx");
            if (!h) return false;
            void* v = MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
            if (!v) { CloseHandle(h); return false; }
            ctMap = h;
            ctPtr = static_cast<const unsigned char*>(v);
            return true;
        }

        // Core Temp's shared memory stays alive as long as we hold a mapping
        // handle, with frozen last values after Core Temp exits. Only use it
        // while the Core Temp process is actually running.
        void UpdateCoreTemp() {
            DWORD now = GetTickCount();
            if (lastCtCheckTick != 0 && now - lastCtCheckTick < 2000) return;
            lastCtCheckTick = now;
            bool running = IsCoreTempRunning();
            if (!running) {
                if (ctPtr) {
                    ReleaseCoreTemp();
                    V2Log(L"Core Temp is not running; released stale Core Temp mapping");
                }
                return;
            }
            if (!ctPtr) OpenCoreTemp();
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
            SYSTEM_INFO si{};
            GetSystemInfo(&si);
            UINT n = std::min<UINT>(si.dwNumberOfProcessors, 256);
            auto fn = sensors::GetPowerInfoFn();
            if (n > 0 && fn) {
                ULONG sz = n * sizeof(sensors::ProcPowerInfo);
                std::vector<sensors::ProcPowerInfo> pn(n);
                if (fn(11, nullptr, 0, pn.data(), sz) == 0 && pn[0].MaxMhz > 0) {
                    baseMhz = static_cast<double>(pn[0].MaxMhz);
                }
            }
            if (baseMhz <= 0.0) baseMhz = 3000.0;
            UpdateCoreTemp();
        }

        void PollCpu() {
            cpu.present = true;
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

            MEMORYSTATUSEX ms{};
            ms.dwLength = sizeof(ms);
            if (GlobalMemoryStatusEx(&ms) && ms.ullTotalPhys > 0) {
                unsigned long long used = ms.ullTotalPhys > ms.ullAvailPhys ? ms.ullTotalPhys - ms.ullAvailPhys : 0;
                cpu.hasMem = true;
                cpu.memGB = static_cast<double>(used) / (1024.0 * 1024.0 * 1024.0);
                cpu.hasMemPercent = true;
                cpu.memPercent = 100.0 * static_cast<double>(used) / static_cast<double>(ms.ullTotalPhys);
            } else {
                cpu.hasMem = false;
                cpu.memGB = 0.0;
                cpu.hasMemPercent = false;
                cpu.memPercent = 0.0;
            }

            UpdateCoreTemp();

            cpu.hasTemp = false;
            cpu.tempLimitKnown = false;
            cpu.hasPower = false;
            cpu.powerLimitKnown = false;
            double ctFreqMhz = 0.0;

            if (ctPtr) {
                uint32_t coreCnt = sensors::ReadU32(ctPtr, 1536);
                if (coreCnt >= 1 && coreCnt <= 64) {
                    float maxT = -1000.0f;
                    bool tempsOk = true;
                    for (uint32_t c = 0; c < coreCnt; ++c) {
                        float t = sensors::ReadF32(ctPtr, 1544 + c * 4);
                        if (t < -40.0f || t > 150.0f) { tempsOk = false; break; }
                        if (t > maxT) maxT = t;
                    }
                    if (tempsOk) {
                        cpu.hasTemp = true;
                        cpu.temp = maxT;
                    }
                }
                uint32_t tj = sensors::ReadU32(ctPtr, 1024);
                if (tj >= 40 && tj <= 125) {
                    cpu.tempLimit = static_cast<double>(tj);
                    cpu.tempLimitKnown = true;
                }
                float f = sensors::ReadF32(ctPtr, 2572);
                if (f > 200.0f && f < 8000.0f) ctFreqMhz = f;
                float p = sensors::ReadF32(ctPtr, 3204);
                if (p > 0.5f && p < 1000.0f) {
                    cpu.hasPower = true;
                    cpu.power = p;
                }
            }
            if (!cpu.tempLimitKnown) cpu.tempLimit = 90.0;
            cpu.hasFan = false;
            cpu.fanIsPercent = false;

            cpu.hasClock = false;
            // Prefer Windows' performance counter: unlike Core Temp's frozen
            // frequency field it follows the actual clock (boost/idle changes).
            if (pdhQuery && pdhPerf) {
                if (PdhCollectQueryData(pdhQuery) == ERROR_SUCCESS) {
                    PDH_FMT_COUNTERVALUE v{};
                    if (PdhGetFormattedCounterValue(pdhPerf, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) == ERROR_SUCCESS &&
                        v.CStatus == PDH_CSTATUS_VALID_DATA) {
                        double pct = v.doubleValue;
                        if (pct > 0.0 && pct < 400.0) {
                            cpu.clockGHz = baseMhz * pct / 100.0 / 1000.0;
                            cpu.hasClock = true;
                        }
                    }
                }
            }
            if (!cpu.hasClock && ctFreqMhz > 0.0) {
                cpu.clockGHz = ctFreqMhz / 1000.0;
                cpu.hasClock = true;
            }
            if (!cpu.hasClock) {
                if (auto fn = sensors::GetPowerInfoFn()) {
                    sensors::ProcPowerInfo pi{};
                    if (fn(11, nullptr, 0, &pi, sizeof(pi)) == 0 && pi.CurrentMhz > 0) {
                        cpu.clockGHz = pi.CurrentMhz / 1000.0;
                        cpu.hasClock = true;
                    }
                }
            }
        }

        void RefreshGpus() {
            std::wstring preserve;
            if (selected >= 0 && selected < static_cast<int>(gpus.size())) preserve = gpus[selected].key;
            int oldIdx = selected;
            gpus.clear();
            handles.clear();
            amdIndices.clear();
            intelHandles.clear();
            adapterLuidKeys.clear();
            gpuMetricsLogged = false;

            if (nvml.Load()) {
                unsigned int count = 0;
                if (nvml.getCount(&count) == sensors::NVML_SUCCESS) {
                    for (unsigned int i = 0; i < count; ++i) {
                        sensors::nvmlDevice_t h = nullptr;
                        if (nvml.getHandleByIndex(i, &h) != sensors::NVML_SUCCESS || !h) continue;
                        GpuSummary g;
                        char name[128] = {};
                        if (nvml.getName(h, name, sizeof(name)) == sensors::NVML_SUCCESS && name[0]) g.name = sensors::FromAnsi(name);
                        else g.name = L"NVIDIA GPU";
                        char uuid[128] = {};
                        wchar_t key[160];
                        if (nvml.getUUID && nvml.getUUID(h, uuid, sizeof(uuid)) == sensors::NVML_SUCCESS && uuid[0]) {
                            swprintf(key, 160, L"nvml:%hs", uuid);
                        } else {
                            swprintf(key, 160, L"nvml:%u", i);
                        }
                        g.key = key;
                        g.vendor = L"NVIDIA";
                        if (nvml.getMemoryInfo) {
                            sensors::nvmlMemory_t mi{};
                            if (nvml.getMemoryInfo(h, &mi) == sensors::NVML_SUCCESS && mi.total > 0) {
                                g.memTotalGB = static_cast<double>(mi.total) / (1024.0 * 1024.0 * 1024.0);
                            }
                        }
                        gpus.push_back(g);
                        handles.push_back(h);
                        amdIndices.push_back(-1);
                        intelHandles.push_back(nullptr);
                        adapterLuidKeys.push_back(0);
                    }
                }
            }

            // Discover optional AMD (ADL) and Intel (IGCL) backends. Both are
            // skipped silently when the corresponding driver is not installed.
            amd.Refresh();
            intel.Refresh();
            const auto& amdAdapters = amd.Adapters();
            const auto& intelAdapters = intel.Adapters();
            std::vector<bool> amdUsed(amdAdapters.size(), false);
            std::vector<bool> intelUsed(intelAdapters.size(), false);

            auto matchAmd = [&](const DXGI_ADAPTER_DESC1& d) -> int {
                int best = -1;
                int bestScore = 0;
                for (size_t i = 0; i < amdAdapters.size(); ++i) {
                    if (amdUsed[i]) continue;
                    const auto& a = amdAdapters[i];
                    int score = 0;
                    if (a.deviceId != 0 && a.deviceId == (d.DeviceId & 0xFFFFu)) score += 2;
                    if (!a.name.empty()) {
                        if (_wcsicmp(a.name.c_str(), d.Description) == 0) score += 4;
                        else if (d.Description && wcsstr(d.Description, a.name.c_str()) != nullptr) score += 1;
                    }
                    if (score > 0 && score > bestScore) {
                        bestScore = score;
                        best = static_cast<int>(i);
                    }
                }
                if (best < 0) {
                    for (size_t i = 0; i < amdAdapters.size(); ++i) {
                        if (!amdUsed[i] && amdAdapters[i].deviceId == 0) {
                            best = static_cast<int>(i);
                            break;
                        }
                    }
                }
                if (best >= 0) {
                    amdUsed[static_cast<size_t>(best)] = true;
                    return amdAdapters[static_cast<size_t>(best)].adlIndex;
                }
                return -1;
            };

            auto matchIntel = [&](const DXGI_ADAPTER_DESC1& d) -> void* {
                int best = -1;
                int bestScore = 0;
                for (size_t i = 0; i < intelAdapters.size(); ++i) {
                    if (intelUsed[i]) continue;
                    const auto& a = intelAdapters[i];
                    int score = 0;
                    if (a.deviceId != 0 && a.deviceId == (d.DeviceId & 0xFFFFu)) score += 2;
                    if (!a.name.empty()) {
                        if (_wcsicmp(a.name.c_str(), d.Description) == 0) score += 4;
                        else if (d.Description && wcsstr(d.Description, a.name.c_str()) != nullptr) score += 1;
                    }
                    if (score > 0 && score > bestScore) {
                        bestScore = score;
                        best = static_cast<int>(i);
                    }
                }
                if (best < 0) {
                    for (size_t i = 0; i < intelAdapters.size(); ++i) {
                        if (!intelUsed[i] && intelAdapters[i].deviceId == 0) {
                            best = static_cast<int>(i);
                            break;
                        }
                    }
                }
                if (best >= 0) {
                    intelUsed[static_cast<size_t>(best)] = true;
                    return intelAdapters[static_cast<size_t>(best)].handle;
                }
                return nullptr;
            };

            struct SeenAdapter {
                uint32_t vendor;
                uint32_t device;
                uint32_t subsys;
                std::wstring name;
            };
            std::vector<SeenAdapter> seenDxgi;
            IDXGIFactory1* factory = nullptr;
            if (SUCCEEDED(CreateDXGIFactory1(kIID_IDXGIFactory1, reinterpret_cast<void**>(&factory))) && factory) {
                for (UINT i = 0;; ++i) {
                    IDXGIAdapter1* ad = nullptr;
                    if (factory->EnumAdapters1(i, &ad) == DXGI_ERROR_NOT_FOUND || !ad) break;
                    DXGI_ADAPTER_DESC1 d{};
                    if (SUCCEEDED(ad->GetDesc1(&d))) {
                        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.VendorId != 0x1414) {
                            if (!(d.VendorId == 0x10DE && !handles.empty())) {
                                GpuSummary g;
                                g.name = d.Description;
                                wchar_t key[64];
                                swprintf(key, 64, L"dxgi:%08X:%08X", d.AdapterLuid.HighPart, d.AdapterLuid.LowPart);
                                g.key = key;
                                int adlIdx = -1;
                                void* igcl = nullptr;
                                if (d.VendorId == 0x1002) {
                                    g.vendor = L"AMD";
                                    adlIdx = matchAmd(d);
                                } else if (d.VendorId == 0x8086) {
                                    g.vendor = L"Intel";
                                    igcl = matchIntel(d);
                                } else {
                                    g.vendor = L"Other";
                                }
                                {
                                    const double gib = 1024.0 * 1024.0 * 1024.0;
                                    const unsigned long long ded = static_cast<unsigned long long>(d.DedicatedVideoMemory);
                                    const unsigned long long sh = static_cast<unsigned long long>(d.SharedSystemMemory);
                                    g.memTotalGB = static_cast<double>(ded) / gib;
                                    // iGPU/UMA adapters expose a small dedicated aperture;
                                    // include the shared system memory share they report.
                                    if (ded < (1ull << 30)) g.memTotalGB += static_cast<double>(sh) / gib;
                                }
                                // Remote Desktop / indirect display sessions can expose
                                // the same physical GPU as a second DXGI adapter with a
                                // different LUID. Skip such clones when no matching
                                // physical backend adapter remains.
                                bool duplicate = false;
                                for (const auto& s : seenDxgi) {
                                    if (s.vendor == d.VendorId && s.device == (d.DeviceId & 0xFFFFu) &&
                                        s.subsys == d.SubSysId && s.name == g.name) {
                                        duplicate = true;
                                        break;
                                    }
                                }
                                bool matched = (adlIdx >= 0 || igcl != nullptr);
                                if (duplicate && !matched) {
                                    ad->Release();
                                    continue;
                                }
                                seenDxgi.push_back(SeenAdapter{d.VendorId, d.DeviceId & 0xFFFFu, d.SubSysId, g.name});
                                gpus.push_back(g);
                                handles.push_back(nullptr);
                                amdIndices.push_back(adlIdx);
                                intelHandles.push_back(igcl);
                                adapterLuidKeys.push_back(
                                    (static_cast<uint64_t>(static_cast<uint32_t>(d.AdapterLuid.HighPart)) << 32) |
                                    static_cast<uint32_t>(d.AdapterLuid.LowPart));
                            }
                        }
                    }
                    ad->Release();
                }
                factory->Release();
            }

            V2Log(L"GPU backends: NVML=%d ADL=%d/%d IGCL=%d/%d DXGI-entries=%d",
                  nvml.ok ? 1 : 0, amd.Loaded() ? 1 : 0, static_cast<int>(amdAdapters.size()),
                  intel.Loaded() ? 1 : 0, static_cast<int>(intelAdapters.size()),
                  static_cast<int>(gpus.size()));
            for (size_t i = 0; i < gpus.size(); ++i) {
                V2Log(L"GPU[%d] vendor=%ls name=%ls nvml=%d amdIdx=%d intel=%d", static_cast<int>(i),
                      gpus[i].vendor.c_str(), gpus[i].name.c_str(), handles[i] ? 1 : 0,
                      i < amdIndices.size() ? amdIndices[i] : -1,
                      (i < intelHandles.size() && intelHandles[i]) ? 1 : 0);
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
            gpuMetricsLogged = false;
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
            auto setGpuMemory = [&](double usedGB) {
                gpu.hasMem = true;
                gpu.memGB = usedGB;
                const double totalGB = gpus[selected].memTotalGB;
                if (totalGB > 0.0) {
                    double pct = 100.0 * usedGB / totalGB;
                    if (pct < 0.0) pct = 0.0;
                    if (pct > 100.0) pct = 100.0;
                    gpu.hasMemPercent = true;
                    gpu.memPercent = pct;
                }
            };
            sensors::nvmlDevice_t h = handles[selected];
            if (!h) {
                gpuvendor::Telemetry t;
                bool ok = false;
                if (static_cast<size_t>(selected) < amdIndices.size() && amdIndices[selected] >= 0) {
                    ok = amd.Poll(amdIndices[selected], t);
                } else if (static_cast<size_t>(selected) < intelHandles.size() && intelHandles[selected]) {
                    ok = intel.Poll(intelHandles[selected], t);
                }
                if (!ok) {
                    if (static_cast<size_t>(selected) < adapterLuidKeys.size() &&
                        adapterLuidKeys[selected] != 0) {
                        double pdhLoad = 0.0;
                        if (gpuUsage.Poll(adapterLuidKeys[selected], &pdhLoad)) {
                            gpu.hasLoad = true;
                            gpu.load = pdhLoad;
                        }
                        double memGB = 0.0;
                        if (gpuMemory.Poll(adapterLuidKeys[selected], &memGB)) {
                            setGpuMemory(memGB);
                        }
                    }
                    if (!gpuMetricsLogged && (gpu.hasLoad || gpu.hasMem)) {
                        gpuMetricsLogged = true;
                        V2Log(L"GPU metrics selected idx=%d name=%ls (PDH fallback) load=%d %.1f mem=%d %.2f",
                              selected, gpu.name.c_str(), gpu.hasLoad ? 1 : 0, gpu.load,
                              gpu.hasMem ? 1 : 0, gpu.memGB);
                    }
                    return;
                }
                if (t.hasTemp) {
                    gpu.hasTemp = true;
                    gpu.temp = t.temp;
                }
                if (t.hasLoad) {
                    gpu.hasLoad = true;
                    gpu.load = t.load;
                }
                if (t.hasClock) {
                    gpu.hasClock = true;
                    gpu.clockGHz = t.clockGHz;
                }
                if (t.hasPower) {
                    gpu.hasPower = true;
                    gpu.power = t.power;
                    gpu.powerLimit = t.powerLimit;
                    gpu.powerLimitKnown = t.powerLimitKnown;
                }
                if (t.hasFan) {
                    gpu.hasFan = true;
                    gpu.fan = t.fan;
                    gpu.fanIsPercent = t.fanIsPercent;
                }
                if (t.tempLimitKnown) {
                    gpu.tempLimit = t.tempLimit;
                    gpu.tempLimitKnown = true;
                }
                if (!gpu.hasLoad && static_cast<size_t>(selected) < adapterLuidKeys.size() &&
                    adapterLuidKeys[selected] != 0) {
                    double pdhLoad = 0.0;
                    if (gpuUsage.Poll(adapterLuidKeys[selected], &pdhLoad)) {
                        gpu.hasLoad = true;
                        gpu.load = pdhLoad;
                    }
                }
                if (!gpu.hasMem && static_cast<size_t>(selected) < adapterLuidKeys.size() &&
                    adapterLuidKeys[selected] != 0) {
                    double memGB = 0.0;
                    if (gpuMemory.Poll(adapterLuidKeys[selected], &memGB)) {
                        setGpuMemory(memGB);
                    }
                }
                if (!gpuMetricsLogged &&
                    (gpu.hasTemp || gpu.hasLoad || gpu.hasClock || gpu.hasPower || gpu.hasFan || gpu.hasMem)) {
                    gpuMetricsLogged = true;
                    V2Log(L"GPU metrics selected idx=%d name=%ls temp=%d %.1f load=%d %.1f clock=%d %.3f power=%d %.1f fan=%d %.1f pct=%d mem=%d %.2f",
                          selected, gpu.name.c_str(), gpu.hasTemp ? 1 : 0, gpu.temp, gpu.hasLoad ? 1 : 0,
                          gpu.load, gpu.hasClock ? 1 : 0, gpu.clockGHz, gpu.hasPower ? 1 : 0, gpu.power,
                          gpu.hasFan ? 1 : 0, gpu.fan, gpu.fanIsPercent ? 1 : 0,
                          gpu.hasMem ? 1 : 0, gpu.memGB);
                }
                return;
            }
            unsigned int t = 0;
            if (nvml.getTemperature(h, sensors::NVML_TEMPERATURE_GPU, &t) == sensors::NVML_SUCCESS && t < 200) {
                gpu.hasTemp = true;
                gpu.temp = t;
            }
            sensors::nvmlUtilization_t u{};
            if (nvml.getUtilization(h, &u) == sensors::NVML_SUCCESS) {
                gpu.hasLoad = true;
                gpu.load = u.gpu;
            }
            unsigned int mhz = 0;
            if (nvml.getClockInfo(h, sensors::NVML_CLOCK_GRAPHICS, &mhz) == sensors::NVML_SUCCESS) {
                gpu.hasClock = true;
                gpu.clockGHz = mhz / 1000.0;
            }
            unsigned int mw = 0;
            if (nvml.getPowerUsage(h, &mw) == sensors::NVML_SUCCESS && mw > 0) {
                gpu.hasPower = true;
                gpu.power = mw / 1000.0;
                unsigned int lim = 0;
                bool limOk = nvml.getEnforcedPowerLimit && nvml.getEnforcedPowerLimit(h, &lim) == sensors::NVML_SUCCESS;
                if (!limOk && nvml.getPowerManagementLimit) limOk = nvml.getPowerManagementLimit(h, &lim) == sensors::NVML_SUCCESS;
                if (limOk && lim > 0) {
                    gpu.powerLimit = lim / 1000.0;
                    gpu.powerLimitKnown = true;
                }
            }
            unsigned int fan = 0;
            if (nvml.getFanSpeed(h, &fan) == sensors::NVML_SUCCESS) {
                gpu.hasFan = true;
                gpu.fan = fan;
            }
            unsigned int th = 0;
            if (nvml.getTempThreshold(h, sensors::NVML_TEMP_THRESHOLD_MAX_OPERATING, &th) == sensors::NVML_SUCCESS && th >= 40 && th <= 120) {
                gpu.tempLimit = th;
                gpu.tempLimitKnown = true;
            } else if (nvml.getTempThreshold(h, sensors::NVML_TEMP_THRESHOLD_SLOWDOWN, &th) == sensors::NVML_SUCCESS && th >= 40 && th <= 120) {
                gpu.tempLimit = th;
                gpu.tempLimitKnown = true;
            }
            if (nvml.getMemoryInfo) {
                sensors::nvmlMemory_t mi{};
                if (nvml.getMemoryInfo(h, &mi) == sensors::NVML_SUCCESS && mi.total > 0) {
                    unsigned long long used = mi.used <= mi.total ? mi.used : mi.total;
                    gpu.hasMem = true;
                    gpu.memGB = static_cast<double>(used) / (1024.0 * 1024.0 * 1024.0);
                    gpu.hasMemPercent = true;
                    gpu.memPercent = 100.0 * static_cast<double>(used) / static_cast<double>(mi.total);
                }
            }
        }
    };
    Impl* m_;
};

// ============================================================================
// Taskbar anchors (Shell_TrayWnd / widgets / Start / ReBar / Tray)
// ============================================================================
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
    bool hasAppIcons = false;
    LONG appIconsRight = 0; // actual rightmost taskbar app button (UIA), covers XAML icon group
    bool hasRightBound = false; // Windows 10: DynamicContent2 (news/interests) left edge
    LONG rightBound = 0;
    double dpiScale = 1.0;
};

// Single UIA traversal (cached 2s): WidgetsButton rect + rightmost taskbar app button.
// ReBarWindow32 is a legacy child whose width no longer matches the XAML app icon
// group on crowded Windows 11 taskbars, so the real rightmost button is measured.
struct TaskbarUiaProbe {
    IUIAutomation* uia = nullptr;
    bool uiaFailed = false;
    HWND lastTaskbar = nullptr;
    DWORD lastTick = 0;
    bool widgetsFound = false;
    RECT widgetsRect{};
    bool appRightFound = false;
    LONG appRight = 0;
    bool trayFound = false;
    LONG trayLeft = 0;

    // Last known good rects for the current taskbar geometry. UIA can miss the
    // widgets/weather button (or app buttons) for a moment when the taskbar
    // context menu, Start, search, flyouts, etc. open. Keeping the last good
    // value prevents the capsule from jumping to the left edge and covering
    // the weather widget.
    HWND cacheTaskbar = nullptr;
    RECT cacheTaskbarRect{};
    bool cacheWidgetsValid = false;
    RECT cacheWidgets{};
    bool cacheAppRightValid = false;
    LONG cacheAppRight = 0;
    bool cacheTrayValid = false;
    LONG cacheTrayLeft = 0;

    void Refresh(HWND hTb) {
        const DWORD now = GetTickCount();
        if (lastTaskbar == hTb && lastTick != 0 && (now - lastTick) < 2000) return;

        RECT tbOuter{};
        GetWindowRect(hTb, &tbOuter);
        if (hTb != cacheTaskbar || !EqualRect(&tbOuter, &cacheTaskbarRect)) {
            cacheTaskbar = hTb;
            cacheTaskbarRect = tbOuter;
            cacheWidgetsValid = false;
            cacheAppRightValid = false;
            cacheTrayValid = false;
        }

        if (!uia && !uiaFailed) {
            HRESULT hr = CoCreateInstance(kCLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                          kIID_IUIAutomation, reinterpret_cast<void**>(&uia));
            if (FAILED(hr) || !uia) {
                uiaFailed = true;
                uia = nullptr;
            }
        }
        bool wFound = false;
        RECT wRect{};
        bool aFound = false;
        LONG aRight = 0;
        LONG finalTrayLeft = tbOuter.right;
        bool finalTrayFound = false;
        if (uia) {
            IUIAutomationElement* root = nullptr;
            RECT tb = tbOuter;
            HWND hTray = FindWindowExW(hTb, nullptr, L"TrayNotifyWnd", nullptr);
            RECT tray{};
            LONG trayLeft = tb.right;
            bool trayFallbackValid = false;
            if (hTray && GetWindowRect(hTray, &tray) && tray.left > tb.left && tray.right > tray.left) {
                trayLeft = tray.left;
                trayFallbackValid = true;
            }
            HWND hStart = FindWindowExW(hTb, nullptr, L"Start", nullptr);
            RECT start{};
            LONG startLeft = tb.left;
            bool hasStart = false;
            if (hStart && GetWindowRect(hStart, &start) && start.right > start.left) {
                startLeft = start.left;
                hasStart = true;
            }
            if (SUCCEEDED(uia->ElementFromHandle(hTb, &root)) && root) {
                IUIAutomationCondition* cond = nullptr;
                if (SUCCEEDED(uia->CreateTrueCondition(&cond)) && cond) {
                    IUIAutomationElementArray* arr = nullptr;
                    if (SUCCEEDED(root->FindAll(static_cast<TreeScope>(4), cond, &arr)) && arr) {
                        int len = 0;
                        arr->get_Length(&len);
                        // First pass: locate the real tray start from the XAML tray
                        // buttons (SystemTray.*). The TrayNotifyWnd HWND rect can be
                        // out of sync with the XAML tray when taskbar XAML margins are
                        // modified, while the tray buttons keep their true position.
                        bool uiaTrayFound = false;
                        LONG uiaTrayLeft = tb.right;
                        for (int i = 0; i < len; ++i) {
                            IUIAutomationElement* el = nullptr;
                            if (FAILED(arr->GetElement(i, &el)) || !el) continue;
                            RECT rc{};
                            if (SUCCEEDED(el->get_CurrentBoundingRectangle(&rc)) && rc.right > rc.left + 4 &&
                                rc.top >= tb.top - 2 && rc.bottom <= tb.bottom + 2) {
                                BSTR cls = nullptr;
                                if (SUCCEEDED(el->get_CurrentClassName(&cls)) && cls) {
                                    if (wcsncmp(cls, L"SystemTray.", 11) == 0 &&
                                        (!uiaTrayFound || rc.left < uiaTrayLeft)) {
                                        uiaTrayLeft = rc.left;
                                        uiaTrayFound = true;
                                    }
                                    SysFreeString(cls);
                                }
                            }
                            el->Release();
                        }
                        if (uiaTrayFound) {
                            // The taskbar context menu / flyouts can temporarily make
                            // the leftmost SystemTray.* element disappear from UIA,
                            // which reports the tray edge too far right. Remember the
                            // leftmost edge seen for this taskbar geometry: the real
                            // tray only grows left as icons are added, and a stale
                            // edge to the left merely leaves a slightly larger gap.
                            if (!cacheTrayValid || uiaTrayLeft < cacheTrayLeft) {
                                cacheTrayLeft = uiaTrayLeft;
                                cacheTrayValid = true;
                            }
                            trayLeft = cacheTrayLeft;
                            finalTrayLeft = cacheTrayLeft;
                            finalTrayFound = true;
                        } else if (cacheTrayValid) {
                            // No SystemTray.* elements at all (context menu / flyout
                            // transition). Keep the last known tray edge instead of
                            // falling back to the tiny TrayNotifyWnd rect, which
                            // covers only the clock corner and makes the capsule
                            // jump over the tray and clock.
                            trayLeft = cacheTrayLeft;
                            finalTrayLeft = cacheTrayLeft;
                            finalTrayFound = true;
                        } else if (trayFallbackValid) {
                            finalTrayLeft = trayLeft;
                            finalTrayFound = true;
                        }
                        for (int i = 0; i < len; ++i) {
                            IUIAutomationElement* el = nullptr;
                            if (FAILED(arr->GetElement(i, &el)) || !el) continue;
                            RECT rc{};
                            if (SUCCEEDED(el->get_CurrentBoundingRectangle(&rc)) &&
                                rc.right > rc.left + 2 && rc.bottom > rc.top + 2) {
                                BSTR aid = nullptr;
                                bool isWidgetsBtn = false;
                                if (SUCCEEDED(el->get_CurrentAutomationId(&aid)) && aid) {
                                    if (wcscmp(aid, L"WidgetsButton") == 0) {
                                        isWidgetsBtn = true;
                                        if (rc.right > rc.left + 4 && rc.bottom > rc.top + 4 &&
                                            rc.right > tb.left && rc.left < tb.right) {
                                            wFound = true;
                                            wRect = rc;
                                        }
                                    }
                                    SysFreeString(aid);
                                }
                                // Count taskbar app buttons (ControlType.Button) for the app
                                // icon edge, excluding the Widgets/weather button.
                                bool isAppButton = false;
                                CONTROLTYPEID ct = 0;
                                if (!isWidgetsBtn && SUCCEEDED(el->get_CurrentControlType(&ct)) && ct == 50000 /*Button*/) {
                                    isAppButton = true;
                                }
                                if (isAppButton && !isWidgetsBtn) {
                                    bool inside = rc.top >= tb.top - 2 && rc.bottom <= tb.bottom + 2;
                                    bool inAppRegion = rc.right <= trayLeft - 2 &&
                                                       rc.left >= (hasStart ? startLeft - 2 : tb.left);
                                    if (inside && inAppRegion && rc.right > aRight) {
                                        aRight = rc.right;
                                        aFound = true;
                                    }
                                }
                            }
                            el->Release();
                        }
                        arr->Release();
                    }
                    cond->Release();
                }
                root->Release();
            }
        }
        if (wFound) {
            cacheWidgetsValid = true;
            cacheWidgets = wRect;
        } else if (cacheWidgetsValid) {
            wFound = true;
            wRect = cacheWidgets;
        }
        if (aFound) {
            cacheAppRightValid = true;
            cacheAppRight = aRight;
        } else if (cacheAppRightValid) {
            aFound = true;
            aRight = cacheAppRight;
        }
        lastTaskbar = hTb;
        lastTick = now;
        widgetsFound = wFound;
        widgetsRect = wRect;
        appRightFound = aFound;
        appRight = aRight;
        trayFound = finalTrayFound;
        trayLeft = finalTrayLeft;
    }

    void Invalidate() {
        lastTaskbar = nullptr;
        lastTick = 0;
        cacheTaskbar = nullptr;
        cacheWidgetsValid = false;
        cacheAppRightValid = false;
        cacheTrayValid = false;
    }

    bool Unavailable() const { return uiaFailed && uia == nullptr; }
};

TaskbarUiaProbe g_uiaProbe;

double QueryDpiScale(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static GetDpiForWindowFn fn = []() -> GetDpiForWindowFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow")) : nullptr;
    }();
    if (fn && hwnd) {
        UINT dpi = fn(hwnd);
        if (dpi >= 72 && dpi <= 480) return static_cast<double>(dpi) / 96.0;
    }
    return 1.0;
}

struct OsVersionInfoWx {
    ULONG dwOSVersionInfoSize;
    ULONG dwMajorVersion;
    ULONG dwMinorVersion;
    ULONG dwBuildNumber;
    ULONG dwPlatformId;
    WCHAR szCSDVersion[128];
};

// Windows 10 (build < 22000) uses the classic taskbar: Start is at the far left,
// there is no weather widgets button, and app buttons live in a toolbar rather
// than in a XAML repeater. UIA on that taskbar exposes panes only, so the
// Windows 11 widget/weather probe would reserve a 176px left area and mistake
// the "News and interests" button for an app icon.
bool IsWindows10Taskbar() {
    using RtlGetVersionFn = LONG(WINAPI*)(OsVersionInfoWx*);
    static const bool result = []() {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
        if (!fn) return false;
        OsVersionInfoWx vi{};
        vi.dwOSVersionInfoSize = sizeof(vi);
        if (fn(&vi) != 0) return false;
        return vi.dwMajorVersion == 10 && vi.dwBuildNumber > 0 && vi.dwBuildNumber < 22000;
    }();
    return result;
}

void LogWidgetEnvironment() {
    OsVersionInfoWx vi{};
    vi.dwOSVersionInfoSize = sizeof(vi);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    using RtlGetVersionFn = LONG(WINAPI*)(OsVersionInfoWx*);
    auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    if (fn) fn(&vi);
    wchar_t cpu[128] = {};
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &k) ==
        ERROR_SUCCESS) {
        DWORD cb = sizeof(cpu), type = 0;
        RegQueryValueExW(k, L"ProcessorNameString", nullptr, &type, reinterpret_cast<LPBYTE>(cpu), &cb);
        RegCloseKey(k);
        cpu[127] = 0;
    }
    V2Log(L"debug: os=%lu.%lu build=%lu cpu=%ls", vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber,
          cpu[0] ? cpu : L"?");
}

struct FindClassCtx {
    const wchar_t* cls;
    HWND found;
};

BOOL CALLBACK FindClassProc(HWND h, LPARAM l) {
    auto* ctx = reinterpret_cast<FindClassCtx*>(l);
    wchar_t cls[128] = {};
    GetClassNameW(h, cls, 128);
    if (_wcsicmp(cls, ctx->cls) == 0) {
        ctx->found = h;
        return FALSE;
    }
    return TRUE;
}

HWND FindDescendantByClass(HWND parent, const wchar_t* cls) {
    FindClassCtx ctx{cls, nullptr};
    EnumChildWindows(parent, FindClassProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

// Explorer and the taskbar share an address space, so the classic taskbar's
// toolbar (MSTaskListWClass) can answer TB_GETITEMRECT directly. This gives
// the right edge of the last real app button, leaving the empty taskbar space
// before News/interests or the tray available for the capsule.
struct TaskButtonRects {
    int count = 0;
    int visible = 0;
    LONG visibleRight = 0;
    LONG allRight = 0;
};

// On the classic Windows 10 taskbar the app buttons are exposed through MSAA
// (MSTaskListWClass), while UIA only exposes the outer panes. Each child gives
// its screen rectangle; invisible/off-screen placeholders are skipped.
TaskButtonRects GetTaskListMsaaRects(HWND hTaskList) {
    TaskButtonRects info;
    if (!hTaskList) return info;
    IAccessible* acc = nullptr;
    if (FAILED(AccessibleObjectFromWindow(hTaskList, OBJID_CLIENT, IID_IAccessible,
                                          reinterpret_cast<void**>(&acc))) ||
        !acc) {
        return info;
    }
    long count = 0;
    if (SUCCEEDED(acc->get_accChildCount(&count)) && count > 0) {
        info.count = static_cast<int>(count);
        for (long i = 1; i <= count; ++i) {
            VARIANT child;
            VariantInit(&child);
            child.vt = VT_I4;
            child.lVal = i;
            long x = 0, y = 0, w = 0, h = 0;
            if (SUCCEEDED(acc->accLocation(&x, &y, &w, &h, child)) && w > 0 && h > 0) {
                LONG right = x + w;
                if (right > info.allRight) info.allRight = right;
                VARIANT st;
                VariantInit(&st);
                long state = 0;
                if (SUCCEEDED(acc->get_accState(child, &st)) && st.vt == VT_I4) state = st.lVal;
                VariantClear(&st);
                wchar_t nameBuf[128] = {};
                BSTR bstrName = nullptr;
                if (SUCCEEDED(acc->get_accName(child, &bstrName)) && bstrName) {
                    wcsncpy_s(nameBuf, bstrName, _TRUNCATE);
                    SysFreeString(bstrName);
                }
                const bool hidden = (state & (STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN)) != 0;
                // The classic task list has a trailing unnamed placeholder button
                // (ROLE_SYSTEM_GRAPHIC) that draws nothing; skip those.
                const bool empty = nameBuf[0] == 0;
                if (!hidden && !empty) {
                    ++info.visible;
                    if (right > info.visibleRight) info.visibleRight = right;
                }
            }
            VariantClear(&child);
        }
    }
    acc->Release();
    return info;
}

TaskbarAnchor QueryTaskbar(bool includeWidgets) {
    TaskbarAnchor a;
    HWND hTb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!hTb || !IsWindowVisible(hTb)) return a;
    RECT tb{};
    if (!GetWindowRect(hTb, &tb)) return a;
    int tbW = tb.right - tb.left, tbH = tb.bottom - tb.top;
    if (tbW < 100 || tbH < 12) return a;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR hMon = MonitorFromWindow(hTb, MONITOR_DEFAULTTOPRIMARY);
    if (!hMon || !GetMonitorInfoW(hMon, &mi)) return a;
    RECT vis{};
    if (!IntersectRect(&vis, &tb, &mi.rcMonitor)) return a;
    if ((vis.right - vis.left) < 100 || (vis.bottom - vis.top) < 12) return a;

    a.valid = true;
    a.taskbar = vis;
    if (tb.top >= mi.rcMonitor.top && tb.bottom <= mi.rcMonitor.bottom) a.taskbar = tb;
    a.dpiScale = QueryDpiScale(hTb);

    HWND hStart = FindWindowExW(hTb, nullptr, L"Start", nullptr);
    if (hStart) {
        RECT r{};
        if (GetWindowRect(hStart, &r) && r.right > r.left && r.left >= tb.left && r.right <= tb.right) {
            a.start = r;
            a.hasStart = true;
        }
    }
    HWND hRebar = FindWindowExW(hTb, nullptr, L"ReBarWindow32", nullptr);
    if (hRebar && IsWindowVisible(hRebar)) {
        RECT r{};
        if (GetWindowRect(hRebar, &r) && r.right > r.left) {
            a.apps = r;
            a.hasApps = true;
        }
    }
    HWND hTray = FindWindowExW(hTb, nullptr, L"TrayNotifyWnd", nullptr);
    if (hTray && IsWindowVisible(hTray)) {
        RECT r{};
        if (GetWindowRect(hTray, &r) && r.right > r.left) {
            a.tray = r;
            a.hasTray = true;
        }
    }
    if (IsWindows10Taskbar()) {
        if (!a.hasStart) {
            HWND hStartAlt = FindDescendantByClass(hTb, L"Start");
            RECT r{};
            if (hStartAlt && GetWindowRect(hStartAlt, &r) && r.right > r.left && r.left >= tb.left && r.right <= tb.right) {
                a.start = r;
                a.hasStart = true;
            }
        }
        HWND hNews = FindWindowExW(hTb, nullptr, L"DynamicContent2", nullptr);
        if (hNews && IsWindowVisible(hNews)) {
            RECT r{};
            if (GetWindowRect(hNews, &r) && r.right > r.left + 4 && r.left >= tb.left && r.left < tb.right) {
                a.hasRightBound = true;
                a.rightBound = r.left;
            }
        }
        HWND hTaskList = FindDescendantByClass(hTb, L"MSTaskListWClass");
        TaskButtonRects btns = GetTaskListMsaaRects(hTaskList);
        LONG buttonsRight = btns.visibleRight > 0 ? btns.visibleRight : btns.allRight;
        if (buttonsRight > tb.left && buttonsRight < tb.right) {
            a.hasAppIcons = true;
            a.appIconsRight = buttonsRight;
        } else if (a.hasApps) {
            a.hasAppIcons = true;
            a.appIconsRight = a.apps.right;
        }
        a.hasWidgets = false;
        return a;
    }
    g_uiaProbe.Refresh(hTb);
    if (g_uiaProbe.trayFound && g_uiaProbe.trayLeft > a.taskbar.left && g_uiaProbe.trayLeft < a.taskbar.right) {
        a.tray.left = g_uiaProbe.trayLeft;
        a.tray.top = a.taskbar.top;
        a.tray.right = a.taskbar.right;
        a.tray.bottom = a.taskbar.bottom;
        a.hasTray = true;
    }
    if (includeWidgets) {
        if (g_uiaProbe.widgetsFound) {
            a.widgets = g_uiaProbe.widgetsRect;
            a.hasWidgets = true;
        } else {
            // No UIA result at all yet: reserve the weather/widgets area instead
            // of letting the capsule fall back to the taskbar's left edge.
            a.widgets = RECT{a.taskbar.left, a.taskbar.top,
                             a.taskbar.left + static_cast<LONG>(std::lround(176.0 * a.dpiScale)),
                             a.taskbar.bottom};
            a.hasWidgets = true;
        }
    }
    if (g_uiaProbe.appRightFound) {
        a.appIconsRight = g_uiaProbe.appRight;
        a.hasAppIcons = true;
    } else if (a.hasApps) {
        a.appIconsRight = a.apps.right;
        a.hasAppIcons = true;
    }
    return a;
}

bool GetLeftSlot(const TaskbarAnchor& a, int* leftX, int* rightLimit) {
    if (!a.valid || !a.hasStart) return false;
    const int gap = std::max(4, static_cast<int>(std::lround(8.0 * a.dpiScale)));
    const int edge = std::max(4, static_cast<int>(std::lround(6.0 * a.dpiScale)));
    int safeLeft = a.taskbar.left + edge;
    if (a.hasWidgets) {
        const int afterWidgets = a.widgets.right + gap;
        if (afterWidgets > safeLeft) safeLeft = afterWidgets;
    }
    const int rightLim = a.start.left - gap;
    if (rightLim - safeLeft < static_cast<int>(std::lround(80.0 * a.dpiScale))) return false;
    if (leftX) *leftX = safeLeft;
    if (rightLimit) *rightLimit = rightLim;
    return true;
}

// Detect full-screen apps (games, videos, PotPlayer fullscreen, etc.) so the
// taskbar overlay is hidden while they cover the taskbar's monitor.
bool IsFullScreenBlockingTaskbar(HWND hTaskbar) {
    // Shell notification state covers full-screen / presentation / D3D modes
    // even when the player uses a borderless full-size window.
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_BUSY || quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE) {
            return true;
        }
    }

    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    HWND root = GetAncestor(fg, GA_ROOT);
    if (!root) root = fg;
    if (root == GetShellWindow() || root == hTaskbar) return false;
    wchar_t cls[64] = {};
    if (GetClassNameW(root, cls, 64)) {
        if (_wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
            _wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0) {
            return false;
        }
    }

    HMONITOR monTaskbar = MonitorFromWindow(hTaskbar, MONITOR_DEFAULTTONEAREST);
    HMONITOR monFg = MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST);
    if (!monTaskbar || monFg != monTaskbar) return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfo(monTaskbar, &mi)) return false;
    RECT wr{};
    if (!GetWindowRect(root, &wr)) return false;
    RECT bounds = wr;
    RECT dwm{};
    if (SUCCEEDED(DwmGetWindowAttribute(root, DWMWA_EXTENDED_FRAME_BOUNDS, &dwm, sizeof(dwm)))) {
        bounds = dwm;
    }

    const RECT& m = mi.rcMonitor;
    // A real full-screen window covers the monitor. Tolerate a few pixels for
    // DWM borders/title bars used by borderless full-screen players.
    const LONG tol = 8;
    bool coversMonitor = bounds.left <= m.left + tol && bounds.top <= m.top + tol &&
                         bounds.right >= m.right - tol && bounds.bottom >= m.bottom - tol;
    if (coversMonitor) return true;

    // Some players use a slightly smaller borderless frame that still covers
    // the taskbar strip; treat that as full-screen too (a maximized window
    // stops above the taskbar, so it does not match).
    RECT tb{};
    if (GetWindowRect(hTaskbar, &tb)) {
        bool coversTaskbar = bounds.left <= m.left + tol && bounds.right >= m.right - tol &&
                             bounds.top <= tb.top + tol && bounds.bottom >= tb.bottom - tol;
        if (coversTaskbar) return true;
    }
    return false;
}

// ============================================================================
// Widget window + banded placement (based on net-speed-taskbar's MIT pattern)
// ============================================================================
enum ZBID {
    ZBID_DEFAULT = 0,
    ZBID_IMMERSIVE_NOTIFICATION = 4,
};

typedef HWND(WINAPI* CreateWindowInBand_t)(
    DWORD dwExStyle, LPCWSTR lpClassName, LPCWSTR lpWindowName, DWORD dwStyle,
    int X, int Y, int nWidth, int nHeight, HWND hWndParent, HMENU hMenu,
    HINSTANCE hInstance, LPVOID lpParam, DWORD dwBand);

const UINT WM_APP_SETTINGS_CHANGED = WM_APP + 1;
const UINT WM_APP_REPOSITION = WM_APP + 2;
const UINT_PTR kTimerId = 1001;

std::atomic<HWND> g_hWnd{nullptr};
std::mutex g_wndLifecycleMutex;
std::atomic<bool> g_exiting{false};
std::atomic<bool> g_usingBandedWindow{false};
ULONG_PTR g_gdiplusToken = 0;
HANDLE g_hThread = nullptr;
DWORD g_threadId = 0;
HANDLE g_hQueueReady = nullptr;
HANDLE g_hExitEvent = nullptr;
HANDLE g_quitEvent = nullptr;
HANDLE g_loadedEvent = nullptr;
HWINEVENTHOOK g_hLocationHook = nullptr;
HWINEVENTHOOK g_hDestroyHook = nullptr;
HWND g_hCachedTaskbar = nullptr;

CapsuleRenderer* g_renderer = nullptr;
SensorEngine* g_sensors = nullptr;

HINSTANCE GetCurrentModuleHandle() {
    HINSTANCE hInst = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&GetCurrentModuleHandle), &hInst);
    return hInst;
}

// ============================================================================
// Plugin strip renderer + per-plugin taskbar windows
// ============================================================================
const wchar_t* kPluginWndClass = L"TaskbarSysMonPluginWndV2";
HWND CreateBandedWidgetWindow(DWORD exStyle, LPCWSTR className, DWORD style, HINSTANCE hInstance);

struct PluginDisplayItem {
    std::wstring icon, tone, label, value;
};
struct PluginDisplay {
    std::wstring id, anchor;
    int x = 0;
    int order = 100;
    bool compact = false;
    bool stack = false;
    std::vector<PluginDisplayItem> items;
};

Rgb PluginToneRgb(const std::wstring& tone, const Palette& pal) {
    if (tone == L"good") return pal.mint;
    if (tone == L"warn") return pal.amber;
    if (tone == L"high") return pal.orange;
    if (tone == L"critical") return pal.red;
    return pal.neutral;
}

void DrawPluginIcon(Graphics& g, const std::wstring& icon, float x, float y, float size, const Color& col) {
    float u = size / 16.0f;
    Pen pen(col, 1.45f * u);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush br(col);
    if (icon == L"headset") {
        g.DrawArc(&pen, x + 2.2f * u, y + 1.8f * u, 11.6f * u, 10.6f * u, 180.0f, 180.0f);
        GraphicsPath l, r;
        AddRoundRect(l, x + 1.4f * u, y + 7.2f * u, 3.1f * u, 5.6f * u, 1.3f * u);
        AddRoundRect(r, x + 11.5f * u, y + 7.2f * u, 3.1f * u, 5.6f * u, 1.3f * u);
        g.FillPath(&br, &l);
        g.FillPath(&br, &r);
    } else if (icon == L"keyboard") {
        GraphicsPath body;
        AddRoundRect(body, x + 1.2f * u, y + 3.6f * u, 13.6f * u, 8.8f * u, 1.6f * u);
        g.DrawPath(&pen, &body);
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 4; ++c) {
                float kx = x + (3.0f + c * 2.6f) * u;
                float ky = y + (5.6f + r * 2.5f) * u;
                g.FillEllipse(&br, kx, ky, 1.25f * u, 1.25f * u);
            }
        }
    } else if (icon == L"mouse") {
        GraphicsPath body;
        AddRoundRect(body, x + 4.2f * u, y + 1.4f * u, 7.6f * u, 13.2f * u, 3.6f * u);
        g.DrawPath(&pen, &body);
        g.DrawLine(&pen, x + 8.0f * u, y + 1.8f * u, x + 8.0f * u, y + 6.4f * u);
        g.DrawLine(&pen, x + 4.4f * u, y + 6.4f * u, x + 11.6f * u, y + 6.4f * u);
    } else if (icon == L"disk") {
        GraphicsPath body;
        AddRoundRect(body, x + 1.4f * u, y + 3.2f * u, 13.2f * u, 9.6f * u, 2.0f * u);
        g.DrawPath(&pen, &body);
        g.FillEllipse(&br, x + 9.8f * u, y + 6.8f * u, 2.2f * u, 2.2f * u);
        g.DrawLine(&pen, x + 3.6f * u, y + 9.4f * u, x + 7.6f * u, y + 9.4f * u);
    } else if (icon == L"battery") {
        GraphicsPath body;
        AddRoundRect(body, x + 1.6f * u, y + 4.0f * u, 11.2f * u, 8.0f * u, 1.6f * u);
        g.DrawPath(&pen, &body);
        g.FillRectangle(&br, x + 13.2f * u, y + 6.4f * u, 1.8f * u, 3.2f * u);
        g.FillRectangle(&br, x + 3.4f * u, y + 5.8f * u, 6.4f * u, 4.4f * u);
    } else if (icon == L"gamepad") {
        GraphicsPath body;
        AddRoundRect(body, x + 1.0f * u, y + 4.6f * u, 14.0f * u, 7.6f * u, 3.2f * u);
        g.DrawPath(&pen, &body);
        g.DrawLine(&pen, x + 4.8f * u, y + 8.4f * u, x + 7.2f * u, y + 8.4f * u);
        g.DrawLine(&pen, x + 6.0f * u, y + 7.2f * u, x + 6.0f * u, y + 9.6f * u);
        g.FillEllipse(&br, x + 10.2f * u, y + 7.6f * u, 1.4f * u, 1.4f * u);
        g.FillEllipse(&br, x + 11.8f * u, y + 8.8f * u, 1.4f * u, 1.4f * u);
    } else if (icon == L"none" || icon.empty()) {
        // no icon
    } else {
        g.FillEllipse(&br, x + 4.8f * u, y + 4.8f * u, 6.4f * u, 6.4f * u);
    }
}

class PluginStripRenderer {
public:
    PluginStripRenderer() {}
    ~PluginStripRenderer() { Destroy(); }

    void Measure(const PluginDisplay& d, double scale, int* pw, int* ph) {
        Prepare(d, scale);
        if (pw) *pw = layout_.pw;
        if (ph) *ph = layout_.ph;
    }

    bool Present(HWND hwnd, const PluginDisplay& d, double scale, int x, int y) {
        Prepare(d, scale);
        const int pw = layout_.pw, ph = layout_.ph;
        if (pw <= 0 || ph <= 0) return false;
        bool need = (sig_ != drawnSig_) || !bmp_ || surfW_ != pw || surfH_ != ph;
        if (need) {
            if (!EnsureSurface(pw, ph)) return false;
            Draw(d);
            drawnSig_ = sig_;
        }
        if (!need && presented_ && lastX_ == x && lastY_ == y) return true;
        if (!memDC_) return false;
        POINT ptDst{x, y};
        SIZE sz{pw, ph};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        BOOL ok = UpdateLayeredWindow(hwnd, nullptr, &ptDst, &sz, memDC_, &ptSrc, 0, &bf, ULW_ALPHA);
        if (ok) {
            presented_ = true;
            lastX_ = x;
            lastY_ = y;
        }
        return ok != FALSE;
    }

    int Width() const { return layout_.pw; }
    int Height() const { return layout_.ph; }

    void Destroy() {
        delete bmp_;
        bmp_ = nullptr;
        if (memDC_ && hOld_) { SelectObject(memDC_, hOld_); hOld_ = nullptr; }
        if (hDib_) { DeleteObject(hDib_); hDib_ = nullptr; }
        if (memDC_) { DeleteDC(memDC_); memDC_ = nullptr; }
        surfW_ = surfH_ = 0;
        presented_ = false;
        drawnSig_.clear();
        lastX_ = lastY_ = INT_MIN;
    }

private:
    struct ItemLayout {
        float x = 0.0f;
        float labelX = 0.0f;
        float valueX = 0.0f;
        float centerY = 0.0f;
        bool hasIcon = false;
    };
    struct Layout {
        int pw = 0, ph = 0;
        int logicalW = 0;
        int logicalH = 30;
        std::vector<ItemLayout> items;
    };
    struct Metrics {
        float h, padL, padR, icon, iconGap, textGap, itemGap, labelSize, valueSize, baselineShift, rowGap;
    };
    static Metrics MetricsFor(bool compact, bool stack) {
        if (stack) {
            if (compact) return {30.0f, 4.0f, 4.0f, 10.5f, 3.0f, 3.0f, 9.0f, 9.4f, 10.4f, 3.0f, 1.0f};
            return {38.0f, 5.0f, 5.0f, 12.5f, 3.5f, 4.0f, 12.0f, 10.8f, 11.8f, 3.5f, 1.0f};
        }
        if (compact) return {24.0f, 4.0f, 4.0f, 11.0f, 3.0f, 3.0f, 9.0f, 9.8f, 10.8f, 3.4f, 0.0f};
        return {30.0f, 5.0f, 5.0f, 13.5f, 4.0f, 4.0f, 14.0f, 11.5f, 12.5f, 4.2f, 0.0f};
    }

    bool compact_ = false;
    bool stack_ = false;
    HDC memDC_ = nullptr;
    HBITMAP hDib_ = nullptr;
    HGDIOBJ hOld_ = nullptr;
    Bitmap* bmp_ = nullptr;
    int surfW_ = 0, surfH_ = 0;
    int lastX_ = INT_MIN, lastY_ = INT_MIN;
    bool presented_ = false;
    std::wstring drawnSig_;
    std::wstring sig_;
    Layout layout_;

    bool EnsureSurface(int w, int h) {
        if (bmp_ && surfW_ == w && surfH_ == h) return true;
        Destroy();
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC screen = GetDC(nullptr);
        memDC_ = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!memDC_) return false;
        void* bits = nullptr;
        hDib_ = CreateDIBSection(memDC_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!hDib_ || !bits) { Destroy(); return false; }
        hOld_ = SelectObject(memDC_, hDib_);
        bmp_ = new Bitmap(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
        if (!bmp_ || bmp_->GetLastStatus() != Ok) { Destroy(); return false; }
        surfW_ = w;
        surfH_ = h;
        presented_ = false;
        return true;
    }

    void Prepare(const PluginDisplay& d, double scale) {
        double s = scale > 0.25 ? scale : 1.0;
        compact_ = d.compact;
        stack_ = d.stack && d.items.size() >= 2;
        const Metrics m = MetricsFor(compact_, stack_);
        Layout lo;
        int count = static_cast<int>(d.items.size());
        float x = m.padL;
        if (count > 0) {
            Bitmap scratch(1, 1, PixelFormat32bppPARGB);
            Graphics g(&scratch);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            FontFamily fam(L"Segoe UI");
            Font fLabel(&fam, m.labelSize * static_cast<float>(s), FontStyleBold, UnitPixel);
            Font fValue(&fam, m.valueSize * static_cast<float>(s), FontStyleBold, UnitPixel);
            if (stack_) {
                const int rows = 2;
                const float rowH = (m.h - m.rowGap * static_cast<float>(rows - 1)) / static_cast<float>(rows);
                float maxX = m.padL;
                float colX = m.padL;
                const int countItems = static_cast<int>(d.items.size());
                for (int base = 0; base < countItems; base += 2) {
                    ItemLayout col[2];
                    float colW = 0.0f;
                    for (int r = 0; r < rows; ++r) {
                        int idx = base + r;
                        if (idx >= countItems) break;
                        const auto& it = d.items[static_cast<size_t>(idx)];
                        ItemLayout il;
                        float cx = 0.0f;
                        il.x = cx;
                        if (!it.icon.empty() && it.icon != L"none") {
                            il.hasIcon = true;
                            cx += m.icon * static_cast<float>(s) + m.iconGap * static_cast<float>(s);
                        }
                        il.labelX = cx;
                        if (!it.label.empty()) {
                            cx += MeasureW(g, it.label, fLabel) + m.textGap * static_cast<float>(s);
                        }
                        il.valueX = cx;
                        if (!it.value.empty()) cx += MeasureW(g, it.value, fValue);
                        il.centerY = (static_cast<float>(r) * (rowH + m.rowGap) + rowH * 0.5f) * static_cast<float>(s);
                        col[r] = il;
                        colW = std::max(colW, cx);
                    }
                    for (int r = 0; r < rows; ++r) {
                        int idx = base + r;
                        if (idx >= countItems) break;
                        ItemLayout il = col[r];
                        il.x += colX;
                        il.labelX += colX;
                        il.valueX += colX;
                        lo.items.push_back(il);
                    }
                    maxX = std::max(maxX, colX + colW);
                    colX += colW + m.itemGap * static_cast<float>(s);
                }
                x = maxX + m.padR;
            } else {
                for (int i = 0; i < count; ++i) {
                    const auto& it = d.items[static_cast<size_t>(i)];
                    ItemLayout il;
                    il.x = x;
                    if (!it.icon.empty() && it.icon != L"none") {
                        il.hasIcon = true;
                        x += m.icon * static_cast<float>(s) + m.iconGap * static_cast<float>(s);
                    }
                    il.labelX = x;
                    if (!it.label.empty()) {
                        x += MeasureW(g, it.label, fLabel) + m.textGap * static_cast<float>(s);
                    }
                    il.valueX = x;
                    if (!it.value.empty()) x += MeasureW(g, it.value, fValue);
                    il.centerY = m.h * 0.5f * static_cast<float>(s);
                    lo.items.push_back(il);
                    if (i + 1 < count) x += m.itemGap * static_cast<float>(s);
                }
                x += m.padR;
            }
        } else {
            x += m.padR;
        }
        lo.logicalW = static_cast<int>(std::lround(x / s));
        lo.pw = static_cast<int>(std::ceil(x));
        lo.logicalH = static_cast<int>(std::lround(m.h));
        lo.ph = static_cast<int>(std::lround(m.h * static_cast<float>(s)));
        layout_ = lo;

        std::wstring sg = d.id;
        sg += L"#";
        sg += d.anchor;
        sg += compact_ ? L"#compact" : L"#normal";
        sg += stack_ ? L"#stack" : L"#row";
        sg += L"@";
        sg += std::to_wstring(static_cast<int>(std::lround(s * 1000.0)));
        for (const auto& it : d.items) {
            sg += L"|";
            sg += it.icon; sg += L"^"; sg += it.tone; sg += L"^"; sg += it.label; sg += L"^"; sg += it.value;
        }
        sig_ = sg;
    }

    void Draw(const PluginDisplay& d) {
        if (!bmp_) return;
        Graphics g(bmp_);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.Clear(Color(0, 0, 0, 0));
        const Metrics m = MetricsFor(compact_, stack_);
        // Re-derive scale from height for consistent text/icon sizes.
        double s = static_cast<double>(layout_.ph) / static_cast<double>(m.h);
        const Palette& pal = g_pluginLightTheme ? kPaletteLight : kPaletteDark;
        FontFamily fam(L"Segoe UI");
        Font fLabel(&fam, m.labelSize * static_cast<float>(s), FontStyleBold, UnitPixel);
        Font fValue(&fam, m.valueSize * static_cast<float>(s), FontStyleBold, UnitPixel);
        float iconSize = m.icon * static_cast<float>(s);
        for (size_t i = 0; i < d.items.size() && i < layout_.items.size(); ++i) {
            const auto& it = d.items[i];
            const auto& il = layout_.items[i];
            Rgb rgb = PluginToneRgb(it.tone, pal);
            Color toneCol = MakeColor(rgb);
            float baseline = il.centerY + m.baselineShift * static_cast<float>(s);
            if (il.hasIcon) {
                DrawPluginIcon(g, it.icon, il.x, il.centerY - iconSize / 2.0f, iconSize, toneCol);
            }
            DrawTextBaseline(g, it.label, fLabel, MakeColor(pal.label), il.labelX, baseline);
            DrawTextBaseline(g, it.value, fValue, toneCol, il.valueX, baseline);
        }
    }
public:
    static bool g_pluginLightTheme;
};
bool PluginStripRenderer::g_pluginLightTheme = false;

struct PluginWindowState {
    HWND hwnd = nullptr;
    std::unique_ptr<PluginStripRenderer> renderer;
};
std::map<std::wstring, PluginWindowState> g_pluginWindows;

LRESULT CALLBACK PluginWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void HideAllPluginWindows() {
    for (auto& kv : g_pluginWindows) {
        if (kv.second.hwnd && IsWindow(kv.second.hwnd) && IsWindowVisible(kv.second.hwnd)) {
            ShowWindow(kv.second.hwnd, SW_HIDE);
        }
    }
}

void DestroyAllPluginWindows() {
    for (auto& kv : g_pluginWindows) {
        if (kv.second.hwnd && IsWindow(kv.second.hwnd)) DestroyWindow(kv.second.hwnd);
        if (kv.second.renderer) kv.second.renderer->Destroy();
    }
    g_pluginWindows.clear();
}

bool ReadPluginDisplays(std::vector<PluginDisplay>& out) {
    out.clear();
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, tsmplugin::kShmName);
    if (!h) return false;
    const tsmplugin::StateShm* view = static_cast<const tsmplugin::StateShm*>(
        MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(tsmplugin::StateShm)));
    if (!view) {
        CloseHandle(h);
        return false;
    }
    tsmplugin::StateShm copy{};
    bool ok = false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        LONG s1 = view->seq;
        if (s1 & 1) continue;
        memcpy(&copy, view, sizeof(copy));
        MemoryBarrier();
        LONG s2 = view->seq;
        if (s1 == s2) { ok = true; break; }
    }
    UnmapViewOfFile(view);
    CloseHandle(h);
    if (!ok || copy.magic != tsmplugin::kMagic || copy.version != tsmplugin::kVersion) return false;
    if (copy.updatedTickMs == 0 || GetTickCount64() > copy.updatedTickMs + 5000) return false;
    uint32_t n = std::min<uint32_t>(copy.count, tsmplugin::kMaxPlugins);
    for (uint32_t i = 0; i < n; ++i) {
        const auto& p = copy.plugins[i];
        if (!p.enabled || p.itemCount <= 0) continue;
        PluginDisplay d;
        d.id = p.id;
        d.anchor = p.anchor;
        d.x = p.x;
        d.order = p.order;
        d.compact = p.compact != 0;
        d.stack = p.stack != 0;
        int items = std::min<int>(p.itemCount, tsmplugin::kMaxItems);
        for (int j = 0; j < items; ++j) {
            PluginDisplayItem it;
            it.icon = p.items[j].icon;
            it.tone = p.items[j].tone;
            it.label = p.items[j].label;
            it.value = p.items[j].value;
            d.items.push_back(it);
        }
        if (!d.items.empty()) out.push_back(d);
    }
    std::sort(out.begin(), out.end(), [](const PluginDisplay& a, const PluginDisplay& b) {
        if (a.order != b.order) return a.order < b.order;
        return a.id < b.id;
    });
    return !out.empty();
}

struct PluginRect { int l, t, r, b; };
bool RectOverlap(const PluginRect& a, const PluginRect& b) {
    return a.l < b.r && b.l < a.r && a.t < b.b && b.t < a.b;
}

void TickPlugins(const TaskbarAnchor& anchor, int mainX, int mainY, int mainW, int mainH, bool mainVisible) {
    std::vector<PluginDisplay> list;
    if (!ReadPluginDisplays(list)) {
        HideAllPluginWindows();
        return;
    }
    const double dpiScale = anchor.dpiScale > 0.25 ? anchor.dpiScale : 1.0;
    const int gap = std::max(4, static_cast<int>(std::lround(8.0 * dpiScale)));
    const int edge = std::max(4, static_cast<int>(std::lround(6.0 * dpiScale)));
    HWND hInstOwner = FindWindowW(L"Shell_TrayWnd", nullptr);

    // Drop windows for plugins that disappeared.
    for (auto it = g_pluginWindows.begin(); it != g_pluginWindows.end();) {
        bool present = false;
        for (const auto& d : list) if (d.id == it->first) { present = true; break; }
        if (!present) {
            if (it->second.hwnd && IsWindow(it->second.hwnd)) DestroyWindow(it->second.hwnd);
            if (it->second.renderer) it->second.renderer->Destroy();
            it = g_pluginWindows.erase(it);
        } else {
            ++it;
        }
    }

    auto lightDword = [](const wchar_t* name, DWORD def) -> DWORD {
        DWORD v = def, sz = sizeof(v);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     name, RRF_RT_REG_DWORD, nullptr, &v, &sz);
        return v;
    };
    DWORD light = lightDword(L"SystemUsesLightTheme", 0);
    PluginStripRenderer::g_pluginLightTheme = (light != 0);

    int leftL = 0, leftR = 0;
    bool hasLeft = GetLeftSlot(anchor, &leftL, &leftR);
    int rightL = anchor.taskbar.left + edge;
    if (anchor.hasAppIcons) rightL = std::max(rightL, static_cast<int>(anchor.appIconsRight) + gap);
    else if (anchor.hasApps) rightL = std::max(rightL, static_cast<int>(anchor.apps.right) + gap);
    int rightR = anchor.hasTray ? static_cast<int>(anchor.tray.left) - gap : static_cast<int>(anchor.taskbar.right) - edge;
    if (anchor.hasRightBound) {
        int rb = static_cast<int>(anchor.rightBound) - gap;
        if (rb < rightR) rightR = rb;
    }
    if (anchor.hasWidgets) {
        int wl = static_cast<int>(anchor.widgets.left);
        if (wl >= rightL && wl < rightR) rightR = wl - gap;
    }
    const int minX = static_cast<int>(anchor.taskbar.left) + edge;
    const int maxX = static_cast<int>(anchor.taskbar.right) - edge;

    std::vector<PluginRect> occupied;
    if (mainVisible && mainW > 0 && mainH > 0) {
        occupied.push_back({mainX, mainY, mainX + mainW, mainY + mainH});
    }
    int leftCursor = hasLeft ? leftL : minX;
    int rightCursor = rightR;

    for (const auto& d : list) {
        auto& st = g_pluginWindows[d.id];
        if (!st.renderer) st.renderer = std::make_unique<PluginStripRenderer>();
        if (!st.hwnd || !IsWindow(st.hwnd)) {
            DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
            HINSTANCE hInst = GetCurrentModuleHandle();
            st.hwnd = CreateBandedWidgetWindow(exStyle, kPluginWndClass, WS_POPUP, hInst);
            if (!st.hwnd) continue;
        }
        int pw = 0, ph = 0;
        st.renderer->Measure(d, dpiScale, &pw, &ph);
        if (pw <= 0 || ph <= 0) continue;
        int y = anchor.taskbar.top + (static_cast<int>(anchor.taskbar.bottom - anchor.taskbar.top) - ph) / 2;
        if (y < anchor.taskbar.top) y = anchor.taskbar.top;

        auto makeRect = [&](int px) -> PluginRect { return {px, y, px + pw, y + ph}; };
        auto overlapsAny = [&](int px) {
            PluginRect r = makeRect(px);
            for (const auto& o : occupied) if (RectOverlap(r, o)) return true;
            return false;
        };
        // Find a position inside a safe taskbar slot. Starting at the cursor,
        // scan in small steps so we can also fit around the main capsule without
        // ever crossing into app icons, search/Start, the widgets button or tray.
        auto placeInSlot = [&](int slotL, int slotR, bool fromRight, int cursor) -> int {
            if (slotR - slotL < pw) return INT_MIN;
            if (fromRight) {
                int start = std::min(cursor, slotR) - pw;
                for (int px = start; px >= slotL; px -= gap) {
                    if (!overlapsAny(px)) return px;
                }
            } else {
                int start = std::max(cursor, slotL);
                for (int px = start; px + pw <= slotR; px += gap) {
                    if (!overlapsAny(px)) return px;
                }
            }
            return INT_MIN;
        };

        int x = INT_MIN;
        bool placedInLeft = false;
        bool handled = false;
        if (d.anchor == L"custom") {
            int cx = anchor.taskbar.left + static_cast<int>(std::lround(d.x * dpiScale));
            if (cx < minX) cx = minX;
            if (cx + pw > maxX) cx = maxX - pw;
            for (int guard = 0; guard < 24 && cx + pw <= maxX; ++guard, cx += gap) {
                if (!overlapsAny(cx)) { x = cx; handled = true; break; }
            }
        } else if (d.anchor == L"main-left") {
            if (mainVisible) {
                int start = mainX - gap - pw;
                for (int px = start; px >= minX; px -= gap) {
                    if (!overlapsAny(px)) { x = px; handled = true; break; }
                }
            } else {
                if (hasLeft) {
                    x = placeInSlot(leftL, leftR, false, leftCursor);
                    if (x != INT_MIN) { handled = true; placedInLeft = true; }
                }
                if (!handled) {
                    x = placeInSlot(rightL, rightR, true, rightCursor);
                    if (x != INT_MIN) handled = true;
                }
            }
        } else if (d.anchor == L"main-right") {
            if (mainVisible) {
                int start = mainX + mainW + gap;
                for (int px = start; px + pw <= maxX; px += gap) {
                    if (!overlapsAny(px)) { x = px; handled = true; break; }
                }
            } else {
                x = placeInSlot(rightL, rightR, true, rightCursor);
                if (x != INT_MIN) handled = true;
                if (!handled && hasLeft) {
                    x = placeInSlot(leftL, leftR, false, leftCursor);
                    if (x != INT_MIN) { handled = true; placedInLeft = true; }
                }
            }
        } else if (d.anchor == L"left") {
            if (hasLeft) {
                x = placeInSlot(leftL, leftR, false, leftCursor);
                if (x != INT_MIN) { handled = true; placedInLeft = true; }
            }
            if (!handled) {
                x = placeInSlot(rightL, rightR, true, rightCursor);
                if (x != INT_MIN) handled = true;
            }
            if (!handled && !hasLeft) {
                // Fallback for taskbars where the Start button rect is unknown.
                int px = leftCursor;
                if (px >= minX && px + pw <= maxX && !overlapsAny(px)) { x = px; handled = true; placedInLeft = true; }
            }
        } else { // right
            x = placeInSlot(rightL, rightR, true, rightCursor);
            if (x != INT_MIN) {
                handled = true;
            } else if (hasLeft) {
                // No room between app icons and tray: use the left slot instead
                // of covering app icons.
                x = placeInSlot(leftL, leftR, false, leftCursor);
                if (x != INT_MIN) { handled = true; placedInLeft = true; }
            }
        }

        if (!handled) {
            if (st.hwnd && IsWindow(st.hwnd) && IsWindowVisible(st.hwnd)) ShowWindow(st.hwnd, SW_HIDE);
            continue;
        }
        occupied.push_back(makeRect(x));
        if (d.anchor == L"left" || d.anchor == L"right") {
            if (placedInLeft) leftCursor = std::max(leftCursor, x + pw + gap);
            else rightCursor = std::min(rightCursor, x - gap);
        }

        bool ok = st.renderer->Present(st.hwnd, d, dpiScale, x, y);
        if (ok) {
            if (!IsWindowVisible(st.hwnd)) ShowWindow(st.hwnd, SW_SHOWNOACTIVATE);
            SetWindowPos(st.hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    (void)hInstOwner;
}

struct SharedSensorsV1 {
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

// Reads CPU temperature / power / fan RPM published by TaskbarSysMonSvc (elevated,
// via PawnIO). Returns silently if the service or shared memory is unavailable.
void ApplyExternalSensors(DeviceMetrics& cpu) {
    static HANDLE hMap = nullptr;
    static const SharedSensorsV1* view = nullptr;
    static DWORD lastTry = 0;
    if (!view) {
        DWORD now = GetTickCount();
        if (lastTry == 0 || (now - lastTry) > 2000) {
            lastTry = now;
            HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Global\\TaskbarSysMonSensors_v1");
            if (h) {
                void* p = MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(SharedSensorsV1));
                if (p) {
                    view = static_cast<const SharedSensorsV1*>(p);
                    hMap = h;
                } else {
                    CloseHandle(h);
                }
            }
        }
    }
    if (!view) return;
    for (int attempt = 0; attempt < 4; ++attempt) {
        LONG s1 = view->seq;
        if (s1 & 1) continue;
        uint32_t magic = view->magic, ver = view->version, flags = view->flags;
        float temp = view->cpuTemp, limit = view->cpuTempLimit, power = view->cpuPower, fan = view->cpuFanRpm;
        uint64_t tick = view->updatedTickMs;
        MemoryBarrier();
        LONG s2 = view->seq;
        if (s1 != s2 || magic != 0x54534D31u || ver != 1) continue;
        if (GetTickCount64() > tick + 3000) {
            // Service restarted or stopped: drop the old section so we can reopen it.
            UnmapViewOfFile(view);
            CloseHandle(hMap);
            view = nullptr;
            hMap = nullptr;
            lastTry = 0;
            return;
        }
        if (flags & 1u) {
            cpu.hasTemp = true;
            cpu.temp = temp;
            cpu.tempLimit = (limit > 20.0f && limit < 125.0f) ? limit : 90.0;
            cpu.tempLimitKnown = true;
        }
        if (flags & 2u) {
            cpu.hasPower = true;
            cpu.power = power;
            cpu.powerLimitKnown = false;
        }
        if (flags & 4u) {
            cpu.hasFan = true;
            cpu.fan = fan;
            cpu.fanIsPercent = false;
        }
        return;
    }
}

void HideIfVisible(HWND hwnd) {
    if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
}

// ============================================================================
// Taskbar alignment override for right placement
// Windows 11 centers Start/Search/app icons; when the taskbar is full there is
// no free gap before the tray. Switching the taskbar to left alignment
// (TaskbarAl=0) moves Start + the running app list to the left and leaves room
// on the right. The original TaskbarAl value is remembered in our settings key
// and restored when right placement (or the option) is turned off.
// ============================================================================
const wchar_t* kTaskbarAdvancedKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

bool RegReadDword(HKEY root, const wchar_t* sub, const wchar_t* name, DWORD* out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    DWORD type = 0, data = 0, cb = sizeof(data);
    LONG rc = RegQueryValueExW(k, name, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb);
    RegCloseKey(k);
    if (rc == ERROR_SUCCESS && type == REG_DWORD) {
        if (out) *out = data;
        return true;
    }
    return false;
}

bool RegWriteDword(HKEY root, const wchar_t* sub, const wchar_t* name, DWORD value) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LONG rc = RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(k);
    return rc == ERROR_SUCCESS;
}

void RegRemoveValue(HKEY root, const wchar_t* sub, const wchar_t* name) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, sub, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, name);
    RegCloseKey(k);
}

// Migrate from the older v2 prototype that changed the global taskbar
// alignment (TaskbarAl). Restore the original alignment if that marker exists.
void RestoreLegacyTaskbarAl() {
    DWORD orig = 1;
    if (RegReadDword(HKEY_CURRENT_USER, L"Software\\TaskbarSysMon", L"TaskbarAlOriginal", &orig)) {
        RegWriteDword(HKEY_CURRENT_USER, kTaskbarAdvancedKey, L"TaskbarAl", orig);
        RegRemoveValue(HKEY_CURRENT_USER, L"Software\\TaskbarSysMon", L"TaskbarAlOriginal");
        V2Log(L"legacy TaskbarAl override restored (TaskbarAl=%lu)", orig);
    }
}

void TickWidget(HWND hwnd) {
    if (!g_renderer || !g_sensors) return;
    if (!IsWindows10Taskbar()) tsxaml::StartInit();
    HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!hTaskbar || !IsWindowVisible(hTaskbar) || IsFullScreenBlockingTaskbar(hTaskbar)) {
        HideIfVisible(hwnd);
        HideAllPluginWindows();
        return;
    }

    g_sensors->Poll();
    LoadSettings();
    Settings s = GetSettings();
    Config cfg;
    cfg.placement = (s.placement == L"left") ? 0 : 1;
    cfg.lines = s.lines;
    cfg.showTemp = s.showTemp;
    cfg.showLoad = s.showLoad;
    cfg.showClock = s.showClock;
    cfg.showPower = s.showPower;
    cfg.showFan = s.showFan;
    cfg.showMem = s.showMem;
    cfg.fanPercent = s.fanPercent;
    cfg.memPercent = s.memPercent;
    cfg.metricIcons = s.metricIcons;
    cfg.showGpu = s.showGpu;
    cfg.gpuIndex = s.gpuIndex;
    cfg.itemOrder = s.itemOrder;
    cfg.minVisible = s.minVisible;
    cfg.rotateSeconds = s.rotateSeconds;
    cfg.shiftTaskbarLeft = s.shiftTaskbarLeft;

    int gpuCount = static_cast<int>(g_sensors->Gpus().size());
    int wantGpu = gpuCount > 0 ? std::clamp(cfg.gpuIndex, 0, gpuCount - 1) : 0;
    if (g_sensors->SelectedGpuIndex() != wantGpu) g_sensors->SelectGpu(L"", wantGpu);

    TaskbarAnchor anchor = QueryTaskbar(true);
    if (!anchor.valid) {
        HideIfVisible(hwnd);
        HideAllPluginWindows();
        return;
    }

    RenderData rd;
    rd.cfg = cfg;
    DeviceMetrics cpu = g_sensors->Cpu();
    DeviceMetrics gpu = g_sensors->Gpu();
    ApplyExternalSensors(cpu);
    rd.cpu = cpu;
    rd.gpu = gpu;
    // Hide the GPU row when disabled in Settings or when the selected adapter
    // exposes no metrics at all (e.g. AMD/Intel iGPU without a supported backend).
    rd.gpu.present = cfg.showGpu && gpu.present &&
                     (gpu.hasTemp || gpu.hasLoad || gpu.hasClock || gpu.hasPower || gpu.hasFan || gpu.hasMem);
    rd.gpuCount = gpuCount;
    rd.gpuSelected = std::max(0, g_sensors->SelectedGpuIndex());
    {
        // Tighter per-metric widths; fan width depends on the units actually present
        // (CPU RPM needs room, GPU % / missing "--" does not).
        bool pctFan = (rd.cpu.hasFan && (rd.cpu.fanIsPercent || cfg.fanPercent)) ||
                      (rd.gpu.hasFan && (rd.gpu.fanIsPercent || cfg.fanPercent));
        bool rpmFan = (rd.cpu.hasFan && !(rd.cpu.fanIsPercent || cfg.fanPercent)) ||
                      (rd.gpu.hasFan && !(rd.gpu.fanIsPercent || cfg.fanPercent));
        bool memPctMode = cfg.memPercent &&
                          ((rd.cpu.hasMem && rd.cpu.hasMemPercent) ||
                           (rd.gpu.present && rd.gpu.hasMem && rd.gpu.hasMemPercent));
        rd.colW[0] = 38; // temp  "88°C"
        rd.colW[1] = 30; // load  "99%"
        rd.colW[2] = 52; // clock "4.55GHz"
        rd.colW[3] = 40; // power "142W"
        rd.colW[4] = (rpmFan ? 56 : (pctFan ? 34 : 22)) + (cfg.metricIcons ? kFanIconPad : 0);
        rd.colW[5] = (memPctMode ? 33 : 53) + (cfg.metricIcons ? kMemoryIconPad : 0); // memory "18.4GB" / "73%"
    }
    {
        DWORD light = 0, sz = sizeof(light);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                         L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &sz) != ERROR_SUCCESS) {
            light = 0;
        }
        rd.lightTaskbar = (light != 0);
    }

    std::vector<int> order = BuildOrder(cfg);
    // Fan speed is not available on many laptops / unsupported Super I/O boards.
    // Drop the fan metric automatically instead of reserving a column for "--".
    const bool anyFanShown = cpu.hasFan || (rd.gpu.present && gpu.hasFan);
    if (!anyFanShown) {
        order.erase(std::remove(order.begin(), order.end(), 4), order.end());
        if (order.empty()) order.push_back(0);
    }
    const int N = static_cast<int>(order.size());
    const int minVis = std::clamp(cfg.minVisible, 1, kMetricCount);
    const int rotSec = std::max(1, cfg.rotateSeconds);

    auto rotWidthFor = [&](int startIdx) {
        int mw = 0;
        for (int i = startIdx; i < N; ++i) mw = std::max(mw, rd.colW[order[i]]);
        return mw > 0 ? mw : rd.colW[0];
    };
    auto rotMetricAt = [&](int startIdx) {
        int rem = N - startIdx;
        if (rem <= 0) return order[0];
        unsigned long long step = GetTickCount64() / (1000ULL * static_cast<unsigned long long>(rotSec));
        return order[startIdx + static_cast<int>(step % static_cast<unsigned long long>(rem))];
    };

    const int gapPx = std::max(4, static_cast<int>(std::lround(8.0 * anchor.dpiScale)));
    const int edgePx = std::max(4, static_cast<int>(std::lround(6.0 * anchor.dpiScale)));

    // Right placement: reserve space between the app list and the tray by
    // growing the TaskbarFrameRepeater's right margin (XAML). The centered
    // Start/Search/app list group shifts left by the needed amount while the
    // weather widget and tray stay in place.
    static ULONGLONG g_nextMarginAdjustTick = 0;
    if (cfg.shiftTaskbarLeft && cfg.placement == 1) {
        if (tsxaml::IsReady() && GetTickCount64() >= g_nextMarginAdjustTick) {
            RenderData probe = rd;
            probe.cols = order;
            probe.rotateMetric = 0;
            probe.rotateWidth = 0;
            probe.scale = anchor.dpiScale;
            int fullW = 0, fullH = 0;
            g_renderer->Measure(probe, &fullW, &fullH);
            int applied = tsxaml::AppliedRightMarginPx();
            int shiftApplied = applied / 2;
            int trayLeft = anchor.hasTray ? static_cast<int>(anchor.tray.left)
                                          : static_cast<int>(anchor.taskbar.right) - edgePx;
            int appRight = anchor.hasAppIcons
                               ? static_cast<int>(anchor.appIconsRight)
                               : (anchor.hasApps ? static_cast<int>(anchor.apps.right)
                                                 : static_cast<int>(anchor.taskbar.left) + edgePx);
            int baselineAppRight = appRight + shiftApplied;
            int baselineStartLeft = anchor.hasStart ? static_cast<int>(anchor.start.left) + shiftApplied
                                                    : baselineAppRight;
            int currentGap = trayLeft - appRight;
            // Right slot: [appRight + gap] .. [trayLeft - gap]; need room for
            // the full capsule plus a gap on each side.
            int needGap = fullW + 2 * gapPx;
            int additional = std::max(0, needGap - currentGap);
            int totalShift = shiftApplied + additional;
            int maxShift = baselineStartLeft -
                           (anchor.hasWidgets ? static_cast<int>(anchor.widgets.right) + gapPx
                                              : static_cast<int>(anchor.taskbar.left) + edgePx);
            if (maxShift < 0) maxShift = 0;
            if (totalShift > maxShift) totalShift = maxShift;
            if (totalShift < 0) totalShift = 0;
            int wantMargin = totalShift * 2;
            if (wantMargin != applied &&
                (std::abs(wantMargin - applied) >= 4 || (applied == 0) != (wantMargin == 0))) {
                V2Log(L"reserve: applied=%d fullW=%d trayL=%d appR=%d startL=%d widgetsR=%d add=%d total=%d max=%d want=%d",
                      applied, fullW, trayLeft, appRight, anchor.hasStart ? static_cast<int>(anchor.start.left) : -1,
                      anchor.hasWidgets ? static_cast<int>(anchor.widgets.right) : -1, additional, totalShift,
                      maxShift, wantMargin);
                if (tsxaml::ApplyRightMarginPx(hTaskbar, wantMargin)) {
                    // Give the taskbar layout/animation time to settle before measuring.
                    Sleep(650);
                    g_uiaProbe.Invalidate();
                    anchor = QueryTaskbar(true);
                    if (!anchor.valid) {
                        HideIfVisible(hwnd);
        HideAllPluginWindows();
                        return;
                    }
                    g_nextMarginAdjustTick = GetTickCount64() + 2200;
                }
            }
        }
    } else {
        if (tsxaml::IsApplied() || tsxaml::HasStoredBaseline()) {
            tsxaml::ResetRightMargin(hTaskbar);
            Sleep(650);
            g_uiaProbe.Invalidate();
            anchor = QueryTaskbar(true);
            if (!anchor.valid) {
                HideIfVisible(hwnd);
        HideAllPluginWindows();
                return;
            }
        }
    }

    // Choose columns for the available pixel width at the given scale.
    // If the full order doesn't fit, lower-priority items collapse into one
    // rotating cell while at least minVisible priority columns stay visible.
    auto chooseCols = [&](int availPx, double scale) {
        rd.cols = order;
        rd.rotateMetric = 0;
        rd.rotateWidth = rotWidthFor(0);
        rd.scale = scale;
        int w = 0, h = 0;
        g_renderer->Measure(rd, &w, &h);
        if (availPx <= 0 || w <= availPx) return;

        for (int k = N - 2; k >= minVis; --k) {
            if (k < 1) break;
            std::vector<int> cols(order.begin(), order.begin() + k);
            cols.push_back(kRotateColumn);
            rd.cols = cols;
            rd.rotateWidth = rotWidthFor(k);
            rd.rotateMetric = rotMetricAt(k);
            g_renderer->Measure(rd, &w, &h);
            if (w <= availPx) return;
        }
        // Still too wide: use the minimum visible layout (or full layout if a
        // rotating cell would not save any width). Caller scales it down.
        int k = std::min(minVis, N);
        if (N >= 3 && k <= N - 2) {
            std::vector<int> cols(order.begin(), order.begin() + k);
            cols.push_back(kRotateColumn);
            rd.cols = cols;
            rd.rotateWidth = rotWidthFor(k);
            rd.rotateMetric = rotMetricAt(k);
        } else {
            rd.cols = order;
            rd.rotateMetric = 0;
            rd.rotateWidth = rotWidthFor(0);
        }
        rd.scale = scale;
        g_renderer->Measure(rd, &w, &h);
    };

    auto measureNow = [&]() {
        int w = 0, h = 0;
        g_renderer->Measure(rd, &w, &h);
        return std::make_pair(w, h);
    };

    int pw = 0, ph = 0;
    int x = 0, y = 0;
    bool placed = false;
    const double dpiScale = anchor.dpiScale;

    auto trySlot = [&](int availPx, double minFit) -> bool {
        if (availPx <= 0) return false;
        chooseCols(availPx, dpiScale);
        auto wh = measureNow();
        if (wh.first > availPx) {
            double fit = static_cast<double>(availPx) / static_cast<double>(wh.first);
            if (fit < minFit) return false;
            rd.scale = dpiScale * fit;
            wh = measureNow();
            if (wh.first > availPx) {
                rd.scale *= (static_cast<double>(availPx) / static_cast<double>(wh.first)) * 0.995;
                wh = measureNow();
            }
        }
        pw = wh.first;
        ph = wh.second;
        return true;
    };
    auto leftSlot = [&](int* outX) -> int {
        int lx = 0, rl = 0;
        if (!GetLeftSlot(anchor, &lx, &rl)) return -1;
        if (outX) *outX = lx;
        return rl - lx;
    };
    auto rightSlot = [&](int* outLeft, int* outRight) -> int {
        int ll = anchor.taskbar.left + edgePx;
        if (anchor.hasAppIcons) ll = std::max(ll, static_cast<int>(anchor.appIconsRight) + gapPx);
        else if (anchor.hasApps) ll = std::max(ll, static_cast<int>(anchor.apps.right) + gapPx);
        int rl = anchor.hasTray ? static_cast<int>(anchor.tray.left) - gapPx
                                : static_cast<int>(anchor.taskbar.right) - edgePx;
        if (anchor.hasRightBound) {
            int rb = static_cast<int>(anchor.rightBound) - gapPx;
            if (rb < rl) rl = rb;
        }
        // Left-aligned taskbar: the weather/widgets button sits on the right
        // side (between the app group and the tray); keep the capsule clear of
        // it as well.
        if (anchor.hasWidgets) {
            LONG wl = anchor.widgets.left;
            if (wl >= ll && wl < rl) rl = static_cast<int>(wl) - gapPx;
        }
        if (outLeft) *outLeft = ll;
        if (outRight) *outRight = rl;
        return rl - ll;
    };

    if (cfg.placement == 0) {
        int lx = 0;
        int avail = leftSlot(&lx);
        if (avail > 0 && trySlot(avail, 0.50)) {
            x = lx;
            placed = true;
        }
    }
    if (!placed) {
        int ll = 0, rl = 0;
        int avail = rightSlot(&ll, &rl);
        if (cfg.placement != 0) {
            // Right placement only when the real gap before the tray is usable;
            // otherwise fall back to the left slot instead of overlapping icons.
            if (trySlot(avail, 0.68)) {
                x = std::max(ll, rl - pw);
                placed = true;
            } else {
                int lx = 0;
                int lavail = leftSlot(&lx);
                if (lavail > 0 && trySlot(lavail, 0.50)) {
                    x = lx;
                    placed = true;
                }
            }
        }
        if (!placed) {
            if (trySlot(avail, 0.0)) {
                x = std::max(ll, rl - pw);
                placed = true;
            }
        }
    }
    if (!placed) {
        HideIfVisible(hwnd);
        HideAllPluginWindows();
        return;
    }

    y = anchor.taskbar.top + (anchor.taskbar.bottom - anchor.taskbar.top - ph) / 2;
    if (y < anchor.taskbar.top) y = anchor.taskbar.top;

    bool ok = g_renderer->Present(hwnd, rd, x, y);
    if (ok) {
        if (!IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        // Keep our window at the top of the immersive band on every tick
        // (Explorer can raise Shell_TrayWnd within the band).
        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    TickPlugins(anchor, x, y, pw, ph, ok);
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_TIMER:
            if (wParam == kTimerId) {
                if (!g_hCachedTaskbar || !IsWindow(g_hCachedTaskbar)) {
                    g_hCachedTaskbar = nullptr;
                    PostMessageW(hWnd, WM_CLOSE, 0, 0);
                    return 0;
                }
                TickWidget(hWnd);
            }
            return 0;
        case WM_APP_SETTINGS_CHANGED:
            LoadSettings();
            TickWidget(hWnd);
            return 0;
        case WM_APP_REPOSITION:
            TickWidget(hWnd);
            return 0;
        case WM_PAINT:
            ValidateRect(hWnd, nullptr);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_CLOSE:
            KillTimer(hWnd, kTimerId);
            DestroyWindow(hWnd);
            return 0;
        case WM_NCDESTROY: {
            {
                std::lock_guard<std::mutex> lock(g_wndLifecycleMutex);
                g_hWnd.store(nullptr);
            }
            PostQuitMessage(0);
            break;
        }
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

HWND CreateBandedWidgetWindow(DWORD exStyle, LPCWSTR className, DWORD style, HINSTANCE hInstance) {
    static CreateWindowInBand_t pCreateWindowInBand =
        reinterpret_cast<CreateWindowInBand_t>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "CreateWindowInBand"));
    if (pCreateWindowInBand) {
        HWND hwnd = pCreateWindowInBand(exStyle, className, L"", style, 0, 0, 1, 1, nullptr, nullptr,
                                        hInstance, nullptr, ZBID_IMMERSIVE_NOTIFICATION);
        if (hwnd) {
            g_usingBandedWindow.store(true);
            V2Log(L"CreateWindowInBand succeeded (ZBID_IMMERSIVE_NOTIFICATION)");
            return hwnd;
        }
        V2Log(L"CreateWindowInBand failed, gle=%lu -- falling back to topmost", GetLastError());
    } else {
        V2Log(L"CreateWindowInBand not exported -- falling back to topmost");
    }
    g_usingBandedWindow.store(false);
    return CreateWindowExW(exStyle | WS_EX_TOPMOST, className, L"", style, 0, 0, 1, 1, nullptr, nullptr, hInstance, nullptr);
}

DWORD WINAPI WidgetMessageLoop(LPVOID) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_renderer = new CapsuleRenderer();
    g_sensors = new SensorEngine();
    g_sensors->Init();

    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    SetEvent(g_hQueueReady);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetCurrentModuleHandle();
    wc.hbrBackground = nullptr;
    LPCWSTR szClassName = L"TaskbarSysMonWidgetV2";
    wc.lpszClassName = szClassName;
    if (!RegisterClassW(&wc)) {
        V2Log(L"RegisterClassW failed, gle=%lu", GetLastError());
        return 0;
    }
    WNDCLASSW pwc{};
    pwc.lpfnWndProc = PluginWndProc;
    pwc.hInstance = wc.hInstance;
    pwc.hbrBackground = nullptr;
    pwc.lpszClassName = kPluginWndClass;
    if (!RegisterClassW(&pwc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        V2Log(L"RegisterClassW(plugin) failed, gle=%lu", GetLastError());
    }

    bool quitRequested = false;
    auto quitSignaled = [&]() {
        return quitRequested || WaitForSingleObject(g_quitEvent, 0) == WAIT_OBJECT_0;
    };

    while (!g_exiting.load() && !quitSignaled()) {
        HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (!hTaskbar) {
            HANDLE waits[2] = {g_quitEvent, g_hExitEvent};
            DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 1000);
            if (wr == WAIT_OBJECT_0 || wr == WAIT_OBJECT_0 + 1) break;
            continue;
        }
        DWORD pid = 0;
        DWORD tid = GetWindowThreadProcessId(hTaskbar, &pid);
        g_hCachedTaskbar = hTaskbar;

        DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
        HWND hwnd = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_wndLifecycleMutex);
            if (g_exiting.load() || quitSignaled()) break;
            hwnd = CreateBandedWidgetWindow(exStyle, szClassName, WS_POPUP, wc.hInstance);
            if (hwnd) g_hWnd.store(hwnd);
        }
        if (!hwnd) {
            V2Log(L"Widget window creation failed, gle=%lu", GetLastError());
            HANDLE waits[2] = {g_quitEvent, g_hExitEvent};
            DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 1000);
            if (wr == WAIT_OBJECT_0 || wr == WAIT_OBJECT_0 + 1) break;
            continue;
        }

        SetTimer(hwnd, kTimerId, 1000, nullptr);
        PostMessageW(hwnd, WM_APP_SETTINGS_CHANGED, 0, 0);

        g_hDestroyHook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY, nullptr,
            [](HWINEVENTHOOK, DWORD, HWND hwndHook, LONG idObj, LONG, DWORD, DWORD) {
                if (idObj == OBJID_WINDOW && hwndHook == g_hCachedTaskbar) {
                    g_hCachedTaskbar = nullptr;
                    HWND widget = g_hWnd.load();
                    if (widget) PostMessageW(widget, WM_CLOSE, 0, 0);
                }
            }, pid, tid, WINEVENT_OUTOFCONTEXT);

        g_hLocationHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
            [](HWINEVENTHOOK, DWORD, HWND hwndHook, LONG idObj, LONG, DWORD, DWORD) {
                if (idObj == OBJID_WINDOW && hwndHook == g_hCachedTaskbar) {
                    HWND widget = g_hWnd.load();
                    if (widget) PostMessageW(widget, WM_APP_REPOSITION, 0, 0);
                }
            }, pid, tid, WINEVENT_OUTOFCONTEXT);

        bool windowClosed = false;
        while (!quitSignaled()) {
            DWORD wr = MsgWaitForMultipleObjects(1, &g_quitEvent, FALSE, INFINITE, QS_ALLINPUT);
            if (wr == WAIT_OBJECT_0) break;
            if (wr == WAIT_OBJECT_0 + 1) {
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) { windowClosed = true; break; }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                if (windowClosed) break;
            }
        }

        if (!windowClosed && quitSignaled()) {
            HWND widget = g_hWnd.load();
            if (widget && IsWindow(widget)) {
                KillTimer(widget, kTimerId);
                DestroyWindow(widget);
            }
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            quitRequested = true;
        }

        if (g_hLocationHook) { UnhookWinEvent(g_hLocationHook); g_hLocationHook = nullptr; }
        if (g_hDestroyHook) { UnhookWinEvent(g_hDestroyHook); g_hDestroyHook = nullptr; }
        DestroyAllPluginWindows();
        g_hCachedTaskbar = nullptr;
    }

    DestroyAllPluginWindows();
    UnregisterClassW(kPluginWndClass, wc.hInstance);
    UnregisterClassW(szClassName, wc.hInstance);
    delete g_sensors; g_sensors = nullptr;
    delete g_renderer; g_renderer = nullptr;
    CoUninitialize();
    return 0;
}

} // namespace

// Entry point called by TaskbarSysMonV2Bootstrap.dll on its own thread in explorer.exe.
// Returns when the quit event is signaled; all resources are released before return.
extern "C" __declspec(dllexport) DWORD WINAPI TaskbarSysMonWidgetThread(LPVOID) {
    const DWORD pid = GetCurrentProcessId();
    wchar_t name[128];
    swprintf_s(name, L"Local\\TaskbarSysMonV2Quit_%lu", pid);
    g_quitEvent = CreateEventW(nullptr, TRUE, FALSE, name);
    swprintf_s(name, L"Local\\TaskbarSysMonV2Loaded_%lu", pid);
    g_loadedEvent = CreateEventW(nullptr, TRUE, FALSE, name);
    if (!g_quitEvent || !g_loadedEvent) {
        V2Log(L"event creation failed, gle=%lu", GetLastError());
        if (g_quitEvent) { CloseHandle(g_quitEvent); g_quitEvent = nullptr; }
        if (g_loadedEvent) { CloseHandle(g_loadedEvent); g_loadedEvent = nullptr; }
        return 1;
    }
    ResetEvent(g_quitEvent);

    V2Log(L"widget thread starting (pid=%lu)", pid);
    LogWidgetEnvironment();
    RestoreLegacyTaskbarAl();
    if (!IsWindows10Taskbar()) tsxaml::StartInit();
    LoadSettings();
    GdiplusStartupInput gdiplusStartupInput;
    if (GdiplusStartup(&g_gdiplusToken, &gdiplusStartupInput, nullptr) != Ok) {
        V2Log(L"GdiplusStartup failed");
        CloseHandle(g_quitEvent); g_quitEvent = nullptr;
        CloseHandle(g_loadedEvent); g_loadedEvent = nullptr;
        return 1;
    }
    g_exiting.store(false);
    g_hExitEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_hQueueReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_hExitEvent || !g_hQueueReady) {
        V2Log(L"event creation failed (2), gle=%lu", GetLastError());
        if (g_hExitEvent) { CloseHandle(g_hExitEvent); g_hExitEvent = nullptr; }
        if (g_hQueueReady) { CloseHandle(g_hQueueReady); g_hQueueReady = nullptr; }
        GdiplusShutdown(g_gdiplusToken); g_gdiplusToken = 0;
        CloseHandle(g_quitEvent); g_quitEvent = nullptr;
        CloseHandle(g_loadedEvent); g_loadedEvent = nullptr;
        return 1;
    }
    g_hThread = CreateThread(nullptr, 0, WidgetMessageLoop, nullptr, 0, &g_threadId);
    if (!g_hThread) {
        V2Log(L"CreateThread failed, gle=%lu", GetLastError());
        CloseHandle(g_hExitEvent); g_hExitEvent = nullptr;
        CloseHandle(g_hQueueReady); g_hQueueReady = nullptr;
        GdiplusShutdown(g_gdiplusToken); g_gdiplusToken = 0;
        CloseHandle(g_quitEvent); g_quitEvent = nullptr;
        CloseHandle(g_loadedEvent); g_loadedEvent = nullptr;
        return 1;
    }
    SetEvent(g_loadedEvent);
    V2Log(L"widget thread running (pid=%lu)", pid);

    WaitForSingleObject(g_hThread, INFINITE);
    CloseHandle(g_hThread);
    g_hThread = nullptr;
    g_threadId = 0;
    // Restore the taskbar app-list margin if we reserved space for right placement.
    if (tsxaml::IsApplied() || tsxaml::HasStoredBaseline()) {
        HWND hTb = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (hTb) tsxaml::ResetRightMargin(hTb);
    }
    if (g_hQueueReady) { CloseHandle(g_hQueueReady); g_hQueueReady = nullptr; }
    if (g_hExitEvent) { CloseHandle(g_hExitEvent); g_hExitEvent = nullptr; }
    if (g_gdiplusToken) { GdiplusShutdown(g_gdiplusToken); g_gdiplusToken = 0; }
    CloseHandle(g_loadedEvent); g_loadedEvent = nullptr;
    CloseHandle(g_quitEvent); g_quitEvent = nullptr;
    V2Log(L"widget thread stopped (pid=%lu)", pid);
    return 0;
}

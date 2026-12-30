#include "render.h"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cwchar>

using namespace Gdiplus;

namespace {

const int kColW[5] = {58, 48, 68, 48, 66}; // temp, load, clock, power, fan (logical px)
const int kPadL2 = 11, kPadR2 = 13, kLabelW = 46, kGap2 = 6;
const int kPadL1 = 12, kPadR1 = 14;
const int kHeight2 = 48;
const int kHeight1 = 36;

struct Rgb { BYTE r, g, b; };
const Rgb kMint{0x46, 0xE3, 0xB7};
const Rgb kAmber{0xFF, 0xCB, 0x61};
const Rgb kOrange{0xFF, 0x9A, 0x62};
const Rgb kRed{0xFF, 0x61, 0x88};
const Rgb kIce{0xDC, 0xE7, 0xFF};
const Rgb kDim{0x7C, 0x88, 0x9E};
const Rgb kCpuLab{0x8F, 0xD3, 0xFF};
const Rgb kGpuLab{0xC9, 0xB8, 0xFF};

Rgb LevelRgb(Level l) {
    switch (l) {
        case Level::Good: return kMint;
        case Level::Warn: return kAmber;
        case Level::High: return kOrange;
        case Level::Critical: return kRed;
        default: return kIce;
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

void BuildCells(const DeviceMetrics& m, Cell out[5]) {
    // 0 temp
    if (m.hasTemp && m.temp > -40.0 && m.temp < 200.0) {
        out[0] = {FmtInt(m.temp), L"°C", TempLevel(m), false};
    } else {
        out[0] = {L"—", L"", Level::Neutral, true};
    }
    // 1 load
    if (m.hasLoad) {
        out[1] = {FmtInt(m.load), L"%", LoadLevel(m), false};
    } else {
        out[1] = {L"—", L"", Level::Neutral, true};
    }
    // 2 clock
    if (m.hasClock && m.clockGHz > 0.0) {
        out[2] = {FmtClock(m.clockGHz), L"GHz", Level::Neutral, false};
    } else {
        out[2] = {L"—", L"", Level::Neutral, true};
    }
    // 3 power
    if (m.hasPower && m.power > 0.0) {
        out[3] = {FmtInt(m.power), L"W", PowerLevel(m), false};
    } else {
        out[3] = {L"—", L"", Level::Neutral, true};
    }
    // 4 fan
    if (m.hasFan) {
        out[4] = {FmtInt(m.fan), m.fanIsPercent ? L"%" : L"RPM", FanLevel(m), false};
    } else {
        out[4] = {L"—", L"", Level::Neutral, true};
    }
}

struct Layout {
    int pw = 0, ph = 0;
    int logicalW = 0, logicalH = 0;
    bool twoLine = true;
    std::vector<int> cols; // 0..4
    // 1-line segments (physical px, relative to capsule left)
    struct Seg { float x = 0, w = 0; };
    std::vector<Seg> g1, g2; // [0]=label, [1..]=metrics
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
    // logical 18 x 14 box scaled into w x h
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

void AddRect(RECT r, int* x0, int* y0, int* x1, int* y1) { *x0 = r.left; *y0 = r.top; *x1 = r.right; *y1 = r.bottom; }

} // namespace

// ---------------------------------------------------------------- Impl
struct CapsuleRenderer::Impl {
    HDC memDC = nullptr;
    HBITMAP hDib = nullptr;
    HGDIOBJ hOld = nullptr;
    Gdiplus::Bitmap* bmp = nullptr;
    int surfW = 0, surfH = 0;
    int lastX = INT_MIN, lastY = INT_MIN;
    bool presented = false;
    std::wstring drawnSig;

    Cell cellsCpu[5], cellsGpu[5];
    std::wstring labelCpu = L"CPU", labelGpu = L"GPU";
    Layout layout;
    std::wstring sig;

    ~Impl() { Destroy(); }

    void DestroySurface() {
        delete bmp; bmp = nullptr;
        if (memDC && hOld) { SelectObject(memDC, hOld); hOld = nullptr; }
        if (hDib) { DeleteObject(hDib); hDib = nullptr; }
        if (memDC) { DeleteDC(memDC); memDC = nullptr; }
        surfW = surfH = 0;
    }

    void Destroy() {
        DestroySurface();
        presented = false;
        drawnSig.clear();
        lastX = lastY = INT_MIN;
    }

    bool EnsureSurface(int w, int h) {
        if (bmp && surfW == w && surfH == h) return true;
        DestroySurface();
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC screen = GetDC(nullptr);
        memDC = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!memDC) return false;
        void* bits = nullptr;
        hDib = CreateDIBSection(memDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!hDib || !bits) { DestroySurface(); return false; }
        hOld = SelectObject(memDC, hDib);
        bmp = new Gdiplus::Bitmap(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
        if (!bmp || bmp->GetLastStatus() != Ok) { DestroySurface(); return false; }
        surfW = w; surfH = h;
        presented = false;
        return true;
    }

    void Prepare(const RenderData& d) {
        BuildCells(d.cpu, cellsCpu);
        BuildCells(d.gpu, cellsGpu);
        labelCpu = L"CPU";
        if (d.gpuCount > 1 && d.gpuSelected >= 0) {
            wchar_t b[16];
            swprintf(b, 16, L"GPU%d", d.gpuSelected + 1);
            labelGpu = b;
        } else {
            labelGpu = L"GPU";
        }

        Layout lo;
        lo.twoLine = (d.cfg.lines != 1);
        lo.cols.clear();
        if (d.cfg.showTemp) lo.cols.push_back(0);
        if (d.cfg.showLoad) lo.cols.push_back(1);
        if (d.cfg.showClock) lo.cols.push_back(2);
        if (d.cfg.showPower) lo.cols.push_back(3);
        if (d.cfg.showFan) lo.cols.push_back(4);
        if (lo.cols.empty()) lo.cols.push_back(0);

        double s = d.scale > 0.25 ? d.scale : 1.0;

        if (lo.twoLine) {
            lo.logicalH = kHeight2;
            int w = kPadL2 + kLabelW + kGap2;
            for (size_t i = 0; i < lo.cols.size(); ++i) {
                w += kColW[lo.cols[i]];
                if (i + 1 < lo.cols.size()) w += kGap2;
            }
            w += kPadR2;
            lo.logicalW = w;
            lo.pw = static_cast<int>(std::lround(w * s));
            lo.ph = static_cast<int>(std::lround(lo.logicalH * s));
        } else {
            // 1-line: measure natural text widths with GDI+ scratch surface
            lo.logicalH = kHeight1;
            Bitmap scratch(1, 1, PixelFormat32bppPARGB);
            Graphics g(&scratch);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            FontFamily fam(L"Segoe UI");
            const float fTemp = 16.0f * (float)s, fLoad = 14.5f * (float)s, fClock = 13.0f * (float)s,
                        fPower = 13.5f * (float)s, fFan = 12.5f * (float)s, fUnit = 8.0f * (float)s,
                        fLabel = 9.0f * (float)s;
            Font numFonts[5] = {
                Font(&fam, fTemp, FontStyleBold, UnitPixel),
                Font(&fam, fLoad, FontStyleBold, UnitPixel),
                Font(&fam, fClock, FontStyleBold, UnitPixel),
                Font(&fam, fPower, FontStyleBold, UnitPixel),
                Font(&fam, fFan, FontStyleBold, UnitPixel)
            };
            Font unitFont(&fam, fUnit, FontStyleBold, UnitPixel);
            Font labelFont(&fam, fLabel, FontStyleBold, UnitPixel);
            float unitGap = 1.4f * (float)s;
            float innerGap = 5.0f * (float)s;
            float iconW = 13.0f * (float)s;
            float iconGap = 3.0f * (float)s;

            auto buildGroup = [&](const std::wstring& label, const Cell* cells, std::vector<Layout::Seg>& segs, float startX) -> float {
                segs.clear();
                float lw = iconW + iconGap + MeasureW(g, label, labelFont);
                segs.push_back({startX, lw});
                float cur = startX + lw;
                for (size_t i = 0; i < lo.cols.size(); ++i) {
                    const Cell& c = cells[lo.cols[i]];
                    float wNum = MeasureW(g, c.num, numFonts[lo.cols[i]]);
                    float w = wNum;
                    if (!c.unit.empty()) w += unitGap + MeasureW(g, c.unit, unitFont);
                    cur += innerGap;
                    segs.push_back({cur, w});
                    cur += w;
                }
                return cur - startX;
            };

            float padL = kPadL1 * (float)s, padR = kPadR1 * (float)s, sepGap = 8.0f * (float)s;
            std::vector<Layout::Seg> g1, g2;
            // First pass with dummy start to measure widths.
            float w1 = buildGroup(labelCpu, cellsCpu, g1, 0.0f);
            float w2 = buildGroup(labelGpu, cellsGpu, g2, 0.0f);
            float total = padL + w1 + sepGap + 1.0f * (float)s + sepGap + w2 + padR;
            lo.pw = static_cast<int>(std::ceil(total));
            lo.ph = static_cast<int>(std::lround(lo.logicalH * s));
            // Second pass with real offsets
            lo.sepX = padL + w1 + sepGap;
            buildGroup(labelCpu, cellsCpu, lo.g1, padL);
            buildGroup(labelGpu, cellsGpu, lo.g2, lo.sepX + 1.0f * (float)s + sepGap);
            lo.logicalW = static_cast<int>(std::lround(lo.pw / s));
        }
        layout = lo;

        // Signature for change detection
        std::wstring sg;
        sg.reserve(256);
        auto addCell = [&](const Cell& c) {
            sg += c.num; sg += L'|'; sg += c.unit; sg += L'|';
            sg += static_cast<wchar_t>(L'0' + static_cast<int>(c.level));
            sg += c.missing ? L'1' : L'0';
        };
        sg += labelCpu; sg += L'/'; sg += labelGpu; sg += L'#';
        for (int i = 0; i < 5; ++i) addCell(cellsCpu[i]);
        sg += L'#';
        for (int i = 0; i < 5; ++i) addCell(cellsGpu[i]);
        wchar_t tail[96];
        swprintf(tail, 96, L"#%d.%d.%d.%d.%d.%d.%d|%d|%d|%d|%d|%d",
                 d.cfg.lines, d.cfg.showTemp ? 1 : 0, d.cfg.showLoad ? 1 : 0, d.cfg.showClock ? 1 : 0,
                 d.cfg.showPower ? 1 : 0, d.cfg.showFan ? 1 : 0, d.gpuCount > 1 ? 1 : 0,
                 static_cast<int>(std::lround(s * 1000.0)), lo.pw, lo.ph, static_cast<int>(lo.cols.size()), d.gpuSelected);
        sg += tail;
        sig = sg;
    }

    void DrawValue2(Graphics& g, Font& numFont, Font& unitFont, const Cell& c, float colRight, float baseline,
                    float unitGap, float unitAlpha) {
        Rgb rgb = c.missing ? kDim : LevelRgb(c.level);
        float wNum = MeasureW(g, c.num, numFont);
        float wUnit = c.unit.empty() ? 0.0f : MeasureW(g, c.unit, unitFont);
        float total = wNum + (c.unit.empty() ? 0.0f : unitGap + wUnit);
        float x = colRight - total;
        DrawTextBaseline(g, c.num, numFont, MakeColor(rgb), x, baseline);
        if (!c.unit.empty()) {
            DrawTextBaseline(g, c.unit, unitFont, MakeColor(rgb, static_cast<BYTE>(unitAlpha)), x + wNum + unitGap, baseline);
        }
    }

    void DrawValueInline(Graphics& g, Font& numFont, Font& unitFont, const Cell& c, float x, float baseline,
                         float unitGap, float unitAlpha) {
        Rgb rgb = c.missing ? kDim : LevelRgb(c.level);
        DrawTextBaseline(g, c.num, numFont, MakeColor(rgb), x, baseline);
        if (!c.unit.empty()) {
            float wNum = MeasureW(g, c.num, numFont);
            DrawTextBaseline(g, c.unit, unitFont, MakeColor(rgb, static_cast<BYTE>(unitAlpha)), x + wNum + unitGap, baseline);
        }
    }

    void Draw(const RenderData& d) {
        const int pw = layout.pw, ph = layout.ph;
        if (!bmp) return;
        Graphics g(bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.Clear(Color(0, 0, 0, 0));

        const float s = (d.scale > 0.25 ? static_cast<float>(d.scale) : 1.0f);
        const float W = static_cast<float>(pw), H = static_cast<float>(ph);

        // Capsule background + border
        GraphicsPath bgPath;
        AddRoundRect(bgPath, 0.5f, 0.5f, W - 1.0f, H - 1.0f, (H - 1.0f) / 2.0f);
        LinearGradientBrush bg(PointF(0, 0), PointF(0, H), Color(255, 0x11, 0x1A, 0x2C), Color(255, 0x08, 0x0D, 0x16));
        g.FillPath(&bg, &bgPath);
        Pen borderPen(Color(82, 121, 150, 232), std::max(1.0f, 1.0f * s));
        g.DrawPath(&borderPen, &bgPath);

        FontFamily fam(L"Segoe UI");
        const float unitAlpha = 158.0f;

        if (layout.twoLine) {
            Font fTemp(&fam, 17.0f * s, FontStyleBold, UnitPixel);
            Font fLoad(&fam, 15.0f * s, FontStyleBold, UnitPixel);
            Font fClock(&fam, 13.5f * s, FontStyleBold, UnitPixel);
            Font fPower(&fam, 14.5f * s, FontStyleBold, UnitPixel);
            Font fFan(&fam, 13.5f * s, FontStyleBold, UnitPixel);
            Font fUnit(&fam, 9.0f * s, FontStyleBold, UnitPixel);
            Font fTempUnit(&fam, 9.5f * s, FontStyleBold, UnitPixel);
            Font fLabel(&fam, 9.5f * s, FontStyleBold, UnitPixel);
            Font* numFonts[5] = {&fTemp, &fLoad, &fClock, &fPower, &fFan};
            Font* unitFonts[5] = {&fTempUnit, &fUnit, &fUnit, &fUnit, &fUnit};
            const float unitGap = 1.6f * s;

            for (int row = 0; row < 2; ++row) {
                const bool isCpu = (row == 0);
                const Cell* cells = isCpu ? cellsCpu : cellsGpu;
                float rowCenter = (row == 0 ? 13.5f : 34.5f) * s;
                float baseline = rowCenter + 5.85f * s;

                // Label icon + text
                float lx = kPadL2 * s;
                float iconSize = 14.0f * s;
                float iy = rowCenter - iconSize / 2.0f;
                const Rgb& labRgb = isCpu ? kCpuLab : kGpuLab;
                if (isCpu) DrawCpuIcon(g, lx, iy, iconSize, labRgb);
                else DrawGpuIcon(g, lx - 0.5f * s, rowCenter - 6.75f * s, 15.5f * s, 13.5f * s, labRgb);
                float labelX = lx + 15.5f * s + 2.5f * s;
                DrawTextBaseline(g, isCpu ? labelCpu : labelGpu, fLabel, Color(235, 238, 244, 255), labelX, baseline);

                // Columns
                float cx = (kPadL2 + kLabelW + kGap2) * s;
                for (size_t i = 0; i < layout.cols.size(); ++i) {
                    int ci = layout.cols[i];
                    float cw = kColW[ci] * s;
                    DrawValue2(g, *numFonts[ci], *unitFonts[ci], cells[ci], cx + cw, baseline, unitGap, unitAlpha);
                    cx += cw + kGap2 * s;
                }
            }
        } else {
            Font fTemp(&fam, 16.0f * s, FontStyleBold, UnitPixel);
            Font fLoad(&fam, 14.5f * s, FontStyleBold, UnitPixel);
            Font fClock(&fam, 13.0f * s, FontStyleBold, UnitPixel);
            Font fPower(&fam, 13.5f * s, FontStyleBold, UnitPixel);
            Font fFan(&fam, 12.5f * s, FontStyleBold, UnitPixel);
            Font fUnit(&fam, 8.0f * s, FontStyleBold, UnitPixel);
            Font fLabel(&fam, 9.0f * s, FontStyleBold, UnitPixel);
            Font* numFonts[5] = {&fTemp, &fLoad, &fClock, &fPower, &fFan};
            const float unitGap = 1.4f * s;
            const float centerY = 18.0f * s;
            const float baseline = centerY + 5.6f * s;

            auto drawGroup = [&](bool isCpu, const std::vector<Layout::Seg>& segs) {
                const Cell* cells = isCpu ? cellsCpu : cellsGpu;
                const Rgb& labRgb = isCpu ? kCpuLab : kGpuLab;
                float iconSize = 13.0f * s;
                float iy = centerY - iconSize / 2.0f;
                if (!segs.empty()) {
                    if (isCpu) DrawCpuIcon(g, segs[0].x, iy, iconSize, labRgb);
                    else DrawGpuIcon(g, segs[0].x - 0.5f * s, centerY - 6.5f * s, 15.0f * s, 13.0f * s, labRgb);
                    float labelX = segs[0].x + 13.0f * s + 3.0f * s;
                    DrawTextBaseline(g, isCpu ? labelCpu : labelGpu, fLabel, Color(235, 238, 244, 255), labelX, baseline);
                }
                for (size_t i = 0; i < layout.cols.size() && i + 1 < segs.size(); ++i) {
                    int ci = layout.cols[i];
                    DrawValueInline(g, *numFonts[ci], fUnit, cells[ci], segs[i + 1].x, baseline, unitGap, unitAlpha);
                }
            };
            drawGroup(true, layout.g1);
            // Divider
            Pen sepPen(Color(120, 160, 180, 230), std::max(1.0f, 1.0f * s));
            g.DrawLine(&sepPen, layout.sepX + 0.5f * s, centerY - 8.5f * s, layout.sepX + 0.5f * s, centerY + 8.5f * s);
            drawGroup(false, layout.g2);
        }
    }

    bool Present(HWND hwnd, const RenderData& d, int x, int y) {
        Prepare(d);
        const int pw = layout.pw, ph = layout.ph;
        if (pw <= 0 || ph <= 0) return false;
        bool needScale = (sig != drawnSig) || !bmp || surfW != pw || surfH != ph;
        if (needScale) {
            if (!EnsureSurface(pw, ph)) return false;
            Draw(d);
            drawnSig = sig;
        }
        if (!needScale && presented && lastX == x && lastY == y) return true;
        if (!memDC) return false;
        POINT ptDst{x, y};
        SIZE sz{pw, ph};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        BOOL ok = UpdateLayeredWindow(hwnd, nullptr, &ptDst, &sz, memDC, &ptSrc, 0, &bf, ULW_ALPHA);
        if (ok) {
            presented = true;
            lastX = x;
            lastY = y;
        }
        return ok != FALSE;
    }
};

CapsuleRenderer::CapsuleRenderer() : impl_(new Impl()) {}
CapsuleRenderer::~CapsuleRenderer() { delete impl_; }

void CapsuleRenderer::Measure(const RenderData& d, int* pw, int* ph) {
    impl_->Prepare(d);
    if (pw) *pw = impl_->layout.pw;
    if (ph) *ph = impl_->layout.ph;
}

bool CapsuleRenderer::Present(HWND hwnd, const RenderData& d, int x, int y) {
    return impl_->Present(hwnd, d, x, y);
}

void CapsuleRenderer::Invalidate() { impl_->drawnSig.clear(); impl_->presented = false; }

void CapsuleRenderer::Destroy() { impl_->Destroy(); }

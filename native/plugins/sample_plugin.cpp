// Taskbar SysMon sample plugin: disk free/usage percentage for fixed drives.
// Protocol v1 (UTF-8 lines on stdout):
//   ITEM|<icon>|<tone>|<label>|<value>
//   END
// The host keeps one process alive and reads updated blocks periodically.
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

namespace {

std::string WideToUtf8(const wchar_t* s) {
    if (!s || !*s) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n - 1, nullptr, nullptr);
    return out;
}

void EmitBlock(const std::string& s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &written, nullptr);
}

bool QuitRequested() {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE) return false;
    DWORD avail = 0;
    if (!PeekNamedPipe(in, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) return false;
    char buf[64] = {};
    DWORD got = 0;
    if (!ReadFile(in, buf, sizeof(buf) - 1, &got, nullptr) || got == 0) return true;
    return true;
}

void BuildBlock() {
    std::string out;
    wchar_t winDir[MAX_PATH] = {};
    DWORD len = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (len >= 2 && winDir[1] == L':') {
        std::wstring root(winDir, 2);
        root += L"\\";
        ULARGE_INTEGER freeAvail{}, total{}, totalFree{};
        if (GetDiskFreeSpaceExW(root.c_str(), &freeAvail, &total, &totalFree) && total.QuadPart > 0) {
            double usedPct = 100.0 * static_cast<double>(total.QuadPart - freeAvail.QuadPart) /
                             static_cast<double>(total.QuadPart);
            if (usedPct < 0) usedPct = 0;
            if (usedPct > 100) usedPct = 100;
            const char* tone = usedPct >= 92.0 ? "critical" : (usedPct >= 80.0 ? "warn" : "good");
            char val[32];
            snprintf(val, sizeof(val), "%.0f%%", usedPct);
            out += "ITEM|disk|";
            out += tone;
            out += "|";
            std::wstring label(winDir, 2);
            out += WideToUtf8(label.c_str());
            out += "|";
            out += val;
            out += "\n";
        }
    }
    out += "END\n";
    EmitBlock(out);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    BuildBlock();
    for (;;) {
        for (int i = 0; i < 50; ++i) {
            if (QuitRequested()) return 0;
            Sleep(100);
        }
        BuildBlock();
    }
}

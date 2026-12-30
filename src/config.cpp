#include "config.h"
#include <windows.h>
#include <shlobj.h>

std::wstring Config::SettingsPath() {
    wchar_t appdata[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH) == 0) {
        wchar_t* p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p) {
            wcscpy_s(appdata, p);
            CoTaskMemFree(p);
        }
    }
    std::wstring dir = std::wstring(appdata) + L"\\TaskbarSysMon";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}

void Config::Load() {
    const std::wstring path = SettingsPath();
    const wchar_t* sec = L"widget";
    placement = GetPrivateProfileIntW(sec, L"placement", placement, path.c_str());
    if (placement != 0 && placement != 1) placement = 1;
    lines = GetPrivateProfileIntW(sec, L"lines", lines, path.c_str());
    if (lines != 1 && lines != 2) lines = 2;
    showTemp = GetPrivateProfileIntW(sec, L"show_temp", showTemp ? 1 : 0, path.c_str()) != 0;
    showLoad = GetPrivateProfileIntW(sec, L"show_load", showLoad ? 1 : 0, path.c_str()) != 0;
    showClock = GetPrivateProfileIntW(sec, L"show_clock", showClock ? 1 : 0, path.c_str()) != 0;
    showPower = GetPrivateProfileIntW(sec, L"show_power", showPower ? 1 : 0, path.c_str()) != 0;
    showFan = GetPrivateProfileIntW(sec, L"show_fan", showFan ? 1 : 0, path.c_str()) != 0;
    if (!AnyMetric()) showTemp = true;
    gpuIndex = GetPrivateProfileIntW(sec, L"gpu_index", gpuIndex, path.c_str());
    wchar_t key[512] = {};
    GetPrivateProfileStringW(sec, L"gpu_key", L"", key, 512, path.c_str());
    gpuKey = key;
}

void Config::Save() const {
    const std::wstring path = SettingsPath();
    const wchar_t* sec = L"widget";
    auto wi = [&](const wchar_t* k, int v) {
        wchar_t buf[32];
        wsprintfW(buf, L"%d", v);
        WritePrivateProfileStringW(sec, k, buf, path.c_str());
    };
    wi(L"placement", placement);
    wi(L"lines", lines);
    wi(L"show_temp", showTemp ? 1 : 0);
    wi(L"show_load", showLoad ? 1 : 0);
    wi(L"show_clock", showClock ? 1 : 0);
    wi(L"show_power", showPower ? 1 : 0);
    wi(L"show_fan", showFan ? 1 : 0);
    wi(L"gpu_index", gpuIndex);
    WritePrivateProfileStringW(sec, L"gpu_key", gpuKey.c_str(), path.c_str());
}

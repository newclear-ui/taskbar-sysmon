// Shared between TaskbarSysMonV2Agent.exe (plugin host) and the widget DLL.
// Plugin host runs external plugin processes and publishes their latest items
// and placement settings into a session-local shared memory section.
#pragma once

#include <windows.h>
#include <cstdint>

namespace tsmplugin {

constexpr wchar_t kShmName[] = L"Local\\TaskbarSysMonPlugins_v1";
constexpr uint32_t kMagic = 0x54535031u; // "TSP1"
constexpr uint32_t kVersion = 4u;
constexpr int kMaxPlugins = 8;
constexpr int kMaxItems = 16;
constexpr int kMaxId = 32;
constexpr int kMaxName = 48;
constexpr int kMaxIcon = 16;
constexpr int kMaxTone = 12;
constexpr int kMaxLabel = 64;
constexpr int kMaxValue = 32;
constexpr int kMaxAnchor = 16;

struct ItemShm {
    wchar_t icon[kMaxIcon];
    wchar_t tone[kMaxTone];
    wchar_t label[kMaxLabel];
    wchar_t value[kMaxValue];
};

struct PluginShm {
    wchar_t id[kMaxId];
    wchar_t name[kMaxName];
    wchar_t anchor[kMaxAnchor]; // left | right | main-left | main-right | custom
    int32_t x;                  // custom anchor offset from taskbar left (logical px)
    int32_t order;
    int32_t enabled;
    int32_t compact; // 1 = render the plugin strip at the smaller compact size
    int32_t stack;   // 1 = stack the first two items vertically (top = item 0, bottom = item 1)
    int32_t itemCount;
    ItemShm items[kMaxItems];
};

struct StateShm {
    volatile LONG seq; // odd while writing
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint64_t updatedTickMs;
    PluginShm plugins[kMaxPlugins];
};

constexpr const wchar_t* kProtocolHeader = L"TSM-PLUGIN 1";

} // namespace tsmplugin

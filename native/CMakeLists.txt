cmake_minimum_required(VERSION 3.20)
project(TaskbarSysMonV2 VERSION 0.1.8.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Statically link the MSVC C/C++ runtime so the binaries do not need the
# Visual C++ Redistributable installed on the target machine.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(COMMON_DEFS UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000008)
set(COMMON_OPTS /W3 /utf-8 /permissive-)

# Injected into explorer.exe by TaskbarSysMonV2Agent.exe; hosts the widget DLL.
add_library(TaskbarSysMonV2Bootstrap SHARED bootstrap/TaskbarSysMonV2Bootstrap.cpp)
target_compile_definitions(TaskbarSysMonV2Bootstrap PRIVATE ${COMMON_DEFS})
target_compile_options(TaskbarSysMonV2Bootstrap PRIVATE ${COMMON_OPTS})

# Native port of the Windhawk mod widget (loaded by the bootstrap inside explorer.exe).
add_library(TaskbarSysMonV2Widget SHARED widget/TaskbarSysMonWidget.cpp widget/TaskbarXaml.cpp widget/GpuVendorBackends.cpp)
target_compile_definitions(TaskbarSysMonV2Widget PRIVATE ${COMMON_DEFS} _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS)
target_compile_options(TaskbarSysMonV2Widget PRIVATE ${COMMON_OPTS} /EHsc)
file(GLOB _cppwinrt_dirs "C:/Program Files (x86)/Windows Kits/10/Include/*/cppwinrt")
list(SORT _cppwinrt_dirs)
if(_cppwinrt_dirs)
    list(GET _cppwinrt_dirs -1 _cppwinrt_dir)
    target_include_directories(TaskbarSysMonV2Widget PRIVATE "${_cppwinrt_dir}")
endif()
target_link_libraries(TaskbarSysMonV2Widget PRIVATE
    gdiplus pdh ole32 oleaut32 oleacc uiautomationcore dxgi user32 gdi32 shell32 advapi32 dwmapi
    windowsapp runtimeobject dbghelp urlmon)

# Per-user supervisor + tray icon / Settings / About UI.
add_executable(TaskbarSysMonV2Agent WIN32 agent/TaskbarSysMonV2Agent.cpp agent/agent.rc)
target_compile_definitions(TaskbarSysMonV2Agent PRIVATE ${COMMON_DEFS})
target_compile_options(TaskbarSysMonV2Agent PRIVATE ${COMMON_OPTS})
target_link_libraries(TaskbarSysMonV2Agent PRIVATE shell32 user32 gdi32 advapi32 dxgi winhttp bcrypt crypt32 comctl32)

# Sample plugin executable (disk usage) demonstrating the plugin protocol.
add_executable(TaskbarSysMonPluginSample WIN32 plugins/sample_plugin.cpp)
target_compile_definitions(TaskbarSysMonPluginSample PRIVATE ${COMMON_DEFS})
target_compile_options(TaskbarSysMonPluginSample PRIVATE ${COMMON_OPTS})

# Example plugin executable: wireless mouse battery over HID (Attack Shark X11 / VXE R1 Pro Max).
add_executable(TaskbarSysMonPluginMouseBattery WIN32 plugins/mouse_battery_plugin.cpp)
target_compile_definitions(TaskbarSysMonPluginMouseBattery PRIVATE ${COMMON_DEFS})
target_compile_options(TaskbarSysMonPluginMouseBattery PRIVATE ${COMMON_OPTS})
target_link_libraries(TaskbarSysMonPluginMouseBattery PRIVATE setupapi hid)

# Example plugin executable: physical disk read/write speed (PDH PhysicalDisk counters).
add_executable(TaskbarSysMonPluginDiskIO WIN32 plugins/disk_io_plugin.cpp)
target_compile_definitions(TaskbarSysMonPluginDiskIO PRIVATE ${COMMON_DEFS})
target_compile_options(TaskbarSysMonPluginDiskIO PRIVATE ${COMMON_OPTS})
target_link_libraries(TaskbarSysMonPluginDiskIO PRIVATE pdh shell32)

# Example plugin executable: LAN / Wi-Fi upload/download speed (GetIfTable2).
add_executable(TaskbarSysMonPluginNetworkIO WIN32 plugins/network_io_plugin.cpp)
target_compile_definitions(TaskbarSysMonPluginNetworkIO PRIVATE ${COMMON_DEFS})
target_compile_options(TaskbarSysMonPluginNetworkIO PRIVATE ${COMMON_OPTS})
target_link_libraries(TaskbarSysMonPluginNetworkIO PRIVATE iphlpapi shell32)
target_link_options(TaskbarSysMonV2Agent PRIVATE
    "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'")

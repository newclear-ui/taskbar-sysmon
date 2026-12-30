cmake_minimum_required(VERSION 3.20)
project(TaskbarSysMon VERSION 0.1.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(TaskbarSysMon WIN32
    src/main.cpp
    src/config.cpp
    src/sensors.cpp
    src/taskbar.cpp
    src/render.cpp
    src/app.rc
)

target_compile_definitions(TaskbarSysMon PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(TaskbarSysMon PRIVATE /W3 /utf-8 /permissive-)

target_link_libraries(TaskbarSysMon PRIVATE
    user32
    gdi32
    gdiplus
    shell32
    advapi32
    ole32
    dxgi
    powrprof
    pdh
    oleaut32
    uiautomationcore
)

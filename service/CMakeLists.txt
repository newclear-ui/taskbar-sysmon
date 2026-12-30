cmake_minimum_required(VERSION 3.20)
project(TaskbarSysMonSvc VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(TaskbarSysMonSvc TaskbarSysMonSvc.cpp)

target_compile_definitions(TaskbarSysMonSvc PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(TaskbarSysMonSvc PRIVATE /W3 /utf-8)

target_link_libraries(TaskbarSysMonSvc PRIVATE advapi32 user32)

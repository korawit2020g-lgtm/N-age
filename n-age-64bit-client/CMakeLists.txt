cmake_minimum_required(VERSION 3.20)

project(nage64_client
    VERSION 1.0.0
    DESCRIPTION "N-Age Online 64-bit native Windows C++20 DirectX 11 client"
    LANGUAGES CXX
)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "nage64_client must be configured for an x64 (64-bit) target.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static MSVC runtime (/MT, /MTd) so binaries run standalone without VC++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(nage64c_options INTERFACE)
if(MSVC)
    target_compile_options(nage64c_options INTERFACE
        /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus
        /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00
    )
else()
    target_compile_options(nage64c_options INTERFACE -Wall -Wextra -Wpedantic)
endif()

add_library(nage64c_core STATIC
    src/assets.cpp
    src/mesh_loader.cpp
    src/net_client.cpp
    src/renderer_d3d11.cpp
    src/world_scene.cpp
)
target_include_directories(nage64c_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(nage64c_core PUBLIC nage64c_options)
if(WIN32)
    target_link_libraries(nage64c_core PUBLIC ws2_32 d3d11 d3dcompiler dxgi winmm)
endif()

add_executable(nage64_client
    src/main.cpp
    res/nage64.rc
)
target_link_libraries(nage64_client PRIVATE nage64c_core)
if(WIN32)
    target_link_libraries(nage64_client PRIVATE user32 gdi32)
endif()

enable_testing()
add_executable(nage64_client_tests
    tests/test_client.cpp
)
target_link_libraries(nage64_client_tests PRIVATE nage64c_core)
add_test(NAME nage64_client_tests COMMAND nage64_client_tests)

cmake_minimum_required(VERSION 3.25)
project(3DConsoleBridge-SR VERSION 1.0 LANGUAGES CXX)
set(EXEC_NAME "3DConsoleBridge-SR")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

if(MSVC)
    add_compile_options(/W3 /Zc:__cplusplus)
endif()

# ── LeiaSR SDK ──────────────────────────────────────────────────────────────
set(LEIASR_SDKROOT "$ENV{LEIASR_SDKROOT}" CACHE PATH "Path to the LeiaSR SDK root")
list(APPEND CMAKE_PREFIX_PATH "${LEIASR_SDKROOT}/lib/cmake")

find_package(simulatedreality REQUIRED)
find_package(srDirectX        REQUIRED)

# 32-bit suffix for srDirectX target name (leave empty on 64-bit builds)
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(BUILD_PLATFORM 32)
endif()

# ── Dear ImGui ──────────────────────────────────────────────────────────────
include(FetchContent)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        master
)
FetchContent_MakeAvailable(imgui)

# ── Executable ──────────────────────────────────────────────────────────────
add_executable(${EXEC_NAME} WIN32
    src/main.cpp
    src/App.cpp
    src/Renderer.cpp
    src/Capture.cpp
    src/app.rc
)

target_sources(${EXEC_NAME} PRIVATE
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
)

target_include_directories(${EXEC_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)

target_link_libraries(${EXEC_NAME} PRIVATE
    simulatedreality
    srDirectX${BUILD_PLATFORM}::srDirectX
    d3d11
    d3dcompiler
    dxgi
    mf
    mfplat
    mfuuid
    mfreadwrite
    user32
    gdi32
    dwmapi
    shcore
)

# folder structure: core-engine/CMakeLists.txt
# ==============================================================================
# Mac Management System (MacMS) v0.8.1-BETA - Core Daemon Build Configuration
#
# Purpose:
#   Configures the C++20 native hardware daemon target (`MacMSD`), registers
#   all translation units (including `process_pressure.cpp` for v0.8.1-BETA),
#   and links platform-specific OS power, window, and hardware libraries.
# ==============================================================================
cmake_minimum_required(VERSION 3.20)
project(MacMSD_Core LANGUAGES CXX)

# ENFORCE strict ISO C++20 without compiler-specific GNU extensions. 
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Register every `.cpp` implementation file so Ninja compiles and links them into MacMSD.exe
add_executable(MacMSD
    src/main.cpp
    src/system/smc_controller.cpp
    src/system/thermal_monitor.cpp
    src/system/power_monitor.cpp
    src/system/battery_guard.cpp      # [ADD!] v0.7.0-ALPHA 75%–80% SoC & 40°C MOSFET charge limiter
    src/system/hardware_info.cpp      # [ADD!] v0.7.0-ALPHA CPU/GPU/SoC model detection for macOS & Windows
    src/system/process_pressure.cpp   # [ADD!] v0.8.1-BETA CPU/GPU/SoC pressure monitoring for macOS & Windows
    src/system/profile_manager.cpp
    src/timer/session_tracker.cpp
    src/ipc/websocket_server.cpp
)

# Expose `core-engine/include/` so headers resolve cleanly via `#include "system/..."`
target_include_directories(MacMSD PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# [REMOVE!] find_package(ixwebsocket CONFIG REQUIRED)
# [REMOVE!] find_package(nlohmann_json CONFIG REQUIRED)
# [ADD!] EDUCATIONAL NOTE — Linking CMake `FetchContent` Targets:
# Your root `CMakeLists.txt` already populates `json` (v3.11.3) and `ixwebsocket` (v11.4.4)
# inside `build-win/_deps/`. Those subprojects register the CMake targets `ixwebsocket` and
# `nlohmann_json::nlohmann_json` directly in memory—including their header search paths—so
# `find_package()` is neither needed nor valid here.
target_link_libraries(MacMSD PRIVATE
    ixwebsocket
    nlohmann_json::nlohmann_json
)

# Platform-specific hardware & socket libraries
if(WIN32)
    # EDUCATIONAL NOTE — Why `powrprof` and `user32` Are Linked on Windows:
    #   - `ws2_32`  : Windows Sockets 2 required by `ixwebsocket`.
    #   - `powrprof`: Win32 Power Profile API (`PowrProf.dll`), providing
    #                 `PowerGetActiveScheme`, `PowerReadDCValueIndex`, and
    #                 `PowerWriteDCValueIndex` for Stage B DC Turbo Boost clamping.
    #   - `user32`  : Win32 Window Manager API (`GetForegroundWindow` and
    #                 `GetWindowThreadProcessId`) so Pressure shields the user's
    #                 active foreground window from background QoS throttling.
    target_link_libraries(MacMSD PRIVATE 
        ws2_32
        powrprof
        user32
    )
elseif(APPLE)
    target_link_libraries(MacMSD PRIVATE
        "-framework IOKit"
        "-framework CoreFoundation"
    )
endif()
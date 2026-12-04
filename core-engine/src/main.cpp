// folder location: core-engine/src/main.cpp

// =============================================================================
// Mac Management System (MacMS) v0.8.1-BETA
// File: core-engine/src/main.cpp
//
// Purpose:
//   Entry point for the native C++20 hardware daemon (`MacMSD.exe`).
//   Coordinates low-level AppleSMC communication, thermal/power telemetry,
//   the 80% BatteryGuard charge limiter, the v0.8.1-BETA "Pressure" battery
//   endurance engine, and the localhost WebSocket IPC server.
// =============================================================================

#include "system/smc_controller.hpp"
#include "system/thermal_monitor.hpp"
#include "system/profile_manager.hpp"
#include "system/power_monitor.hpp"
#include "system/process_pressure.hpp" // [ADD! v0.8.1-BETA] User-space Pressure battery endurance engine
#include "timer/session_tracker.hpp"
#include "ipc/websocket_server.hpp"

#include <iostream>
#include <thread>
#include <chrono>
#include <csignal>
#include <cstdlib> // Required for std::atexit() fail-safe hardware & process restoration
#include <string>  // [ADD!] Required for std::to_string in startup telemetry log
#include <atomic>
#include <algorithm>

// Include Windows APIs for UTF-8 console output and window-close signal handling.
#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#endif

// Global atomic flag cleared by SIGINT, SIGTERM, or Windows Console control events.
std::atomic<bool> g_running{true};

// -----------------------------------------------------------------------------
// Dead-Man's Switch Global Pointers (Used ONLY by `std::atexit()`)
//
// Why These Exist:
//   If `std::exit()` is invoked anywhere in the process, `std::atexit()` runs
//   `onProcessExitRestoreHardware()` so:
//     1. `ProfileManager` restores SMC fans to automatic mode (`FS! = 0x00`)
//        and releases any `CH0B` charge inhibit (`CH0B = 0x00`).
//     2. `ProcessPressureManager` restores every throttled background PID to
//        its original Win32 priority/QoS class and resets DC `PROCTHROTTLEMAX`.
// -----------------------------------------------------------------------------
static macms::system::ProfileManager*         g_failsafeProfile  = nullptr;
static macms::system::ProcessPressureManager* g_failsafePressure = nullptr; // [ADD! v0.8.1-BETA]

void onProcessExitRestoreHardware() {
    if (g_failsafePressure != nullptr) {
        g_failsafePressure->releaseAll();
        g_failsafePressure = nullptr;
    }
    if (g_failsafeProfile != nullptr) {
        g_failsafeProfile->setProfile(macms::system::PowerProfile::Normal);
        g_failsafeProfile = nullptr;
    }
}

void signalHandler(int /*signum*/) {
    g_running = false;
}

// Handle Windows Ctrl+C, Ctrl+Break, and terminal window close ('X' button)
// so the main loop exits cleanly and releases hardware/process controls first.
#ifdef _WIN32
BOOL WINAPI winConsoleHandler(DWORD ctrlType) {
    switch (ctrlType) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            g_running = false;
            return TRUE;
        default:
            return FALSE;
    }
}
#endif

int main() {
    // Enable UTF-8 console output on Windows so 'MacMSDα' and '°C' print cleanly.
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(winConsoleHandler, TRUE);
#endif

    // Register POSIX termination signals and the C++ `atexit` dead-man's switch.
    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);
    std::atexit(onProcessExitRestoreHardware); // [ADD!] Arms the `atexit` safety hook

    std::cout << "[MacMSDα] Starting Mac Management System Daemon (v0.8.1-BETA)...\n";

    // -------------------------------------------------------------------------
    // Step 1: Initialize the Low-Level AppleSMC Driver Connection
    // -------------------------------------------------------------------------
    macms::system::SmcController smc;
    if (!smc.connect()) {
#ifdef _WIN32
        std::cerr << "[MacMSDα] FATAL_ERROR: Failed to connect to \\\\.\\AppleSMC! (Are you running as Administrator?)\n";
#else
        std::cerr << "[MacMSDα] FATAL_ERROR: Failed to connect to AppleSMC! (ARE YOU RUNNING WITH sudo ?)\n";
#endif
        return 1;
    }

    // -------------------------------------------------------------------------
    // Step 2: Initialize Subsystem Managers & Wire Dead-Man's Switch Pointers
    //
    // Note on C++ Stack Destruction Order:
    //   Local objects are destroyed in reverse order of declaration when `main()`
    //   returns. Declaring `smc` first and `wsDaemon` last ensures the WebSocket
    //   server stops before `pressure` and `profile` clean up, and `smc` closes
    //   its kernel handle last.
    // -------------------------------------------------------------------------
    macms::system::ThermalMonitor         thermal(smc);
    macms::system::PowerMonitor           power;
    macms::system::ProfileManager         profile(smc, thermal, power);
    macms::system::ProcessPressureManager pressure; // [ADD! v0.8.1-BETA]
    macms::timer::SessionTracker          tracker(profile);

    // [REMOVE!] macms::ipc::WebSocketDaemon wsDaemon(thermal, profile, tracker);
    // [REMOVE!] macms::ipc::WebSocketDaemon wsDaemon(thermal, power, profile, tracker);
    macms::ipc::WebSocketDaemon wsDaemon(thermal, power, profile, pressure, tracker); // [ADD! v0.8.1-BETA]

    // Populate the protected Windows process allowlist (`dwm.exe`, `audiodg.exe`,
    // `csrss.exe`, `explorer.exe`, `MacMSD.exe`) and cache our own PID.
    if (!pressure.initialize()) {
        std::cerr << "[MacMSDα][!] Warning: ProcessPressureManager failed to initialize.\n";
    }

    // Arm the global fail-safe pointers now that both managers are constructed.
    g_failsafeProfile  = &profile;
    g_failsafePressure = &pressure; // [ADD! v0.8.1-BETA]

    // Log initial power source and battery State of Charge (SoC) at startup.
    const auto bootPower = power.getPowerTelemetry();
    std::cout << "[MacMSDα] Power Source: " << (bootPower.onACPower ? "AC Adapter" : "Battery")
              << " | Battery SoC: " << (bootPower.batteryPresent ? std::to_string(bootPower.batteryPercent) + "%" : "N/A")
              << (bootPower.isCharging ? " (Charging)\n" : "\n");

    // -------------------------------------------------------------------------
    // Step 3: Start Localhost WebSocket IPC Bridge (`ws://127.0.0.1:8080`)
    // -------------------------------------------------------------------------
    if (!wsDaemon.start(8080)) {
        std::cerr << "[MacMSD] FATAL: Failed to start WebSocket daemon on port 8080!\n";
        onProcessExitRestoreHardware();
        return 1;
    }

    std::cout << "[MacMSDα] Daemon running natively. Press Ctrl + C to TERMINATE.\n";

    // -------------------------------------------------------------------------
    // Step 4: Ultra-Low-Overhead Main Control Loop (1 Tick Per Second / 1 Hz)
    // -------------------------------------------------------------------------
    while (g_running) {
        // Wrap tick execution in try-catch so transient sensor or IPC errors
        // never terminate the daemon while hardware overrides are active.
        try {
            tracker.update();
            profile.enforceProfileRules();

            // [ADD! v0.8.1-BETA] Evaluate Pressure Battery Endurance Engine:
            //   1. Query live AC/battery status and ThermalMonitor telemetry.
            //   2. Prefer the ACPI Smart Battery discharge rate, with CPU/GPU
            //      power as a fallback when that rate is unavailable.
            //   3. Feed inputs into `pressure.update()`, which runs the discrete
            //      EMA low-pass filter, Schmitt-trigger latch, and Win32 LowQoS
            //      demotion on unfocused background processes.
            const auto powerTelemetry = power.getPowerTelemetry();
            const auto thermals = thermal.getSystemThermals();

            double rawDischargeW = 0.0;
            if (!powerTelemetry.onACPower) {
                if (powerTelemetry.dischargeWatts > 0.5) {
                    rawDischargeW = powerTelemetry.dischargeWatts; // Exact ACPI Smart Battery rate
                } else if (thermals.has_value()) {
                    // Fallback only if ACPI battery rate is unavailable
                    rawDischargeW = std::clamp(thermals->cpuPower + thermals->gpuPower + 5.5, 4.0, 65.0);
                }
            }

            const double cpuTempC = thermals.has_value() ? thermals->cpuTemp : 0.0;
            // Note: `batteryHealthPercent` defaults to 100.0 in v0.8.1-BETA and
            // will connect to Win32 `IOCTL_BATTERY_QUERY_INFORMATION` in v0.9.0-RC.
            pressure.update(powerTelemetry.onACPower, rawDischargeW, 100.0, false, cpuTempC);

            wsDaemon.broadcastMetrics();
        } catch (const std::exception& e) {
            std::cerr << "[MacMSDα][!] Warning: Exception caught in main loop tick: " << e.what() << "\n";
        } catch (...) {
            std::cerr << "[MacMSDα][!] Warning: Unknown hardware exception caught in main loop tick.\n";
        }

        // Sleep in 100 ms slices outside the try-catch block so Ctrl+C / window
        // close responds within 100 ms while preventing 100% CPU runaway loops.
        for (int slice = 0; slice < 10 && g_running; ++slice) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    // -------------------------------------------------------------------------
    // Step 5: Deterministic, Race-Free Shutdown Restoration
    //
    // Order Matters:
    //   1. Stop the WebSocket IPC server FIRST so incoming React messages cannot
    //      re-enable Pressure or Manual fan speeds while we are tearing down.
    //   2. Release all throttled background processes and any DC Turbo clamp.
    //   3. Restore SMC fans and `CH0B` charge control to automatic defaults.
    //   4. Clear global fail-safe pointers before `atexit()` runs.
    // -------------------------------------------------------------------------
    std::cout << "\n[MacMSDα] Shutting down cleanly...\n";

    wsDaemon.stop();
    pressure.releaseAll(); // [ADD! v0.8.1-BETA] Restore all LowQoS PIDs & DC Turbo Boost
    profile.setProfile(macms::system::PowerProfile::Normal);

    g_failsafePressure = nullptr; // [ADD! v0.8.1-BETA]
    g_failsafeProfile  = nullptr;

    return 0;
}
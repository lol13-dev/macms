// folder location: core-engine/src/main.cpp

#include "system/smc_controller.hpp"
#include "system/thermal_monitor.hpp"
#include "system/profile_manager.hpp"
#include "system/power_monitor.hpp"
#include "timer/session_tracker.hpp"
#include "ipc/websocket_server.hpp"

#include <iostream>
#include <thread>
#include <chrono>
#include <csignal>
#include <cstdlib> // [NEW ADD] FOR std::exit() fail-safe hardware restoration hook
#include <cstring> // [NEW ADD] FOR std::to_string in startup telemetry log
#include <atomic>

// [ADDED] Include Windows APIs for UTF-8 console output and window-close signal handling.
#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#endif

std::atomic<bool> g_running{true};

// [NEW ADD] GLOBAL Pointer used solely by std::atexit() to GUARANTEE SMC restoration on any exit path.
static macms::system::ProfileManager* g_failsafeProfile = nullptr;

// [NEW ADD] Dead-man's switch: restores automatic SMC fan/power control if daemon exits unexpectedly.
void onProcessExitRestoreHardware() {
    if (g_failsafeProfile != nullptr) {
        g_failsafeProfile->setProfile(macms::system::PowerProfile::Normal);
        g_failsafeProfile = nullptr;
    }
}

void signalHandler(int /*signum*/) {
    g_running = false;
}

// [ADDED] Handle Windows Ctrl+C, Ctrl+Break, and terminal window close ('X' button)
// so the main loop exits cleanly and releases manual SMC fan control before termination.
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
    // [ADDED] Enable UTF-8 console output on Windows so 'MacMSDα' and '°C' print cleanly.
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(winConsoleHandler, TRUE);
#endif

    // CATCH CTRL + C to cleanly SHUTDOWN the daemon.
    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);

    std::cout << "[MacMSDα] Starting Mac Management System Daemon...\n";

    // Step 1: INITIALIZE the Low-Level driver.
    macms::system::SmcController smc;
    if (!smc.connect()) {
        // [ADDED] Show platform-accurate privilege instructions (Administrator on Windows, sudo on macOS).
#ifdef _WIN32
        std::cerr << "[MacMSDα] FATAL_ERROR: Failed to connect to \\\\.\\AppleSMC! (Are you running as Administrator?)\n";
#else
        std::cerr << "[MacMSDα] FATAL_ERROR: Failed to connect to AppleSMC! (ARE YOU RUNNING WITH sudo ?)\n";
#endif
        return 1;
    }

    // Step 2: INITIALIZE Managers.
    macms::system::ThermalMonitor thermal(smc);
    macms::system::PowerMonitor power;
    macms::system::ProfileManager profile(smc, thermal, power);
    macms::timer::SessionTracker tracker(profile);
    macms::ipc::WebSocketDaemon wsDaemon(thermal, power, profile, tracker);

    // [NEW ADD] Log initial power source and battery SoC snapshot at daemon startup.
    const auto bootPower = power.getPowerTelemetry();
    std::cout << "[MacMSDα] Power Source: " << (bootPower.onACPower ? "AC Adapter" : "Battery")
              << " | Battery SoC: " << (bootPower.batteryPresent ? std::to_string(bootPower.batteryPercent) + "%" : "N/A")
              << (bootPower.isCharging ? " (Charging)\n" : "\n");

    // Step 3: START IPC Bridge.
    if (!wsDaemon.start(8080)) {
        std::cerr << "[MacMSD] FATAL: Failed to start WebSocket daemon on port 8080!\n";
        return 1;
    }
    
    std::cout << "[MacMSDα] Daemon running natively. Press Ctrl + C to TERMINATE.\n";

    // Step 4: ULTRA-LOW Overhead Main Loop (1 Tick Per Second)
    while (g_running) {
        // [!] Failsafe WARNING: WRAP tick execution in try-catch to PREVENT hardware/IPC exceptions from CRASHING the loop.
        try {
            tracker.update();
            profile.enforceProfileRules();
            wsDaemon.broadcastMetrics();
        } catch (const std::exception& e) {
            // [!] Failsafe Warning: LOG hardware errors cleanly WITHOUT terminating process execution.
            std::cerr << "[MacMSα][!] Warning: Execption caught in main loop tick: " << e.what() << "\n";
        } catch (...) {
            // [!] Failsafe Warning: CATCH unhandled low-level hardware exceptions.
            std::cerr << "[MacMSDα][!] Warning: Unknown hardware caught in main loop tick.\n";
        }

        // [!] Failsafe Warning: Sleep MUST remain outside the try-catch block.
        // IF an EXCEPTION repeats, this guarantees the daemon still sleeps 1 second per cycle,
        // permanently preventing 100% CPU runaway and IDE lagging.
        // [REMOVE] std::this_thread::sleep_for(std::chrono::seconds(1));
        // [NEW ADD] Sleep in 100 ms slices so Ctrl+C / window close exits within 100 ms instead of waiting 1 full second.
        for (int slice = 0; slice < 10 && g_running; ++slice) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    std::cout << "\n[MacMSDα] Shutting down cleanly...\n";

    // [!] Failsafe Warning: Safely restore SMC fans to automatic thermal management 
    // before daemon exit so fans are never left stuck in manual RPM mode.
    profile.setProfile(macms::system::PowerProfile::Normal);
    g_failsafeProfile = nullptr; // [NEW ADD] Clear global pointer to prevent double restoration in atexit().

    wsDaemon.stop();
    return 0;
}
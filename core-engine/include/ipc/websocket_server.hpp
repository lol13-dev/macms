// folder location: core-engine/include/ipc/websocket_server.hpp
#pragma once

#include <ixwebsocket/IXWebSocketServer.h>
#include <nlohmann/json.hpp>
#include "system/thermal_monitor.hpp"
#include "system/power_monitor.hpp"      // [ADD!] Needed so WebSocketDaemon can read AC, charging, and battery SoC %.
#include "system/hardware_info.hpp"
#include "system/profile_manager.hpp"
#include "system/process_pressure.hpp" // [ADD! v0.8.1-BETA] Needed so WebSocketDaemon can stream & toggle Pressure engine state.
#include "timer/session_tracker.hpp"
#include <atomic>
#include <memory>

namespace macms::ipc {

class WebSocketDaemon {
public:
    // [REMOVE!] // TAKES references to my CORE MANAGERS to READ data AND APPLY UI commands.
    // [REMOVE!] WebSocketDaemon(system::ThermalMonitor& thermal, system::ProfileManager& profile, timer::SessionTracker& tracker);
    // [REMOVE!] WebSocketDaemon(system::ThermalMonitor& thermal,
    // [REMOVE!]                 system::PowerMonitor& power,
    // [REMOVE!]                 system::ProfileManager& profile,
    // [REMOVE!]                 timer::SessionTracker& tracker);

    // [ADD!] EDUCATIONAL NOTE — Dependency Injection via Non-Owning References (`&`):
    // Instead of creating its own hardware managers or copying them, WebSocketDaemon accepts
    // references (`&`) to the single instances created in `main.cpp`.
    // In C++, passing by reference:
    //   1. Copies zero bytes (it passes a memory address under the hood).
    //   2. Guarantees all subsystems observe the exact same hardware and OS scheduler state.
    //   3. Keeps ownership clear: `main.cpp` owns the lifetime of `power`, `profile`, and
    //      `pressure`, while `WebSocketDaemon` only borrows access to query and toggle them.
    WebSocketDaemon(system::ThermalMonitor& thermal,
                    system::PowerMonitor& power,
                    system::ProfileManager& profile,
                    system::ProcessPressureManager& pressure, // [ADD! v0.8.1-BETA]
                    timer::SessionTracker& tracker);

    // Destructor.
    ~WebSocketDaemon();

    WebSocketDaemon(const WebSocketDaemon&) = delete;
    WebSocketDaemon& operator=(const WebSocketDaemon&) = delete;

    // STARTS the local websocket SERVER (default port 8080)
    bool start(int port = 8080);
    void stop();

    // SCRAPES data from the monitors and broadcasts JSON to the React Frontend.
    void broadcastMetrics();

private:
    // IMPORTANT: Keep member declaration order identical to `main.cpp` and the
    // constructor initializer list in `websocket_server.cpp` to avoid `-Wreorder`.
    system::ThermalMonitor& thermal_;
    system::PowerMonitor& power_;              // [ADD!] Borrowed reference to query live battery SoC % and AC adapter status.
    system::ProfileManager& profile_;
    system::ProcessPressureManager& pressure_; // [ADD! v0.8.1-BETA] Borrowed reference to Pressure battery endurance engine.
    timer::SessionTracker& tracker_;
    system::DeviceIdentity deviceId_;
    
    // FIXED: I use a unique_ptr to AVOID atomic copy-assignment restrictions.
    std::unique_ptr<ix::WebSocketServer> server_;
    std::atomic<bool> isRunning_{false};

    // FIXED: SIMPLIFIED signature for processing incoming JSON.
    void handleMessage(const ix::WebSocketMessagePtr& msg);
};

} // end of namespace macms::ipc
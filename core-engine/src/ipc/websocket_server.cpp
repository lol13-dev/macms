// core-engine/src/ipc/websocket_server.cpp
#include "ipc/websocket_server.hpp"
#include <iostream>

namespace macms::ipc {

// [REMOVE!] WebSocketDaemon::WebSocketDaemon(system::ThermalMonitor& thermal, 
// [REMOVE!]                                  system::ProfileManager& profile, 
// [REMOVE!]                                  timer::SessionTracker& tracker)
// [REMOVE!]     : thermal_(thermal),
// [REMOVE!]       profile_(profile),
// [REMOVE!]       tracker_(tracker),
// [REMOVE!]       isRunning_(false) {
// [REMOVE!] WebSocketDaemon::WebSocketDaemon(system::ThermalMonitor& thermal,
// [REMOVE!]                                  system::PowerMonitor& power,
// [REMOVE!]                                  system::ProfileManager& profile,
// [REMOVE!]                                  timer::SessionTracker& tracker)
// [REMOVE!]     : thermal_(thermal),
// [REMOVE!]       power_(power),
// [REMOVE!]       profile_(profile),
// [REMOVE!]       tracker_(tracker),
// [REMOVE!]       deviceId_(system::HardwareInfo::detect()),
// [REMOVE!]       isRunning_(false) {

// [ADD!] EDUCATIONAL NOTE — Member Initializer List Order:
// In C++, reference members (`thermal_`, `power_`, `profile_`, `pressure_`, `tracker_`)
// CANNOT be default-constructed and assigned later inside `{ ... }` because a C++ reference
// can never be null or rebound after creation. They MUST be bound in the `: member(arg)`
// initializer list in the exact order they are declared in `websocket_server.hpp`.
WebSocketDaemon::WebSocketDaemon(system::ThermalMonitor& thermal,
                                 system::PowerMonitor& power,
                                 system::ProfileManager& profile,
                                 system::ProcessPressureManager& pressure, // [ADD! v0.8.1-BETA]
                                 timer::SessionTracker& tracker)
    : thermal_(thermal),
      power_(power),
      profile_(profile),
      pressure_(pressure), // [ADD! v0.8.1-BETA]
      tracker_(tracker),
      deviceId_(system::HardwareInfo::detect()),
      isRunning_(false) {
#ifdef _WIN32
    // [Step 1] Initialize Winsock (`WSAStartup`) once when the daemon is constructed.
    ix::initNetSystem();
#endif
}

WebSocketDaemon::~WebSocketDaemon() {
    // [Step 1] Stop the server before releasing networking resources.
    stop();
#ifdef _WIN32
    // [ADD!] EDUCATIONAL NOTE — Balanced Winsock Cleanup (`WSACleanup`):
    // Windows maintains an internal reference counter for `WSAStartup()` / `WSACleanup()`.
    // Previously, both `stop()` and `~WebSocketDaemon()` called `ix::uninitNetSystem()`,
    // decrementing Winsock's counter twice for a single `initNetSystem()` call. Keeping
    // `uninitNetSystem()` strictly in the destructor guarantees a 1:1 init/cleanup pair.
    ix::uninitNetSystem();
#endif
}

bool WebSocketDaemon::start(int port) {
    // [Step 1] Avoid starting a second server if this daemon is already running.
    if (isRunning_) return true;

    // [Step 2] Create a server bound to localhost (`127.0.0.1`) so external devices on
    // your Wi-Fi/LAN cannot connect to your MacBook's hardware fan & power controls.
    server_ = std::make_unique<ix::WebSocketServer>(port, "127.0.0.1");
    
    // [Step 3] Register a callback that runs whenever a client connects.
    server_->setOnConnectionCallback([this](std::weak_ptr<ix::WebSocket> webSocket, 
                                            std::shared_ptr<ix::ConnectionState> connectionState) {
        // EDUCATIONAL NOTE — `std::weak_ptr::lock()`:
        // IXWebSocket passes a `weak_ptr` so the callback doesn't accidentally keep a
        // disconnected socket alive in memory. `.lock()` atomically promotes it to a
        // `shared_ptr` only if the client is still connected.
        auto ws = webSocket.lock();
        if (ws) {
            std::cout << "\n[MacMSD] >>> React UI Connected! (" << connectionState->getRemoteIp() << ")\n";
            
            // [Step 4] Handle incoming messages and report WebSocket errors for this client.
            ws->setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
                if (msg->type == ix::WebSocketMessageType::Message) {
                    std::cout << "[MacMSD] >>> INCOMING CLICK FROM UI: " << msg->str << "\n";
                    handleMessage(msg);
                }
                else if (msg->type == ix::WebSocketMessageType::Error) {
                    std::cerr << "[MacMSD] WebSocket Error: " << msg->errorInfo.reason << "\n";
                }
            });
        }
    });

    // [Step 5] Bind the socket and begin listening; report failure if the port is unavailable.
    auto res = server_->listen();
    if (!res.first) {
        std::cerr << "[MacMSD] FATAL: Failed to bind to port " << port << " - " << res.second << "\n";
        return false;
    }

    // [Step 6] Start accepting connections and record that startup succeeded.
    server_->start();
    isRunning_ = true;
    std::cout << "[MacMSD] IPC Server running on ws://127.0.0.1:" << port << "\n";
    return true;
}

void WebSocketDaemon::stop() {
    if (isRunning_) {
        if (server_) server_->stop();
        // [REMOVE!] ix::uninitNetSystem(); // Moved exclusively to ~WebSocketDaemon() for 1:1 Winsock pairing.
        isRunning_ = false;
    }
}

void WebSocketDaemon::broadcastMetrics() {
    // Fast-path guard: skip SMC/OS sensor polling if no React browser/Tauri window is connected.
    if (!isRunning_ || !server_ || server_->getClients().empty()) return;

    auto thermals = thermal_.getSystemThermals();
    if (!thermals) return;

    // [ADD!] EDUCATIONAL NOTE — Single-Syscall Telemetry Snapshot:
    // Calling `power_.getPowerTelemetry()` once captures `onACPower`, `isCharging`,
    // `batteryPresent`, and `batteryPercent` from a single Win32 `GetSystemPowerStatus()`
    // (or macOS `IOPSCopyPowerSourcesInfo()`) call. This avoids 3x redundant OS calls
    // and prevents torn reads where `onACPower` and `isCharging` disagree mid-unplug.
    // Added `BatteryGuardStatus` and `PressureTelemetry` so the React UI can display both
    // the 80% SoC cap and the v0.8.1-BETA Pressure battery endurance engine state.
    const system::PowerTelemetry power = power_.getPowerTelemetry();
    const system::BatteryGuardStatus battGuard = profile_.getBatteryGuardStatus();
    // [REMOVE!] const system::PressureStatus pressure = pressure_.getStatus();
    const system::PressureTelemetry pressure = pressure_.getStatus(); // [ADD! v0.8.1-BETA] Matches process_pressure.hpp

    nlohmann::json payload = {
        {"type", "metrics"},
        {"data", {
            {"cpuTemp", thermals->cpuTemp},
            {"gpuTemp", thermals->gpuTemp},
            {"cpuPower", thermals->cpuPower},                        // [ADD!] CPU package Watts (PCPC/PCTR/PC0R)
            {"gpuPower", thermals->gpuPower},                        // [ADD!] Discrete Radeon GPU Watts (PG0R/PGTR)
            {"fanLeftRpm", thermals->fanLeftRpm},
            {"fanRightRpm", thermals->fanRightRpm},
            {"customLeftRpm", profile_.getCustomLeftRpm()},
            {"customRightRpm", profile_.getCustomRightRpm()},
            {"profile", profile_.getProfileName()},
            {"sessionActive", tracker_.isSessionActive()},
            {"sessionDurationMin", tracker_.getActiveDurationMinutes()},
            // [REMOVE!] {"onACPower", profile_.isOnACPower()}
            {"onACPower", power.onACPower},                             // [ADD!] Live AC adapter state from PowerTelemetry
            {"isCharging", power.isCharging},                           // [ADD!] True while battery pack is actively charging
            {"batteryPresent", power.batteryPresent},                   // [ADD!] True when physical battery is detected
            {"batteryPercent", power.batteryPercent},                   // [ADD!] 0..100% State of Charge (or -1 if unknown)
            {"batteryTemp", battGuard.batteryTempC},                    // [ADD!] Pack temp (°C)
            {"chargeLimitEnabled", battGuard.limiterEnabled},           // [ADD!] 80% SoC cap toggle state
            {"chargingInhibited", battGuard.chargingInhibited},         // [ADD!] True when CH0B == 0x02
            {"socLatched", battGuard.socLatched},                       // [ADD!] Held by 75%–80% deadband
            {"thermalLatched", battGuard.thermalLatched},               // [ADD!] Held by 37°C–40°C thermal guard
            {"chargeControlKey", battGuard.activeKey},                  // [ADD!] "CH0B", "BCLM", or "NONE"
            {"pressureEnabled", pressure.enabled},                      // [ADD! v0.8.1-BETA] User master switch for Pressure
            {"pressureActive", pressure.active},                        // [ADD! v0.8.1-BETA] True while actively throttling on BAT
            {"pressureRedFlag", pressure.redFlagMode},                  // [ADD! v0.8.1-BETA] True when battery SoH <= 78%
            {"pressureSpikeLatched", pressure.spikeLatched},            // [ADD! v0.8.1-BETA] True when Schmitt latch is engaged
            {"pressureClampReason", pressure.clampReason},              // [ADD! v0.8.1-BETA] Diagnostic reason badge string
            {"pressureRawWatts", pressure.rawDischargeWatts},           // [ADD! v0.8.1-BETA] Unfiltered discharge draw (W)
            {"pressureEmaWatts", pressure.filteredDischargeWatts},      // [ADD! v0.8.1-BETA] Discrete EMA low-pass filtered draw (W)
            {"pressureHighThresholdW", pressure.activeHighThresholdW},  // [ADD! v0.8.1-BETA] Active P_high bound (13.0 W or 10.0 W)
            {"pressureLowThresholdW", pressure.activeLowThresholdW},    // [ADD! v0.8.1-BETA] Active P_low bound (9.5 W or 7.5 W)
            {"pressureThrottledCount", pressure.throttledProcessCount}, // [ADD! v0.8.1-BETA] Unfocused background PIDs in LowQoS
            {"pressureProtectedCount", pressure.protectedProcessCount}, // [ADD! v0.8.1-BETA] Shielded system/foreground PIDs
            {"pressureForegroundApp", pressure.foregroundProcessName},  // [ADD! v0.8.1-BETA] Image name of active foreground window
            {"pressureTurboOptIn", pressure.turboClampOptIn},           // [ADD! v0.8.1-BETA] Stage B DC Turbo Boost opt-in toggle
            {"pressureTurboClamped", pressure.turboClampApplied},       // [ADD! v0.8.1-BETA] True while DC PROCTHROTTLEMAX == 99%
            {"deviceDisplay", deviceId_.displayLabel},                  // [ADD!] Formatted header string, e.g., "MacBook Pro A1707 (C02...)"
            {"deviceFamily", deviceId_.familyName},             
            {"modelNumber", deviceId_.modelNumber},
            {"serialNumber", deviceId_.serialNumber}
        }}
    };

    // Serialize the JSON tree once into a UTF-8 string, then send to all open UI clients.
    std::string msg = payload.dump();
    for (auto client : server_->getClients()) {
        client->sendText(msg);
    }
}

void WebSocketDaemon::handleMessage(const ix::WebSocketMessagePtr& msg) {
    try {
        auto json = nlohmann::json::parse(msg->str);

        // [ADD!] EDUCATIONAL NOTE — Defensive JSON Lookup (`.value()` vs `operator[]`):
        // Using `json["type"]` throws an exception if a malformed packet omits `"type"`.
        // `json.value("type", "")` safely returns an empty string if the key is missing
        // or not a string, preventing unnecessary exception overhead.
        const std::string msgType = json.value("type", "");

        // [REMOVE!] if (json["type"] == "setProfile") {
        if (msgType == "setProfile") { // [ADD!]
            std::string p = json.value("profile", "Normal");
            std::cout << "[MacMSD] >>> Executing hardware profile switch to: " << p << "\n";
            
            if (p == "Silent") profile_.setProfile(system::PowerProfile::Silent);
            else if (p == "Normal") profile_.setProfile(system::PowerProfile::Normal);
            else if (p == "Performance") profile_.setProfile(system::PowerProfile::Performance);
            else if (p == "Maximum") profile_.setProfile(system::PowerProfile::Maximum);
            else if (p == "Manual") {
                // Re-engage Manual mode using the last saved Left/Right slider values.
                profile_.setCustomFanSpeeds(profile_.getCustomLeftRpm(), profile_.getCustomRightRpm());
            }
        // [REMOVE!] } else if (json["type"] == "setCustomFanSpeeds") {
        } else if (msgType == "setCustomFanSpeeds") { // [ADD!]
            // Handle real-time Left (F0) and Right (F1) RPM slider adjustments from React.
            int leftRpm = json.value("leftRpm", profile_.getCustomLeftRpm());
            int rightRpm = json.value("rightRpm", profile_.getCustomRightRpm());
            profile_.setCustomFanSpeeds(leftRpm, rightRpm);
        } else if (msgType == "setChargeLimit") { // [ADD!]
            // [ADD!] EDUCATIONAL NOTE — Bidirectional IPC Command for v0.7.0 Charge Limiter:
            // When the user toggles the "80% Charge Limiter" switch in the React UI, React
            // sends `{"type": "setChargeLimit", "enabled": true/false}`, arming/disarming
            // the `CH0B` (`0x02` / `0x00`) MOSFET protection latch.
            const bool enabled = json.value("enabled", true);
            profile_.setChargeLimitEnabled(enabled); // [ADD!] Arms/disarms CH0B (0x02 / 0x00) immediately
            std::cout << "[MacMSD] >>> Charge Limiter (80% SoC cap) toggle received: "
                      << (enabled ? "ENABLED" : "DISABLED") << "\n";
            // [REMOVE!] profile_.setChargeLimitEnabled(enabled); // [ADD!] Uncomment once ProfileManager integrates BatteryGuard
        } else if (msgType == "setPressureEnabled") { // [ADD! v0.8.1-BETA]
            // [ADD! v0.8.1-BETA] EDUCATIONAL NOTE — Bidirectional IPC Command for Pressure:
            // When the user toggles the "Pressure Battery Endurance" switch in the React UI,
            // React sends `{"type": "setPressureEnabled", "enabled": true/false}`. Disabling
            // immediately calls `releaseAll()` inside `ProcessPressureManager` so every
            // throttled background PID and DC `PROCTHROTTLEMAX` value is restored on the spot.
            const bool enabled = json.value("enabled", true);
            pressure_.setEnabled(enabled);
            std::cout << "[MacMSD] >>> Pressure Battery Endurance toggle received: "
                      << (enabled ? "ENABLED" : "DISABLED") << "\n";
        } else if (msgType == "setPressureTurboClamp") { // [ADD! v0.8.1-BETA]
            // Stage B Opt-In: caps Intel Turbo Boost on battery (`PROCTHROTTLEMAX = 99%`)
            // while the Schmitt-trigger spike latch or Red Flag Mode is active.
            const bool enabled = json.value("enabled", false);
            pressure_.setTurboClampOptIn(enabled);
            std::cout << "[MacMSD] >>> Pressure Stage B DC Turbo Clamp toggle received: "
                      << (enabled ? "ENABLED" : "DISABLED") << "\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "[MacMSD] >>> FATAL JSON ERROR: " << e.what() << "\n";
    }
}

} // end of namespace macms::ipc
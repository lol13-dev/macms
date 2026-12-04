// folder location: core-engine/include/system/power_monitor.hpp
#pragma once

// [NEW ADD] This class reads the macOS power source state (AC vs battery) using the IOKit Power Sources API.
#include <optional>

namespace macms::system {

// [NEW ADD] Unified cross-platform battery and AC adapter snapshot for BatteryGuard (v0.7.0) & UI.
struct PowerTelemetry {
    bool onACPower{false};       // true when MagSafe / USB-C charger is connected
    bool isCharging{false};      // true while battery pack is actively charging
    bool batteryPresent{false};  // true when a physical battery pack is detected
    int  batteryPercent{-1};     // 0..100 State of Charge (SoC), or -1 if unavailable
    double dischargeWatts{0.0}; // [NEW ADD for v0.8.2-Beta] Instantaneous battery discharge power (Watts) from OS telemetry
    int remainingMwh{0};        // [NEW ADD for v0.8.2-Beta] Remaining battery energy (mWh) from OS telemetry
};

// READS the REAL power source from the macOS (IOKit Power Sources API).
// [NEW ADD] Reads AC adapter and battery state from macOS (IOKit) or Windows Boot Camp (Win32).
class PowerMonitor {
public:
    // Constructor.
    PowerMonitor() = default;

    // Destructor.
    ~PowerMonitor() = default;

    PowerMonitor(const PowerMonitor&) = delete;
    PowerMonitor& operator=(const PowerMonitor&) = delete;

    // TRUE ONLY when macOS reports AC power (CHARGER PLUGGED IN)
    // [!] Failsafe: IF THE STATE CAN'T BE READ, returns FALSE (treated as battery).
    bool isOnACPower() const;

    // [NEW ADD] Returns true only while the battery is actively drawing charge current.
    bool isCharging() const;

    // [NEW ADD] Returns current battery State of Charge (0..100%), or std::nullopt if unavailable.
    std::optional<int> getBatteryPercent() const;

    // [NEW ADD] Fetches AC, charging, and State of Charge telemetry in a single OS query.
    PowerTelemetry getPowerTelemetry () const;
};

} // end of namespace macms::system
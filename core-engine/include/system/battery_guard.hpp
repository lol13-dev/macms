// folder structure: core-engine/include/system/battery_guard.hpp
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#include "system/power_monitor.hpp"
#include "system/smc_controller.hpp"
#include "system/thermal_monitor.hpp"

namespace macms::system {

// -----------------------------------------------------------------------------
// Hardware Charge-Inhibit Key Kind
//
// On Intel pre-T2 MacBooks like the A1707, `CH0B` directly controls the charger
// IC's inhibit bitmask (`0x00` = normal charging, `0x02` = inhibit charging so
// the USB-C adapter powers the logic board directly without charging cells).
// Newer Intel/T2 MacBooks fall back to `BCLM` (Battery Charge Level Max).
// -----------------------------------------------------------------------------

enum class ChargeControlKey : uint8_t {
    None = 0,
    CH0B = 1,
    BCLM = 2,
};

// -----------------------------------------------------------------------------
// BatteryGuardStatus : Immutable telemetry & latch snapshot for WebSocket IPC
//
// Serialized every 1000 ms by WebSocketDaemon so the React Armoury Control UI
// can render SoC %, pack temperature, power draw, and active latch reasons.
// -----------------------------------------------------------------------------
struct BatteryGuardStatus {
    bool limiterEnabled     = true;   // User toggle for the 80% SoC cap
    bool smcKeyVerified     = false;  // True after read-first 1-byte SMC check succeeds
    std::string activeKey   = "NONE"; // "CH0B", "BCLM", or "NONE"
    bool chargingInhibited  = false;  // True when hardware charging path is currently cut off
    bool socLatched         = false;  // True when held by the 75%–80% SoC deadband
    bool thermalLatched     = false;  // True when held by the 37.0 °C–40.0 °C thermal guard
    int batteryPercent      = 0;      // Current battery SoC (0..100%)
    double batteryTempC     = 0.0;    // Battery pack thermistor reading (`TB0T`) in °C
    double powerWatts       = 0.0;    // Signed pack wattage (+ charging, - discharging)
    bool onACPower          = false;  // True when USB-C / MagSafe external power is connected
    bool isCharging         = false;  // True when current is actively flowing into the cells
};

// -----------------------------------------------------------------------------
// BatteryGuard : Dual-Latch Charging Interlock & MOSFET Protection Controller
//
// Safety Guarantees Enforced by This Class:
//   1. 75%–80% SoC Schmitt-Trigger Hysteresis:
//      Cuts charging at >= 80% SoC and holds across 75%–79% so +/-1% SoC jitter
//      never causes the charging MOSFETs to rapidly cycle on and off.
//   2. Independent 37.0 °C–40.0 °C Thermal Protection:
//      Pauses charging immediately if pack temperature (`TB0T`) reaches 40.0 °C
//      (even mid-charge below 80%) and resumes only after cooling to <= 37.0 °C.
//   3. Sensor Glitch Hold (Fail-Safe):
//      If `TB0T` or battery SoC fails sanity checks (NaN/out-of-range), the
//      existing inhibit latch is preserved rather than accidentally released.
//   4. Deterministic Exit Restoration:
//      `restoreNormalCharging()` resets `CH0B = 0x00` (or `BCLM = 100`) on
//      `Ctrl+C`, shutdown, or SMC disconnect so the MacBook is never stranded
//      unable to charge.
// -----------------------------------------------------------------------------

class BatteryGuard {
public:
    // Hysteresis thresholds (5% SoC deadband and 3.0 °C thermal deadband)
    static constexpr int    kChargeStopPercent    = 80;
    static constexpr int    kChargeResumePercent  = 75;
    static constexpr double kThermalStopCelsius   = 40.0;
    static constexpr double kThermalResumeCelsius = 37.0;

    // Constructor / Destructor
    BatteryGuard(SmcController& smc, ThermalMonitor& thermal, PowerMonitor& power);
    ~BatteryGuard();

    // Non-copyable, because this controller owns live hardware mutation state.
    BatteryGuard(const BatteryGuard&) = delete;
    BatteryGuard& operator=(const BatteryGuard&) = delete;

    // Performs read-first SMC key discovery (`CH0B` primary, `BCLM` fallback),
    // confirms 1-byte payload width, and records the baseline hardware byte.
    bool initialize();

    // Enables or disables the 80% SoC charge limiter from the React UI toggle.
    // Note: The 40.0 °C thermal guard remains active on AC power for cell safety.
    void setLimiterEnabled(bool enabled);
    bool isLimiterEnabled() const;

    // Returns true if either the SoC latch or thermal latch is inhibiting charge.
    bool isChargingInhibited() const;

    // Evaluates live SoC, AC power state, and `TB0T` pack temperature on each
    // 1000 ms tick, issuing a verified 1-byte SMC write only when state changes.
    void evaluate();

    // Unconditionally restores normal charging (`CH0B = 0x00` / `BCLM = 100`)
    // if mutated by MacMS. Safe to call multiple times (e.g., Ctrl+C + destructor).
    void restoreNormalCharging();

    // THREAD-SAFE, snapshot for WebSocketDaemon::broadcastMetrics()
    BatteryGuardStatus getStatus() const;

private:
    uint8_t desiredSmcByte(bool inhibit) const;
    bool applyHardwareState(bool inhibit);

    SmcController&  smc_;
    ThermalMonitor& thermal_;
    PowerMonitor&   power_;

    std::atomic<bool> limiterEnabled_{true};
    std::atomic<bool> chargingInhibited_{false};

    mutable std::mutex mutex_;
    bool initialized_            = false;
    bool smcKeyVerified_         = false;
    bool smcMutatedByUs_         = false;
    bool socInhibitLatched_      = false;
    bool thermalInhibitLatched_  = false;
    uint8_t baselineByte_        = 0x00;
    uint8_t lastKnownSmcByte_    = 0x00;
    ChargeControlKey activeKey_  = ChargeControlKey::None;
    BatteryGuardStatus lastStatus_{};
};

} // end of namespace macms::system
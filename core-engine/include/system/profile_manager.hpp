// folder location: core-engine/include/system/profile_manager.hpp
#pragma once

#include "system/smc_controller.hpp"
#include "system/thermal_monitor.hpp"
#include "system/power_monitor.hpp"
#include "system/battery_guard.hpp" // [ADD!] Brings in BatteryGuard & BatteryGuardStatus for v0.7.0 charge limiting.
#include <atomic>
#include <string>

namespace macms::system {

// TYPE of Modes
enum class PowerProfile {
    Silent,
    Normal,
    Performance,
    Maximum,
    Manual
};

class ProfileManager {
public:
    // Special Constructor.
    ProfileManager(SmcController& smc, ThermalMonitor& thermal, PowerMonitor& power);

    // [ADD!] EDUCATIONAL NOTE — Deterministic RAII Destruction Order:
    // Because `batteryGuard_` is stored by value as a member of `ProfileManager`,
    // `~ProfileManager() = default` automatically invokes `BatteryGuard::~BatteryGuard()`
    // when `ProfileManager` goes out of scope in `main.cpp`. That guarantees `CH0B = 0x00`
    // (normal charging) is restored before `SmcController::~SmcController()` closes `\\.\AppleSMC`.
    ~ProfileManager() = default;
    
    ProfileManager(const ProfileManager&) = delete;
    ProfileManager& operator=(const ProfileManager&) = delete;

    // ATTEMPTS to switch the PROFILE.
    bool setProfile(PowerProfile profile, bool isCharging = false);

    // SET independent Left (F0) and Right (F1) fan speeds and switch to Manual mode.
    bool setCustomFanSpeeds(int leftRpm, int rightRpm);

    PowerProfile getCurrentProfile() const;
    std::string getProfileName() const;

    // USED by the UI payload so the frontend can LOCK the maximum button on Battery.
    bool isOnACPower() const;

    // GETTERS, so the React UI sliders stay synced with active daemon targets.
    int getCustomLeftRpm() const;
    int getCustomRightRpm() const;

    // [ADD!] v0.7.0 80% Charge Limiter & MOSFET Protection Controls:
    // Called by WebSocketDaemon when the user toggles the 80% SoC cap in React,
    // and queried every 1000 ms to broadcast latch status back to the UI.
    void setChargeLimitEnabled(bool enabled);
    bool isChargeLimitEnabled() const;
    bool isChargingInhibited() const;
    BatteryGuardStatus getBatteryGuardStatus() const;

    // THIS WILL BE CALLED periodically in the main LOOP to dynamically adjust
    // hardware targets BASED on the active profile's rules and BatteryGuard latches.
    void enforceProfileRules();

private:
    SmcController& smc_;
    ThermalMonitor& thermal_;
    PowerMonitor& power_;

    // [ADD!] EDUCATIONAL NOTE — Composition Over Inheritance:
    // `ProfileManager` owns `batteryGuard_` directly by value rather than heap-allocating
    // with `new` or `std::unique_ptr`. Zero dynamic heap allocations occur during runtime,
    // and all hardware state lives contiguously inside `ProfileManager`'s memory footprint.
    BatteryGuard batteryGuard_;

    // [!!] Failsafe Watchdog State.
    int overloadTicks_;
    void checkEmergencyFailsafe();

    // WRITTEN by the WebSocket thread AND the main loop thread, SO IT MUST BE atomic.
    std::atomic<PowerProfile> currentProfile_{PowerProfile::Normal};

    // STORED manual targets clamped to A1707 hardware bounds (2160–5927 RPM).
    std::atomic<int> customLeftRpm_{3200};
    std::atomic<int> customRightRpm_{3200};
};

} // end of namespace macms::system
// folder structure: core-engine/src/system/profile_manager.cpp
#include "system/profile_manager.hpp"
#include <algorithm> // for std::clamp
#include <iostream>

namespace macms::system {

namespace {

bool requiresAcPower(PowerProfile profile) {
    return profile == PowerProfile::Performance ||
           profile == PowerProfile::Maximum ||
           profile == PowerProfile::Manual;
}

} // namespace

// [CHANGE] Match the declaration order in profile_manager.hpp (overloadTicks_ before currentProfile_).
ProfileManager::ProfileManager(SmcController& smc, ThermalMonitor& thermal, PowerMonitor& power)
    : smc_(smc), thermal_(thermal), power_(power), overloadTicks_(0), currentProfile_(PowerProfile::Normal),
      customLeftRpm_(3200), customRightRpm_(3200) {}

bool ProfileManager::setProfile(PowerProfile profile, bool /*isCharging*/) {
    if (requiresAcPower(profile) && !power_.isOnACPower()) {
        std::cerr << "[ProfileManager_WARNING] Cannot engage "
                  << (profile == PowerProfile::Performance ? "Performance" :
                      profile == PowerProfile::Maximum ? "Maximum" : "Manual")
                  << " profile while on battery power.\n";
        if (requiresAcPower(currentProfile_.load())) {
            setProfile(PowerProfile::Normal);
        }
        return false;
    }

    currentProfile_ = profile;
    std::cout << "[ProfileManager] Profile switched to: " << getProfileName() << "\n";

    // Immediately apply the new fan rules
    enforceProfileRules();
    return true;
}

// [ADDED] Clamp Left (F0) and Right (F1) targets to safe A1707 limits and engage Manual mode.
bool ProfileManager::setCustomFanSpeeds(int leftRpm, int rightRpm) {
    if (!power_.isOnACPower()) {
        std::cerr << "[ProfileManager_WARNING] Ignoring manual fan targets while on battery power.\n";
        if (requiresAcPower(currentProfile_.load())) {
            setProfile(PowerProfile::Normal);
        }
        return false;
    }

    const int clampedLeft = std::clamp(leftRpm, 2160, 5927);
    const int clampedRight = std::clamp(rightRpm, 2160, 5927);

    customLeftRpm_.store(clampedLeft);
    customRightRpm_.store(clampedRight);
    currentProfile_.store(PowerProfile::Manual);

    std::cout << "[ProfileManager] Manual fan targets updated -> Left: "
              << clampedLeft << " RPM, Right: " << clampedRight << " RPM\n";

    enforceProfileRules();
    return true;
}

bool ProfileManager::isOnACPower() const {
    return power_.isOnACPower();
}

PowerProfile ProfileManager::getCurrentProfile() const {
    return currentProfile_;
}

// [ADDED] Definitions required by WebSocketDaemon to serialize active slider targets.
int ProfileManager::getCustomLeftRpm() const {
    return customLeftRpm_.load();
}

int ProfileManager::getCustomRightRpm() const {
    return customRightRpm_.load();
}

std::string ProfileManager::getProfileName() const {
    switch (currentProfile_) {
        case PowerProfile::Silent: return "Silent";
        case PowerProfile::Normal: return "Normal";
        case PowerProfile::Performance: return "Performance";
        case PowerProfile::Maximum: return "Maximum";
        case PowerProfile::Manual: return "Manual";
    }
    return "Unknown";
}

void ProfileManager::enforceProfileRules() {
    // Revert every AC-only profile when external power is disconnected.
    if (requiresAcPower(currentProfile_.load()) && !power_.isOnACPower()) {
        std::cout << "\n[ProfileManager_SAFETY] AC power disconnected during a restricted profile. Reverting to Normal.\n\n";
        setProfile(PowerProfile::Normal);
        return;
    }
    
    // [+][!!] RUN the Emergency Failsafe Watchdog BEFORE enforcing any USER PROFILES.
    checkEmergencyFailsafe();

    auto thermals = thermal_.getSystemThermals();
    if (!thermals) return;

    // setFanSpeed() switches the fan to manual mode itself and logs any SMC failure.
    switch (currentProfile_) {
        case PowerProfile::Silent:
            // [ADDED] Note: On A1707, SmcController clamps 2000 RPM up to hardware minimum F0Mn (2160 RPM).
            if (thermals->cpuTemp < 75.0) {
                smc_.setFanSpeed(0, 2000);
                smc_.setFanSpeed(1, 2000);
            } else {
                smc_.setFanSpeed(0, 3200);
                smc_.setFanSpeed(1, 3200);
            }
            break;

        case PowerProfile::Normal:
            // FIXED: writing 0 to the target does NOT release control.
            // Switch the fans back to AUTOMATIC mode so the T1 SMC drives them again.
            // [ADDED] Skips redundant SMC writes if FS! bitmask is already 0 (Auto).
            smc_.releaseFanControl(0);
            smc_.releaseFanControl(1);
            break;

        case PowerProfile::Performance:
            // [ADDED] Engages 4800 RPM cooling under load (> 60°C); restores Auto mode when cool.
            if (thermals->cpuTemp > 60.0) {
                smc_.setFanSpeed(0, 4800);
                smc_.setFanSpeed(1, 4800);
            } else {
                // FIXED: below the threshold, give control back instead of
                // leaving the previous profile's RPM stuck on the fans.
                smc_.releaseFanControl(0);
                smc_.releaseFanControl(1);
            }
            break;

        case PowerProfile::Maximum:
            // [ADDED] Locks both fans near the A1707 hardware ceiling (F0Mx = 5927 RPM).
            smc_.setFanSpeed(0, 5900);
            smc_.setFanSpeed(1, 5900);
            break;
        
        // [ADDED] DRIVE Left (F0) and Right (F1) fans to the user-defined targets in Manual mode.
        case PowerProfile::Manual:
            smc_.setFanSpeed(0, customLeftRpm_.load());
            smc_.setFanSpeed(1, customRightRpm_.load());
            break;
    }
}

void ProfileManager::checkEmergencyFailsafe() {
    auto dataOpt = thermal_.getSystemThermals();

    // [!!] Failsafe 1: Sensor DISCONNECT (Hardware Read Failure)
    if (!dataOpt) {
        if (currentProfile_ != PowerProfile::Normal) {
            std::cerr << "[!!] FAILSAFE_INITIATED: SMC Sensors disconnected! Reverting to Normal control.\n";
            setProfile(PowerProfile::Normal);
        }
        return;
    }

    auto data = dataOpt.value();

    // [!!] Failsafe 2: Thermal Watchdog (Overload PROTECTION)
    // TRIGGER condition: CPU hits 90°C OR draws more THAN 35 Watts (Heavy Turbo Boost)
    if (data.cpuTemp >= 90.0 || data.cpuPower >= 35.0) {
        overloadTicks_++;

        // IF sustained for 5 consecutive SECONDS while CHOCKED in Silent Mode.
        if (overloadTicks_ >= 5 && (currentProfile_ == PowerProfile::Silent || currentProfile_ == PowerProfile::Manual)) {
            std::cout << "\n[!!] EMERGENCY FAILSAFE TRIGGERED [!!]";
            std::cout << "[!!] SUSTAINED OVERLOAD (Temp: " << data.cpuTemp
                      << "°C, Power: " << data.cpuPower << "W)\n";
            std::cout << "[!!] Forcefully unlocking fans to PERFORMANCE mode.\n\n";

            setProfile(PowerProfile::Performance);
            overloadTicks_ = 0; // RESET the counter.
        }
    } else {
        // [+] Cooldown: gradually decay ticks to PREVENT flip-floping.
        if (overloadTicks_ > 0) overloadTicks_--; 
    }
}

} // end of namespace macms::system
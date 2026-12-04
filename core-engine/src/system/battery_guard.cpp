// folder structure: core-engine/src/system/battery_guard.cpp
#include "system/battery_guard.hpp"

#include <cmath>
#include <iostream>

namespace macms::system {

BatteryGuard::BatteryGuard(SmcController& smc, ThermalMonitor& thermal, PowerMonitor& power)
    : smc_(smc),
      thermal_(thermal),
      power_(power),
      limiterEnabled_(true),
      chargingInhibited_(false),
      initialized_(false),
      smcKeyVerified_(false),
      smcMutatedByUs_(false),
      socInhibitLatched_(false),
      thermalInhibitLatched_(false),
      baselineByte_(0x00),
      lastKnownSmcByte_(0x00),
      activeKey_(ChargeControlKey::None),
      lastStatus_{} {}

BatteryGuard::~BatteryGuard() {
    restoreNormalCharging();
}

bool BatteryGuard::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);

    initialized_           = true;
    smcKeyVerified_        = false;
    smcMutatedByUs_        = false;
    socInhibitLatched_     = false;
    thermalInhibitLatched_ = false;
    activeKey_             = ChargeControlKey::None;
    baselineByte_          = 0x00;
    lastKnownSmcByte_      = 0x00;

    // Read-first key discovery:
    //   1. Primary: `CH0B` (direct charger FET inhibit bit on Intel A1707 SMC)
    //   2. Fallback: `BCLM` (Battery Charge Level Max ceiling on newer Intel/T2 Macs)
    uint8_t initialByte = 0x00;
    if (smc_.readByteVerified("CH0B", initialByte)) {
        activeKey_        = ChargeControlKey::CH0B;
        smcKeyVerified_   = true;
        baselineByte_     = initialByte;
        lastKnownSmcByte_ = initialByte;
        std::cout << "[BatteryGuard] Verified SMC key CH0B (baseline=0x"
                  << std::hex << static_cast<int>(initialByte) << std::dec << ")\n";
    } else if (smc_.readByteVerified("BCLM", initialByte)) {
        activeKey_        = ChargeControlKey::BCLM;
        smcKeyVerified_   = true;
        baselineByte_     = initialByte;
        lastKnownSmcByte_ = initialByte;
        std::cout << "[BatteryGuard] Verified SMC key BCLM (baseline="
                  << static_cast<int>(initialByte) << "%)\n";
    } else {
        std::cerr << "[BatteryGuard_WARNING] Neither CH0B nor BCLM verified on AppleSMC. "
                  << "Charge limiter running in telemetry-only mode.\n";
    }

    // Recover from a prior ungraceful shutdown (e.g., Windows BSOD or power loss)
    // if `CH0B` was left inhibited (`0x02`) while baseline should allow charging.
    if (smcKeyVerified_ && activeKey_ == ChargeControlKey::CH0B && initialByte != 0x00) {
        std::cout << "[BatteryGuard] Clearing stale CH0B inhibit state from previous session...\n";
        if (smc_.writeByteVerified("CH0B", 0x00)) {
            baselineByte_     = 0x00;
            lastKnownSmcByte_ = 0x00;
        }
    }

    lastStatus_.limiterEnabled = limiterEnabled_.load();
    lastStatus_.smcKeyVerified = smcKeyVerified_;
    lastStatus_.activeKey      = (activeKey_ == ChargeControlKey::CH0B) ? "CH0B"
                               : (activeKey_ == ChargeControlKey::BCLM) ? "BCLM"
                                                                        : "NONE";
    return smcKeyVerified_;
}

void BatteryGuard::setLimiterEnabled(bool enabled) {
    const bool previous = limiterEnabled_.exchange(enabled);
    if (previous != enabled) {
        std::cout << "[BatteryGuard] 80% Charge Limiter "
                  << (enabled ? "ENABLED" : "DISABLED (allowing 100% charge)") << "\n";
    }

    // Re-evaluate immediately so toggling in the React UI updates CH0B without waiting 1s
    if (initialized_) {
        evaluate();
    }
}

bool BatteryGuard::isLimiterEnabled() const {
    return limiterEnabled_.load();
}

bool BatteryGuard::isChargingInhibited() const {
    return chargingInhibited_.load();
}

uint8_t BatteryGuard::desiredSmcByte(bool inhibit) const {
    if (activeKey_ == ChargeControlKey::CH0B) {
        // `0x02` disables charger current path on A1707 SMC; `0x00` enables normal charging
        return inhibit ? 0x02 : 0x00;
    }
    if (activeKey_ == ChargeControlKey::BCLM) {
        // `80` caps max charge level at 80%; restore baseline (typically `100`) when released
        const uint8_t restoreCap = (baselineByte_ >= 80 && baselineByte_ <= 100)
                                       ? baselineByte_
                                       : 100;
        return inhibit ? 80 : restoreCap;
    }
    return baselineByte_;
}

bool BatteryGuard::applyHardwareState(bool inhibit) {
    if (!smcKeyVerified_ || activeKey_ == ChargeControlKey::None) {
        return false;
    }

    const char* keyName = (activeKey_ == ChargeControlKey::CH0B) ? "CH0B" : "BCLM";
    const uint8_t targetByte = desiredSmcByte(inhibit);

    // Read live SMC byte first to avoid redundant writes and detect external changes
    uint8_t liveByte = lastKnownSmcByte_;
    if (smc_.readByteVerified(keyName, liveByte)) {
        lastKnownSmcByte_ = liveByte;
    }

    if (liveByte == targetByte) {
        smcMutatedByUs_ = (liveByte != baselineByte_);
        return true;
    }

    if (smc_.writeByteVerified(keyName, targetByte)) {
        lastKnownSmcByte_ = targetByte;
        smcMutatedByUs_   = (targetByte != baselineByte_);
        std::cout << "[BatteryGuard] SMC " << keyName << " updated: 0x"
                  << std::hex << static_cast<int>(liveByte)
                  << " -> 0x" << static_cast<int>(targetByte) << std::dec
                  << (inhibit ? " (CHARGING INHIBITED)" : " (CHARGING ALLOWED)") << "\n";
        return true;
    }

    std::cerr << "[BatteryGuard_ERROR] Failed to write/verify SMC key " << keyName << "\n";
    return false;
}

void BatteryGuard::evaluate() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return;

    // [REMOVE!] const PowerStatus powerStatus = power_.getPowerStatus();
    const PowerTelemetry powerStatus = power_.getPowerTelemetry(); // [ADD!] Matches power_monitor.hpp
    const auto thermalsOpt = thermal_.getSystemThermals();

    const int socPct = powerStatus.batteryPercent;
    const bool socValid = (socPct >= 0 && socPct <= 100);

    const bool thermalValid = thermalsOpt.has_value() &&
                              std::isfinite(thermalsOpt->batteryTemp) &&
                              thermalsOpt->batteryTemp >= -10.0 &&
                              thermalsOpt->batteryTemp <= 130.0;

    const double battTempC = thermalValid ? thermalsOpt->batteryTemp : lastStatus_.batteryTempC;
    const bool limiterOn = limiterEnabled_.load();

    if (!powerStatus.onACPower) {
        // On battery power: clear latches and ensure CH0B allows charging for the next plug-in
        socInhibitLatched_     = false;
        thermalInhibitLatched_ = false;
    } else {
        // 1. Independent Battery Thermal Protection Latch (37.0 °C – 40.0 °C):
        //    Pauses charging immediately if pack temperature reaches >= 40.0 °C (even mid-charge
        //    below 80% SoC) and holds until pack cools to <= 37.0 °C. On sensor dropout, hold state.
        if (thermalValid) {
            if (battTempC >= kThermalStopCelsius) {
                thermalInhibitLatched_ = true;
            } else if (battTempC <= kThermalResumeCelsius) {
                thermalInhibitLatched_ = false;
            }
        }

        // 2. 75%–80% SoC Schmitt-Trigger Hysteresis Latch:
        //    Engages at >= 80% SoC, holds across 75%–79% to prevent charging MOSFET chatter,
        //    and releases once SoC drops to <= 75%. If user turns off the limiter, release SoC latch.
        if (!limiterOn) {
            socInhibitLatched_ = false;
        } else if (socValid) {
            if (socPct >= kChargeStopPercent) {
                socInhibitLatched_ = true;
            } else if (socPct <= kChargeResumePercent) {
                socInhibitLatched_ = false;
            }
        }
    }

    const bool shouldInhibit = powerStatus.onACPower && (socInhibitLatched_ || thermalInhibitLatched_);
    applyHardwareState(shouldInhibit);
    chargingInhibited_.store(shouldInhibit);

    // Refresh immutable status snapshot for WebSocketDaemon IPC broadcast
    lastStatus_.limiterEnabled    = limiterOn;
    lastStatus_.smcKeyVerified    = smcKeyVerified_;
    lastStatus_.activeKey         = (activeKey_ == ChargeControlKey::CH0B) ? "CH0B"
                                  : (activeKey_ == ChargeControlKey::BCLM) ? "BCLM"
                                                                           : "NONE";
    lastStatus_.chargingInhibited = shouldInhibit;
    lastStatus_.socLatched        = socInhibitLatched_;
    lastStatus_.thermalLatched    = thermalInhibitLatched_;
    lastStatus_.batteryPercent    = socValid ? socPct : lastStatus_.batteryPercent;
    lastStatus_.batteryTempC      = battTempC;
    // [REMOVE!] lastStatus_.powerWatts = powerStatus.powerWatts;
    const double totalPkgWatts = thermalsOpt.has_value()
        ? (thermalsOpt->cpuPower + thermalsOpt->gpuPower)
        : 0.0;
    lastStatus_.powerWatts = powerStatus.onACPower ? totalPkgWatts : -totalPkgWatts; // [ADD!]
    lastStatus_.onACPower         = powerStatus.onACPower;
    lastStatus_.isCharging        = powerStatus.isCharging && !shouldInhibit;
}

void BatteryGuard::restoreNormalCharging() {
    std::lock_guard<std::mutex> lock(mutex_);

    socInhibitLatched_     = false;
    thermalInhibitLatched_ = false;
    chargingInhibited_.store(false);

    if (smcKeyVerified_ && activeKey_ != ChargeControlKey::None &&
        (smcMutatedByUs_ || lastKnownSmcByte_ != baselineByte_)) {
        const char* keyName = (activeKey_ == ChargeControlKey::CH0B) ? "CH0B" : "BCLM";
        const uint8_t restoreByte = desiredSmcByte(false);
        if (smc_.writeByteVerified(keyName, restoreByte)) {
            lastKnownSmcByte_ = restoreByte;
            smcMutatedByUs_   = false;
            std::cout << "[BatteryGuard] Restored normal charging (" << keyName
                      << " = 0x" << std::hex << static_cast<int>(restoreByte) << std::dec << ")\n";
        }
    }
}

BatteryGuardStatus BatteryGuard::getStatus() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastStatus_;
}

} // end of namespace macms::system
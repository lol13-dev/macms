// folder location: core-engine/src/system/power_monitor.cpp
#include "system/power_monitor.hpp"
// [ADDED] Platform-specific power headers: IOKit for macOS , Win32 API for Windows 10/11 Bootcamp.
// [NEW ADD] Platform-specific power headers: IOKit for macOS, Win32 API for Windows 10/11 Boot Camp.
#ifdef __APPLE__
    #include <CoreFoundation/CoreFoundation.h>
    #include <IOKit/ps/IOPowerSources.h>
    #include <IOKit/ps/IOPSKeys.h>
#elif defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <powrprof.h>
#endif

namespace macms::system {

// REMOVED BECAUSE getPowerTelemetry() now provides a unified cross-platform snapshot of AC, charging, and SoC state.
// bool PowerMonitor::isOnACPower() const {
// #ifdef __APPLE__
//     // [ADDED] macOS path: Query IOKit power source dictionary to check if MagSafe/USB-C charger is active.
//     CFTypeRef info = IOPSCopyPowerSourcesInfo();
//     if (!info) return false; // [!] Failsafe: UNKNOWN STATE TREATED AS Battery.

//     // [+] "GET" rule: THE returned string is OWNED by `info`, so compare BEFORE releasing it.
//     CFStringRef source = IOPSGetProvidingPowerSourceType(info);
//     const bool onAC = source != nullptr && CFStringCompare(source, CFSTR(kIOPMACPowerKey), 0) == kCFCompareEqualTo;

//     CFRelease(info);
//     return onAC;

// #elif defined(_WIN32)
//     // [ADDED] Windows 10 path: Query Win32 battery/charger state without needing admin privileges.
//     SYSTEM_POWER_STATUS status{};
//     if (!GetSystemPowerStatus(&status)) {
//         // [ADDED] Failsafe: If Windows API fails, assume battery power so Maximum profile stays locked.
//         return false;
//     }

//     // [ADDED] ACLineStatus == 1 means plugged into AC wall power; 0 = battery, 255 = unknown.
//     return status.ACLineStatus == 1;

// #else
//     // [ADDED] Fallback for unsupported platforms: treat as battery power for thermal safety.
//     return false;
// #endif
// }

// [NEW ADD] Single-query telemetry reader shared by isOnACPower(), isCharging(), and getBatteryPercent().
PowerTelemetry PowerMonitor::getPowerTelemetry() const {
    PowerTelemetry telemetry{};

#ifdef __APPLE__
    // macOS path: Query IOKit power source snapshot for AC state, charging flag, and SoC %.
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    if (!info) {
        return telemetry; // Failsafe: unknown state treated as battery (onACPower = false).
    }

    // "GET" rule: `source` is owned by `info`, so compare BEFORE releasing `info`.
    CFStringRef source = IOPSGetProvidingPowerSourceType(info);
    telemetry.onACPower =
        (source != nullptr) && (CFStringCompare(source, CFSTR(kIOPMACPowerKey), 0) == kCFCompareEqualTo);

    // "COPY" rule: `list` is retained by IOPSCopyPowerSourcesList, so it must be CFRelease'd.
    CFArrayRef list = IOPSCopyPowerSourcesList(info);
    if (list != nullptr) {
        const CFIndex count = CFArrayGetCount(list);
        for (CFIndex i = 0; i < count; ++i) {
            CFTypeRef ps = CFArrayGetValueAtIndex(list, i);
            CFDictionaryRef desc = IOPSGetPowerSourceDescription(info, ps);
            if (!desc) continue;

            int curCap = 0;
            int maxCap = 0;
            CFTypeRef curRef = CFDictionaryGetValue(desc, CFSTR(kIOPSCurrentCapacityKey));
            CFTypeRef maxRef = CFDictionaryGetValue(desc, CFSTR(kIOPSMaxCapacityKey));

            if (curRef && CFGetTypeID(curRef) == CFNumberGetTypeID() &&
                maxRef && CFGetTypeID(maxRef) == CFNumberGetTypeID() &&
                CFNumberGetValue(static_cast<CFNumberRef>(curRef), kCFNumberIntType, &curCap) &&
                CFNumberGetValue(static_cast<CFNumberRef>(maxRef), kCFNumberIntType, &maxCap) &&
                maxCap > 0) {
                telemetry.batteryPresent = true;
                telemetry.batteryPercent = std::clamp((curCap * 100) / maxCap, 0, 100);
            }

            CFTypeRef chargingRef = CFDictionaryGetValue(desc, CFSTR(kIOPSIsChargingKey));
            if (chargingRef && CFGetTypeID(chargingRef) == CFBooleanGetTypeID()) {
                telemetry.isCharging = CFBooleanGetValue(static_cast<CFBooleanRef>(chargingRef));
            }

            if (telemetry.batteryPresent) {
                break;
            }
        }
        CFRelease(list);
    }

    CFRelease(info);
    return telemetry;
#elif defined(_WIN32)
    // Windows 10/11 path: Query Win32 battery/charger state without needing admin privileges.
    SYSTEM_POWER_STATUS status{};
    if (!GetSystemPowerStatus(&status)) {
        // Failsafe: If Windows API fails, assume battery power so Maximum profile stays locked.
        return telemetry;
    }

    // ACLineStatus == 1 means plugged into AC wall power; 0 = battery, 255 = unknown.
    telemetry.onACPower = (status.ACLineStatus == 1);

    // BatteryFlag bit 128 (0x80) = no system battery; bit 8 (0x08) = charging; 255 = unknown.
    telemetry.batteryPresent = ((status.BatteryFlag & 128) == 0) && (status.BatteryFlag != 255);
    telemetry.isCharging = telemetry.batteryPresent && ((status.BatteryFlag & 8) != 0);

    // BatteryLifePercent is 0..100 when valid, or 255 when unknown.
    if (telemetry.batteryPresent && status.BatteryLifePercent <= 100) {
        telemetry.batteryPercent = static_cast<int>(status.BatteryLifePercent);
    }

    if (!telemetry.onACPower && telemetry.batteryPresent) {
        SYSTEM_BATTERY_STATE sbs{};
        if (CallNtPowerInformation(SystemBatteryState, nullptr, 0, &sbs, sizeof(sbs)) == 0) {
            telemetry.remainingMwh = static_cast<int>(sbs.RemainingCapacity);

            // `sbs.Rate` is signed milliwatts (negative = discharging, 0x80000000 = unknown).
            const LONG signedRateMw = static_cast<LONG>(sbs.Rate);
            if (sbs.Rate != 0x80000000U && signedRateMw < 0) {
                const double watts = static_cast<double>(-signedRateMw) / 1000.0;
                // Physical sanity clamp: an A1707 battery cannot discharge > 95 W.
                if (watts > 0.5 && watts <= 95.0) {
                    telemetry.dischargeWatts = watts;
                }
            }
        }
    }

    return telemetry;

#else
    // Fallback for unsupported platforms: treat as battery power for thermal safety.
    return telemetry;
#endif
}

// [NEW ADD] Delegates to getPowerTelemetry() while preserving the original failsafe contract.
bool PowerMonitor::isOnACPower() const {
    return getPowerTelemetry().onACPower;
}

// [NEW ADD] Convenience accessor for active battery charging status.
bool PowerMonitor::isCharging() const {
    return getPowerTelemetry().isCharging;
}

// [NEW ADD] Convenience accessor for validated 0..100% State of Charge.
std::optional<int> PowerMonitor::getBatteryPercent() const {
    const int pct = getPowerTelemetry().batteryPercent;
    if (pct < 0 || pct > 100) {
        return std::nullopt;
    }
    return pct;
}

} // end of namespace macms::system
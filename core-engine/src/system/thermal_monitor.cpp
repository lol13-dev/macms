// core-engine/src/system/thermal_monitor.cpp
#include "system/thermal_monitor.hpp"
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string_view>

namespace macms::system {

namespace {

constexpr uint32_t fourCC(const char (&s)[5]) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8)  |
            static_cast<uint32_t>(static_cast<uint8_t>(s[3]));
}

constexpr uint32_t kTypeSp78 = fourCC("sp78");
constexpr uint32_t kTypeFpe2 = fourCC("fpe2");

} // namespace

ThermalMonitor::ThermalMonitor(SmcController& smc) : smc_(smc) {}

std::optional<ThermalData> ThermalMonitor::getSystemThermals() {
    ThermalData data{};

    auto cpuOpt      = smc_.getCpuTemperature(); // Reads "TCXC" (CPU PECI package) or "TC0D" fallback.
    auto gpuOpt      = getGpuTemperature();      // Reads "TG0D" / "TG0P" / "TG1D" (returns 0.0 when dGPU is asleep).
    auto fanLeftOpt  = smc_.getFanSpeed(0);      // Reads "F0Ac" (Left cooling fan RPM).
    auto fanRightOpt = smc_.getFanSpeed(1);      // Reads "F1Ac" (Right cooling fan RPM).
    auto cpuPowerOpt = getCpuPower();            // Reads "PCPC" / "PCTR" / "PC0R" CPU wattage.
    auto gpuPowerOpt = getGpuPower();            // Reads "PG0R" / "PGTR" GPU wattage.

    // Probe Intel MacBook battery bay thermistors (`TB0T` primary, `TB1T`/`TB2T` fallback).
    std::optional<double> battOpt = std::nullopt;
    for (const char* key : {"TB0T", "TB1T", "TB2T"}) {
        if (auto t = smc_.readTemperature(key)) {
            battOpt = t;
            break;
        }
    }

    if (!cpuOpt)      std::cerr << "[ThermalMonitor_STATUS!] SMC Read Failed: CPU Temp (TCXC/TC0D)\n";
    if (!fanLeftOpt)  std::cerr << "[ThermalMonitor_STATUS!] SMC Read Failed: Left Fan (F0Ac)\n";
    if (!fanRightOpt) std::cerr << "[ThermalMonitor_STATUS!] SMC Read Failed: Right Fan (F1Ac)\n";

    data.cpuTemp     = cpuOpt.value_or(0.0);
    data.gpuTemp     = gpuOpt.value_or(0.0);
    data.batteryTemp = battOpt.value_or(0.0);
    data.fanLeftRpm  = fanLeftOpt.value_or(0);
    data.fanRightRpm = fanRightOpt.value_or(0);
    data.cpuPower    = cpuPowerOpt.value_or(0.0);
    data.gpuPower    = gpuPowerOpt.value_or(0.0);

    return data;
}

std::optional<double> ThermalMonitor::getGpuTemperature() {
    // A1707 (MacBookPro13,3 / 14,3) exposes TG0P (GPU Proximity) or TG1D when TG0D is absent,
    // and returns an SMC read error when Windows/AMD ULPS powers down the dGPU on battery.
    static constexpr std::array<std::string_view, 3> kGpuKeys = {"TG0D", "TG0P", "TG1D"};
    static bool loggedGpuAsleep = false;

    for (std::string_view key : kGpuKeys) {
        auto temp = smc_.readTemperature(key);
        if (temp.has_value() && *temp > 0.0 && *temp < 130.0) {
            loggedGpuAsleep = false; // Reset notice once dGPU wakes up under load
            return *temp;
        }
    }

    if (!loggedGpuAsleep) {
        std::cout << "[ThermalMonitor] Discrete GPU sensor inactive (dGPU asleep or key unavailable); reporting 0.0 °C.\n";
        loggedGpuAsleep = true;
    }
    return 0.0;
}

std::optional<double> ThermalMonitor::getCpuPower() {
    for (const char* key : {"PCPC", "PCTR", "PC0R"}) {
        if (auto watts = readPowerWatts(key)) {
            return watts;
        }
    }
    return std::nullopt;
}

std::optional<double> ThermalMonitor::getGpuPower() {
    for (const char* key : {"PG0R", "PGTR"}) {
        if (auto watts = readPowerWatts(key)) {
            return watts;
        }
    }
    return std::nullopt;
}

std::optional<double> ThermalMonitor::readPowerWatts(std::string_view keyName) {
    auto data = smc_.readKey(keyName);
    if (!data) return std::nullopt;

    double watts = 0.0;
    if (data->dataSize == 4u) {
        float rawFloat = 0.0f;
        std::memcpy(&rawFloat, data->bytes, sizeof(rawFloat));
        watts = static_cast<double>(rawFloat);
    } else if (data->dataSize == 2u) {
        if (data->dataType == kTypeSp78) {
            const int16_t rawSigned = static_cast<int16_t>(
                (static_cast<uint16_t>(data->bytes[0]) << 8) | data->bytes[1]
            );
            watts = rawSigned / 256.0;
        } else if (data->dataType == kTypeFpe2) {
            const uint16_t rawUnsigned =
                (static_cast<uint16_t>(data->bytes[0]) << 8) | data->bytes[1];
            watts = rawUnsigned / 4.0;
        } else {
            return std::nullopt;
        }
    } else {
        return std::nullopt;
    }

    if (!std::isfinite(watts) || watts < 0.0 || watts > 250.0) {
        return std::nullopt;
    }
    return watts;
}

} // end of namespace macms::system
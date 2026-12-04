// folder location: core-engine/include/system/thermal_monitor.hpp
#pragma once
#include "system/smc_controller.hpp"
#include <optional>
#include <string_view> // [NEW ADD]

namespace macms::system {

// A UNIFIED struct CONTAINING everything the UI NEEDS in ONE PACKAGE.
struct ThermalData {
    double cpuTemp{0.0};
    double gpuTemp{0.0};
    double batteryTemp{0.0}; // [+] new struct
    int fanLeftRpm{0};
    int fanRightRpm{0};
    double cpuPower{0.0}; // [+] new struct
    double gpuPower{0.0}; // [+] new struct
};

class ThermalMonitor {

public:
    // TAKES a reference to the SMC Controller, so it doesn't OPEN MULTIPLE kernel CONNECTIONS
    explicit ThermalMonitor(SmcController& smc);
    
    // Special Destructor.
    ~ThermalMonitor() = default;

    ThermalMonitor(const ThermalMonitor&) = delete;
    ThermalMonitor& operator=(const ThermalMonitor&) = delete;

    // FETCHES all RELEVANT sensor data at ONCE.
    std::optional<ThermalData> getSystemThermals();

private:
    SmcController& smc_;

    // HELPER specifically for reading the GPU temperature logic.
    std::optional<double> getGpuTemperature();

    // [NEW ADD] Helpers for decoding CPU and GPU package power telemetry from AppleSMC.
    std::optional<double> getCpuPower();
    std::optional<double> getGpuPower();
    std::optional<double> readPowerWatts(std::string_view keyName);
};

} // end of namespace macms::system 
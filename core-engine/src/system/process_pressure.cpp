// folder structure: core-engine/src/system/process_pressure.cpp

// =============================================================================
// Mac Management System (MacMS) v0.8.1-BETA
// File: core-engine/src/system/process_pressure.cpp
//
// Implementation Overview:
//   Implements `macms::system::ProcessPressureManager` in 100% ring-3 user
//   space using standard C++20 and Win32 system APIs (`kernel32`, `user32`,
//   `powrprof`). Zero kernel drivers (`.sys`), zero MSR writes (`wrmsr`),
//   and zero hard process suspensions (`NtSuspendProcess`) are used.
//
// Control-Loop Execution Order (1 Hz Tick via `update()`):
//   1. AC / Master-Switch Gate:
//      If AC external power is connected or Pressure is toggled off, immediately
//      calls `releaseAll()` so every background process and DC Turbo Boost
//      setting returns to native Windows defaults.
//   2. Red Flag Mode Evaluation (Electrochemical Health Check):
//      Activates Red Flag Mode if battery State of Health (SoH) <= 78.0% or
//      firmware reports a service warning—tightening the discharge spike
//      ceiling from 13.0 W down to 10.0 W to prevent aged-cell voltage collapse.
//   3. Discrete EMA Low-Pass Filter (DSP Noise Rejection):
//      Computes P_filt[n] = alpha * P_raw[n] + (1 - alpha) * P_filt[n - 1]
//      to filter sub-second wattage noise before threshold comparison.
//   4. Schmitt-Trigger Hysteresis Latch:
//      Engages aggressive clamping at P_filt >= P_high and holds until
//      P_filt <= P_low, eliminating rapid priority-class oscillation.
//   5. Snapshot Scan, Focus Restoration & Cooperative Demotion:
//      Walks running processes via `CreateToolhelp32Snapshot`, immediately
//      restores the focused foreground application (and its worker children),
//      skips Session 0 and the protected system allowlist, and applies Win32
//      `LowQoS` (`SetProcessInformation`) + `IDLE_PRIORITY_CLASS` to unfocused
//      background tasks.
// =============================================================================

#include "system/process_pressure.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iostream>
#include <utility>

#ifdef _WIN32
    #include <powrprof.h>
    #include <tlhelp32.h>

    // -------------------------------------------------------------------------
    // Windows 10 / Windows 11 SDK Compatibility Definitions
    //
    // `PROCESS_POWER_THROTTLING_EXECUTION_SPEED` (0x1, "LowQoS") was introduced
    // in Windows 10 build 1709. `PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION`
    // (0x4, "EcoQoS" timer coalescing) was added later in Windows 11. Defining
    // fallback constants ensures clean compilation under MSYS2 UCRT64 headers.
    // -------------------------------------------------------------------------
    #ifndef PROCESS_POWER_THROTTLING_CURRENT_VERSION
        #define PROCESS_POWER_THROTTLING_CURRENT_VERSION 1
    #endif
    #ifndef PROCESS_POWER_THROTTLING_EXECUTION_SPEED
        #define PROCESS_POWER_THROTTLING_EXECUTION_SPEED 0x1
    #endif
    #ifndef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
        #define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
    #endif
#endif

namespace macms::system {

namespace {

#ifdef _WIN32
// This Windows power setting GUID is missing from the MSYS2 UCRT64 headers.
constexpr GUID kGuidProcessorPerfEnergyPerformancePreference{
    0x36687f9e, 0xe3a5, 0x4dbf, {0xb1, 0xdc, 0x15, 0xeb, 0x38, 0x1c, 0x68, 0x63}};
#endif

// -----------------------------------------------------------------------------
// Compile-Time Protected System Process Allowlist (Critical Stability Guard)
//
// Why These Binaries Must NEVER Be Throttled:
//   - `dwm.exe` / `csrss.exe` / `winlogon.exe`: Desktop Window Manager and
//     client/server runtime subsystem; demoting them causes visible frame drops
//     and input lag.
//   - `audiodg.exe`: Windows Audio Device Graph Isolation; starving it causes
//     immediate audio crackling and buffer dropouts during playback.
//   - `lsass.exe` / `services.exe` / `smss.exe`: Core security and session
//     management daemons.
//   - `explorer.exe` / `shellexperiencehost.exe` / `startmenuexperiencehost.exe`:
//     Taskbar, Start Menu, and desktop shell responsiveness.
//   - `msmpeng.exe` / `securityhealthservice.exe`: Windows Defender real-time
//     engine (throttling can stall file I/O locks).
//   - `macmsd.exe`: This daemon itself (must never starve its own 1 Hz thermal
//     and battery safety watchdog).
// -----------------------------------------------------------------------------
constexpr std::array<std::string_view, 18> kDefaultProtectedExecutables = {
    "system",
    "idle",
    "smss.exe",
    "csrss.exe",
    "wininit.exe",
    "services.exe",
    "lsass.exe",
    "winlogon.exe",
    "dwm.exe",
    "audiodg.exe",
    "explorer.exe",
    "shellexperiencehost.exe",
    "startmenuexperiencehost.exe",
    "searchhost.exe",
    "ctfmon.exe",
    "msmpeng.exe",
    "securityhealthservice.exe",
    "macmsd.exe"
};

// Converts an ASCII/UTF-8 executable filename to lowercase for case-insensitive
// matching on Windows NTFS (`DWM.EXE` == `dwm.exe`).
std::string toLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

#ifdef _WIN32
// Converts a Win32 wide-character `WCHAR` string (e.g., `PROCESSENTRY32W::szExeFile`)
// into a UTF-8 `std::string` using `WideCharToMultiByte`.
std::string wideToUtf8(const wchar_t* wideStr) {
    if (wideStr == nullptr || wideStr[0] == L'\0') {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wideStr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wideStr, -1, utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

// Applies or clears Win32 `ProcessPowerThrottling` (`LowQoS` / `EcoQoS`) on an
// open process handle.
//
// Windows 10 vs. Windows 11 Compatibility Strategy:
//   On Windows 11, combining `EXECUTION_SPEED | IGNORE_TIMER_RESOLUTION` both
//   clamps CPU frequency to efficient states AND stops background Electron apps
//   from pinning the 1 ms system timer. On Windows 10 (build 1709+), passing
//   `IGNORE_TIMER_RESOLUTION` returns `ERROR_INVALID_PARAMETER` (87), so we
//   automatically fall back to `PROCESS_POWER_THROTTLING_EXECUTION_SPEED` alone.
bool setProcessLowQoS(HANDLE hProcess, bool enableThrottle) {
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;

    if (enableThrottle) {
        constexpr ULONG kWin11Mask =
            PROCESS_POWER_THROTTLING_EXECUTION_SPEED |
            PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        constexpr ULONG kWin10Mask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;

        // Attempt full Win11 EcoQoS + timer coalescing first
        state.ControlMask = kWin11Mask;
        state.StateMask   = kWin11Mask;
        if (SetProcessInformation(hProcess, ProcessPowerThrottling, &state, sizeof(state))) {
            return true;
        }

        // Fall back to Win10 1709+ LowQoS execution-speed throttling
        state.ControlMask = kWin10Mask;
        state.StateMask   = kWin10Mask;
        return SetProcessInformation(hProcess, ProcessPowerThrottling, &state, sizeof(state)) != FALSE;
    }

    // Clear throttling bits (`ControlMask` selects the bits to clear; `StateMask = 0` disables them)
    constexpr ULONG kClearMask =
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED |
        PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    state.ControlMask = kClearMask;
    state.StateMask   = 0;
    if (SetProcessInformation(hProcess, ProcessPowerThrottling, &state, sizeof(state))) {
        return true;
    }

    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask   = 0;
    return SetProcessInformation(hProcess, ProcessPowerThrottling, &state, sizeof(state)) != FALSE;
}
#endif

} // namespace

// =============================================================================
// Constructor & RAII Destructor
// =============================================================================

ProcessPressureManager::ProcessPressureManager(PressureThresholds thresholds)
    : thresholds_(thresholds) {
    lastStatus_.enabled              = enabled_.load(std::memory_order_relaxed);
    lastStatus_.turboClampOptIn      = turboClampOptIn_.load(std::memory_order_relaxed);
    lastStatus_.activeHighThresholdW = thresholds_.normalSpikeHighWatts;
    lastStatus_.activeLowThresholdW  = thresholds_.normalSpikeLowWatts;
}

ProcessPressureManager::~ProcessPressureManager() {
    // Deterministic RAII Cleanup: ensures that if `MacMSD.exe` exits normally
    // or unwinds via `Ctrl+C`, every throttled PID and DC Turbo Boost setting
    // is restored before the process terminates.
    releaseAll();
}

// =============================================================================
// Initialization & Public Configuration Controls
// =============================================================================

bool ProcessPressureManager::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);

    protectedExeNames_.clear();
    protectedExeNames_.reserve(kDefaultProtectedExecutables.size());
    for (std::string_view exe : kDefaultProtectedExecutables) {
        protectedExeNames_.emplace(exe);
    }

#ifdef _WIN32
    selfPid_ = static_cast<ProcessId>(GetCurrentProcessId());
#else
    selfPid_ = 0;
#endif

    initialized_ = true;
    std::cout << "[ProcessPressure] Initialized user-space endurance engine "
              << "(protected allowlist=" << protectedExeNames_.size()
              << " binaries, alpha=" << computeEmaAlpha() << ")\n";
    return true;
}

void ProcessPressureManager::setEnabled(bool enabled) {
    const bool previous = enabled_.exchange(enabled, std::memory_order_acq_rel);
    if (previous && !enabled) {
        // User turned Pressure off in the UI: immediately restore all apps.
        releaseAll();
        std::cout << "[ProcessPressure] Disabled by user; all processes restored.\n";
    } else if (!previous && enabled) {
        std::cout << "[ProcessPressure] Enabled (will engage automatically on battery).\n";
    }
}

bool ProcessPressureManager::isEnabled() const noexcept {
    return enabled_.load(std::memory_order_acquire);
}

void ProcessPressureManager::setTurboClampOptIn(bool enabled) {
    const bool previous = turboClampOptIn_.exchange(enabled, std::memory_order_acq_rel);
    if (previous && !enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        restoreDcTurboClampLocked();
        lastStatus_.turboClampOptIn   = false;
        lastStatus_.turboClampApplied = false;
        std::cout << "[ProcessPressure] DC Turbo Boost clamp opt-in disabled.\n";
    } else if (!previous && enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        lastStatus_.turboClampOptIn = true;
        std::cout << "[ProcessPressure] DC Turbo Boost clamp opt-in enabled (Stage B).\n";
    }
}

bool ProcessPressureManager::isTurboClampOptIn() const noexcept {
    return turboClampOptIn_.load(std::memory_order_acquire);
}

// =============================================================================
// 1 Hz Discrete Control Loop (`update`)
// =============================================================================

void ProcessPressureManager::update(bool   onACPower,
                                    double rawDischargeWatts,
                                    double batteryHealthPercent,
                                    bool   serviceRecommended,
                                    double cpuPackageTempC) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        return;
    }

    const bool masterEnabled = enabled_.load(std::memory_order_acquire);
    const bool turboOptIn    = turboClampOptIn_.load(std::memory_order_acquire);

    // Clamp telemetry inputs against sensor dropouts or negative sign conventions
    const double cleanWatts = (std::isfinite(rawDischargeWatts) && rawDischargeWatts > 0.0)
                                  ? rawDischargeWatts
                                  : 0.0;
    const double cleanSoH   = (std::isfinite(batteryHealthPercent) && batteryHealthPercent > 0.0)
                                  ? std::clamp(batteryHealthPercent, 1.0, 100.0)
                                  : 100.0;
    const double cleanCpuC  = std::isfinite(cpuPackageTempC) ? cpuPackageTempC : 0.0;

    // -------------------------------------------------------------------------
    // Step 1: AC Power or Disabled Gate
    // When plugged into USB-C AC power, battery endurance pressure is not
    // needed—release all throttled processes and re-enable full Turbo Boost.
    // -------------------------------------------------------------------------
    if (!masterEnabled || onACPower) {
        if (!managedProcesses_.empty() || turboClampApplied_) {
            restoreAllManagedProcessesLocked();
            restoreDcTurboClampLocked();
        }
        emaInitialized_ = false;
        filteredWatts_  = 0.0;
        spikeLatched_   = false;

        PressureTelemetry idleStatus{};
        idleStatus.enabled                = masterEnabled;
        idleStatus.active                 = false;
        idleStatus.redFlagMode            = (cleanSoH <= thresholds_.redFlagHealthPercent) || serviceRecommended;
        idleStatus.turboClampOptIn        = turboOptIn;
        idleStatus.clampReason            = "NONE";
        idleStatus.rawDischargeWatts      = cleanWatts;
        idleStatus.filteredDischargeWatts = 0.0;
        idleStatus.activeHighThresholdW   = idleStatus.redFlagMode
                                                ? thresholds_.redFlagSpikeHighWatts
                                                : thresholds_.normalSpikeHighWatts;
        idleStatus.activeLowThresholdW    = idleStatus.redFlagMode
                                                ? thresholds_.redFlagSpikeLowWatts
                                                : thresholds_.normalSpikeLowWatts;
        idleStatus.batteryHealthPercent   = cleanSoH;
        lastStatus_                       = std::move(idleStatus);
        return;
    }

    // -------------------------------------------------------------------------
    // Step 2: Red Flag Mode Evaluation (Electrochemical Aging Protection)
    // Aged packs (SoH <= 78%) suffer elevated internal resistance R_int,
    // amplifying terminal voltage droop dV = I * R_int. Lowering the spike
    // ceiling from 13.0 W to 10.0 W protects against sudden BMS undervoltage.
    // -------------------------------------------------------------------------
    const bool redFlag =
        (cleanSoH <= thresholds_.redFlagHealthPercent) || serviceRecommended;

    const double highThresholdW = redFlag
                                      ? thresholds_.redFlagSpikeHighWatts
                                      : thresholds_.normalSpikeHighWatts;
    const double lowThresholdW  = redFlag
                                      ? thresholds_.redFlagSpikeLowWatts
                                      : thresholds_.normalSpikeLowWatts;
    const double cpuLimitC      = redFlag
                                      ? thresholds_.redFlagCpuTempLimitC
                                      : thresholds_.normalCpuTempLimitC;

    // -------------------------------------------------------------------------
    // Step 3: Discrete Exponential Moving Average (EMA) Low-Pass Power Filter
    // P_filt[n] = alpha * P_raw[n] + (1 - alpha) * P_filt[n - 1]
    // -------------------------------------------------------------------------
    const double alpha = computeEmaAlpha();
    if (!emaInitialized_) {
        filteredWatts_  = cleanWatts;
        emaInitialized_ = true;
    } else {
        filteredWatts_ = (alpha * cleanWatts) + ((1.0 - alpha) * filteredWatts_);
    }

    // -------------------------------------------------------------------------
    // Step 4: Schmitt-Trigger Hysteresis Latch
    // Engages at >= P_high; holds inside (P_low, P_high); releases at <= P_low.
    // -------------------------------------------------------------------------
    if (filteredWatts_ >= highThresholdW) {
        spikeLatched_ = true;
    } else if (filteredWatts_ <= lowThresholdW) {
        spikeLatched_ = false;
    }

    const bool thermalAssist = (cleanCpuC >= cpuLimitC);
    const bool engageThrottle =
        thresholds_.ecoBaselineOnBattery || spikeLatched_ || thermalAssist || redFlag;

    // Determine highest-priority diagnostic reason badge for the UI
    PressureClampReason reason = PressureClampReason::None;
    if (engageThrottle) {
        if (spikeLatched_ && redFlag) {
            reason = PressureClampReason::RedFlagVoltageSag;
        } else if (spikeLatched_) {
            reason = PressureClampReason::PowerSpikeSchmitt;
        } else if (thermalAssist) {
            reason = PressureClampReason::ThermalAssist;
        } else {
            reason = PressureClampReason::BatteryEcoBaseline;
        }
    }

    // Stage B Optional DC Turbo Boost Clamp (`PROCTHROTTLEMAX = 99%`):
    // Only engaged if user explicitly opted in AND either a power spike latched
    // or Red Flag Mode is active on battery.
    const bool wantTurboClamp = turboOptIn && (spikeLatched_ || redFlag);
    if (wantTurboClamp && !turboClampApplied_) {
        (void)applyDcTurboClampLocked();
    } else if (!wantTurboClamp && turboClampApplied_) {
        restoreDcTurboClampLocked();
    }

    // -------------------------------------------------------------------------
    // Step 5: Foreground Window Exemption & Background Process QoS Enforcement
    // -------------------------------------------------------------------------
    std::string fgExeName = "none";
    const ProcessId fgPid = queryForegroundProcess(fgExeName);
    const std::string fgExeLower = toLowerAscii(fgExeName);

    // Immediately restore the active foreground process if it was previously
    // demoted while in the background so user input feels instantaneous.
    if (fgPid != 0) {
        auto it = managedProcesses_.find(fgPid);
        if (it != managedProcesses_.end()) {
            restoreProcess(fgPid, it->second);
            managedProcesses_.erase(it);
        }
    }

    std::uint32_t protectedCount = 0;

#ifdef _WIN32
    if (engageThrottle) {
        HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (hSnap != INVALID_HANDLE_VALUE) {
            std::unordered_set<ProcessId> seenLivePids;
            seenLivePids.reserve(256);

            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);

            const bool aggressiveDemote = (spikeLatched_ || thermalAssist || redFlag);

            if (Process32FirstW(hSnap, &pe)) {
                do {
                    const ProcessId pid = static_cast<ProcessId>(pe.th32ProcessID);
                    seenLivePids.insert(pid);

                    const std::string exeUtf8  = wideToUtf8(pe.szExeFile);
                    const std::string exeLower = toLowerAscii(exeUtf8);

                    // Shield 1: Active foreground window PID and sibling worker
                    // processes sharing the foreground executable (e.g., browser
                    // or IDE renderer tabs).
                    const bool isForegroundFamily =
                        (fgPid != 0 && pid == fgPid) ||
                        (!fgExeLower.empty() && fgExeLower != "none" && exeLower == fgExeLower);

                    if (isForegroundFamily) {
                        ++protectedCount;
                        auto it = managedProcesses_.find(pid);
                        if (it != managedProcesses_.end()) {
                            restoreProcess(pid, it->second);
                            managedProcesses_.erase(it);
                        }
                        continue;
                    }

                    // Shield 2: Session 0 OS services, `MacMSD.exe`, and critical
                    // desktop binaries (`dwm.exe`, `audiodg.exe`, `csrss.exe`, etc.).
                    if (isProtectedProcess(pid, exeLower)) {
                        ++protectedCount;
                        continue;
                    }

                    // Demote unfocused background user-session process
                    (void)throttleProcess(pid, exeLower, aggressiveDemote);

                } while (Process32NextW(hSnap, &pe));
            }
            CloseHandle(hSnap);

            // Prune PIDs that exited on their own so a recycled PID number
            // cannot be confused with an already-managed process.
            for (auto it = managedProcesses_.begin(); it != managedProcesses_.end();) {
                if (seenLivePids.find(it->first) == seenLivePids.end()) {
                    it = managedProcesses_.erase(it);
                } else {
                    ++it;
                }
            }
        }
    } else if (!managedProcesses_.empty()) {
        restoreAllManagedProcessesLocked();
    }
#else
    (void)fgExeLower;
    (void)protectedCount;
#endif

    // Publish updated telemetry snapshot for WebSocket IPC
    PressureTelemetry status{};
    status.enabled                = masterEnabled;
    status.active                 = engageThrottle;
    status.redFlagMode            = redFlag;
    status.spikeLatched           = spikeLatched_;
    status.thermalAssistActive    = thermalAssist;
    status.turboClampOptIn        = turboOptIn;
    status.turboClampApplied      = turboClampApplied_;
    status.clampReason            = reasonToString(reason);
    status.rawDischargeWatts      = cleanWatts;
    status.filteredDischargeWatts = filteredWatts_;
    status.activeHighThresholdW   = highThresholdW;
    status.activeLowThresholdW    = lowThresholdW;
    status.batteryHealthPercent   = cleanSoH;
    status.foregroundPid          = fgPid;
    status.foregroundProcessName  = fgExeName.empty() ? "none" : fgExeName;
    status.throttledProcessCount  = static_cast<std::uint32_t>(managedProcesses_.size());
    status.protectedProcessCount  = protectedCount;

    lastStatus_ = std::move(status);
}

// =============================================================================
// Deterministic Cleanup & Snapshot Accessors
// =============================================================================

void ProcessPressureManager::releaseAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    restoreAllManagedProcessesLocked();
    restoreDcTurboClampLocked();

    emaInitialized_                     = false;
    filteredWatts_                      = 0.0;
    spikeLatched_                       = false;
    lastStatus_.active                  = false;
    lastStatus_.spikeLatched            = false;
    lastStatus_.thermalAssistActive     = false;
    lastStatus_.turboClampApplied       = false;
    lastStatus_.clampReason             = "NONE";
    lastStatus_.throttledProcessCount   = 0;
}

PressureTelemetry ProcessPressureManager::getStatus() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastStatus_;
}

// =============================================================================
// Private Helpers: DSP Math, Foreground Detection, Win32 QoS & PowrProf
// =============================================================================

double ProcessPressureManager::computeEmaAlpha() const noexcept {
    const double dt  = (thresholds_.sampleIntervalSec > 0.05) ? thresholds_.sampleIntervalSec : 1.0;
    const double tau = (thresholds_.emaTimeConstantSec >= 0.0) ? thresholds_.emaTimeConstantSec : 3.0;
    return std::clamp(dt / (tau + dt), 0.01, 1.0);
}

ProcessId ProcessPressureManager::queryForegroundProcess(std::string& outExeName) const {
    outExeName = "none";
#ifdef _WIN32
    HWND hwnd = GetForegroundWindow();
    if (hwnd == nullptr) {
        return 0;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) {
        return 0;
    }

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hProc != nullptr) {
        wchar_t fullPath[MAX_PATH]{};
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(hProc, 0, fullPath, &size)) {
            std::string utf8Path = wideToUtf8(fullPath);
            const std::size_t slash = utf8Path.find_last_of("\\/");
            outExeName = (slash != std::string::npos) ? utf8Path.substr(slash + 1) : utf8Path;
        }
        CloseHandle(hProc);
    }

    return static_cast<ProcessId>(pid);
#else
    return 0;
#endif
}

bool ProcessPressureManager::isProtectedProcess(ProcessId pid, std::string_view lowerExeName) const {
    // Kernel / System Idle PIDs (0 and 4) and MacMSD itself are always shielded
    if (pid <= 4 || (selfPid_ != 0 && pid == selfPid_)) {
        return true;
    }

#ifdef _WIN32
    // Never touch Session 0 system services (`svchost.exe`, drivers, RPC, etc.)
    DWORD sessionId = 0;
    if (!ProcessIdToSessionId(static_cast<DWORD>(pid), &sessionId) || sessionId == 0) {
        return true;
    }
#endif

    if (lowerExeName.empty()) {
        return true;
    }

    return protectedExeNames_.find(std::string(lowerExeName)) != protectedExeNames_.end();
}

bool ProcessPressureManager::throttleProcess(ProcessId        pid,
                                             std::string_view lowerExeName,
                                             bool             aggressiveDemote) {
#ifdef _WIN32
    auto existing = managedProcesses_.find(pid);
    if (existing != managedProcesses_.end()) {
        // Already tracked: only upgrade to IDLE_PRIORITY_CLASS if spike/thermal latched
        if (aggressiveDemote && !existing->second.priorityDemoted) {
            HANDLE hProc = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION,
                                       FALSE, static_cast<DWORD>(pid));
            if (hProc != nullptr) {
                if (SetPriorityClass(hProc, IDLE_PRIORITY_CLASS)) {
                    existing->second.priorityDemoted = true;
                }
                CloseHandle(hProc);
            }
        }
        return true;
    }

    HANDLE hProc = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION,
                               FALSE, static_cast<DWORD>(pid));
    if (hProc == nullptr) {
        return false; // Protected / PPL process (e.g., anti-cheat or DRM); skip safely
    }

    const DWORD origPrio = GetPriorityClass(hProc);
    if (origPrio == 0) {
        CloseHandle(hProc);
        return false;
    }

    // Do not touch processes already running at REALTIME_PRIORITY_CLASS
    if (origPrio == REALTIME_PRIORITY_CLASS) {
        CloseHandle(hProc);
        return false;
    }

    ManagedProcessState saved{};
    saved.originalPriorityClass = static_cast<std::uint32_t>(origPrio);
    saved.executableName        = std::string(lowerExeName);

    // 1. Apply cooperative Win32 LowQoS / EcoQoS execution-speed clamping
    saved.lowQoSApplied = setProcessLowQoS(hProc, true);

    // 2. Apply IDLE_PRIORITY_CLASS when spike/thermal/RedFlag is active, or
    //    BELOW_NORMAL_PRIORITY_CLASS during gentle battery-eco baseline.
    const DWORD targetPrio = aggressiveDemote
                                 ? IDLE_PRIORITY_CLASS
                                 : BELOW_NORMAL_PRIORITY_CLASS;
    if (origPrio != IDLE_PRIORITY_CLASS && SetPriorityClass(hProc, targetPrio)) {
        saved.priorityDemoted = true;
    }

    CloseHandle(hProc);

    if (saved.lowQoSApplied || saved.priorityDemoted) {
        managedProcesses_.emplace(pid, std::move(saved));
        return true;
    }
    return false;
#else
    (void)pid;
    (void)lowerExeName;
    (void)aggressiveDemote;
    return false;
#endif
}

void ProcessPressureManager::restoreProcess(ProcessId pid, const ManagedProcessState& savedState) {
#ifdef _WIN32
    HANDLE hProc = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION,
                               FALSE, static_cast<DWORD>(pid));
    if (hProc == nullptr) {
        return; // Process already exited
    }

    if (savedState.lowQoSApplied) {
        (void)setProcessLowQoS(hProc, false);
    }

    if (savedState.priorityDemoted && savedState.originalPriorityClass != 0) {
        (void)SetPriorityClass(hProc, static_cast<DWORD>(savedState.originalPriorityClass));
    }

    CloseHandle(hProc);
#else
    (void)pid;
    (void)savedState;
#endif
}

void ProcessPressureManager::restoreAllManagedProcessesLocked() {
    for (const auto& [pid, savedState] : managedProcesses_) {
        restoreProcess(pid, savedState);
    }
    managedProcesses_.clear();
}

bool ProcessPressureManager::applyDcTurboClampLocked() {
#ifdef _WIN32
    GUID* activeScheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &activeScheme) != ERROR_SUCCESS || !activeScheme) {
        return false;
    }

    // Target 80% max processor state (~2.1 GHz) during spike/Red Flag latch,
    // or 99% (Turbo Boost disabled, 2.8 GHz base) during normal battery baseline.
    const DWORD targetMaxPct = spikeLatched_ ? 80 : 99;

    if (!hasSavedDcMax_) {
        DWORD origMax = 100;
        if (PowerReadDCValueIndex(nullptr, activeScheme,
                                  &GUID_PROCESSOR_SETTINGS_SUBGROUP,
                                  &GUID_PROCESSOR_THROTTLE_MAXIMUM,
                                  &origMax) == ERROR_SUCCESS) {
            savedDcThrottleMax_ = origMax;
            hasSavedDcMax_ = true;
        }
    }

    if (!hasSavedDcEpp_) {
        DWORD origEpp = 50;
        if (PowerReadDCValueIndex(nullptr, activeScheme,
                                  &GUID_PROCESSOR_SETTINGS_SUBGROUP,
                                  &kGuidProcessorPerfEnergyPerformancePreference,
                                  &origEpp) == ERROR_SUCCESS) {
            savedDcEpp_ = origEpp;
            hasSavedDcEpp_ = true;
        }
    }

    if (!hasSavedDcAspm_) {
        DWORD origAspm = 1;
        if (PowerReadDCValueIndex(nullptr, activeScheme,
                                  &GUID_PCIEXPRESS_SETTINGS_SUBGROUP,
                                  &GUID_PCIEXPRESS_ASPM_POLICY,
                                  &origAspm) == ERROR_SUCCESS) {
            savedDcAspm_ = origAspm;
            hasSavedDcAspm_ = true;
        }
    }

    bool changed = false;
    if (!turboClampApplied_ || appliedDcThrottleMax_ != targetMaxPct) {
        PowerWriteDCValueIndex(nullptr, activeScheme,
                               &GUID_PROCESSOR_SETTINGS_SUBGROUP,
                               &GUID_PROCESSOR_THROTTLE_MAXIMUM,
                               targetMaxPct);
        PowerWriteDCValueIndex(nullptr, activeScheme,
                               &GUID_PROCESSOR_SETTINGS_SUBGROUP,
                               &kGuidProcessorPerfEnergyPerformancePreference,
                               80);
        PowerWriteDCValueIndex(nullptr, activeScheme,
                               &GUID_PCIEXPRESS_SETTINGS_SUBGROUP,
                               &GUID_PCIEXPRESS_ASPM_POLICY,
                               2); // 2 = Maximum power savings for dGPU PCIe link
        appliedDcThrottleMax_ = targetMaxPct;
        changed = true;
    }

    if (changed) {
        (void)PowerSetActiveScheme(nullptr, activeScheme);
    }
    LocalFree(activeScheme);
    turboClampApplied_ = true;
    return true;
#else
    return false;
#endif
}

void ProcessPressureManager::restoreDcTurboClampLocked() {
#ifdef _WIN32
    if (!turboClampApplied_) return;

    GUID* activeScheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &activeScheme) == ERROR_SUCCESS && activeScheme) {
        if (hasSavedDcMax_) {
            PowerWriteDCValueIndex(nullptr, activeScheme,
                                   &GUID_PROCESSOR_SETTINGS_SUBGROUP,
                                   &GUID_PROCESSOR_THROTTLE_MAXIMUM,
                                   savedDcThrottleMax_);
        }
        if (hasSavedDcEpp_) {
            PowerWriteDCValueIndex(nullptr, activeScheme,
                                   &GUID_PROCESSOR_SETTINGS_SUBGROUP,
                                   &kGuidProcessorPerfEnergyPerformancePreference,
                                   savedDcEpp_);
        }
        if (hasSavedDcAspm_) {
            PowerWriteDCValueIndex(nullptr, activeScheme,
                                   &GUID_PCIEXPRESS_SETTINGS_SUBGROUP,
                                   &GUID_PCIEXPRESS_ASPM_POLICY,
                                   savedDcAspm_);
        }
        PowerSetActiveScheme(nullptr, activeScheme);
        LocalFree(activeScheme);
    }

    turboClampApplied_    = false;
    hasSavedDcMax_        = false;
    hasSavedDcEpp_        = false;
    hasSavedDcAspm_       = false;
    appliedDcThrottleMax_ = 100;
#endif
}

std::string ProcessPressureManager::reasonToString(PressureClampReason reason) {
    switch (reason) {
        case PressureClampReason::BatteryEcoBaseline:
            return "BATTERY_ECO";
        case PressureClampReason::PowerSpikeSchmitt:
            return "POWER_SPIKE";
        case PressureClampReason::RedFlagVoltageSag:
            return "RED_FLAG_SAG";
        case PressureClampReason::ThermalAssist:
            return "THERMAL_ASSIST";
        case PressureClampReason::None:
        default:
            return "NONE";
    }
}

} // end of namespace macms::system
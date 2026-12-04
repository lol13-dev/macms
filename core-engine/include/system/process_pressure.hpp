// folder structure: core-engine/include/system/process_pressure.hpp
#pragma once

// =============================================================================
// Mac Management System (MacMS) v0.8.1-BETA
// File: core-engine/include/system/process_pressure.hpp
//
// Purpose:
//   Declares `macms::system::ProcessPressureManager`, MacMS's 100% ring-3
//   user-space battery endurance and voltage-sag protection engine for Intel
//   x86_64 MacBooks running Windows 10/11 Boot Camp (e.g., 15" MacBook Pro A1707).
//
// Physical & Control-Theory Architecture:
//   1. Discrete EMA Low-Pass Power Filter (DSP):
//      Smooths noisy 1 Hz battery discharge wattage samples using a first-order
//      Infinite Impulse Response (IIR) filter:
//        P_filt[n] = alpha * P_raw[n] + (1 - alpha) * P_filt[n - 1]
//        alpha     = dt / (tau + dt)   [0.25 for dt = 1.0 s, tau = 3.0 s]
//      This prevents sub-second transient spikes from causing OS scheduler chatter.
//
//   2. Red Flag Mode (Aged-Cell Electrochemistry Guardrail):
//      Engages automatically when battery State of Health (SoH) <= 78.0% or
//      firmware reports a "Service Battery" condition. Aged Li-Po cells exhibit
//      elevated internal resistance (R_int > 200 mOhm), causing larger terminal
//      voltage sag (dV = I * R_int) and Joule heating (P = I^2 * R_int). Red Flag
//      Mode tightens the discharge ceiling from 13.0 W down to 10.0 W to prevent
//      sudden BMS undervoltage (< 9.0 V) black-screen shutdowns.
//
//   3. Schmitt-Trigger Hysteresis Deadband:
//      Engages aggressive clamping when P_filt >= P_high (13.0 W Normal / 10.0 W
//      Red Flag) and releases only once P_filt <= P_low (9.5 W Normal / 7.5 W
//      Red Flag), holding state inside the deadband so background processes do
//      not oscillate between priority classes.
//
//   4. Cooperative User-Space QoS & Strict Process Allowlist:
//      - Demotes unfocused background apps using Win32 `SetProcessInformation`
//        (`PROCESS_POWER_THROTTLING_EXECUTION_SPEED` / LowQoS) paired with
//        `IDLE_PRIORITY_CLASS`.
//      - NEVER calls `NtSuspendProcess` or `TerminateProcess` (zero deadlocks).
//      - Protects the active foreground window (`GetForegroundWindow`), Session 0
//        kernel services, audio engine (`audiodg.exe`), desktop compositor
//        (`dwm.exe`), Windows Shell (`explorer.exe`), and `MacMSD.exe` itself.
//      - Restores every demoted PID and any optional DC Turbo Boost clamp
//        (`PROCTHROTTLEMAX`) immediately on AC plug-in, toggle-off, or exit.
// =============================================================================

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#endif

namespace macms::system {

// Strongly-typed 32-bit OS Process Identifier (matches Win32 DWORD PID).
using ProcessId = std::uint32_t;

// -----------------------------------------------------------------------------
// PressureClampReason : Diagnostic reason why background throttling is active
// -----------------------------------------------------------------------------
enum class PressureClampReason : std::uint8_t {
    None               = 0, // AC connected, disabled, or below engagement floor
    BatteryEcoBaseline = 1, // Unplugged on battery: cooperative background LowQoS
    PowerSpikeSchmitt  = 2, // Filtered discharge exceeded 13.0 W (Normal Mode)
    RedFlagVoltageSag  = 3, // Filtered discharge exceeded 10.0 W (SoH <= 78% Mode)
    ThermalAssist      = 4  // CPU package temp exceeded 75.0 C (65.0 C Red Flag)
};

// -----------------------------------------------------------------------------
// PressureThresholds : Configurable physical & control-loop constants
//
// Default values are calibrated for a 76.0 Wh 15-inch MacBook Pro (A1707)
// targeting 11.0–12.5 W average battery draw (6.5+ hours unplugged runtime).
// -----------------------------------------------------------------------------
struct PressureThresholds {
    // Discrete sampling period (dt) and EMA filter time constant (tau) in seconds.
    // alpha = dt / (tau + dt) = 1.0 / (3.0 + 1.0) = 0.25.
    double sampleIntervalSec      = 1.0;
    double emaTimeConstantSec     = 3.0;

    // State-of-Health (SoH) threshold at or below which Red Flag Mode activates.
    double redFlagHealthPercent   = 78.0;

    // Normal Mode (SoH > 78%) Schmitt-trigger power bounds in Watts.
    double normalSpikeHighWatts   = 16.0; // Engage aggressive clamp at >= 16.0 W
    double normalSpikeLowWatts    = 12.0;  // Release aggressive clamp at <= 12.0 W

    // Red Flag Mode (SoH <= 78%) Schmitt-trigger power bounds in Watts.
    double redFlagSpikeHighWatts  = 13.0; // Engage aggressive clamp at >= 13.0 W
    double redFlagSpikeLowWatts   = 10.0;  // Release aggressive clamp at <= 10.0 W

    // CPU package thermal-assist ceilings (°C) to shed background heat early.
    double normalCpuTempLimitC    = 75.0;
    double redFlagCpuTempLimitC   = 65.0;

    // When true, applies lightweight background LowQoS to unfocused apps
    // whenever running on battery power, even before a >13 W spike occurs.
    bool   ecoBaselineOnBattery   = true;
};

// -----------------------------------------------------------------------------
// ManagedProcessState : Per-PID snapshot saved prior to applying throttling
//
// Storing the process's original Win32 priority class ensures that when the user
// clicks into that app's window—or plugs in AC power—MacMS restores its exact
// prior scheduling class rather than blindly forcing `NORMAL_PRIORITY_CLASS`.
// -----------------------------------------------------------------------------
struct ManagedProcessState {
    std::uint32_t originalPriorityClass = 0;     // Saved Win32 GetPriorityClass() value
    bool          lowQoSApplied         = false; // True if LowQoS EcoQoS flag was set
    bool          priorityDemoted       = false; // True if IDLE_PRIORITY_CLASS was set
    std::string   executableName;                // Lowercase image name for diagnostics
};

// -----------------------------------------------------------------------------
// PressureTelemetry : Immutable status snapshot streamed over WebSocket IPC
//
// Serialized every 1000 ms by `WebSocketDaemon` so the React Armoury Control
// UI (`PressureCard.jsx`) can render real-time filtered wattage, Red Flag
// status, active Schmitt-trigger bounds, and throttled process counts.
// -----------------------------------------------------------------------------
struct PressureTelemetry {
    bool          enabled                 = true;   // User master switch for Pressure
    bool          active                  = false;  // True while actively throttling on BAT
    bool          redFlagMode             = false;  // True when battery SoH <= 78%
    bool          spikeLatched            = false;  // True when Schmitt latch is engaged
    bool          thermalAssistActive     = false;  // True when CPU temp triggered clamp
    bool          turboClampOptIn         = false;  // Stage B: opt-in DC Turbo Boost cap
    bool          turboClampApplied       = false;  // True while DC PROCTHROTTLEMAX == 99%
    std::string   clampReason             = "NONE"; // Human-readable active reason badge

    double        rawDischargeWatts       = 0.0;    // Unfiltered instantaneous draw (W)
    double        filteredDischargeWatts  = 0.0;    // EMA low-pass filtered draw (W)
    double        activeHighThresholdW    = 13.0;   // Current P_high (13.0 W or 10.0 W)
    double        activeLowThresholdW     = 9.5;    // Current P_low (9.5 W or 7.5 W)
    double        batteryHealthPercent    = 100.0;  // Current pack SoH (%)

    ProcessId     foregroundPid           = 0;      // PID currently owning user focus
    std::string   foregroundProcessName   = "none"; // Image name of focused window
    std::uint32_t throttledProcessCount   = 0;      // Count of background PIDs in LowQoS
    std::uint32_t protectedProcessCount   = 0;      // Count of shielded system/focus PIDs
};

// -----------------------------------------------------------------------------
// ProcessPressureManager : Thread-Safe User-Space Battery Endurance Controller
//
// Lifecycle & Thread-Safety Contract:
//   - `update()` is called at 1 Hz from the main daemon control loop.
//   - `setEnabled()`, `setTurboClampOptIn()`, and `getStatus()` may be called
//     asynchronously from the Boost.Beast WebSocket server thread.
//   - All internal state mutations are serialized by `mutex_`.
//   - Destructor (`~ProcessPressureManager()`) invokes `releaseAll()` so no
//     background process or Windows power scheme is left modified on exit.
// -----------------------------------------------------------------------------
class ProcessPressureManager {
public:
    // Constructs the manager with calibrated A1707 default thresholds (or custom).
    explicit ProcessPressureManager(PressureThresholds thresholds = PressureThresholds{});

    // RAII Destructor: guarantees all throttled PIDs and DC power-plan settings
    // are cleanly restored before `MacMSD.exe` exits.
    ~ProcessPressureManager();

    // Non-copyable and non-movable because this class owns live OS process state.
    ProcessPressureManager(const ProcessPressureManager&) = delete;
    ProcessPressureManager& operator=(const ProcessPressureManager&) = delete;
    ProcessPressureManager(ProcessPressureManager&&) = delete;
    ProcessPressureManager& operator=(ProcessPressureManager&&) = delete;

    // Populates the critical Windows system process allowlist (`dwm.exe`,
    // `audiodg.exe`, `csrss.exe`, `explorer.exe`, `MacMSD.exe`, etc.) and caches
    // the daemon's own PID so it never throttles itself.
    bool initialize();

    // Enables or disables the Pressure engine from the React UI toggle.
    // Disabling immediately calls `releaseAll()` to restore all background apps.
    void setEnabled(bool enabled);
    [[nodiscard]] bool isEnabled() const noexcept;

    // Stage B Opt-In: enables or disables capping Intel Turbo Boost on battery
    // (`PROCTHROTTLEMAX = 99%` in the active Windows DC power scheme) whenever
    // the Schmitt-trigger spike latch or Red Flag Mode engages.
    void setTurboClampOptIn(bool enabled);
    [[nodiscard]] bool isTurboClampOptIn() const noexcept;

    // Executes one 1 Hz discrete control-loop evaluation:
    //   1. If on AC power or disabled, releases all throttles and resets EMA.
    //   2. Evaluates Red Flag Mode (SoH <= 78% or service warning).
    //   3. Updates the EMA low-pass filter with `rawDischargeWatts`.
    //   4. Advances the Schmitt-trigger hysteresis latch (`P_high` / `P_low`).
    //   5. Scans running user-session processes, restores the newly focused
    //      foreground window immediately, and demotes unfocused background apps.
    void update(bool   onACPower,
                double rawDischargeWatts,
                double batteryHealthPercent,
                bool   serviceRecommended,
                double cpuPackageTempC);

    // Unconditionally restores every tracked background PID to its original
    // priority/QoS class and restores the original DC `PROCTHROTTLEMAX` value.
    // Safe to call repeatedly (idempotent).
    void releaseAll();

    // Returns a thread-safe telemetry snapshot for WebSocket JSON serialization.
    [[nodiscard]] PressureTelemetry getStatus() const;

private:
    // Computes discrete EMA smoothing factor alpha = dt / (tau + dt), clamped to (0, 1].
    [[nodiscard]] double computeEmaAlpha() const noexcept;

    // Resolves the PID and lowercase executable name of the active foreground window.
    [[nodiscard]] ProcessId queryForegroundProcess(std::string& outExeName) const;

    // Returns true if `pid` or `lowerExeName` belongs to the protected system allowlist,
    // Session 0 services, or `MacMSD.exe` itself.
    [[nodiscard]] bool isProtectedProcess(ProcessId pid, std::string_view lowerExeName) const;

    // Applies cooperative `LowQoS` + `IDLE_PRIORITY_CLASS` to a single background PID,
    // recording its original priority class in `managedProcesses_` first.
    bool throttleProcess(ProcessId pid, std::string_view lowerExeName, bool aggressiveDemote);

    // Restores a single PID back to its saved priority class and normal QoS.
    void restoreProcess(ProcessId pid, const ManagedProcessState& savedState);

    // Restores all currently tracked PIDs without altering `emaInitialized_`.
    void restoreAllManagedProcessesLocked();

    // Stage B Win32 PowrProf helpers: saves DC processor, EPP, and ASPM values
    // before applying battery power settings, then restores them on release.
    bool applyDcTurboClampLocked();
    void restoreDcTurboClampLocked();

    // Converts `PressureClampReason` enum to uppercase badge string for JSON IPC.
    [[nodiscard]] static std::string reasonToString(PressureClampReason reason);

    PressureThresholds thresholds_;

    // Lock-free atomic flags for fast reads across WebSocket and control threads.
    std::atomic<bool> enabled_{true};
    std::atomic<bool> turboClampOptIn_{false};

    mutable std::mutex mutex_;
    bool initialized_                = false;
    ProcessId selfPid_               = 0;

    // EMA low-pass filter state.
    bool   emaInitialized_           = false;
    double filteredWatts_            = 0.0;

    // Schmitt-trigger hysteresis latch state.
    bool   spikeLatched_             = false;

    // Stage B DC Turbo Boost clamp state (`PowrProf.dll` `PROCTHROTTLEMAX`).
    bool          turboClampApplied_ = false;
    bool          hasSavedDcMax_     = false;
    std::uint32_t savedDcThrottleMax_= 100;
    std::uint32_t appliedDcThrottleMax_ = 100;
    bool          hasSavedDcEpp_        = false;
    std::uint32_t savedDcEpp_           = 50;
    bool          hasSavedDcAspm_       = false;
    std::uint32_t savedDcAspm_          = 1;

    // Lowercase image names that must NEVER be throttled (compositor, audio, shell).
    std::unordered_set<std::string> protectedExeNames_;

    // Active map of PID -> original priority snapshot for instant restoration.
    std::unordered_map<ProcessId, ManagedProcessState> managedProcesses_;

    // Cached latest telemetry snapshot returned by `getStatus()`.
    PressureTelemetry lastStatus_{};
};

} // end of namespace macms::system
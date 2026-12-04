# MacMS — Mac Management System & Armoury Control

![Version](https://img.shields.io/badge/version-v0.8.1--BETA-00e5ff?style=flat-square)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=cplusplus&logoColor=white)
![React](https://img.shields.io/badge/React-18%2B-61DAFB?style=flat-square&logo=react&logoColor=black)
![CMake](https://img.shields.io/badge/CMake-3.20%2B-064F8C?style=flat-square&logo=cmake&logoColor=white)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20Boot%20Camp%20%7C%20macOS-1f2838?style=flat-square)
![License](https://img.shields.io/badge/License-MIT-00e676?style=flat-square)

**MacMS** (`MacMSD` daemon + **Armoury Control** dashboard) is a native hardware telemetry, thermal management, and battery longevity suite engineered for Intel-based **MacBook Pro**, **MacBook Air**, and **MacBook** models running **Windows 10/11 Boot Camp** (with cross-platform macOS IOKit support).

Built from the ground up in **C++20** and **React**, MacMS talks directly to the Apple System Management Controller (`\\.\AppleSMC`) to unlock dual-fan control, real-time sensor graphing, hardware-level 80% battery charge limiting, and user-space background process power throttling (**"Pressure"**).

---

## Key Features

### Hardware Telemetry & Dual-Fan Control
* **Direct `AppleSMC` IOCTL Bridge:** Communicates directly with Boot Camp's `AppleSMC.sys` driver (`0x220000` read / `0x220004` write) on Windows and `IOKit` on macOS.
* **Live Sensor Deck:** Streams CPU package temperature (`TCXC` / `TC0D`), discrete AMD Radeon GPU temperature (`TG0D` / `TG0P` / `TG1D` with automatic ULPS sleep detection), CPU/GPU package wattage (`PCPC` / `PG0R`), and left/right fan speeds (`F0Ac` / `F1Ac`) at 1 Hz over local WebSockets (`ws://127.0.0.1:8080`).
* **5 Cooling Profiles + Independent Dual-Fan Sliders:** Switch between **Silent**, **Normal** (SMC Auto), **Performance**, **Maximum**, and **Manual** modes, or dial in custom left (`F0Tg`) and right (`F1Tg`) fan RPM targets (`2160–5927 RPM` on A1707).
* **Rolling 60-Second Thermal Graph:** Live SVG telemetry chart plotting CPU and GPU thermal curves in real time.

### Battery & MOSFET Guard (`v0.7.0+`)
* **80% Charge Limiter (`CH0B` / `BCLM`):** Toggles the SMC charger inhibit bit (`CH0B = 0x02`) so USB-C AC power bypasses the battery cells during plugged-in gaming or workstation loads, keeping Li-Po cells out of high-voltage `4.20 V/cell` stress.
* **75%–80% Schmitt-Trigger Hysteresis Deadband:** Latches charging off at $\ge 80\%$ SoC and holds until $\le 75\%$ SoC to prevent rapid charging MOSFET switching ("chattering").
* **40 °C Battery Pack Thermal Cutoff:** Monitors battery thermistor `TB0T` (`TB1T` / `TB2T` fallbacks) and pauses charging automatically at $\ge 40.0\text{ }^\circ\text{C}$ until the pack cools to $\le 37.0\text{ }^\circ\text{C}$.

### Adaptive Hardware Identity & Fail-Safe Architecture
* **Automatic Model & Serial Detection:** Reads Windows SMBIOS Type 1 firmware tables (`GetSystemFirmwareTable`) or macOS `IOPlatformExpertDevice` at startup to identify the exact MacBook family (**MacBook Pro**, **MacBook Air**, **MacBook Neo**, **MacBook**), A-model number (e.g., `A1707`), and hardware serial number.
* **Multi-Layer Hardware Fail-Safes:**
  * Locks high-power profiles (`Performance`, `Maximum`, `Manual`) when running on battery power and automatically reverts to `Normal` if AC power is unplugged.
  * **Emergency Thermal Watchdog:** Overrides `Silent` or `Manual` profiles to `Performance` if CPU temperature exceeds `90 °C` or package draw exceeds `35 W` for 5 consecutive seconds.
  * **Dead-Man's Switch (`atexit` + `SIGINT` + `SetConsoleCtrlHandler`):** Restores automatic SMC fan control and normal charging (`CH0B = 0x00`) on exit or signal interruption.

---

## Tech Stack & Development Tools

| Category | Technologies & Tools |
| :--- | :--- |
| **IDE & Editor** | **Visual Studio Code (VS Code)** |
| **Languages** | **C++20**, **JavaScript (ES2022 / React JSX)**, **CSS3**, **CMake**, **PowerShell** |
| **Compiler & Build System** | **MSYS2 UCRT64 (`g++`)**, **CMake `3.20+`**, **Ninja**, **Node.js & Vite** |
| **C++ Libraries** | **IXWebSocket `v11.4.4`** (localhost IPC), **nlohmann/json `v3.11.3`** (fetched via CMake `FetchContent`) |
| **OS & Hardware APIs** | Windows Boot Camp `AppleSMC.sys`, Win32 `DeviceIoControl`, `GetSystemPowerStatus`, `GetSystemFirmwareTable`, `PowrProf.dll`, macOS `IOKit` & `CoreFoundation` |

---

## Project Structure

```text
macms/
├── core-engine/                  # C++20 native hardware daemon (MacMSD.exe)
│   ├── CMakeLists.txt            # Core executable build target & platform libraries
│   ├── include/
│   │   ├── ipc/
│   │   │   └── websocket_server.hpp
│   │   ├── system/
│   │   │   ├── battery_guard.hpp
│   │   │   ├── hardware_info.hpp
│   │   │   ├── power_monitor.hpp
│   │   │   ├── profile_manager.hpp
│   │   │   ├── smc_controller.hpp
│   │   │   └── thermal_monitor.hpp
│   │   └── timer/
│   │       └── session_tracker.hpp
│   └── src/
│       ├── main.cpp              # 1 Hz main loop, signal handlers & atexit safety hook
│       ├── ipc/
│       │   └── websocket_server.cpp
│       ├── system/
│       │   ├── battery_guard.cpp
│       │   ├── hardware_info.cpp
│       │   ├── power_monitor.cpp
│       │   ├── profile_manager.cpp
│       │   ├── smc_controller.cpp
│       │   └── thermal_monitor.cpp
│       └── timer/
│           └── session_tracker.cpp
├── ui/                           # React + Vite Armoury Control frontend
│   ├── package.json
│   └── src/
│       ├── App.jsx               # Main dashboard, WebSocket client & profile controls
│       └── components/
│           ├── BatteryGuardCard.jsx
│           └── ThermalChart.jsx
├── CMakeLists.txt                # Root CMake configuration & FetchContent dependencies
└── README.md
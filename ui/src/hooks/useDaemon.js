// folder location: ui/src/hooks/useDaemon.js
// =============================================================================
// Mac Management System (MacMS) v0.8.1-BETA
// File: ui/src/hooks/useDaemon.js
//
// Purpose:
//   Custom React hook that manages the local WebSocket IPC bridge between the
//   Vite/React Armoury Control UI and the native C++ daemon (`MacMSD.exe`)
//   listening on `ws://127.0.0.1:8080`.
//
// How This Hook Works (End-to-End Architecture):
//   1. Loopback WebSocket Lifecycle & Auto-Reconnect:
//      Connects exclusively to `127.0.0.1:8080` so hardware controls stay local
//      to this MacBook. If `MacMSD.exe` restarts or hasn't launched yet, the
//      `onclose` handler schedules a 2000 ms retry timer automatically.
//   2. React 18 `<React.StrictMode>` Double-Mount Safety:
//      In development mode, React mounts -> unmounts -> remounts components
//      once to detect side-effect bugs. Each `useEffect` run creates its own
//      local `cancelled` boolean and checks `wsRef.current === ws` so an older
//      closing socket can never overwrite the active socket's state.
//   3. 1 Hz Telemetry Stream & 60-Second Rolling Chart Buffer:
//      Every 1000 ms, `MacMSD.exe` broadcasts `{"type": "metrics", "data": {...}}`.
//      `useDaemon` updates `metrics` (for live cards/badges) and appends the
//      latest `{ cpuTemp, gpuTemp }` sample into a capped 60-entry `history`
//      array for `<ThermalChart />`.
//   4. Bidirectional Hardware Command Dispatchers:
//      Exposes memoized `useCallback` helpers (`setProfile`, `setChargeLimit`,
//      `setCustomFans`, `setPressureEnabled`, `setPressureTurboClamp`) that
//      serialize JSON payloads matching `WebSocketDaemon::handleMessage()` in
//      `core-engine/src/ipc/websocket_server.cpp`.
// =============================================================================

import { useEffect, useRef, useState, useCallback } from 'react';

const WS_URL = 'ws://127.0.0.1:8080';
const MAX_HISTORY_SAMPLES = 60; // 60 samples @ 1000 ms polling = 1 minute window
const RECONNECT_DELAY_MS = 2000;  // Retry interval when MacMSD.exe is offline

export function useDaemon() {
  // EDUCATIONAL NOTE — `useRef` vs `useState` for the WebSocket Instance:
  // Storing the live `WebSocket` object in `wsRef` lets command dispatchers
  // (`setProfile`, `setPressureEnabled`, etc.) send packets immediately without
  // triggering a React re-render whenever the socket reference changes.
  const wsRef = useRef(null);

  const [isConnected, setIsConnected] = useState(false);
  const [metrics, setMetrics] = useState(null);
  const [history, setHistory] = useState([]);

  // ---------------------------------------------------------------------------
  // Effect 1: Establish & Maintain the WebSocket IPC Connection
  // ---------------------------------------------------------------------------
  useEffect(() => {
    let cancelled = false;
    let retryTimer = null;

    const connect = () => {
      const ws = new WebSocket(WS_URL);
      wsRef.current = ws;

      ws.onopen = () => {
        // Guard against stale sockets if StrictMode remounted mid-handshake
        if (wsRef.current === ws) {
          setIsConnected(true);
        }
      };

      ws.onmessage = (event) => {
        try {
          const msg = JSON.parse(event.data);
          if (msg.type === 'metrics' && msg.data) {
            setMetrics(msg.data);
          }
        } catch (err) {
          console.error('[useDaemon] Malformed JSON frame from MacMSD:', err);
        }
      };

      ws.onclose = () => {
        if (wsRef.current === ws) {
          wsRef.current = null;
          setIsConnected(false);
        }
        // Automatically reconnect if the component is still mounted
        if (!cancelled) {
          retryTimer = setTimeout(connect, RECONNECT_DELAY_MS);
        }
      };

      ws.onerror = () => {
        // Closing on error funnels cleanup cleanly through `ws.onclose`
        ws.close();
      };
    };

    connect();

    // Cleanup function executed on unmount (or StrictMode simulated unmount)
    return () => {
      cancelled = true;
      clearTimeout(retryTimer);
      const ws = wsRef.current;
      wsRef.current = null;
      if (ws) ws.close();
      setIsConnected(false);
    };
  }, []);

  // ---------------------------------------------------------------------------
  // Effect 2: Append Valid Thermal Samples to the 60-Second Rolling Buffer
  //
  // EDUCATIONAL NOTE — Sliding Window via `.slice(-60)`:
  // Whenever a new `metrics` snapshot arrives with valid numeric `cpuTemp`
  // and `gpuTemp` values, we append one point and keep only the newest 60
  // entries so memory usage stays constant regardless of uptime.
  // ---------------------------------------------------------------------------
  useEffect(() => {
    if (
      !metrics ||
      typeof metrics.cpuTemp !== 'number' ||
      typeof metrics.gpuTemp !== 'number'
    ) {
      return;
    }

    setHistory((previous) =>
      [...previous, { cpuTemp: metrics.cpuTemp, gpuTemp: metrics.gpuTemp }].slice(
        -MAX_HISTORY_SAMPLES
      )
    );
  }, [metrics]);

  // Clears the 60-second thermal graph history (wired to ThermalChart's Clear button)
  const clearHistory = useCallback(() => {
    setHistory([]);
  }, []);

  // ---------------------------------------------------------------------------
  // Helper: Safe JSON Sender
  // Verifies the socket exists and is in `WebSocket.OPEN` (readyState === 1)
  // before writing to prevent `InvalidStateError` exceptions if clicked offline.
  // ---------------------------------------------------------------------------
  const sendCommand = useCallback((payloadObj) => {
    const ws = wsRef.current;
    if (!ws || ws.readyState !== WebSocket.OPEN) {
      console.warn('[useDaemon] IPC offline; dropped command:', payloadObj);
      return;
    }
    ws.send(JSON.stringify(payloadObj));
  }, []);

  // ---------------------------------------------------------------------------
  // Bidirectional IPC Dispatchers (React UI -> MacMSD.exe)
  // ---------------------------------------------------------------------------

  // 1. Switches active fan/thermal profile ("Silent", "Normal", "Performance", "Maximum", "Manual")
  const setProfile = useCallback(
    (profile) => {
      sendCommand({ type: 'setProfile', profile });
    },
    [sendCommand]
  );

  // 2. Arms or disarms the v0.7.0 80% SoC BatteryGuard latch (`CH0B` 0x02 / 0x00)
  const setChargeLimit = useCallback(
    (enabled) => {
      sendCommand({ type: 'setChargeLimit', enabled: Boolean(enabled) });
    },
    [sendCommand]
  );

  // 3. Sets independent Left (F0) and Right (F1) manual target RPMs
  //    NOTE: Uses `"setCustomFanSpeeds"` to match `websocket_server.cpp`.
  const setCustomFans = useCallback(
    (leftRpm, rightRpm) => {
      sendCommand({
        type: 'setCustomFanSpeeds',
        leftRpm: Math.round(leftRpm),
        rightRpm: Math.round(rightRpm),
      });
    },
    [sendCommand]
  );

  // 4. [v0.8.1-BETA] Master switch for the Pressure Battery Endurance engine.
  //    Disabling immediately restores all demoted background PIDs to normal priority/QoS.
  const setPressureEnabled = useCallback(
    (enabled) => {
      sendCommand({ type: 'setPressureEnabled', enabled: Boolean(enabled) });
    },
    [sendCommand]
  );

  // 5. [v0.8.1-BETA] Opt-in Stage B switch for capping Intel Turbo Boost on battery
  //    (`PROCTHROTTLEMAX = 99%`) when a discharge spike or Red Flag event latches.
  const setPressureTurboClamp = useCallback(
    (enabled) => {
      sendCommand({ type: 'setPressureTurboClamp', enabled: Boolean(enabled) });
    },
    [sendCommand]
  );

  return {
    isConnected,
    metrics,
    history,
    setProfile,
    setChargeLimit,
    setCustomFans,
    setPressureEnabled,
    setPressureTurboClamp,
    clearHistory,
  };
}
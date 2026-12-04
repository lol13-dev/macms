// ui/src/hooks/useDaemon.js
import { useEffect, useRef, useState, useCallback } from 'react';

const WS_URL = 'ws://127.0.0.1:8080';

export function useDaemon() {
  const wsRef = useRef(null);
  const [isConnected, setIsConnected] = useState(false);
  const [metrics, setMetrics] = useState(null);
  const [history, setHistory] = useState([]);

  useEffect(() => {
    let cancelled = false;
    let retryTimer = null;

    const connect = () => {
      const ws = new WebSocket(WS_URL);
      wsRef.current = ws;

      ws.onopen = () => {
        if (wsRef.current === ws) setIsConnected(true);
      };

      ws.onmessage = (event) => {
        try {
          const msg = JSON.parse(event.data);
          if (msg.type === 'metrics') setMetrics(msg.data);
        } catch (err) {
          console.error('[useDaemon] Bad JSON from daemon:', err);
        }
      };

      ws.onclose = () => {
        if (wsRef.current === ws) {
          wsRef.current = null;
          setIsConnected(false);
        }
        if (!cancelled) retryTimer = setTimeout(connect, 2000);
      };

      ws.onerror = () => ws.close();
    };

    connect();

    return () => {
      cancelled = true;
      clearTimeout(retryTimer);
      const ws = wsRef.current;
      wsRef.current = null;
      if (ws) ws.close();
      setIsConnected(false);
    };
  }, []);

  useEffect(() => {
    if (
      !metrics ||
      typeof metrics.cpuTemp !== 'number' ||
      typeof metrics.gpuTemp !== 'number'
    ) {
      return;
    }

    setHistory((previous) =>
      [...previous, { cpuTemp: metrics.cpuTemp, gpuTemp: metrics.gpuTemp }].slice(-60)
    );
  }, [metrics]);

  const clearHistory = useCallback(() => {
    setHistory([]);
  }, []);

  const setProfile = useCallback((profile) => {
    const ws = wsRef.current;
    if (!ws || ws.readyState !== WebSocket.OPEN) return;
    ws.send(JSON.stringify({ type: 'setProfile', profile }));
  }, []);

  const setChargeLimit = useCallback((enabled) => {
    const ws = wsRef.current;
    if (!ws || ws.readyState !== WebSocket.OPEN) return;
    ws.send(JSON.stringify({ type: 'setChargeLimit', enabled }));
  }, []);

  // [ADDED] Send independent Left (F0) and Right (F1) target RPMs to MacMSD.
  const setCustomFans = useCallback((leftRpm, rightRpm) => {
    const ws = wsRef.current;
    if (!ws || ws.readyState !== WebSocket.OPEN) return;
    ws.send(
      JSON.stringify({
        type: 'setCustomFanSpeeds',
        leftRpm: Math.round(leftRpm),
        rightRpm: Math.round(rightRpm),
      })
    );
  }, []);

  return { isConnected, metrics, history, setProfile, setChargeLimit, setCustomFans, clearHistory };
}
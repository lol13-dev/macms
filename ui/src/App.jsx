// ui/src/App.jsx
import React, { useState, useEffect, useRef } from 'react';
import { useDaemon } from './hooks/useDaemon';
import ThermalChart from './components/ThermalChart';
import BatteryGuardCard from './components/BatteryGuardCard';
import PressureCard from './components/PressureCard';

const MIN_RPM = 2160;
const MAX_RPM = 6100;

const PROFILES = [
  { id: 'Silent', label: 'SILENT', desc: '2160 RPM quiet floor' },
  { id: 'Normal', label: 'NORMAL', desc: 'SMC automatic curve' },
  { id: 'Performance', label: 'PERFORMANCE', desc: '4800 RPM active boost', acOnly: true },
  { id: 'Maximum', label: 'MAXIMUM', desc: '6100 RPM full turbo', acOnly: true },
  { id: 'Manual', label: 'MANUAL', desc: 'Custom Left/Right RPM', acOnly: true },
];

export default function App() {
  const {
    isConnected,
    metrics,
    history,
    setProfile,
    setChargeLimit,
    setCustomFans,
    setPressureEnabled,
    setPressureTurboClamp,
    clearHistory,
  } = useDaemon();
  const activeProfile = metrics?.profile || 'Unknown';
  const isPluggedIn = metrics?.onACPower ?? false;
  const isManualActive = isConnected && activeProfile === 'Manual';

  const [leftTarget, setLeftTarget] = useState(3200);
  const [rightTarget, setRightTarget] = useState(3200);
  const [linkFans, setLinkFans] = useState(true);
  const isDraggingRef = useRef(false);
  const debounceTimerRef = useRef(null);

  useEffect(() => {
    if (!metrics || isDraggingRef.current) return;
    if (typeof metrics.customLeftRpm === 'number') setLeftTarget(metrics.customLeftRpm);
    if (typeof metrics.customRightRpm === 'number') setRightTarget(metrics.customRightRpm);
  }, [metrics?.customLeftRpm, metrics?.customRightRpm]);

  const dispatchFanTargets = (nextLeft, nextRight, immediate = false) => {
    clearTimeout(debounceTimerRef.current);
    if (immediate) {
      setCustomFans(nextLeft, nextRight);
      return;
    }
    debounceTimerRef.current = setTimeout(() => {
      setCustomFans(nextLeft, nextRight);
    }, 120);
  };

  const handleLeftChange = (val) => {
    if (!isManualActive) return;
    const rpm = Number(val);
    const nextRight = linkFans ? rpm : rightTarget;
    setLeftTarget(rpm);
    if (linkFans) setRightTarget(rpm);
    dispatchFanTargets(rpm, nextRight, false);
  };

  const handleRightChange = (val) => {
    if (!isManualActive) return;
    const rpm = Number(val);
    const nextLeft = linkFans ? rpm : leftTarget;
    setRightTarget(rpm);
    if (linkFans) setLeftTarget(rpm);
    dispatchFanTargets(nextLeft, rpm, false);
  };

  const handleSliderRelease = () => {
    isDraggingRef.current = false;
    if (!isManualActive) return;
    dispatchFanTargets(leftTarget, rightTarget, true);
  };

  const applyPresetRpm = (rpm) => {
    if (!isManualActive) return;
    setLeftTarget(rpm);
    setRightTarget(rpm);
    dispatchFanTargets(rpm, rpm, true);
  };

  const handleProfileClick = (profileId, isDisabled) => {
    if (isDisabled || activeProfile === profileId) return;
    if (profileId === 'Manual') {
      setProfile('Manual');
      dispatchFanTargets(leftTarget, rightTarget, true);
    } else {
      setProfile(profileId);
    }
  };

  const handleToggleChargeLimit = (enabled) => {
    setChargeLimit(enabled);
  };

  const cpuTemp = metrics?.cpuTemp ?? 0;
  const gpuTemp = metrics?.gpuTemp ?? 0;
  const leftRpm = metrics?.fanLeftRpm ?? 0;
  const rightRpm = metrics?.fanRightRpm ?? 0;

  return (
    <div style={styles.page}>
      <div style={styles.shell}>
        {/* Top Armoury Header */}
        <header style={styles.header}>
          <div>
            <div style={styles.brandRow}>
              <span style={styles.brandAccent} />
              <h1 style={styles.title}>MACMS // ARMOURY CONTROL</h1>
              <span style={styles.versionTag}>v0.8.1-BETA</span>
            </div>
            <p style={styles.subtitle}>
              {metrics?.deviceDisplay || 'MacBook (Detecting Model...)'} • AppleSMC Hardware Telemetry &amp; Thermal Deck
            </p>
          </div>

          <div style={styles.statusGroup}>
            <div style={styles.statusPill}>
              <span style={styles.dot(isConnected ? '#00ff88' : '#ff2a5f')} />
              <span>IPC: {isConnected ? 'ONLINE' : 'OFFLINE'}</span>
            </div>
            <div style={styles.statusPill}>
              <span style={styles.dot(isPluggedIn ? '#00e5ff' : '#ffaa00')} />
              <span>{isPluggedIn ? 'AC ADAPTER' : 'BATTERY'}</span>
            </div>
          </div>
        </header>

        {/* Live Telemetry Grid */}
        <section style={styles.panel}>
          <div style={styles.panelHeader}>
            <span style={styles.panelTitle}>SYSTEM TELEMETRY</span>
            <span style={styles.panelMeta}>1000 MS POLLING</span>
          </div>

          <div style={styles.telemetryGrid}>
            <TelemetryCard
              label="CPU PACKAGE (TCXC)"
              value={metrics ? `${cpuTemp.toFixed(1)}\u00B0C` : '--'}
              percent={Math.min(100, Math.max(0, ((cpuTemp - 30) / 70) * 100))}
              color={getTempColor(cpuTemp)}
            />
            <TelemetryCard
              label="RADEON GPU DIE (TG0D)"
              value={metrics ? `${gpuTemp.toFixed(1)}\u00B0C` : '--'}
              percent={Math.min(100, Math.max(0, ((gpuTemp - 30) / 70) * 100))}
              color={getTempColor(gpuTemp)}
            />
            <TelemetryCard
              label="LEFT FAN (F0 • CPU)"
              value={metrics ? `${leftRpm} RPM` : '--'}
              percent={rpmToPercent(leftRpm)}
              color="#00e5ff"
            />
            <TelemetryCard
              label="RIGHT FAN (F1 • GPU)"
              value={metrics ? `${rightRpm} RPM` : '--'}
              percent={rpmToPercent(rightRpm)}
              color="#00e5ff"
            />
          </div>
        </section>

        <BatteryGuardCard
          ipcOnline={isConnected}
          onACPower={metrics?.onACPower}
          isCharging={metrics?.isCharging}
          batteryPresent={metrics?.batteryPresent}
          batteryPercent={metrics?.batteryPercent}
          batteryTemp={metrics?.batteryTemp}
          chargeLimitEnabled={metrics?.chargeLimitEnabled ?? true}
          chargingInhibited={metrics?.chargingInhibited ?? false}
          socLatched={metrics?.socLatched ?? false}
          thermalLatched={metrics?.thermalLatched ?? false}
          chargeControlKey={metrics?.chargeControlKey ?? 'CH0B'}
          onToggleChargeLimit={handleToggleChargeLimit}
        />

        <PressureCard
          ipcOnline={isConnected}
          onACPower={metrics?.onACPower ?? false}
          pressureEnabled={metrics?.pressureEnabled ?? true}
          pressureActive={metrics?.pressureActive ?? false}
          pressureRedFlag={metrics?.pressureRedFlag ?? false}
          pressureSpikeLatched={metrics?.pressureSpikeLatched ?? false}
          pressureClampReason={metrics?.pressureClampReason ?? 'NONE'}
          pressureRawWatts={metrics?.pressureRawWatts ?? 0}
          pressureEmaWatts={metrics?.pressureEmaWatts ?? 0}
          pressureHighThresholdW={metrics?.pressureHighThresholdW ?? 13.0}
          pressureLowThresholdW={metrics?.pressureLowThresholdW ?? 9.5}
          pressureThrottledCount={metrics?.pressureThrottledCount ?? 0}
          pressureProtectedCount={metrics?.pressureProtectedCount ?? 0}
          pressureForegroundApp={metrics?.pressureForegroundApp ?? 'none'}
          pressureTurboOptIn={metrics?.pressureTurboOptIn ?? false}
          pressureTurboClamped={metrics?.pressureTurboClamped ?? false}
          onTogglePressure={setPressureEnabled}
          onToggleTurboClamp={setPressureTurboClamp}
        />

        {/* Live 60-Second Thermal History Graph */}
        <ThermalChart history={history} onClear={clearHistory} />

        {/* Operating Profile Selector */}
        <section style={styles.panel}>
          <div style={styles.panelHeader}>
            <span style={styles.panelTitle}>OPERATING PROFILE</span>
            <span style={{ ...styles.panelMeta, color: '#00e5ff' }}>ACTIVE: {activeProfile.toUpperCase()}</span>
          </div>

          <div style={styles.profileGrid}>
            {PROFILES.map((p) => {
              const isActive = activeProfile === p.id;
              const isDisabled = !isConnected || (p.acOnly && !isPluggedIn);
              return (
                <button
                  key={p.id}
                  onClick={() => handleProfileClick(p.id, isDisabled)}
                  disabled={isDisabled}
                  title={p.acOnly && !isPluggedIn ? 'Connect AC Adapter to unlock this profile' : p.desc}
                  style={styles.profileCard(isActive, p.id === 'Maximum', isDisabled)}
                >
                  <div style={styles.profileName}>{p.label}</div>
                  <div style={styles.profileDesc}>{p.desc}</div>
                </button>
              );
            })}
          </div>
        </section>

        {/* Manual Dual-Fan Slider Deck (Locked unless MANUAL profile is active) */}
        <section
          style={{
            ...styles.panel,
            opacity: isManualActive ? 1 : 0.38,
            transition: 'opacity 0.2s ease',
          }}
        >
          <div style={styles.panelHeader}>
            <div>
              <span style={styles.panelTitle}>MANUAL FAN CURVE OVERRIDE</span>
              <span style={styles.sliderHint}>
                {isManualActive
                  ? ` (${MIN_RPM} – ${MAX_RPM} RPM)`
                  : ' • LOCKED (SELECT MANUAL PROFILE TO UNLOCK)'}
              </span>
            </div>

            <div style={styles.toolbarRow}>
              <button
                onClick={() => setLinkFans((prev) => !prev)}
                disabled={!isManualActive}
                style={styles.syncButton(linkFans, !isManualActive)}
              >
                {linkFans ? 'LINKED: L + R' : 'INDEPENDENT: L / R'}
              </button>
            </div>
          </div>

          <div style={styles.sliderStack}>
            <FanSliderRow
              title="LEFT EXHAUST FAN (F0 — CPU SIDE)"
              targetRpm={leftTarget}
              liveRpm={leftRpm}
              disabled={!isManualActive}
              onPointerDown={() => { if (isManualActive) isDraggingRef.current = true; }}
              onPointerUp={handleSliderRelease}
              onChange={handleLeftChange}
            />
            <FanSliderRow
              title="RIGHT EXHAUST FAN (F1 — GPU SIDE)"
              targetRpm={rightTarget}
              liveRpm={rightRpm}
              disabled={!isManualActive}
              onPointerDown={() => { if (isManualActive) isDraggingRef.current = true; }}
              onPointerUp={handleSliderRelease}
              onChange={handleRightChange}
            />
          </div>

          <div style={styles.presetRow}>
            <span style={styles.presetLabel}>QUICK TARGETS:</span>
            {[
              { label: 'MIN (2160)', rpm: 2160 },
              { label: 'CRUISE (3400)', rpm: 3400 },
              { label: 'GAMING (4800)', rpm: 4800 },
              { label: 'TURBO (6100)', rpm: 6100 },
            ].map((preset) => (
              <button
                key={preset.rpm}
                disabled={!isManualActive}
                onClick={() => applyPresetRpm(preset.rpm)}
                style={styles.presetBtn(!isManualActive)}
              >
                {preset.label}
              </button>
            ))}
          </div>
        </section>

        {metrics?.sessionActive && (
          <div style={styles.watchdogBanner}>
            <strong>THERMAL WATCHDOG ACTIVE:</strong> High-load profile running for {metrics.sessionDurationMin} min (auto-reverts to Normal at 180 min).
          </div>
        )}
      </div>
    </div>
  );
}

function TelemetryCard({ label, value, percent, color }) {
  return (
    <div style={styles.metricCard}>
      <div style={styles.metricLabel}>{label}</div>
      <div style={{ ...styles.metricValue, color }}>{value}</div>
      <div style={styles.barTrack}>
        <div style={{ ...styles.barFill, width: `${percent}%`, backgroundColor: color }} />
      </div>
    </div>
  );
}

function FanSliderRow({ title, targetRpm, liveRpm, disabled, onPointerDown, onPointerUp, onChange }) {
  const pct = rpmToPercent(targetRpm);
  return (
    <div style={styles.sliderBox}>
      <div style={styles.sliderTop}>
        <span style={styles.sliderTitle}>{title}</span>
        <span style={styles.sliderReadout}>
          TARGET: <strong style={{ color: disabled ? '#7d8899' : '#00e5ff' }}>{targetRpm} RPM</strong> ({Math.round(pct)}%) • LIVE: {liveRpm} RPM
        </span>
      </div>
      <input
        type="range"
        min={MIN_RPM}
        max={MAX_RPM}
        step={50}
        value={targetRpm}
        disabled={disabled}
        onMouseDown={onPointerDown}
        onTouchStart={onPointerDown}
        onMouseUp={onPointerUp}
        onTouchEnd={onPointerUp}
        onChange={(e) => onChange(e.target.value)}
        style={{
          width: '100%',
          accentColor: disabled ? '#647084' : '#ff2a5f',
          cursor: disabled ? 'not-allowed' : 'pointer',
        }}
      />
    </div>
  );
}

function rpmToPercent(rpm) {
  if (!rpm || rpm <= MIN_RPM) return 0;
  return Math.min(100, ((rpm - MIN_RPM) / (MAX_RPM - MIN_RPM)) * 100);
}

function getTempColor(temp) {
  if (temp >= 82) return '#ff2a5f';
  if (temp >= 68) return '#ffaa00';
  return '#00ff88';
}

const styles = {
  page: {
    minHeight: '100vh',
    backgroundColor: '#090b10',
    color: '#e6edf3',
    fontFamily: "'Segoe UI', Roboto, Helvetica, Arial, sans-serif",
    padding: '1.75rem',
  },
  shell: {
    maxWidth: '820px',
    margin: '0 auto',
    display: 'flex',
    flexDirection: 'column',
    gap: '1.25rem',
  },
  header: {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    flexWrap: 'wrap',
    gap: '1rem',
    backgroundColor: '#121620',
    border: '1px solid #232a3b',
    borderLeft: '4px solid #ff2a5f',
    borderRadius: '6px',
    padding: '1.1rem 1.4rem',
  },
  brandRow: { display: 'flex', alignItems: 'center', gap: '10px' },
  brandAccent: { width: '10px', height: '10px', backgroundColor: '#ff2a5f', transform: 'rotate(45deg)' },
  title: { margin: 0, fontSize: '1.2rem', letterSpacing: '1.5px', fontWeight: 700, color: '#ffffff' },
  versionTag: {
    fontSize: '0.7rem',
    padding: '2px 8px',
    borderRadius: '4px',
    backgroundColor: 'rgba(0, 229, 255, 0.12)',
    color: '#00e5ff',
    border: '1px solid rgba(0, 229, 255, 0.3)',
    fontWeight: 600,
  },
  subtitle: { margin: '0.35rem 0 0 0', fontSize: '0.8rem', color: '#8b949e' },
  statusGroup: { display: 'flex', gap: '0.65rem' },
  statusPill: {
    display: 'flex',
    alignItems: 'center',
    gap: '7px',
    backgroundColor: '#0b0e14',
    border: '1px solid #262e40',
    padding: '6px 12px',
    borderRadius: '4px',
    fontSize: '0.75rem',
    fontWeight: 700,
    letterSpacing: '0.6px',
  },
  dot: (color) => ({
    width: '8px',
    height: '8px',
    borderRadius: '50%',
    backgroundColor: color,
    boxShadow: `0 0 8px ${color}`,
  }),
  panel: {
    backgroundColor: '#121620',
    border: '1px solid #232a3b',
    borderRadius: '6px',
    padding: '1.25rem 1.4rem',
  },
  panelHeader: {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    marginBottom: '1rem',
  },
  panelTitle: { fontSize: '0.8rem', fontWeight: 700, letterSpacing: '1.2px', color: '#9aa5b4' },
  panelMeta: { fontSize: '0.72rem', fontWeight: 700, letterSpacing: '0.8px', color: '#647084' },
  telemetryGrid: {
    display: 'grid',
    gridTemplateColumns: 'repeat(auto-fit, minmax(170px, 1fr))',
    gap: '0.9rem',
  },
  metricCard: {
    backgroundColor: '#0c0f17',
    border: '1px solid #1e2536',
    borderRadius: '5px',
    padding: '0.95rem',
  },
  metricLabel: { fontSize: '0.7rem', fontWeight: 700, letterSpacing: '0.7px', color: '#7d8899' },
  metricValue: {
    fontSize: '1.55rem',
    fontWeight: 700,
    margin: '0.35rem 0 0.65rem 0',
    fontVariantNumeric: 'tabular-nums',
  },
  barTrack: {
    height: '4px',
    backgroundColor: '#1c2230',
    borderRadius: '2px',
    overflow: 'hidden',
  },
  barFill: { height: '100%', transition: 'width 0.35s ease, background-color 0.35s ease' },
  profileGrid: {
    display: 'grid',
    gridTemplateColumns: 'repeat(auto-fit, minmax(135px, 1fr))',
    gap: '0.75rem',
  },
  profileCard: (isActive, isDanger, isDisabled) => ({
    textAlign: 'left',
    padding: '0.85rem',
    borderRadius: '5px',
    backgroundColor: isActive ? (isDanger ? 'rgba(255, 42, 95, 0.16)' : 'rgba(0, 229, 255, 0.14)') : '#0c0f17',
    border: isActive
      ? `1px solid ${isDanger ? '#ff2a5f' : '#00e5ff'}`
      : '1px solid #202738',
    color: '#fff',
    cursor: isDisabled ? 'not-allowed' : isActive ? 'default' : 'pointer',
    opacity: isDisabled ? 0.3 : 1,
    transition: 'all 0.15s ease',
  }),
  profileName: { fontSize: '0.8rem', fontWeight: 700, letterSpacing: '0.8px' },
  profileDesc: { fontSize: '0.7rem', color: '#8b949e', marginTop: '4px' },
  sliderHint: { fontSize: '0.72rem', color: '#647084' },
  toolbarRow: { display: 'flex', gap: '8px' },
  syncButton: (linked, disabled) => ({
    padding: '5px 11px',
    fontSize: '0.72rem',
    fontWeight: 700,
    letterSpacing: '0.6px',
    borderRadius: '4px',
    border: `1px solid ${linked && !disabled ? '#00e5ff' : '#30394f'}`,
    backgroundColor: linked && !disabled ? 'rgba(0, 229, 255, 0.14)' : '#0c0f17',
    color: linked && !disabled ? '#00e5ff' : '#9aa5b4',
    cursor: disabled ? 'not-allowed' : 'pointer',
  }),
  sliderStack: { display: 'flex', flexDirection: 'column', gap: '0.9rem' },
  sliderBox: {
    backgroundColor: '#0c0f17',
    border: '1px solid #1e2536',
    borderRadius: '5px',
    padding: '0.85rem 1rem',
  },
  sliderTop: {
    display: 'flex',
    justifyContent: 'space-between',
    flexWrap: 'wrap',
    gap: '0.5rem',
    marginBottom: '0.55rem',
  },
  sliderTitle: { fontSize: '0.74rem', fontWeight: 700, letterSpacing: '0.6px', color: '#cfd8e3' },
  sliderReadout: { fontSize: '0.74rem', color: '#8b949e', fontVariantNumeric: 'tabular-nums' },
  presetRow: {
    display: 'flex',
    alignItems: 'center',
    flexWrap: 'wrap',
    gap: '8px',
    marginTop: '1rem',
  },
  presetLabel: { fontSize: '0.7rem', fontWeight: 700, color: '#7d8899', letterSpacing: '0.7px' },
  presetBtn: (disabled) => ({
    padding: '5px 10px',
    fontSize: '0.7rem',
    fontWeight: 700,
    backgroundColor: '#0c0f17',
    color: '#cfd8e3',
    border: '1px solid #262f45',
    borderRadius: '4px',
    cursor: disabled ? 'not-allowed' : 'pointer',
  }),
  watchdogBanner: {
    backgroundColor: 'rgba(255, 170, 0, 0.12)',
    border: '1px solid rgba(255, 170, 0, 0.45)',
    borderLeft: '4px solid #ffaa00',
    color: '#ffd27d',
    padding: '0.85rem 1.1rem',
    borderRadius: '5px',
    fontSize: '0.8rem',
  },
};
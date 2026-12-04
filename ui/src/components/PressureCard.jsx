// folder location: ui/src/components/PressureCard.jsx
import React from 'react';

const MAX_WATTS_SCALE = 25.0;

export default function PressureCard({
  ipcOnline = false,
  onACPower = false,
  pressureEnabled = true,
  pressureActive = false,
  pressureRedFlag = false,
  pressureSpikeLatched = false,
  pressureClampReason = 'NONE',
  pressureRawWatts = 0,
  pressureEmaWatts = 0,
  pressureHighThresholdW = 16.0,
  pressureLowThresholdW = 12.0,
  pressureThrottledCount = 0,
  pressureProtectedCount = 0,
  pressureForegroundApp = 'none',
  pressureTurboOptIn = false,
  pressureTurboClamped = false,
  onTogglePressure,
  onToggleTurboClamp,
}) {
  // Resolve live status badge color and label
  let badgeText = 'OFFLINE';
  let badgeColor = '#647084';
  let badgeBg = 'rgba(100, 112, 132, 0.14)';

  if (ipcOnline) {
    if (!pressureEnabled) {
      badgeText = 'DISABLED BY USER';
      badgeColor = '#647084';
      badgeBg = 'rgba(100, 112, 132, 0.14)';
    } else if (onACPower) {
      badgeText = pressureRedFlag
        ? 'STANDBY (AC) • RED FLAG ARMED'
        : 'STANDBY (AC POWER)';
      badgeColor = pressureRedFlag ? '#ffaa00' : '#94a3b8';
      badgeBg = pressureRedFlag
        ? 'rgba(255, 170, 0, 0.14)'
        : 'rgba(148, 163, 184, 0.14)';
    } else if (pressureRedFlag && pressureSpikeLatched) {
      badgeText = `RED FLAG SAG GUARD • ${pressureClampReason}`;
      badgeColor = '#ff2a5f';
      badgeBg = 'rgba(255, 42, 95, 0.16)';
    } else if (pressureSpikeLatched) {
      badgeText = `SPIKE LATCHED • ${pressureClampReason}`;
      badgeColor = '#ffaa00';
      badgeBg = 'rgba(255, 170, 0, 0.16)';
    } else if (pressureActive) {
      badgeText = `ECO BASELINE • ${pressureClampReason}`;
      badgeColor = '#00ff88';
      badgeBg = 'rgba(0, 255, 136, 0.14)';
    } else {
      badgeText = 'BATTERY IDLE';
      badgeColor = '#00e5ff';
      badgeBg = 'rgba(0, 229, 255, 0.14)';
    }
  }

  const emaPct = Math.min(100, Math.max(0, (pressureEmaWatts / MAX_WATTS_SCALE) * 100));
  const lowMarkerPct = Math.min(100, Math.max(0, (pressureLowThresholdW / MAX_WATTS_SCALE) * 100));
  const highMarkerPct = Math.min(100, Math.max(0, (pressureHighThresholdW / MAX_WATTS_SCALE) * 100));

  const barColor =
    pressureEmaWatts >= pressureHighThresholdW
      ? '#ff2a5f'
      : pressureEmaWatts >= pressureLowThresholdW
        ? '#ffaa00'
        : '#00ff88';

  return (
    <section style={styles.card}>
      {/* Card Header */}
      <div style={styles.headerRow}>
        <div style={styles.titleGroup}>
          <div style={styles.titleLine}>
            <span style={styles.sectionTitle}>PRESSURE // BATTERY ENDURANCE ENGINE</span>
            <span style={styles.betaPill}>BETA</span>
            {pressureRedFlag && (
              <span style={styles.redFlagPill}>RED FLAG MODE (SoH ≤ 78%)</span>
            )}
          </div>
          <span style={styles.subCaption}>
            EMA LOW-PASS FILTER (τ=3s) • SCHMITT HYSTERESIS ({pressureLowThresholdW.toFixed(1)}W–{pressureHighThresholdW.toFixed(1)}W) • FOREGROUND SHIELD
          </span>
        </div>

        <span
          style={{
            ...styles.statusBadge,
            color: badgeColor,
            backgroundColor: badgeBg,
            borderColor: `${badgeColor}44`,
          }}
        >
          ● {badgeText}
        </span>
      </div>

      {/* Experimental / Under Construction Disclaimer Banner */}
      <div style={styles.betaWarningBanner} role="note">
        <span style={styles.betaWarningIcon}>⚠</span>
        <span>
          <strong>BETA / UNDER CONSTRUCTION:</strong> ACPI battery discharge sampling,
          Schmitt wattage thresholds, and Boot Camp discrete GPU idle draw are still being
          calibrated. Wattage readings and battery time estimates may be inaccurate.
        </span>
      </div>

      {/* Main 3-Column Grid */}
      <div style={styles.bodyGrid}>
        {/* Column 1: EMA Filtered Discharge Draw & Schmitt Deadband */}
        <div style={styles.metricBox}>
          <div style={styles.metricTop}>
            <span style={styles.metricLabel}>EMA DISCHARGE DRAW</span>
            <span style={{ ...styles.metricValue, color: onACPower ? '#647084' : barColor }}>
              {onACPower ? '0.0 W' : `${pressureEmaWatts.toFixed(1)} W`}
            </span>
          </div>

          <div style={styles.barTrack}>
            <div
              style={{
                ...styles.barFill,
                width: `${onACPower ? 0 : emaPct}%`,
                backgroundColor: barColor,
              }}
            />
            <div
              style={{ ...styles.thresholdMarker, left: `${lowMarkerPct}%` }}
              title={`Release Floor: ${pressureLowThresholdW.toFixed(1)} W`}
            />
            <div
              style={{
                ...styles.thresholdMarker,
                left: `${highMarkerPct}%`,
                backgroundColor: '#ff2a5f',
              }}
              title={`Spike Ceiling: ${pressureHighThresholdW.toFixed(1)} W`}
            />
          </div>

          <div style={styles.markerLegend}>
            <span>RAW: {onACPower ? '0.0' : pressureRawWatts.toFixed(1)} W</span>
            <span>
              {pressureLowThresholdW.toFixed(1)}W / {pressureHighThresholdW.toFixed(1)}W
            </span>
          </div>
        </div>

        {/* Column 2: Foreground Focus Shield & Background LowQoS */}
        <div style={styles.metricBox}>
          <span style={styles.metricLabel}>FOREGROUND SHIELD &amp; BG QOS</span>
          <div style={styles.focusAppValue} title={pressureForegroundApp}>
            {pressureForegroundApp && pressureForegroundApp !== 'none'
              ? pressureForegroundApp
              : 'Idle / Desktop'}
          </div>
          <div style={styles.pidStatsRow}>
            <span style={styles.pidBadgeCyan}>
              THROTTLED: <strong>{pressureThrottledCount}</strong> PIDs
            </span>
            <span style={styles.pidBadgeMuted}>
              SHIELDED: {pressureProtectedCount}
            </span>
          </div>
        </div>

        {/* Column 3: Interactive Master & Stage B Controls */}
        <div style={styles.controlsCol}>
          {/* Toggle 1: Master Pressure Engine */}
          <div style={styles.toggleRow}>
            <div style={styles.toggleTextCol}>
              <span style={styles.toggleTitle}>PRESSURE ENDURANCE</span>
              <span style={styles.toggleDesc}>
                Demotes unfocused apps to LowQoS on battery
              </span>
            </div>

            <button
              type="button"
              role="switch"
              aria-checked={pressureEnabled}
              disabled={!ipcOnline}
              onClick={() => onTogglePressure && onTogglePressure(!pressureEnabled)}
              style={{
                ...styles.switchBtn,
                backgroundColor: pressureEnabled ? 'rgba(0, 229, 255, 0.25)' : '#1a2232',
                borderColor: pressureEnabled ? '#00e5ff' : '#2d3748',
                opacity: ipcOnline ? 1 : 0.45,
                cursor: ipcOnline ? 'pointer' : 'not-allowed',
              }}
            >
              <span
                style={{
                  ...styles.switchThumb,
                  transform: pressureEnabled ? 'translateX(22px)' : 'translateX(2px)',
                  backgroundColor: pressureEnabled ? '#00e5ff' : '#647084',
                }}
              />
            </button>
          </div>

          {/* Toggle 2: Stage B DC Turbo Boost Clamp */}
          <div style={styles.toggleRow}>
            <div style={styles.toggleTextCol}>
              <span style={styles.toggleTitle}>
                DC TURBO CLAMP {pressureTurboClamped ? '(ACTIVE)' : '(OPT-IN)'}
              </span>
              <span style={styles.toggleDesc}>
                Caps Turbo Boost &amp; Speed Shift on battery spikes
              </span>
            </div>

            <button
              type="button"
              role="switch"
              aria-checked={pressureTurboOptIn}
              disabled={!ipcOnline || !pressureEnabled}
              onClick={() => onToggleTurboClamp && onToggleTurboClamp(!pressureTurboOptIn)}
              style={{
                ...styles.switchBtn,
                backgroundColor:
                  pressureTurboOptIn && pressureEnabled
                    ? 'rgba(255, 170, 0, 0.25)'
                    : '#1a2232',
                borderColor:
                  pressureTurboOptIn && pressureEnabled ? '#ffaa00' : '#2d3748',
                opacity: ipcOnline && pressureEnabled ? 1 : 0.4,
                cursor: ipcOnline && pressureEnabled ? 'pointer' : 'not-allowed',
              }}
            >
              <span
                style={{
                  ...styles.switchThumb,
                  transform: pressureTurboOptIn ? 'translateX(22px)' : 'translateX(2px)',
                  backgroundColor:
                    pressureTurboOptIn && pressureEnabled ? '#ffaa00' : '#647084',
                }}
              />
            </button>
          </div>
        </div>
      </div>
    </section>
  );
}

const styles = {
  card: {
    backgroundColor: '#121620',
    border: '1px solid #232a3b',
    borderRadius: '6px',
    padding: '1.25rem 1.4rem',
  },
  headerRow: {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    flexWrap: 'wrap',
    gap: '10px',
    marginBottom: '12px',
  },
  titleGroup: {
    display: 'flex',
    flexDirection: 'column',
    gap: '4px',
  },
  titleLine: {
    display: 'flex',
    alignItems: 'center',
    gap: '8px',
    flexWrap: 'wrap',
  },
  sectionTitle: {
    fontSize: '0.8rem',
    fontWeight: 700,
    letterSpacing: '1.2px',
    color: '#9aa5b4',
  },
  betaPill: {
    fontSize: '10px',
    fontWeight: 800,
    fontFamily: 'Consolas, monospace',
    letterSpacing: '0.08em',
    padding: '2px 7px',
    borderRadius: '4px',
    backgroundColor: 'rgba(255, 170, 0, 0.16)',
    border: '1px solid rgba(255, 170, 0, 0.5)',
    color: '#ffaa00',
  },
  redFlagPill: {
    fontSize: '10px',
    fontWeight: 700,
    fontFamily: 'Consolas, monospace',
    padding: '2px 7px',
    borderRadius: '4px',
    backgroundColor: 'rgba(255, 42, 95, 0.16)',
    border: '1px solid rgba(255, 42, 95, 0.45)',
    color: '#ff2a5f',
  },
  subCaption: {
    fontSize: '10px',
    fontFamily: 'Consolas, monospace',
    color: '#647084',
    letterSpacing: '0.04em',
  },
  statusBadge: {
    fontSize: '11px',
    fontFamily: 'Consolas, monospace',
    fontWeight: 700,
    padding: '5px 10px',
    borderRadius: '4px',
    border: '1px solid',
    letterSpacing: '0.04em',
  },
  betaWarningBanner: {
    display: 'flex',
    alignItems: 'flex-start',
    gap: '8px',
    backgroundColor: 'rgba(255, 170, 0, 0.08)',
    border: '1px solid rgba(255, 170, 0, 0.32)',
    borderLeft: '3px solid #ffaa00',
    borderRadius: '4px',
    padding: '8px 11px',
    marginBottom: '14px',
    fontSize: '11px',
    lineHeight: 1.4,
    color: '#e2c07d',
  },
  betaWarningIcon: {
    color: '#ffaa00',
    fontWeight: 700,
    fontSize: '12px',
    lineHeight: 1.3,
  },
  bodyGrid: {
    display: 'grid',
    gridTemplateColumns: 'repeat(auto-fit, minmax(220px, 1fr))',
    gap: '12px',
    alignItems: 'stretch',
  },
  metricBox: {
    backgroundColor: '#0c0f17',
    border: '1px solid #1e2536',
    borderRadius: '5px',
    padding: '12px 14px',
    display: 'flex',
    flexDirection: 'column',
    justifyContent: 'space-between',
  },
  metricTop: {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'baseline',
    marginBottom: '8px',
  },
  metricLabel: {
    fontSize: '10px',
    fontWeight: 700,
    letterSpacing: '0.08em',
    color: '#7d8899',
  },
  metricValue: {
    fontSize: '19px',
    fontWeight: 700,
    fontFamily: 'Consolas, monospace',
    fontVariantNumeric: 'tabular-nums',
  },
  barTrack: {
    position: 'relative',
    height: '7px',
    backgroundColor: '#1a2232',
    borderRadius: '4px',
    overflow: 'hidden',
  },
  barFill: {
    height: '100%',
    borderRadius: '4px',
    transition: 'width 0.35s ease, background-color 0.35s ease',
  },
  thresholdMarker: {
    position: 'absolute',
    top: 0,
    bottom: 0,
    width: '2px',
    backgroundColor: '#ffaa00',
    opacity: 0.9,
  },
  markerLegend: {
    display: 'flex',
    justifyContent: 'space-between',
    fontSize: '10px',
    fontFamily: 'Consolas, monospace',
    color: '#647084',
    marginTop: '6px',
  },
  focusAppValue: {
    fontSize: '15px',
    fontWeight: 700,
    fontFamily: 'Consolas, monospace',
    color: '#e6edf3',
    margin: '6px 0',
    whiteSpace: 'nowrap',
    overflow: 'hidden',
    textOverflow: 'ellipsis',
  },
  pidStatsRow: {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    gap: '8px',
    fontSize: '10px',
    fontFamily: 'Consolas, monospace',
  },
  pidBadgeCyan: {
    color: '#00e5ff',
  },
  pidBadgeMuted: {
    color: '#647084',
  },
  controlsCol: {
    display: 'flex',
    flexDirection: 'column',
    gap: '8px',
    justifyContent: 'space-between',
  },
  toggleRow: {
    backgroundColor: '#0c0f17',
    border: '1px solid #1e2536',
    borderRadius: '5px',
    padding: '9px 12px',
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    gap: '10px',
  },
  toggleTextCol: {
    display: 'flex',
    flexDirection: 'column',
    gap: '2px',
  },
  toggleTitle: {
    fontSize: '10px',
    fontWeight: 700,
    letterSpacing: '0.07em',
    color: '#e2e8f0',
  },
  toggleDesc: {
    fontSize: '10px',
    color: '#7d8899',
    lineHeight: 1.3,
  },
  switchBtn: {
    position: 'relative',
    width: '46px',
    height: '24px',
    minWidth: '46px',
    borderRadius: '999px',
    border: '1px solid',
    padding: 0,
    transition: 'all 0.2s ease',
  },
  switchThumb: {
    position: 'absolute',
    top: '2px',
    left: 0,
    width: '18px',
    height: '18px',
    borderRadius: '50%',
    transition: 'transform 0.2s ease, background-color 0.2s ease',
  },
};
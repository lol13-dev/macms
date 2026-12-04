// folder location: ui/src/components/BatteryGuardCard.jsx
import React from 'react';

export default function BatteryGuardCard({
  ipcOnline = false,
  onACPower = false,
  isCharging = false,
  batteryPresent = true,
  batteryPercent = -1,
  batteryTemp = 0,
  chargeLimitEnabled = true,
  chargingInhibited = false,
  socLatched = false,
  thermalLatched = false,
  chargeControlKey = 'CH0B',
  onToggleChargeLimit,
}) {
  const validSoc = batteryPresent && batteryPercent >= 0 && batteryPercent <= 100;
  const displaySoc = validSoc ? batteryPercent : 0;

  // Determine live MOSFET / charger IC state badge
  let badgeText = 'OFFLINE';
  let badgeColor = '#647084';
  let badgeBg = 'rgba(100, 112, 132, 0.14)';

  if (ipcOnline) {
    if (!onACPower) {
      badgeText = 'BATTERY DISCHARGE';
      badgeColor = '#f59e0b';
      badgeBg = 'rgba(245, 158, 11, 0.14)';
    } else if (thermalLatched) {
      badgeText = 'THERMAL PAUSE (≥40°C)';
      badgeColor = '#ff5c84';
      badgeBg = 'rgba(255, 92, 132, 0.16)';
    } else if (chargingInhibited || socLatched) {
      badgeText = `AC PASSTHROUGH • ${chargeControlKey} 0x02`;
      badgeColor = '#00e5ff';
      badgeBg = 'rgba(0, 229, 255, 0.14)';
    } else if (isCharging) {
      badgeText = `CHARGING • ${chargeControlKey} 0x00`;
      badgeColor = '#00e676';
      badgeBg = 'rgba(0, 230, 118, 0.14)';
    } else {
      badgeText = `AC IDLE • ${chargeControlKey} 0x00`;
      badgeColor = '#94a3b8';
      badgeBg = 'rgba(148, 163, 184, 0.14)';
    }
  }

  const tempWarning = batteryTemp >= 38.0;

  return (
    <section style={styles.card}>
      {/* Card Header */}
      <div style={styles.headerRow}>
        <div style={styles.titleGroup}>
          <span style={styles.sectionTitle}>BATTERY &amp; MOSFET GUARD</span>
          <span style={styles.subCaption}>
            75%–80% HYSTERESIS DEADBAND • 40°C THERMAL CUTOFF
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

      {/* Main Grid: SoC Progress + Pack Temp + 80% Limiter Toggle */}
      <div style={styles.bodyGrid}>
        {/* Left: State of Charge Bar with 75% / 80% Markers */}
        <div style={styles.metricBox}>
          <div style={styles.metricTop}>
            <span style={styles.metricLabel}>BATTERY STATE OF CHARGE</span>
            <span style={styles.metricValueCyan}>
              {validSoc ? `${displaySoc}%` : 'N/A'}
            </span>
          </div>

          <div style={styles.barTrack}>
            <div
              style={{
                ...styles.barFill,
                width: `${displaySoc}%`,
                backgroundColor: chargingInhibited ? '#00e5ff' : '#00e676',
              }}
            />
            {/* 75% Resume Marker */}
            <div style={{ ...styles.thresholdMarker, left: '75%' }} title="75% Resume Threshold" />
            {/* 80% Cutoff Marker */}
            <div style={{ ...styles.thresholdMarker, left: '80%', backgroundColor: '#ff5c84' }} title="80% Cutoff Ceiling" />
          </div>

          <div style={styles.markerLegend}>
            <span>0%</span>
            <span style={{ color: '#94a3b8' }}>75% RESUME / 80% CAP</span>
            <span>100%</span>
          </div>
        </div>

        {/* Center: Pack Thermistor (TB0T) */}
        <div style={styles.metricBox}>
          <span style={styles.metricLabel}>PACK TEMP (TB0T)</span>
          <div
            style={{
              ...styles.metricValueTemp,
              color: tempWarning ? '#ff5c84' : '#00e676',
            }}
          >
            {batteryTemp > 0 ? `${batteryTemp.toFixed(1)}°C` : '--.-°C'}
          </div>
          <span style={styles.helperText}>
            {thermalLatched
              ? 'Charging paused until ≤ 37.0°C'
              : 'Auto-pauses charging at ≥ 40.0°C'}
          </span>
        </div>

        {/* Right: 80% Charge Limiter Interactive Toggle */}
        <div style={styles.toggleBox}>
          <div style={styles.toggleTextCol}>
            <span style={styles.toggleTitle}>80% CHARGE LIMITER</span>
            <span style={styles.toggleDesc}>
              {chargeLimitEnabled
                ? 'Active: disconnects cell charging at 80% on AC to protect Li-Po & MOSFETs'
                : 'Disabled: allows full 100% charge for travel'}
            </span>
          </div>

          <button
            type="button"
            role="switch"
            aria-checked={chargeLimitEnabled}
            disabled={!ipcOnline}
            onClick={() => onToggleChargeLimit && onToggleChargeLimit(!chargeLimitEnabled)}
            style={{
              ...styles.switchBtn,
              backgroundColor: chargeLimitEnabled ? 'rgba(0, 229, 255, 0.25)' : '#1a2232',
              borderColor: chargeLimitEnabled ? '#00e5ff' : '#2d3748',
              opacity: ipcOnline ? 1 : 0.45,
              cursor: ipcOnline ? 'pointer' : 'not-allowed',
            }}
          >
            <span
              style={{
                ...styles.switchThumb,
                transform: chargeLimitEnabled ? 'translateX(22px)' : 'translateX(2px)',
                backgroundColor: chargeLimitEnabled ? '#00e5ff' : '#647084',
              }}
            />
          </button>
        </div>
      </div>
    </section>
  );
}

const styles = {
  card: {
    backgroundColor: '#121722',
    border: '1px solid #1f2838',
    borderRadius: '10px',
    padding: '18px 20px',
    marginTop: '16px',
  },
  headerRow: {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    flexWrap: 'wrap',
    gap: '10px',
    marginBottom: '14px',
  },
  titleGroup: {
    display: 'flex',
    flexDirection: 'column',
    gap: '3px',
  },
  sectionTitle: {
    fontSize: '12px',
    fontWeight: 700,
    letterSpacing: '0.1em',
    color: '#cbd5e1',
  },
  subCaption: {
    fontSize: '10px',
    fontFamily: 'Consolas, monospace',
    color: '#647084',
    letterSpacing: '0.05em',
  },
  statusBadge: {
    fontSize: '11px',
    fontFamily: 'Consolas, monospace',
    fontWeight: 700,
    padding: '5px 10px',
    borderRadius: '6px',
    border: '1px solid',
    letterSpacing: '0.04em',
  },
  bodyGrid: {
    display: 'grid',
    gridTemplateColumns: 'repeat(auto-fit, minmax(220px, 1fr))',
    gap: '14px',
    alignItems: 'stretch',
  },
  metricBox: {
    backgroundColor: '#0d1119',
    border: '1px solid #1b2333',
    borderRadius: '8px',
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
    color: '#7c8ba1',
  },
  metricValueCyan: {
    fontSize: '20px',
    fontWeight: 800,
    fontFamily: 'Consolas, monospace',
    color: '#00e5ff',
  },
  metricValueTemp: {
    fontSize: '22px',
    fontWeight: 800,
    fontFamily: 'Consolas, monospace',
    margin: '4px 0',
  },
  barTrack: {
    position: 'relative',
    height: '8px',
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
    backgroundColor: '#f59e0b',
    opacity: 0.9,
  },
  markerLegend: {
    display: 'flex',
    justifyContent: 'space-between',
    fontSize: '9px',
    fontFamily: 'Consolas, monospace',
    color: '#647084',
    marginTop: '6px',
  },
  helperText: {
    fontSize: '11px',
    color: '#647084',
  },
  toggleBox: {
    backgroundColor: '#0d1119',
    border: '1px solid #1b2333',
    borderRadius: '8px',
    padding: '12px 14px',
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    gap: '12px',
  },
  toggleTextCol: {
    display: 'flex',
    flexDirection: 'column',
    gap: '4px',
  },
  toggleTitle: {
    fontSize: '11px',
    fontWeight: 700,
    letterSpacing: '0.08em',
    color: '#e2e8f0',
  },
  toggleDesc: {
    fontSize: '11px',
    color: '#7c8ba1',
    lineHeight: 1.35,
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
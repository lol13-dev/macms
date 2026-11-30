// ui/src/components/ThermalChart.jsx
import React, { useState } from 'react';

const MAX_SAMPLES = 60;
const MIN_TEMP = 30;
const MAX_TEMP = 105;
const GRID_TEMPS = [30, 50, 70, 90, 105];

const VB_W = 760;
const VB_H = 210;
const PAD = { top: 14, right: 16, bottom: 24, left: 42 };
const PLOT_W = VB_W - PAD.left - PAD.right;
const PLOT_H = VB_H - PAD.top - PAD.bottom;

export default function ThermalChart({ history, onClear }) {
  const [hoverIdx, setHoverIdx] = useState(null);

  const count = history.length;
  const startSlot = MAX_SAMPLES - count;

  const slotToX = (slot) => PAD.left + (slot / (MAX_SAMPLES - 1)) * PLOT_W;
  const tempToY = (temp) => {
    const clamped = Math.min(MAX_TEMP, Math.max(MIN_TEMP, temp));
    const ratio = (clamped - MIN_TEMP) / (MAX_TEMP - MIN_TEMP);
    return PAD.top + PLOT_H - ratio * PLOT_H;
  };

  const points = history.map((sample, i) => {
    const slot = startSlot + i;
    return {
      ...sample,
      x: slotToX(slot),
      cpuY: tempToY(sample.cpuTemp),
      gpuY: tempToY(sample.gpuTemp),
      secondsAgo: count - 1 - i,
    };
  });

  const cpuPolyline = points.map((p) => `${p.x.toFixed(1)},${p.cpuY.toFixed(1)}`).join(' ');
  const gpuPolyline = points.map((p) => `${p.x.toFixed(1)},${p.gpuY.toFixed(1)}`).join(' ');

  const baselineY = PAD.top + PLOT_H;
  const cpuArea =
    points.length > 1
      ? `${points[0].x.toFixed(1)},${baselineY} ${cpuPolyline} ${points[points.length - 1].x.toFixed(1)},${baselineY}`
      : '';
  const gpuArea =
    points.length > 1
      ? `${points[0].x.toFixed(1)},${baselineY} ${gpuPolyline} ${points[points.length - 1].x.toFixed(1)},${baselineY}`
      : '';

  const cpuPeak = count > 0 ? Math.max(...history.map((d) => d.cpuTemp)) : 0;
  const gpuPeak = count > 0 ? Math.max(...history.map((d) => d.gpuTemp)) : 0;

  const activePoint =
    hoverIdx !== null && points[hoverIdx] ? points[hoverIdx] : points[points.length - 1] || null;

  const handleMouseMove = (e) => {
    if (points.length === 0) return;
    const rect = e.currentTarget.getBoundingClientRect();
    const relX = ((e.clientX - rect.left) / rect.width) * VB_W;
    const rawSlot = Math.round(((relX - PAD.left) / PLOT_W) * (MAX_SAMPLES - 1));
    const idx = rawSlot - startSlot;
    if (idx >= 0 && idx < points.length) {
      setHoverIdx(idx);
    } else {
      setHoverIdx(null);
    }
  };

  return (
    <section style={styles.panel}>
      <div style={styles.header}>
        <div>
          <span style={styles.title}>60-SECOND THERMAL TELEMETRY</span>
          <span style={styles.windowTag}> ({count}/{MAX_SAMPLES}S)</span>
        </div>

        <div style={styles.legendRow}>
          <span style={styles.legendItem}>
            <span style={styles.swatch('#00e5ff')} />
            CPU: <strong style={{ color: '#00e5ff' }}>
              {activePoint ? `${activePoint.cpuTemp.toFixed(1)}\u00B0C` : '--'}
            </strong>
            {count > 0 && <span style={styles.peak}> (PEAK {cpuPeak.toFixed(1)}{'\u00B0'})</span>}
          </span>

          <span style={styles.legendItem}>
            <span style={styles.swatch('#ff2a5f')} />
            GPU: <strong style={{ color: '#ff2a5f' }}>
              {activePoint ? `${activePoint.gpuTemp.toFixed(1)}\u00B0C` : '--'}
            </strong>
            {count > 0 && <span style={styles.peak}> (PEAK {gpuPeak.toFixed(1)}{'\u00B0'})</span>}
          </span>

          {activePoint && hoverIdx !== null && (
            <span style={styles.timeBadge}>-{activePoint.secondsAgo}s</span>
          )}

          <button onClick={onClear} disabled={count === 0} style={styles.clearBtn(count === 0)}>
            CLEAR
          </button>
        </div>
      </div>

      <div style={styles.chartFrame}>
        <svg
          viewBox={`0 0 ${VB_W} ${VB_H}`}
          style={{ width: '100%', height: 'auto', display: 'block' }}
          onMouseMove={handleMouseMove}
          onMouseLeave={() => setHoverIdx(null)}
        >
          <defs>
            <linearGradient id="macms-cpu-grad" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#00e5ff" stopOpacity="0.24" />
              <stop offset="100%" stopColor="#00e5ff" stopOpacity="0.0" />
            </linearGradient>
            <linearGradient id="macms-gpu-grad" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#ff2a5f" stopOpacity="0.22" />
              <stop offset="100%" stopColor="#ff2a5f" stopOpacity="0.0" />
            </linearGradient>
          </defs>

          {/* Horizontal temperature gridlines */}
          {GRID_TEMPS.map((t) => {
            const y = tempToY(t);
            const isFailsafe = t === 90;
            return (
              <g key={t}>
                <line
                  x1={PAD.left}
                  y1={y}
                  x2={VB_W - PAD.right}
                  y2={y}
                  stroke={isFailsafe ? 'rgba(255, 42, 95, 0.45)' : '#1c2333'}
                  strokeDasharray={isFailsafe ? '4 4' : '2 3'}
                  strokeWidth="1"
                />
                <text
                  x={PAD.left - 8}
                  y={y + 3.5}
                  textAnchor="end"
                  fill={isFailsafe ? '#ff5c84' : '#647084'}
                  fontSize="10"
                  fontFamily="Consolas, monospace"
                >
                  {`${t}\u00B0`}
                </text>
              </g>
            );
          })}

          {/* Vertical time markers */}
          {[
            { slot: 0, label: '-60s' },
            { slot: 15, label: '-45s' },
            { slot: 30, label: '-30s' },
            { slot: 45, label: '-15s' },
            { slot: 59, label: 'NOW' },
          ].map((tick) => {
            const x = slotToX(tick.slot);
            return (
              <g key={tick.slot}>
                <line
                  x1={x}
                  y1={PAD.top}
                  x2={x}
                  y2={baselineY}
                  stroke="#161c29"
                  strokeWidth="1"
                />
                <text
                  x={x}
                  y={VB_H - 6}
                  textAnchor={tick.slot === 0 ? 'start' : tick.slot === 59 ? 'end' : 'middle'}
                  fill="#647084"
                  fontSize="10"
                  fontFamily="Consolas, monospace"
                >
                  {tick.label}
                </text>
              </g>
            );
          })}

          {/* Area fills */}
          {gpuArea && <polygon points={gpuArea} fill="url(#macms-gpu-grad)" />}
          {cpuArea && <polygon points={cpuArea} fill="url(#macms-cpu-grad)" />}

          {/* Trend lines */}
          {gpuPolyline && (
            <polyline
              fill="none"
              stroke="#ff2a5f"
              strokeWidth="2"
              strokeLinejoin="round"
              strokeLinecap="round"
              points={gpuPolyline}
            />
          )}
          {cpuPolyline && (
            <polyline
              fill="none"
              stroke="#00e5ff"
              strokeWidth="2.2"
              strokeLinejoin="round"
              strokeLinecap="round"
              points={cpuPolyline}
            />
          )}

          {/* Hover crosshair or live endpoint dots */}
          {activePoint && (
            <g>
              {hoverIdx !== null && (
                <line
                  x1={activePoint.x}
                  y1={PAD.top}
                  x2={activePoint.x}
                  y2={baselineY}
                  stroke="#475569"
                  strokeDasharray="3 3"
                  strokeWidth="1"
                />
              )}
              <circle
                cx={activePoint.x}
                cy={activePoint.gpuY}
                r="4"
                fill="#ff2a5f"
                stroke="#090b10"
                strokeWidth="1.5"
              />
              <circle
                cx={activePoint.x}
                cy={activePoint.cpuY}
                r="4"
                fill="#00e5ff"
                stroke="#090b10"
                strokeWidth="1.5"
              />
            </g>
          )}

          {count === 0 && (
            <text
              x={PAD.left + PLOT_W / 2}
              y={PAD.top + PLOT_H / 2}
              textAnchor="middle"
              fill="#647084"
              fontSize="11"
              letterSpacing="1.2"
            >
              WAITING FOR TELEMETRY STREAM...
            </text>
          )}
        </svg>
      </div>
    </section>
  );
}

const styles = {
  panel: {
    backgroundColor: '#121620',
    border: '1px solid #232a3b',
    borderRadius: '6px',
    padding: '1.25rem 1.4rem',
  },
  header: {
    display: 'flex',
    justifyContent: 'space-between',
    alignItems: 'center',
    flexWrap: 'wrap',
    gap: '0.75rem',
    marginBottom: '0.85rem',
  },
  title: { fontSize: '0.8rem', fontWeight: 700, letterSpacing: '1.2px', color: '#9aa5b4' },
  windowTag: { fontSize: '0.72rem', color: '#647084', fontWeight: 700 },
  legendRow: {
    display: 'flex',
    alignItems: 'center',
    flexWrap: 'wrap',
    gap: '0.9rem',
    fontSize: '0.74rem',
    color: '#cfd8e3',
    fontVariantNumeric: 'tabular-nums',
  },
  legendItem: { display: 'flex', alignItems: 'center', gap: '6px' },
  swatch: (color) => ({
    width: '9px',
    height: '9px',
    borderRadius: '2px',
    backgroundColor: color,
    boxShadow: `0 0 6px ${color}`,
  }),
  peak: { color: '#647084', fontSize: '0.68rem' },
  timeBadge: {
    padding: '2px 6px',
    borderRadius: '3px',
    backgroundColor: '#1e2536',
    color: '#e6edf3',
    fontSize: '0.68rem',
    fontWeight: 700,
  },
  clearBtn: (disabled) => ({
    padding: '3px 9px',
    fontSize: '0.68rem',
    fontWeight: 700,
    letterSpacing: '0.6px',
    backgroundColor: '#0c0f17',
    color: '#9aa5b4',
    border: '1px solid #262f45',
    borderRadius: '4px',
    cursor: disabled ? 'not-allowed' : 'pointer',
    opacity: disabled ? 0.35 : 1,
  }),
  chartFrame: {
    backgroundColor: '#0b0e15',
    border: '1px solid #1e2536',
    borderRadius: '5px',
    padding: '0.5rem 0.4rem 0.25rem 0.2rem',
  },
};
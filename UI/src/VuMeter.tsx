// Patchy — VU meter bar graph (v0.1.8)
//
// The VU Meter Pax's display, also shown when one is pinned on a wrap box
// (user, 2026-12-09: a small, light meter, green → red, a thin peak line that
// falls back after a second). One bar (LEFT / RIGHT) or two thin ones (STEREO).
//
// Live, without React renders: it listens to the port activity for its node's
// read-only levels and writes the DOM directly (as the hub's readout and the
// Value Monitor do — the perf work of v0.0.994).
//
// Scale: dB, −60 … +3 dBFS. The gradient is fixed along the bar (green, yellow
// from about −12 dB, red from −3 dB) and the unlit part is masked, so the
// colour says where the level is, like a classic meter.

import { useEffect, useRef } from 'react';
import { Bridge } from './Bridge';

const DB_MIN = -60, DB_MAX = 3;
const pos = (v: number) => {
  if (! (v > 0)) return 0;
  const db = 20 * Math.log10 (v);
  return Math.max (0, Math.min (1, (db - DB_MIN) / (DB_MAX - DB_MIN)));
};
const at = (db: number) => `${((db - DB_MIN) / (DB_MAX - DB_MIN) * 100).toFixed (1)}%`;
const GRADIENT = `linear-gradient(to right, #22c55e 0%, #22c55e ${at (-18)}, #eab308 ${at (-9)}, #f97316 ${at (-4)}, #ef4444 ${at (-1)}, #ef4444 100%)`;

const HOLD_MS = 1000;   // the peak line stays a second…
const FALL    = 0.5;    // …then falls back, in scale widths per second

export function VuMeter ({ nodeId, l, r, bars }: { nodeId: string; l: number; r: number; bars: 1 | 2 }) {
  const masks = [useRef<HTMLDivElement> (null), useRef<HTMLDivElement> (null)];
  const peaks = [useRef<HTMLDivElement> (null), useRef<HTMLDivElement> (null)];
  const state = useRef ([{ p: 0, at: 0 }, { p: 0, at: 0 }]);
  const last  = useRef (performance.now ());

  useEffect (() => Bridge.onPortActivity ((entries: any[]) => {
    const e = entries.find (x => x.id === nodeId);
    if (! e?.paxReadOnly) return;
    const now = performance.now (), dt = Math.min (0.2, (now - last.current) / 1000);
    last.current = now;
    [l, r].slice (0, bars).forEach ((idx, k) => {
      const v  = e.paxReadOnly.find ((q: any) => q.index === idx)?.value ?? 0;
      const x  = pos (v), st = state.current[k];
      if (x >= st.p) { st.p = x; st.at = now; }
      else if (now - st.at > HOLD_MS) st.p = Math.max (x, st.p - FALL * dt);
      const m = masks[k].current, pk = peaks[k].current;
      if (m)  m.style.transform = `scaleX(${(1 - x).toFixed (4)})`;
      if (pk) { pk.style.left = `${(st.p * 100).toFixed (2)}%`; pk.style.opacity = st.p > 0.01 ? '1' : '0'; }
    });
  }), [nodeId, l, r, bars]);

  const h = bars === 2 ? 5 : 10;
  return (
    <div style={{ width: '100%', display: 'flex', flexDirection: 'column', gap: 2 }}>
      {Array.from ({ length: bars }, (_, k) => (
        <div key={k} style={{ position: 'relative', height: h, borderRadius: 2, overflow: 'hidden',
                              background: GRADIENT, border: '1px solid var(--border)' }}>
          {/* the unlit part, masked from the right (GPU-composited transform, no layout) */}
          <div ref={masks[k]} style={{ position: 'absolute', inset: 0, background: '#0a0f18',
                                       transformOrigin: 'right center', transform: 'scaleX(1)' }} />
          {/* the peak-hold line */}
          <div ref={peaks[k]} style={{ position: 'absolute', top: 0, bottom: 0, left: '0%', width: 2, marginLeft: -1,
                                       background: '#ffffffcc', opacity: 0 }} />
        </div>
      ))}
    </div>
  );
}

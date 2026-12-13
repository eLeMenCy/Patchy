// Patchy — BandGraph: the Audio to DMX node's graphic, kept for Audio to Value
// (v0.1.13, user: "remove the Pax but keep the range graphic").
//
// A frequency-axis graphic, 20 Hz – 20 kHz (log), back to front:
//   1. Wave — the node's live Level (its read-only parameter: after
//      Sensitivity and Damping, i.e. what it really outputs), scrolling.
//   2. Band tint + boundary lines — Band mode only.
//   3. Filter bump — a stylised raised-cosine on the band (not the real
//      filter response), its height following Sensitivity; flat when Whole.
//   4. Sensitivity line + dB label (DOM overlay, on top), 20 / 20k marks and
//      the band's Hz values at its lines.
// Redrawn from Bridge.onPortActivity directly (30 Hz canvas draws, no React
// render); the static layers are redrawn with it — 260 × 44 px, cheap.
import { useEffect, useRef, type CSSProperties } from 'react';
import { Bridge } from './Bridge';
import { freqLabel, resolveCssColor } from './NodeUtils';

const W = 260, H = 44;
const FREQ_MIN = 20, FREQ_MAX = 20000;
const SENS_MIN = -20, SENS_MAX = 60;

const toX = (hz: number) => {
  const c = Math.max (FREQ_MIN, Math.min (FREQ_MAX, hz));
  return (Math.log (c / FREQ_MIN) / Math.log (FREQ_MAX / FREQ_MIN)) * W;
};

export function BandGraph ({ nodeId, levelIdx, band, bandLow, bandHigh, sensitivityDb, color }: {
  nodeId:        string;
  levelIdx:      number;    // the read-only Level parameter (0–1)
  band:          boolean;   // Band (true) or Whole signal
  bandLow:       number;
  bandHigh:      number;
  sensitivityDb: number;
  color:         string;
}) {
  const canvasRef = useRef<HTMLCanvasElement> (null);
  const history   = useRef<number[]> (new Array (W).fill (0));
  const hex       = resolveCssColor (color, '#4ade80');
  const bx1 = toX (bandLow), bx2 = toX (bandHigh);

  // everything the draw needs, readable from the activity callback
  const live = useRef ({ band, bx1, bx2, sensitivityDb, hex });
  live.current = { band, bx1, bx2, sensitivityDb, hex };

  const draw = () => {
    const c = canvasRef.current; if (! c) return;
    const ctx = c.getContext ('2d'); if (! ctx) return;
    const { band: b, bx1: x1, bx2: x2, sensitivityDb: s, hex: col } = live.current;
    ctx.fillStyle = '#0a0f18';
    ctx.fillRect (0, 0, W, H);

    // 1. wave
    const base = H - 3, span = H - 8;
    ctx.beginPath ();
    history.current.forEach ((v, i) => { const y = base - v * span; i === 0 ? ctx.moveTo (i, y) : ctx.lineTo (i, y); });
    ctx.lineTo (W, base); ctx.lineTo (0, base); ctx.closePath ();
    ctx.fillStyle = `${col}55`; ctx.fill ();
    ctx.beginPath ();
    history.current.forEach ((v, i) => { const y = base - v * span; i === 0 ? ctx.moveTo (i, y) : ctx.lineTo (i, y); });
    ctx.strokeStyle = col; ctx.lineWidth = 1; ctx.stroke ();

    // 2. band
    if (b) {
      ctx.fillStyle = `${col}33`;
      ctx.fillRect (x1, 0, Math.max (1, x2 - x1), H);
      ctx.strokeStyle = col; ctx.lineWidth = 1;
      ctx.beginPath (); ctx.moveTo (x1, 0); ctx.lineTo (x1, H); ctx.stroke ();
      ctx.beginPath (); ctx.moveTo (x2, 0); ctx.lineTo (x2, H); ctx.stroke ();
    }

    // 3. filter bump
    const mid  = H / 2;
    const norm = Math.max (0, Math.min (1, (s - SENS_MIN) / (SENS_MAX - SENS_MIN)));
    const peak = 4 + norm * 14;
    const cx = (x1 + x2) / 2, half = Math.max (8, (x2 - x1) * 0.9);
    ctx.beginPath ();
    for (let x = 0; x <= W; x += 2) {
      const t = Math.max (-1, Math.min (1, (x - cx) / half));
      const y = mid - (b ? Math.cos (t * Math.PI * 0.5) ** 2 * peak : 0);
      x === 0 ? ctx.moveTo (x, y) : ctx.lineTo (x, y);
    }
    ctx.strokeStyle = col; ctx.lineWidth = 1.5; ctx.stroke ();
  };

  // static layers follow the settings
  useEffect (draw, [band, bx1, bx2, sensitivityDb, hex]);   // eslint-disable-line react-hooks/exhaustive-deps

  // live wave: the node's Level, 30 Hz
  useEffect (() => Bridge.onPortActivity ((entries: any[]) => {
    const e = entries.find ((q: any) => q.id === nodeId);
    if (! e || ! e.paxReadOnly) return;
    const v = e.paxReadOnly.find ((q: any) => q.index === levelIdx)?.value;
    if (v === undefined) return;
    history.current.push (Math.max (0, Math.min (1, v)));
    if (history.current.length > W) history.current.shift ();
    draw ();
  }), [nodeId, levelIdx]);   // eslint-disable-line react-hooks/exhaustive-deps

  const sensPct = ((SENS_MAX - sensitivityDb) / (SENS_MAX - SENS_MIN)) * 100;
  const lab: CSSProperties = { position: 'absolute', bottom: 1, fontSize: 'var(--fs-label)' };

  return (
    <div style={{ position: 'relative', width: '100%', minWidth: 200, height: H, borderRadius: 2, overflow: 'hidden' }}>
      <canvas ref={canvasRef} width={W} height={H} style={{ display: 'block', width: '100%', height: '100%' }} />
      <div style={{ position: 'absolute', left: 0, right: 0, top: `${sensPct}%`, height: 1, background: color, opacity: 0.9 }} />
      <span style={{ position: 'absolute', top: `${sensPct}%`, right: 3, transform: 'translateY(-50%)',
                     fontSize: 'var(--fs-label)', color, background: '#0a0f18', padding: '0 2px' }}>
        {sensitivityDb >= 0 ? '+' : ''}{sensitivityDb.toFixed (1)}dB
      </span>
      <span style={{ ...lab, left: 3,  color: 'var(--text-muted)' }}>20</span>
      <span style={{ ...lab, right: 3, color: 'var(--text-muted)' }}>20k</span>
      {band && (<>
        <span style={{ ...lab, left: `${(bx1 / W) * 100}%`, transform: 'translateX(calc(-100% - 3px))', color: hex }}>{freqLabel (bandLow)}</span>
        <span style={{ ...lab, left: `${(bx2 / W) * 100}%`, transform: 'translateX(3px)', color: hex }}>{freqLabel (bandHigh)}</span>
      </>)}
    </div>
  );
}

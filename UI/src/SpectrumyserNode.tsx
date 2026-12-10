// Patchy — Spectrumyser node UI

import { useEffect, useRef, useState, useCallback, useContext } from 'react';
import { NodeProps } from '@xyflow/react';
import { Bridge, SpectrumSnapshot } from './Bridge';
import { NodeHandle, useNodeCollapsed, useNodeDisabled, NodeHeaderButton, NodeCollapseArrow, nodeContainerStyle, settingsPanelStyle, sectionDividerStyle, resolveCssColor, EditableTitle, commitModelName, readoutBoxStyle , SettingsPanelHeader, useFillWidth } from './NodeUtils';
import ValueBox from './ValueBox';   // v0.0.943
import { HintContext } from './HintPanel';
import { Settings, X, Power } from 'lucide-react';

// Persist settings panel open state across graph updates (survives undo/redo)
const _settingsOpen = new Map<string, boolean>();

const ACCENT = 'var(--audio)';
const UI_BINS = 64;
const CANVAS_W = 250;
const CANVAS_H = 60;
const BAND_COLORS = ['#a78bfa', '#60a5fa', '#34d399', '#fb923c', '#f87171'];

const DEFAULT_LOW  = [20,   200,  2000,  8000, 16000];
const DEFAULT_HIGH = [200, 2000,  8000, 16000, 20000];

// Logarithmic frequency scale helpers (20Hz - 20000Hz)
const FREQ_MIN = 20, FREQ_MAX = 20000;
const toSlider  = (hz: number) =>
  Math.round((Math.log(hz / FREQ_MIN) / Math.log(FREQ_MAX / FREQ_MIN)) * 1000);
const fromSlider = (v: number) =>
  Math.round(FREQ_MIN * Math.pow(FREQ_MAX / FREQ_MIN, v / 1000));

function freqLabel(hz: number) {
  return hz >= 1000 ? `${(hz/1000).toFixed(1)}k` : `${Math.round(hz)}`;
}

// ── Spectrum canvas ───────────────────────────────────────────────────────────
function SpectrumDisplay({ mags, bands }: { mags: number[]; bands: { lo: number; hi: number }[] }) {
  const ref  = useRef<HTMLCanvasElement>(null);
  const wrap = useRef<HTMLDivElement>(null);
  const W    = useFillWidth (wrap, CANVAS_W);   // v0.1.7 — fills the node's width
  const COLORS = BAND_COLORS.map(col => col + '44');

  useEffect(() => {
    const c = ref.current; if (!c) return;
    const ctx = c.getContext('2d'); if (!ctx) return;
    ctx.clearRect(0, 0, W, CANVAS_H);
    ctx.fillStyle = '#0a0f18';
    ctx.fillRect(0, 0, W, CANVAS_H);
    const minL = Math.log10(20), maxL = Math.log10(20000);
    const xOf = (hz: number) => ((Math.log10(Math.max(20,hz)) - minL) / (maxL - minL)) * W;
    bands.forEach((b, i) => {
      ctx.fillStyle = COLORS[i % COLORS.length];
      ctx.fillRect(xOf(b.lo), 0, xOf(b.hi) - xOf(b.lo), CANVAS_H);
    });
    const bw = W / UI_BINS;
    for (let i = 0; i < UI_BINS; i++) {
      const v = (mags[i] ?? 0) / 1000, bh = v * CANVAS_H;
      ctx.fillStyle = `rgb(${Math.round(52+v*200)},${Math.round(211-v*100)},80)`;
      ctx.fillRect(i*bw, CANVAS_H-bh, bw-1, bh);
    }
    ctx.strokeStyle = '#ffffff18'; ctx.lineWidth = 1;
    [100,1000,10000].forEach(f => {
      const x = xOf(f);
      ctx.beginPath(); ctx.moveTo(x,0); ctx.lineTo(x,CANVAS_H); ctx.stroke();
      ctx.fillStyle = '#ffffff44'; ctx.font = '8px monospace';
      ctx.fillText(freqLabel(f), x+2, CANVAS_H-2);
    });
  }, [mags, bands, W]);

  // the canvas is placed absolutely so its own width never holds the node wide
  // (the wrapper follows the node; the canvas follows the wrapper)
  return <div ref={wrap} style={{ position: 'relative', width: '100%', minWidth: CANVAS_W, height: CANVAS_H }}>
    <canvas ref={ref} width={W} height={CANVAS_H} style={{ position: 'absolute', left: 0, top: 0, display: 'block', borderRadius: 2 }} />
  </div>;
}

// ── Main node ─────────────────────────────────────────────────────────────────
export default function SpectrumyserNode({ id, data, selected }: NodeProps) {
  const { setHint } = useContext(HintContext);
  const { collapsed, toggleCollapsed } = useNodeCollapsed(id, (data as any)._forceCollapsed);
  const { disabled, toggleDisabled } = useNodeDisabled(id, (data as any).disabled);
  const [showSettings, setShowSettings] = useState(() => _settingsOpen.get(id) ?? false);
  // FIXED (2026-08-12): resolved once per render, used only where a
  // hex-alpha suffix gets concatenated onto ACCENT (the header background/
  // border below) — same bug class as NodeSelect.tsx and EnvelopeNode.tsx's
  // identical header-tint bug.
  const accentHex = resolveCssColor(ACCENT);
  const [mags,      setMags]      = useState<number[]>(new Array(UI_BINS).fill(0));
  const [bands,     setBands]     = useState(() =>
    DEFAULT_LOW.slice(0,3).map((lo,i) => ({ lo, hi: DEFAULT_HIGH[i] })));
  const [bandCount, setBandCount] = useState(3);
  const [bandLow,   setBandLow]   = useState([...DEFAULT_LOW]);
  const [bandHigh,  setBandHigh]  = useState([...DEFAULT_HIGH]);

  const portBodyRef  = useRef<HTMLDivElement>(null);
  const cmdDown      = useRef(false);
  const [linked, setLinked] = useState(false);

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const down = e.metaKey || e.ctrlKey;
      cmdDown.current = down;
      setLinked(down);
    };
    window.addEventListener('keydown', onKey);
    window.addEventListener('keyup',   onKey);
    return () => { window.removeEventListener('keydown', onKey); window.removeEventListener('keyup', onKey); };
  }, []);
  const ports    = (data as any)?.ports ?? [];
  const inPorts  = ports.filter((p: any) => p.type === 'audio' && p.direction === 'input');
  const outPorts = ports.filter((p: any) => p.type === 'audio' && p.direction === 'output');

  // Restore state from settingsJson on undo/redo
  useEffect(() => {
    const sj = (data as any)?.settingsJson;
    if (!sj) return;
    try {
      const vals = JSON.parse(sj) as number[];
      if (vals.length < 1) return;
      const n = Math.round(vals[0]);
      setBandCount(n);
      const lo: number[] = [], hi: number[] = [];
      for (let b = 0; b < n; b++) { lo[b] = vals[1+b*2] ?? DEFAULT_LOW[b]; hi[b] = vals[2+b*2] ?? DEFAULT_HIGH[b]; }
      setBandLow(p => { const a=[...p]; lo.forEach((v,i) => a[i]=v); return a; });
      setBandHigh(p => { const a=[...p]; hi.forEach((v,i) => a[i]=v); return a; });
      setBands(Array.from({length:n}, (_,b) => ({ lo: lo[b], hi: hi[b] })));
      Bridge.setPaxParameter(id, 0, n);
      lo.forEach((v,b) => { Bridge.setPaxParameter(id, 1+b*2, v); Bridge.setPaxParameter(id, 2+b*2, hi[b]); });
    } catch {}
  }, [(data as any)?.settingsJson]);

  useEffect(() => Bridge.onSpectrumSnapshots((snaps: SpectrumSnapshot[]) => {
    const s = snaps.find(s => s.id === id); if (!s) return;
    setMags(s.mags);
    setBands(s.bands);
    setBandCount(s.bands.length);
    setBandLow(s.bands.map(b => b.lo));
    setBandHigh(s.bands.map(b => b.hi));
  }), [id]);

  const handleParam = useCallback((idx: number, val: number) => {
    if (idx === 0) {
      const n = Math.round(val);
      Bridge.setPaxParameter(id, idx, val);
      setBandCount(n);
      setBands(Array.from({length:n}, (_,b) => ({
        lo: bandLow[b] ?? DEFAULT_LOW[b],
        hi: bandHigh[b] ?? DEFAULT_HIGH[b],
      })));
      // Band count is a discrete action — commit immediately
      Bridge.setNodeSettings(id, [n, ...Array.from({length:n}, (_,b) => [bandLow[b]??DEFAULT_LOW[b], bandHigh[b]??DEFAULT_HIGH[b]]).flat()]);
      Bridge.commitNodeSettings(id);
      return;
    }

    const isLow  = (idx - 1) % 2 === 0;
    const b      = isLow ? (idx-1)/2 : (idx-2)/2;
    const linked = cmdDown.current;

    if (isLow) {
      Bridge.setPaxParameter(id, idx, val);
      setBandLow(p => { const a=[...p]; a[b]=val; return a; });
      setBands(p => p.map((bd,i) => i===b ? {...bd, lo:val} : bd));
      const newLow = [...bandLow]; newLow[b] = val;
      const newHigh = [...bandHigh];
      if (linked) {
        const prevSlider = toSlider(bandLow[b] ?? DEFAULT_LOW[b]);
        const newSlider  = toSlider(val);
        const delta      = newSlider - prevSlider;
        const newHiSlider = Math.min(1000, Math.max(0, toSlider(bandHigh[b] ?? DEFAULT_HIGH[b]) + delta));
        const newHi = fromSlider(newHiSlider);
        Bridge.setPaxParameter(id, idx+1, newHi);
        newHigh[b] = newHi;
        setBandHigh(p => { const a=[...p]; a[b]=newHi; return a; });
        setBands(p => p.map((bd,i) => i===b ? {...bd, lo:val, hi:newHi} : bd));
      }
      Bridge.setNodeSettings(id, [bandCount, ...Array.from({length:bandCount}, (_,i) => [newLow[i]??DEFAULT_LOW[i], newHigh[i]??DEFAULT_HIGH[i]]).flat()]);
    } else {
      Bridge.setPaxParameter(id, idx, val);
      setBandHigh(p => { const a=[...p]; a[b]=val; return a; });
      setBands(p => p.map((bd,i) => i===b ? {...bd, hi:val} : bd));
      const newLow = [...bandLow];
      const newHigh = [...bandHigh]; newHigh[b] = val;
      if (linked) {
        const prevSlider = toSlider(bandHigh[b] ?? DEFAULT_HIGH[b]);
        const newSlider  = toSlider(val);
        const delta      = newSlider - prevSlider;
        const newLoSlider = Math.min(1000, Math.max(0, toSlider(bandLow[b] ?? DEFAULT_LOW[b]) + delta));
        const newLo = fromSlider(newLoSlider);
        Bridge.setPaxParameter(id, idx-1, newLo);
        newLow[b] = newLo;
        setBandLow(p => { const a=[...p]; a[b]=newLo; return a; });
        setBands(p => p.map((bd,i) => i===b ? {...bd, lo:newLo, hi:val} : bd));
      }
      Bridge.setNodeSettings(id, [bandCount, ...Array.from({length:bandCount}, (_,i) => [newLow[i]??DEFAULT_LOW[i], newHigh[i]??DEFAULT_HIGH[i]]).flat()]);
    }
  }, [id, bandLow, bandHigh]);

  const handleReset = useCallback(() => {
    // Reset only frequency boundaries for current band count — not the count itself
    for (let b = 0; b < bandCount; b++) {
      Bridge.setPaxParameter(id, 1+b*2,   DEFAULT_LOW[b]);
      Bridge.setPaxParameter(id, 1+b*2+1, DEFAULT_HIGH[b]);
    }
    const newLow  = [...DEFAULT_LOW];
    const newHigh = [...DEFAULT_HIGH];
    setBandLow(newLow);
    setBandHigh(newHigh);
    setBands(Array.from({length: bandCount}, (_,b) => ({ lo: DEFAULT_LOW[b], hi: DEFAULT_HIGH[b] })));
    Bridge.setNodeSettings(id, [bandCount, ...newLow.slice(0,bandCount).flatMap((lo,b) => [lo, newHigh[b]])]);
    Bridge.commitNodeSettings(id);
  }, [id, bandCount]);

  const label = (data as any)?.label ?? 'Spectrumyser';

  return (
    <div
      onMouseEnter={() => setHint({ title:'Spectrumyser', body:'FFT spectrum analyser.\nEach output port carries audio filtered to that band.' })}
      onMouseLeave={() => setHint(null)}
      style={{
        ...nodeContainerStyle(ACCENT, !!selected, { disabled }),
        minWidth: 248,
      }}
    >
      {/* IN port — centred on canvas via portBodyRef */}
      {inPorts.map((p: any) => (
        <NodeHandle key={p.id} nodeId={id} label={p.label} direction="in"
          colour={ACCENT} anchor="display" portBodyRef={portBodyRef} />
      ))}

      {/* OUT ports — centred on the spectrum display, 14 px apart (v0.0.918,
          user's request 2026-09-29); merge to the header centre when collapsed. */}
      {outPorts.map((p: any, i: number) => (
        <NodeHandle key={p.id} nodeId={id} label={p.label} direction="out"
          colour={BAND_COLORS[i] ?? ACCENT} index={i} total={outPorts.length}
          anchor="display" portBodyRef={portBodyRef} />
      ))}

      {/* Header — stopPropagation on buttons prevents double-click fold */}
      <div style={{
        display: 'flex', alignItems: 'center',
        padding: '4px 8px', gap: 4,
        background: `${accentHex}18`,
        borderBottom: collapsed ? 'none' : `1px solid ${accentHex}44`,
        cursor: 'pointer',
      }}
        onDoubleClick={toggleCollapsed}
      >
        <NodeHeaderButton onClick={toggleCollapsed}
          onHint={{ onMouseEnter: ()=>{}, onMouseLeave: ()=>{} }}>
          <NodeCollapseArrow collapsed={collapsed} accent={ACCENT} />
        </NodeHeaderButton>

        <div style={{ flex: 1, minWidth: 0 }}>
          {/* Phase 6 in-place rename, 2026-09-25 — pencil on hover */}
          <EditableTitle display={(data as any)?.customName || label} value={(data as any)?.customName ?? ''} placeholder={label}
            onCommit={commitModelName (id)}
            textStyle={{ fontSize:'var(--fs-title)', fontWeight:700, color:ACCENT,
          letterSpacing:'0.1em', fontFamily:"'Syne', sans-serif",
          whiteSpace:'nowrap', textTransform:'uppercase', userSelect:'none' }} />
        </div>

        <div onDoubleClick={e => e.stopPropagation()}>
          <NodeHeaderButton onClick={toggleDisabled}
            active={! disabled} activeAccent={ACCENT}
            onHint={{ onMouseEnter: () => setHint({title:'Disable / Enable Node',body:'Disables or re-enables this node. A disabled node stops processing.'}), onMouseLeave: () => setHint(null) }}>
            <Power size={11} />
          </NodeHeaderButton>
        </div>

        <div onDoubleClick={e => e.stopPropagation()}>
          <NodeHeaderButton
            onClick={() => setShowSettings(v => { const next = !v; _settingsOpen.set(id, next); return next; })}
            onHint={{ onMouseEnter: () => setHint({title:'Band Settings',body:'Configure frequency bands.'}), onMouseLeave: () => setHint(null) }}>
            <span style={{
              display:'flex', alignItems:'center', justifyContent:'center',
              border: showSettings ? `1px solid ${ACCENT}` : '1px solid transparent',
              borderRadius:3, padding:'1px',
            }}>
              <Settings size={11} color={showSettings ? ACCENT : 'var(--text-muted)'} />
            </span>
          </NodeHeaderButton>
        </div>

        <div onDoubleClick={e => e.stopPropagation()}>
          <NodeHeaderButton
            onClick={() => Bridge.removeNode(id)}
            onHint={{ onMouseEnter: () => setHint({title:'Delete node',body:'Remove this node.'}), onMouseLeave: () => setHint(null) }}>
            <X size={12} color="var(--text-muted)" />
          </NodeHeaderButton>
        </div>
      </div>

      {!collapsed && (
        <div ref={portBodyRef} data-port-anchor-first="display" style={{ padding: '6px 8px 8px' }}>
          <SpectrumDisplay mags={mags} bands={bands} />
        </div>
      )}

      {/* Settings panel */}
      {showSettings && !collapsed && (
        // v0.1.7 — width 0 + min-width 100 %: the panel fills the node but never widens it
        // (user: opening ⚙ grew the node, closing it shrank it back); its sliders flex
        <div style={{ ...settingsPanelStyle, width: 0, minWidth: '100%', boxSizing: 'border-box' }}>
          {/* v0.0.945 — Reset lives in the settings panel's header (all nodes) */}
          <SettingsPanelHeader title="SPECTRUMYSER" onReset={handleReset}
            onClose={() => { _settingsOpen.set(id, false); setShowSettings(false); }} />
          {/* Band count + reset */}
          <div className="nodrag" style={{ display:'flex', alignItems:'center', gap:6, marginBottom:6 }}>
            <span style={{ color:'var(--text-muted)', minWidth:40 }}>Bands</span>
            {[1,2,3,4,5].map(n => (
              <div key={n} className="nodrag" onClick={() => handleParam(0,n)} style={{
                width:18, height:18, display:'flex', alignItems:'center', justifyContent:'center',
                cursor:'pointer', borderRadius:2,
                background: n===bandCount ? ACCENT : 'var(--surface)',
                color: n===bandCount ? '#000' : 'var(--text-muted)',
                fontWeight: n===bandCount ? 700 : 400, fontSize:'var(--fs-value)',
              }}>{n}</div>
            ))}
          </div>

          {/* Sliders — nodrag stops node from moving */}
          {Array.from({length: bandCount}, (_,b) => (
            <div key={b} className="nodrag"
              onMouseDown={e => e.stopPropagation()}
              style={{ display:'flex', alignItems:'center', gap:4, marginBottom:4 }}>
              <span style={{ color: BAND_COLORS[b], minWidth:24, fontWeight:700 }}>B{b+1}</span>
              <input type="range" min={0} max={1000} step={1}
                value={toSlider(bandLow[b] ?? DEFAULT_LOW[b])}
                className="nodrag"
                onMouseDown={e => e.stopPropagation()}
                onDoubleClick={e => { e.stopPropagation(); handleParam(1+b*2, DEFAULT_LOW[b]); }}
                onChange={e => handleParam(1+b*2, fromSlider(parseInt(e.target.value)))}
                onMouseUp={() => Bridge.commitNodeSettings(id)}
                onKeyUp={() => Bridge.commitNodeSettings(id)}
                style={{ flex:1, minWidth:0, ['--thumb-color' as any]: BAND_COLORS[b] }} />
              {/* v0.0.943 — value box (Hz, proportional; ⌘ still moves the band) */}
              <ValueBox value={bandLow[b] ?? DEFAULT_LOW[b]} min={20} max={20000} log format={freqLabel} accent={ACCENT}
                onLive={v => handleParam(1+b*2, v)} onCommit={v => { handleParam(1+b*2, v); Bridge.commitNodeSettings(id); }}
                width={34} style={readoutBoxStyle(ACCENT)} />
              <span style={{ color: linked ? '#fbbf24' : 'var(--text-muted)', fontSize: linked ? 'var(--fs-title)' : 'var(--fs-value)', transition: 'all 0.1s' }}>{linked ? '⇔' : '→'}</span>
              <input type="range" min={0} max={1000} step={1}
                value={toSlider(bandHigh[b] ?? DEFAULT_HIGH[b])}
                className="nodrag"
                onMouseDown={e => e.stopPropagation()}
                onDoubleClick={e => { e.stopPropagation(); handleParam(1+b*2+1, DEFAULT_HIGH[b]); }}
                onChange={e => handleParam(1+b*2+1, fromSlider(parseInt(e.target.value)))}
                onMouseUp={() => Bridge.commitNodeSettings(id)}
                onKeyUp={() => Bridge.commitNodeSettings(id)}
                style={{ flex:1, minWidth:0, ['--thumb-color' as any]: BAND_COLORS[b] }} />
              <ValueBox value={bandHigh[b] ?? DEFAULT_HIGH[b]} min={20} max={20000} log format={freqLabel} accent={ACCENT}
                onLive={v => handleParam(1+b*2+1, v)} onCommit={v => { handleParam(1+b*2+1, v); Bridge.commitNodeSettings(id); }}
                width={36} style={readoutBoxStyle(ACCENT)} />
            </div>
          ))}
          {linked && (
            <div style={{ padding:'2px 0 4px', fontSize:'var(--fs-label)', color:'#fbbf24', textAlign:'center' }}>
              ⌘/Ctrl held — sliders linked
            </div>
          )}
        </div>
      )}
    </div>
  );
}

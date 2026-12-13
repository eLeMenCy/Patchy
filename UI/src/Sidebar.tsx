import { DragEvent, useEffect, useState, useContext, useRef } from 'react';
import { Pin, PinOff, Pencil, Trash2 } from 'lucide-react';
import { DawContext } from './DawContext';
import { HintPanel, NODE_HINTS, HintContext } from './HintPanel';
import { Bridge, PaxInfo, WrapLibraryItem } from './Bridge';
import { detectPaxTheme, detectPaxCategoryKey, resolveCssColor } from './NodeUtils';
import { usePointerDrag, startPointerDrag } from './PointerDrag';   // v0.0.978 — Linux

const BUILTIN_GROUPS = [
  {
    label: 'MIDI', accent: 'var(--midi)', dim: 'var(--midi-dim)',
    nodes: [
      { type: 1 as const, label: 'MIDI In Device',  desc: 'Receive from MIDI device', icon: '⊲' },
      { type: 2 as const, label: 'MIDI Out Device', desc: 'Send to MIDI device',      icon: '⊳' },
      { type: 5 as const, label: 'MIDI Monitor',    desc: 'Inspect MIDI events',      icon: '⊞' },
      { type: 7 as const, label: 'MIDI Keyboard',   desc: 'Virtual keyboard / viewer', icon: '♩' },
      { type: 27 as const, label: 'MIDI CH. Matrix', desc: 'Remap/fan-out MIDI channels', icon: '▦' },
      { type: 28 as const, label: 'MIDI Morpher',    desc: 'Turn one MIDI event into another', icon: '⤳' },
      { type: 29 as const, label: 'MIDI File Player', desc: 'Play a .mid file', icon: '▷' },
    ],
  },
  {
    label: 'Audio', accent: 'var(--audio)', dim: 'var(--audio-dim)',
    nodes: [
      { type: 3 as const, label: 'Audio In Device',  desc: 'Receive from audio device', icon: '◀' },
      { type: 4 as const, label: 'Audio Out Device', desc: 'Send to audio device',       icon: '▶' },
      { type: 6 as const, label: 'Audio Monitor',    desc: 'Waveform display',           icon: '◎' },
      { type: 26 as const, label: 'Audio Player',    desc: 'Play a file or generate a signal', icon: '▷' },
    ],
  },
  {
    label: 'UDP', accent: 'var(--udp)', dim: 'var(--udp-dim)',
    nodes: [
      { type: 8  as const, label: 'UDP In Device',     desc: 'Listen on a UDP port',    icon: '⊲' },
      { type: 9  as const, label: 'UDP Out Device',    desc: 'Send to a UDP target',    icon: '⊳' },
      { type: 21 as const, label: 'UDP Monitor',       desc: 'Display raw UDP packets', icon: '⊞' },
    ],
  },
  {
    label: 'Art-Net', accent: 'var(--artnet)', dim: 'var(--artnet-dim)',
    nodes: [
      { type: 12 as const, label: 'ArtNet In Device',  desc: 'Receive ArtDmx universe', icon: '⊲' },
      { type: 13 as const, label: 'ArtNet Out Device', desc: 'Send ArtDmx universe',    icon: '⊳' },
      { type: 19 as const, label: 'ArtNet Console',    desc: 'Control 512 ArtNet channels', icon: '▤' },
      { type: 18 as const, label: 'ArtNet Monitor',    desc: 'Display ArtNet channels',     icon: '⊞' },
    ],
  },
  {
    label: 'DMX', accent: 'var(--dmx)', dim: 'var(--dmx-dim)',
    nodes: [
      { type: 14 as const, label: 'DMX In Device',  desc: 'Receive DMX via Enttec Pro', icon: '⊲' },
      { type: 15 as const, label: 'DMX Out Device', desc: 'Send DMX via Enttec Pro',    icon: '⊳' },
      { type: 17 as const, label: 'DMX Console',    desc: 'Control 512 DMX channels',   icon: '▤' },
      { type: 16 as const, label: 'DMX Monitor',    desc: 'Display 512 DMX channels',   icon: '⊞' },
    ],
  },
  {
    label: 'OSC', accent: 'var(--osc)', dim: 'var(--osc-dim)',
    nodes: [
      { type: 10 as const, label: 'OSC In Device',  desc: 'Receive OSC messages on a UDP port', icon: '⊲' },
      { type: 11 as const, label: 'OSC Out Device', desc: 'Send OSC messages to a target',       icon: '⊳' },
      { type: 20 as const, label: 'OSC Monitor',    desc: 'Display OSC messages',                icon: '⊞' },
    ],
  },
  {
    label: 'MQTT', accent: 'var(--mqtt)', dim: 'var(--mqtt-dim)',
    nodes: [
      { type: 22 as const, label: 'MQTT Subscribe', desc: 'Subscribe to a broker topic', icon: '⊲' },
      { type: 23 as const, label: 'MQTT Publish',   desc: 'Publish to a broker topic',   icon: '⊳' },
      { type: 24 as const, label: 'MQTT Monitor',   desc: 'Display MQTT messages',       icon: '⊞' },
      { type: 25 as const, label: 'MQTT Console',   desc: 'Manual topic+payload composer', icon: '⊟' },
    ],
  },
] as const;

// Maps the backend's value-type tag strings (from PaxInfo.valueInputTypes/
// valueOutputTypes — "generic"/"mqtt"/"osc"/"dmx"/"udp"/"artnet"/"midi") to
// the {type, label} shape detectPaxTheme's portGroupKey expects, so the
// sidebar can build a "ports-like" array from a PaxInfo entry's raw counts
// and call the exact same auto-detection algorithm a placed node uses —
// found this was needed after noticing the sidebar was colouring by a
// fixed per-paxType lookup, producing a real mismatch against placed
// nodes' genuinely auto-detected colour.
const VALUE_TAG_TO_PORT: Record<string, { type: string; label: string }> = {
  generic: { type: 'value', label: 'Value' },
  mqtt:    { type: 'mqtt',  label: 'MQTT' },
  osc:     { type: 'osc',   label: 'OSC' },
  dmx:     { type: 'dmx',  label: 'DMX' },
  udp:     { type: 'udp',   label: 'UDP' },
  artnet:  { type: 'dmx',  label: 'ArtDMX' },
  midi:    { type: 'midi', label: 'MIDI' },
};

// v0.0.999 — one area per protocol (user, 2026-11-28): every Pax is listed
// ONCE, in the area of its source protocol (detectPaxCategoryKey — the same
// key that colours it on the canvas): MIDI to Value / Value to MIDI under
// MIDI, Envelope under Audio, MIDI to DMX under MIDI — after the built-in
// nodes, sorted by name. Pax with only generic Values (Value Console, Value
// Monitor…) are in "Generic".
const PROTOCOL_OF_GROUP: Record<string, string> = { 'MIDI': 'midi', 'Audio': 'audio', 'UDP': 'udp', 'Art-Net': 'artnet', 'DMX': 'dmx', 'OSC': 'osc', 'MQTT': 'mqtt' };
const paxSource = (p: PaxInfo) => detectPaxCategoryKey (paxInfoToPorts (p), p.colourCategory);

function paxInfoToPorts (p: PaxInfo): { type: string; label: string; direction: string }[] {
  const ports: { type: string; label: string; direction: string }[] = [];
  if (p.audioInputs  > 0) ports.push({ type: 'audio', label: 'Audio', direction: 'input' });
  if (p.audioOutputs > 0) ports.push({ type: 'audio', label: 'Audio', direction: 'output' });
  if (p.midiInputs   > 0) ports.push({ type: 'midi',  label: 'MIDI',  direction: 'input' });
  if (p.midiOutputs  > 0) ports.push({ type: 'midi',  label: 'MIDI',  direction: 'output' });
  (p.valueInputTypes  ?? []).forEach(tag => {
    const m = VALUE_TAG_TO_PORT[tag] ?? VALUE_TAG_TO_PORT.generic;
    ports.push({ ...m, direction: 'input' });
  });
  (p.valueOutputTypes ?? []).forEach(tag => {
    const m = VALUE_TAG_TO_PORT[tag] ?? VALUE_TAG_TO_PORT.generic;
    ports.push({ ...m, direction: 'output' });
  });
  return ports;
}

// v0.0.938 — a saved wrap: drag it onto the canvas (lands folded there)
// v0.0.939 — hover: ✎ rename (inline, Enter keeps, Esc cancels), 🗑 delete
// (asks, moves the file to the Trash)
function WrapItem({ item, accent = 'var(--generic)', dim }: { item: WrapLibraryItem; accent?: string; dim?: string }) {   // v0.1.13 — accent: a built-in wrap takes its section's colour
  const { setHint } = useContext(HintContext);
  const [hover, setHover]     = useState(false);
  const [editing, setEditing] = useState(false);
  const [draft, setDraft]     = useState(item.name);
  const commit = () => {
    setEditing(false);
    const v = draft.trim();
    if (v && v !== item.name) Bridge.wrapLibraryRename(item.file, v);
  };
  const iconBtn: React.CSSProperties = { display: 'inline-flex', cursor: 'pointer', color: 'var(--text-muted)', padding: 2, borderRadius: 3 };
  return (
    <div draggable={!editing && !usePointerDrag}
      onDragStart={e => { e.dataTransfer.setData('text/plain', JSON.stringify({ wrapFile: item.file })); e.dataTransfer.effectAllowed = 'copy'; }}
      onPointerDown={e => { if (!editing) startPointerDrag(e, JSON.stringify({ wrapFile: item.file }), item.name, accent); }}
      onMouseEnter={e => {
        const el = e.currentTarget as HTMLDivElement;
        el.style.borderColor = accent;
        setHover(true);
        setHint(item.factory
          ? { title: item.name, body: `A built-in wrap — a converter that comes with Patchy: ${item.name.replace(' → ', ' to Value → Value to ')}. Drag it onto the canvas: a copy lands there, folded, with the essentials on the box (what it listens to, what it sends, the Output range). Open it for everything else; 🔖 Save to library keeps your edited version.` }
          : { title: item.name, body: `A saved wrap${item.nodes ? ` (${item.nodes} nodes)` : ''}. Drag it onto the canvas: an independent copy lands there, folded — its nodes, inner wires, settings and pins. ✎ renames it, 🗑 moves it to the Trash.` });
      }}
      onMouseLeave={e => { (e.currentTarget as HTMLDivElement).style.borderColor = 'var(--border)'; setHover(false); setHint(null); }}
      style={{
        display: 'flex', alignItems: 'center', gap: 10, padding: '7px 10px', borderRadius: 'var(--radius)',
        border: '1px solid var(--border)', background: 'var(--surface)', cursor: 'grab', userSelect: 'none',
        transition: 'border-color .15s',
      }}>
      {item.factory ? (   /* v0.1.13 — a built-in wrap: the Pax / built-ins' 28 px icon box (user) */
        <div style={{ width: 28, height: 28, borderRadius: 4, flexShrink: 0, background: dim ?? 'transparent', border: `1px solid ${accent}`,
                      display: 'flex', alignItems: 'center', justifyContent: 'center', fontSize: 14, color: accent }}>▣</div>
      ) : (
        <span style={{ color: accent, fontSize: 12, width: 14, textAlign: 'center' }}>▣</span>
      )}
      <div style={{ minWidth: 0, flex: 1 }}>
        {editing ? (
          <input autoFocus value={draft} spellCheck={false} autoComplete="off"
            onChange={e => setDraft(e.target.value)}
            onBlur={commit}
            onKeyDown={e => {
              if (e.key === 'Enter') { e.preventDefault(); (e.target as HTMLInputElement).blur(); }
              if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); setDraft(item.name); setEditing(false); }
            }}
            style={{ width: '100%', fontSize: 11, background: 'var(--surface2)', color: 'var(--text)',
                     border: '1px solid var(--border-hi)', borderRadius: 3, padding: '1px 4px', outline: 'none' }} />
        ) : (
          <div style={{ whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis',
                        ...(item.factory   // v0.1.13 — a built-in wrap's name looks like its section's Pax names (user)
                          ? { fontFamily: "'Syne', sans-serif", fontWeight: 600, fontSize: 10, color: accent, letterSpacing: '0.06em' }
                          : { fontSize: 11, color: 'var(--text)' }) }}>{item.name}</div>
        )}
        <div style={{ fontSize: 9, color: 'var(--text-muted)' }}>{item.factory ? 'Built-in wrap' : item.nodes ? `${item.nodes} nodes` : 'Wrap'}</div>
      </div>
      {hover && !editing && !item.factory && (
        <div style={{ display: 'flex', gap: 2, flexShrink: 0 }}>
          <span style={iconBtn} title="Rename"
            onClick={e => { e.stopPropagation(); setDraft(item.name); setEditing(true); }}><Pencil size={11} /></span>
          <span style={iconBtn} title="Move to Trash"
            onClick={e => { e.stopPropagation(); Bridge.wrapLibraryDelete(item.file); }}><Trash2 size={11} /></span>
        </div>
      )}
    </div>
  );
}

function DragItem({ nodeType, label, desc, accent, dim, icon, paxName = '', paxInfo }: {
  nodeType:   number;
  label:      string;
  desc:       string;
  accent:     string;
  dim:        string;
  icon:       string;
  paxName?: string;
  paxInfo?: PaxInfo;
}) {
  // FIXED (2026-08-12): resolved once per render, used only where a
  // hex-alpha suffix gets concatenated below (the hover glow) — same bug
  // class as NodeSelect.tsx. accent arrives as a raw CSS var() string
  // from every caller (the protocol group definitions above, and
  // detectPaxTheme for Pax items).
  const accentHex = resolveCssColor(accent);

  const payload = () => JSON.stringify({
    nodeType:  paxName ? 0 : nodeType,
    paxName,
    paxType:   paxName ? nodeType : 0,
  });
  const onDragStart = (e: DragEvent<HTMLDivElement>) => {
    e.dataTransfer.setData('text/plain', payload());
    e.dataTransfer.effectAllowed = 'copy';
  };

  const { setHint } = useContext(HintContext);
  const nodeHint = NODE_HINTS[paxName ?? ''] ?? NODE_HINTS[label] ?? NODE_HINTS[label.toUpperCase()] ?? null;
  const buildHint = () => {
    if (paxInfo) {
      const categoryKey = detectPaxCategoryKey(paxInfoToPorts(paxInfo), paxInfo.colourCategory);
      const CATEGORY_DISPLAY: Record<string,string> = {
        midi:'MIDI', audio:'Audio', hybrid:'Hybrid', converter:'Converter',
        osc:'OSC', dmx:'DMX', artnet:'ArtNet', mqtt:'MQTT', udp:'UDP', generic:'Generic',
      };
      const typeLabel = CATEGORY_DISPLAY[categoryKey] ?? 'Plugin';
      const ports = [];
      if (paxInfo.audioInputs)  ports.push(`${paxInfo.audioInputs} audio in`);
      if (paxInfo.audioOutputs) ports.push(`${paxInfo.audioOutputs} audio out`);
      if (paxInfo.midiInputs)   ports.push(`${paxInfo.midiInputs} MIDI in`);
      if (paxInfo.midiOutputs)  ports.push(`${paxInfo.midiOutputs} MIDI out`);
      if (paxInfo.valueInputs)  ports.push(`${paxInfo.valueInputs} value in`);
      if (paxInfo.valueOutputs) ports.push(`${paxInfo.valueOutputs} value out`);
      return {
        title: label,
        body: (nodeHint?.body ?? '') +
              `

v${paxInfo.version} · ${paxInfo.vendor}
Type: ${typeLabel} · ${ports.join(', ')}`
      };
    }
    return nodeHint;
  };

  return (
    <div
      draggable={!usePointerDrag} onDragStart={onDragStart}
      onPointerDown={e => startPointerDrag(e, payload(), label, accent)}
      style={{
        display: 'flex', alignItems: 'center', gap: 10,
        padding: '7px 10px', borderRadius: 'var(--radius)',
        border: '1px solid var(--border)', background: 'var(--surface)',
        cursor: 'grab', userSelect: 'none',
        transition: 'border-color .15s, background .15s, box-shadow .15s',
      }}
      onMouseEnter={e => {
        const el = e.currentTarget as HTMLDivElement;
        el.style.borderColor = accent; el.style.background = dim;
        el.style.boxShadow = `0 0 12px ${accentHex}44`;
        const h = buildHint(); if (h) setHint(h);
      }}
      onMouseLeave={e => {
        const el = e.currentTarget as HTMLDivElement;
        el.style.borderColor = 'var(--border)'; el.style.background = 'var(--surface)';
        el.style.boxShadow = 'none';
        setHint(null);
      }}
    >
      <div style={{
        width: 28, height: 28, borderRadius: 4, flexShrink: 0,
        background: dim, border: `1px solid ${accent}`,
        display: 'flex', alignItems: 'center', justifyContent: 'center',
        fontSize: 14, color: accent,
      }}>
        {icon}
      </div>
      <div style={{ overflow: 'hidden' }}>
        <div style={{
          fontFamily: "'Syne', sans-serif", fontWeight: 600, fontSize: 10,
          color: accent, letterSpacing: '0.06em',
          whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis',
        }}>
          {label}
        </div>
        <div style={{ fontSize: 9, color: 'var(--text-muted)', marginTop: 1 }}>{desc}</div>
      </div>
    </div>
  );
}

function Section({ label, accent, children, defaultOpen = true }: {
  label: string; accent: string; children: React.ReactNode; defaultOpen?: boolean;
}) {
  const [open, setOpen] = useState(defaultOpen);
  return (
    <div style={{ borderTop: '1px solid var(--border)' }}>
      <button onClick={() => setOpen(v => !v)} style={{
        width: '100%', display: 'flex', alignItems: 'center', justifyContent: 'space-between',
        padding: '7px 12px', background: 'none', border: 'none', cursor: 'pointer',
      }}>
        <span style={{
          fontSize: 9, fontWeight: 700, letterSpacing: '0.12em',
          textTransform: 'uppercase', color: accent,
        }}>
          {label}
        </span>
        <span style={{
          fontSize: 8, color: 'var(--text-muted)', display: 'inline-block',
          transition: 'transform 0.2s', transform: open ? 'rotate(180deg)' : 'none',
        }}>▼</span>
      </button>
      {open && (
        <div style={{ padding: '0 8px 8px', display: 'flex', flexDirection: 'column', gap: 5 }}>
          {children}
        </div>
      )}
    </div>
  );
}

// ── Sidebar modes — v0.0.921 (2026-10-02) ───────────────────────────────────
// Pinned (default, as before): always open, takes its own column.
// Auto: hidden; slides out FLOATING over the canvas (nodes never move) when
// the cursor reaches the window's left edge, slides back AUTO_HIDE_MS after
// the cursor leaves it (also after a drag from it ends). Pin button in the
// header; per-install, like the other UI preferences (localStorage).
const PIN_KEY      = 'patchy.sidebarPinned';
const AUTO_HIDE_MS = 3000;
const EDGE_PX      = 20;  // hot zone at the left edge that reveals it (was 8: too narrow, user)

function loadPinned (): boolean {
  try { return localStorage.getItem(PIN_KEY) !== 'false'; } catch { return true; }
}

export default function Sidebar() {
  const { isStandalone } = useContext(DawContext);
  const { hint, setHint } = useContext(HintContext);
  const [paxItems, setPaxItems] = useState<PaxInfo[]>([]);
  useEffect(() => { Bridge.onPaxList(list => setPaxItems(list)); }, []);
  // v0.0.938 — the wrap library
  const [wrapLib, setWrapLib] = useState<WrapLibraryItem[]>([]);
  const [factoryLib, setFactoryLib] = useState<WrapLibraryItem[]>([]);   // v0.1.5
  useEffect(() => Bridge.onWrapLibrary(lib => { setWrapLib(lib.items); setFactoryLib(lib.factory ?? []); }), []);
  const hasPax = paxItems.length > 0;

  const [pinned, setPinned] = useState<boolean>(loadPinned);
  // Auto mode: starts OUT (v0.0.922) — a hidden sidebar at launch left only
  // the empty dark canvas, which looked like Patchy was broken (user). It
  // then slides away on the usual countdown unless the cursor moves onto it.
  const [open,   setOpen]   = useState(true);   // Auto mode only
  const hideTimer = useRef<number | null>(null);
  const cancelHide   = () => { if (hideTimer.current !== null) { clearTimeout(hideTimer.current); hideTimer.current = null; } };
  const scheduleHide = () => { cancelHide(); hideTimer.current = window.setTimeout(() => { hideTimer.current = null; setOpen(false); }, AUTO_HIDE_MS); };
  const togglePinned = () => {
    const next = !pinned;
    setPinned(next);
    try { localStorage.setItem(PIN_KEY, String(next)); } catch {}
    cancelHide();
    setOpen(!next);   // just unpinned with the cursor on it: stay out until it leaves
  };
  // v0.0.928 — two ways the auto-hide sidebar used to stay out:
  //  • it only hid on mouseleave; opened by the edge zone on the cursor's way
  //    OUT of the window (or the window losing focus), no mouseleave ever came
  //    (WebKit doesn't send one once the cursor is in another app). Now the
  //    countdown also starts when the edge opens it, when the cursor leaves
  //    the page, when the window loses focus and when it gets it back while
  //    the cursor isn't on the sidebar; entering the sidebar cancels it.
  //  • a click anywhere outside it (graph, nodes, header) now hides it at once.
  const asideRef = useRef<HTMLElement | null>(null);
  const hovered  = useRef(false);
  useEffect(() => {
    if (pinned) return;
    const away = () => { if (! hovered.current) scheduleHide(); };
    const onLeavePage = () => { hovered.current = false; scheduleHide(); };
    const onPointerDown = (e: PointerEvent) => {
      if (asideRef.current && asideRef.current.contains(e.target as Node)) return;
      cancelHide(); hovered.current = false; setOpen(false);
    };
    window.addEventListener('blur', onLeavePage);
    window.addEventListener('focus', away);
    document.documentElement.addEventListener('mouseleave', onLeavePage);
    window.addEventListener('pointerdown', onPointerDown, true);
    return () => {
      window.removeEventListener('blur', onLeavePage);
      window.removeEventListener('focus', away);
      document.documentElement.removeEventListener('mouseleave', onLeavePage);
      window.removeEventListener('pointerdown', onPointerDown, true);
    };
  }, [pinned]);

  // v0.0.928 (user) — the hint panel lives at the bottom of this sidebar: while
  // any hint is showing (node header, button, port…), don't slide away before
  // it can be read. The countdown restarts when the hint goes away. A click
  // in the graph still hides it at once (handler above).
  useEffect(() => {
    if (pinned || ! open) return;
    if (hint) cancelHide();
    else if (! hovered.current) scheduleHide();
  }, [hint, pinned, open]);

  // A drag from the sidebar swallows mouseleave: start the countdown when it ends.
  useEffect(() => {
    if (pinned) return;
    const onDragEnd = () => scheduleHide();
    window.addEventListener('dragend', onDragEnd);
    return () => window.removeEventListener('dragend', onDragEnd);
  }, [pinned]);
  useEffect(() => {
    if (!loadPinned()) scheduleHide();   // launch "peek" in Auto mode, see `open` above
    return () => cancelHide();
  }, []);

  const floating = !pinned;
  return (
    <>
    {floating && !open && (
      <div
        onMouseEnter={() => { setOpen(true); scheduleHide(); }}   // hides unless the cursor moves onto it
        style={{ position: 'absolute', left: 0, top: 0, bottom: 0, width: EDGE_PX, zIndex: 39 }}
      />
    )}
    <aside
      ref={asideRef}
      onMouseEnter={floating ? () => { hovered.current = true; cancelHide(); setOpen(true); } : undefined}
      onMouseLeave={floating ? () => { hovered.current = false; scheduleHide(); } : undefined}
      style={{
      width: 210, background: 'var(--surface2)', borderRight: '1px solid var(--border)',
      display: 'flex', flexDirection: 'column', flexShrink: 0, overflow: 'hidden',
      ...(floating ? {
        position: 'absolute', left: 0, top: 0, bottom: 0, zIndex: 40,
        transform: open ? 'translateX(0)' : 'translateX(-100%)',
        transition: 'transform 0.25s ease, box-shadow 0.25s ease',
        boxShadow: open ? '4px 0 18px rgba(0,0,0,0.45)' : 'none',
      } : {}),
    }}>
      {/* Header — fixed (v0.0.921), with the pin button */}
      <div style={{ padding: '16px 14px 12px', borderBottom: '1px solid var(--border)', flexShrink: 0, position: 'relative' }}>
        <div style={{
          fontFamily: "'Syne', sans-serif", fontWeight: 800,
          fontSize: 15, color: 'var(--text)', letterSpacing: '0.06em',
        }}>PATCHY</div>
        <div style={{ fontSize: 10, color: 'var(--text-muted)', marginTop: 4 }}>Drag nodes onto canvas</div>
        <button
          onClick={togglePinned}
          onMouseEnter={() => setHint({ title: pinned ? 'Sidebar pinned' : 'Sidebar auto-hide',
            body: pinned ? 'Click to auto-hide: the sidebar then slides out when the cursor reaches the left edge, and back a few seconds after it leaves.'
                         : 'Click to pin the sidebar open.' })}
          onMouseLeave={() => setHint(null)}
          style={{
            position: 'absolute', top: 12, right: 10, width: 22, height: 22,
            display: 'flex', alignItems: 'center', justifyContent: 'center',
            background: 'transparent', border: '1px solid var(--border)', borderRadius: 'var(--radius)',
            color: pinned ? 'var(--text-dim)' : 'var(--accent)', cursor: 'pointer',
          }}
        >{pinned ? <Pin size={12} /> : <PinOff size={12} />}</button>
      </div>

      {/* Scrollable node list — the only part that scrolls (v0.0.921) */}
      <div style={{ flex: 1, minHeight: 0, overflowY: 'auto', overflowX: 'hidden', display: 'flex', flexDirection: 'column' }}>

      {/* v0.0.999 — one area per protocol: built-in nodes, then the Pax that
          speak that protocol (converters in both of theirs), by name */}
      {BUILTIN_GROUPS.map(group => {
        const proto = PROTOCOL_OF_GROUP[group.label];
        const pax = paxItems.filter(p => paxSource(p) === proto).sort((a, b) => a.name.localeCompare(b.name));
        // v0.1.13 — built-in wraps sit in their source's section, after its Pax (user: like the Pax)
        const builtIn = factoryLib.filter(w => w.name.split(' → ')[0] === group.label).sort((a, b) => a.name.localeCompare(b.name));
        return (
          <Section key={group.label} label={group.label} accent={group.accent}>
            {group.nodes.map(n => (
              <DragItem key={n.type} nodeType={n.type} label={n.label} desc={n.desc}
                accent={group.accent} dim={group.dim} icon={n.icon} />
            ))}
            {pax.map(p => {
              const itemTheme = detectPaxTheme(paxInfoToPorts(p), p.colourCategory, true);   // by source, always
              return (
                <DragItem key={`pax:${p.name}`} nodeType={p.nodeType} label={p.name}
                  desc={p.vendor || 'Pax'} accent={itemTheme.accent} dim={itemTheme.dim}
                  icon="⬡" paxName={p.name} paxInfo={p} />
              );
            })}
            {builtIn.map(w => <WrapItem key={w.file} item={w} accent={group.accent} dim={group.dim} />)}
          </Section>
        );
      })}

      {/* Pax with no protocol of their own (generic Value only) */}
      {(() => {
        const generic = paxItems.filter(p => ! Object.values(PROTOCOL_OF_GROUP).includes(paxSource(p))).sort((a, b) => a.name.localeCompare(b.name));
        if (generic.length === 0) return null;
        return (
          <Section label="Generic" accent="var(--generic)">
            {generic.map(p => {
              const itemTheme = detectPaxTheme(paxInfoToPorts(p), p.colourCategory, true);   // by source, always
              return (
                <DragItem key={`pax:${p.name}`} nodeType={p.nodeType} label={p.name}
                  desc={p.vendor || 'Pax'} accent={itemTheme.accent} dim={itemTheme.dim}
                  icon="⬡" paxName={p.name} paxInfo={p} />
              );
            })}
          </Section>
        );
      })()}

      {/* No Pax hint */}
      {!hasPax && (
        <div style={{
          padding: '8px 14px', fontSize: 10, color: 'var(--text-muted)', lineHeight: 1.6,
          borderTop: '1px solid var(--border)', marginTop: 4,
        }}>
          No Pax found.<br />
          Drop <span style={{ color: 'var(--text-dim)' }}>.dylib / .so / .dll</span><br />
          into the Pax folder.
        </div>
      )}

      {/* Wrap library (v0.0.938) */}
      <div style={{ padding: '10px 12px 0', borderTop: '1px solid var(--border)', marginTop: 4 }}>
        <div style={{ fontSize: 9, color: 'var(--text-muted)', letterSpacing: '0.1em', textTransform: 'uppercase' }}>
          Wraps
        </div>
      </div>
      {/* v0.1.5 — ready-made converter wraps, built into Patchy (read-only).
          v0.1.13 — moved to their source's section above, named Built-in (user) */}
      {wrapLib.length > 0 ? (
        <Section label="My Library" accent="var(--generic)">   {/* v0.1.13 — was "Library" (user) */}
          {wrapLib.map(w => <WrapItem key={w.file} item={w} />)}
        </Section>
      ) : (
        <div style={{ padding: '6px 14px 8px', fontSize: 10, color: 'var(--text-muted)', lineHeight: 1.6 }}>
          No saved wraps yet.<br />
          Save one with its <span style={{ color: 'var(--text-dim)' }}>🔖 Save to library</span> button.
        </div>
      )}

      {/* Port legend */}
      <div style={{ marginTop: 'auto', padding: '12px 14px', borderTop: '1px solid var(--border)' }}>
        <div style={{ fontSize: 10, color: 'var(--text-muted)', marginBottom: 8, letterSpacing: '0.08em' }}>
          PORT TYPES
        </div>
        {[
          { color: 'var(--midi)',    label: 'MIDI' },
          { color: 'var(--audio)',   label: 'Audio' },
          { color: 'var(--osc)',     label: 'OSC' },
          { color: 'var(--dmx)',     label: 'DMX' },
          { color: 'var(--artnet)',  label: 'ArtNet' },
          { color: 'var(--mqtt)',    label: 'MQTT' },
          { color: 'var(--udp)',     label: 'UDP' },
          { color: 'var(--generic)', label: 'Value' },
        ].map(({ color, label }) => (
          <div key={label} style={{ display: 'flex', alignItems: 'center', gap: 8, marginBottom: 6 }}>
            <div style={{
              width: 10, height: 10, borderRadius: '50%', background: color,
              border: '2px solid var(--bg)', boxShadow: `0 0 6px ${color}`,
            }} />
            <span style={{ fontSize: 11, color: 'var(--text-dim)' }}>{label}</span>
          </div>
        ))}
        <div style={{ marginTop: 10, fontSize: 10, color: 'var(--text-muted)', lineHeight: 1.5 }}>
          Connect ○ out → in ○<br />Same port type only
        </div>
      </div>

      </div>
      {/* Fixed hint panel — fixed height, scrolls internally (v0.0.921) */}
      <HintPanel />
    </aside>
    </>
  );
}

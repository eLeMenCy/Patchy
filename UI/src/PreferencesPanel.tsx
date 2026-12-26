import { useEffect, useRef, useState, useContext } from 'react';
import { Bridge, AudioSettings } from './Bridge';
import { DawContext } from './DawContext';
import ValueBox from './ValueBox';   // v0.0.952
import { HintContext } from './HintPanel';

// PreferencesPanel.tsx — the standalone/DAW preferences popover, with two
// tabs on genuinely different persistence paths. Graph tab: browser
// localStorage, per-install rather than per-project — unlike every node's
// own settingsJson (which travels inside the saved .patchy project file
// via the Bridge), these preferences stay on this machine and don't
// follow the project when it's shared or opened elsewhere. Audio tab
// (standalone only): sent straight to the backend audio engine via
// Bridge.setAudioEngineSettings, with no undo/redo integration at all —
// sample rate/buffer size/mute-feedback are host/device state, not part
// of the document, so Undo doesn't conceptually apply to them the way it
// does to graph edits.

// ── Graph preferences ─────────────────────────────────────────────────────────
export interface GraphPreferences {
  invertZoom: boolean;
  maxWrapFaders: number;   // v0.0.952 — console faders in a wrap's ⚙ panel (1-16)
  maxKbdFaders:  number;   // v0.0.956 — faders per MIDI Keyboard (1-16)
  maxValueFaders: number;  // v0.0.992 — faders per Value Console (1-16)
  paxManualRescan: boolean;   // v0.0.958 — off: the Pax folders are watched (every 2 s); on: "Rescan Pax now" only
  audioNewNodeMono: boolean;  // v0.0.963 — a new Audio In / Out node starts on one channel instead of a stereo pair
  snapGrid: boolean;          // v0.0.965 — nodes snap to an invisible grid (G switches it)
  gridSize: number;           // v0.0.965 — px: one of GRID_SIZES
  tidyAnimate: boolean;       // v0.0.966 — ⌥⌘L Tidy layout: nodes glide to their places (off: they jump)
  reduceEffects: boolean;     // v0.0.982 — no shadows / glows / blur / transitions / animations (old GPUs, Linux)
  portMenu: boolean;          // v0.0.989 — right-click a port: its wires, each with a ✕
  perfOverlay?: boolean;      // v0.0.994 — frame-time overlay (⇧⌘P / Ctrl+Shift+P)
  audioDiagnostics?: boolean; // v0.1.19 — the click log (Audio In / Out diagnostics), off by default
  keepDisplayAwake?: boolean; // v0.1.20 — keep the screen awake while an audio device is open, off by default
  paxColoursByKind?: boolean; // v0.0.999 — canvas Pax colours: classic (by kind) instead of by source
  textSize?:  'normal' | 'large';     // v0.1.14 — node text: Large = values 12 / labels 11 (titles stay 11)
  sentFlash?: 'line' | 'outline';     // v0.1.14 — Out nodes' sent flash: the top line or the whole outline (default: outline)
}

export const GRID_SIZES = [6, 12, 24, 48];   // the canvas dots are 24 apart: every size lines up with them

export const DEFAULT_PREFS: GraphPreferences = { invertZoom: false, maxWrapFaders: 4, maxKbdFaders: 4, maxValueFaders: 4, paxManualRescan: false, audioNewNodeMono: false, snapGrid: false, gridSize: 12, tidyAnimate: true, reduceEffects: false, portMenu: true };
const STORAGE_KEY = 'nodegraph_prefs';

export function loadPrefs(): GraphPreferences {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (raw) return { ...DEFAULT_PREFS, ...JSON.parse(raw) };
  } catch {}
  return { ...DEFAULT_PREFS };
}

export function savePrefs(prefs: GraphPreferences) {
  try { localStorage.setItem(STORAGE_KEY, JSON.stringify(prefs)); } catch {}
}

// ── Shared UI components ──────────────────────────────────────────────────────
function SectionHeader ({ label }: { label: string }) {
  return (
    <div style={{
      fontSize: 9, fontWeight: 700, letterSpacing: '0.12em',
      textTransform: 'uppercase', color: 'var(--text-muted)',
      borderBottom: '1px solid var(--border)', paddingBottom: 5,
      marginBottom: 8, marginTop: 12,
    }}>{label}</div>
  );
}

function ToggleRow ({ label, desc, value, onChange, disabled = false }: {
  label: string; desc?: string; value: boolean;
  onChange: (v: boolean) => void; disabled?: boolean;
}) {
  return (
    <div style={{ display: 'flex', alignItems: 'flex-start',
                  justifyContent: 'space-between', gap: 12, marginBottom: 10,
                  opacity: disabled ? 0.45 : 1 }}>
      <div style={{ flex: 1 }}>
        <div style={{ fontSize: 11, color: 'var(--text)', marginBottom: desc ? 2 : 0 }}>{label}</div>
        {desc && <div style={{ fontSize: 9, color: 'var(--text-muted)', lineHeight: 1.4 }}>{desc}</div>}
      </div>
      <div onClick={() => !disabled && onChange(!value)} style={{
        width: 32, height: 18, borderRadius: 9, flexShrink: 0,
        background: value ? 'var(--accent)' : 'var(--border)',
        position: 'relative', cursor: 'pointer', transition: 'background 0.2s',
        boxShadow: value ? '0 0 8px var(--accent)66' : 'none',
      }}>
        <div style={{
          position: 'absolute', top: 2, left: value ? 16 : 2,
          width: 14, height: 14, borderRadius: '50%',
          background: 'var(--text)', transition: 'left 0.2s',
          boxShadow: '0 1px 3px rgba(0,0,0,0.4)',
        }} />
      </div>
    </div>
  );
}

function SelectRow ({ label, value, options, onChange }: {
  label: string; value: string | number;
  options: (string | number)[]; onChange: (v: string) => void;
}) {
  const [open, setOpen] = useState(false);
  const ref = useRef<HTMLDivElement>(null);

  useEffect(() => {
    if (!open) return;
    const close = (e: MouseEvent) => {
      if (ref.current && !ref.current.contains(e.target as Element)) setOpen(false);
    };
    document.addEventListener('mousedown', close);
    return () => document.removeEventListener('mousedown', close);
  }, [open]);

  return (
    <div style={{ display: 'flex', alignItems: 'center',
                  justifyContent: 'space-between', gap: 12, marginBottom: 10,
                  position: 'relative' }} ref={ref}>
      <div style={{ fontSize: 11, color: 'var(--text)' }}>{label}</div>
      <div
        onClick={() => setOpen(v => !v)}
        style={{
          display: 'flex', alignItems: 'center', gap: 6,
          background: 'var(--surface)', border: '1px solid var(--border)',
          borderRadius: 'var(--radius)', color: 'var(--text)',
          fontSize: 10, padding: '4px 8px', cursor: 'pointer',
          fontFamily: "'JetBrains Mono', monospace",
          minWidth: 90, justifyContent: 'space-between',
          userSelect: 'none',
        }}
      >
        <span>{String(value)}</span>
        <svg width="8" height="5" viewBox="0 0 8 5" style={{ opacity: 0.5, flexShrink: 0 }}>
          <polygon points="0,0 8,0 4,5" fill="currentColor" />
        </svg>
      </div>
      {open && (
        <div style={{
          position: 'absolute', top: '100%', right: 0, zIndex: 1000,
          background: 'var(--surface2)', border: '1px solid var(--border-hi)',
          borderRadius: 'var(--radius)', boxShadow: '0 8px 24px rgba(0,0,0,.7)',
          maxHeight: 200, overflowY: 'auto', minWidth: 100,
          marginTop: 2,
        }}>
          {options.map(o => (
            <div
              key={o}
              onClick={() => { onChange(String(o)); setOpen(false); }}
              style={{
                padding: '5px 10px', fontSize: 10, cursor: 'pointer',
                color: String(o) === String(value) ? 'var(--accent)' : 'var(--text)',
                background: String(o) === String(value) ? 'var(--surface)' : 'transparent',
                fontFamily: "'JetBrains Mono', monospace",
              }}
              onMouseEnter={e => (e.currentTarget.style.background = 'var(--surface)')}
              onMouseLeave={e => (e.currentTarget.style.background =
                String(o) === String(value) ? 'var(--surface)' : 'transparent')}
            >{String(o)}</div>
          ))}
        </div>
      )}
    </div>
  );
}

// ── Audio tab (standalone only) ───────────────────────────────────────────────
function AudioTab({ settings: initSettings }: { settings: AudioSettings | null }) {
  const [settings, setSettings] = useState<AudioSettings | null>(initSettings);

  useEffect(() => {
    if (initSettings) setSettings(initSettings);
  }, [initSettings]);

  if (!settings) return (
    <div style={{ fontSize: 10, color: 'var(--text-muted)', padding: '12px 0' }}>
      Loading audio settings...
    </div>
  );

  const apply = (patch: Partial<AudioSettings>) => {
    const next = { ...settings, ...patch };
    setSettings(next);
    Bridge.setAudioEngineSettings(next.sampleRate, next.bufferSize, next.muteFeedback);
  };

  const srOptions = settings.availableSampleRates.length > 0
    ? settings.availableSampleRates
    : [44100, 48000, 88200, 96000, 176400, 192000];

  const bsOptions = settings.availableBufferSizes.length > 0
    ? settings.availableBufferSizes
    : [64, 128, 256, 512, 1024, 2048];

  return (
    <>
      <SectionHeader label="Audio Engine" />
      <SelectRow
        label="Sample Rate"
        value={settings.sampleRate}
        options={srOptions}
        onChange={v => apply({ sampleRate: Number(v) })}
      />
      <SelectRow
        label="Buffer Size"
        value={settings.bufferSize}
        options={bsOptions}
        onChange={v => apply({ bufferSize: Number(v) })}
      />
      <SectionHeader label="Protection" />
      <ToggleRow
        label="Mute feedback"
        desc="Mutes audio input when the same device is used for output, preventing feedback loops."
        value={settings.muteFeedback}
        onChange={v => apply({ muteFeedback: v })}
      />
    </>
  );
}

// ── Graph tab ─────────────────────────────────────────────────────────────────
function GraphTab ({ prefs, onChange }: {
  prefs: GraphPreferences; onChange: (p: GraphPreferences) => void;
}) {
  const patch = (partial: Partial<GraphPreferences>) => {
    const next = { ...prefs, ...partial };
    onChange(next);
    savePrefs(next);
  };
  const { isStandalone, dawLoopbackEnabled, setDawLoopback, dawHostEnabled, setDawHost } = useContext(DawContext);
  // v0.0.919 — per-project, stored by the backend in the plugin state.
  const [keepRunning, setKeepRunning] = useState(false);
  useEffect(() => Bridge.onKeepRunningWhenHostPaused(setKeepRunning), []);
  // v0.0.923 — Standalone "reopen last project" (app-wide, AppSettings.h).
  const [reopenLast, setReopenLast] = useState(false);
  useEffect(() => Bridge.onAppSettings(st => setReopenLast(st.reopenLastProject === 1)), []);
  // v0.0.939 — wrap library folder
  const [wrapFolder, setWrapFolder]       = useState('');
  const [wrapIsDefault, setWrapIsDefault] = useState(true);
  const [wrapUnreachable, setWrapUnreachable] = useState('');
  useEffect(() => Bridge.onWrapLibrary(lib => { setWrapFolder(lib.folder); setWrapIsDefault(lib.isDefault); setWrapUnreachable(lib.unreachable ?? ''); }), []);
  // v0.0.948 — Panic options (app-wide, AppSettings.h; both on by default)
  const [panicBlackout, setPanicBlackout] = useState(true);
  const [panicMute,     setPanicMute]     = useState(true);
  useEffect(() => Bridge.onPanicState(st => { setPanicBlackout(st.blackout); setPanicMute(st.mute); }), []);
  const prefBtn: React.CSSProperties = {
    fontSize: 10, padding: '3px 10px', borderRadius: 'var(--radius)', cursor: 'pointer',
    background: 'var(--surface)', color: 'var(--text)', border: '1px solid var(--border-hi)',
  };

  return (
    <>
      {isStandalone && (
        <>
          {/* v0.0.923 — Standalone: plug-ins get their project from the host. */}
          <SectionHeader label="Startup" />
          <ToggleRow
            label="Reopen last project at launch"
            desc="When Patchy starts, reopen the project you last opened or saved. If it has moved, Patchy asks you to locate it."
            value={reopenLast}
            onChange={v => Bridge.setReopenLastProject(v)}
          />
        </>
      )}
      {!isStandalone && (
        <>
          <SectionHeader label="DAW Routing" />
          <ToggleRow
            label="Enable DAW loopback"
            desc="Allow AudioOUT to route back to the DAW track. Risk of feedback loop!"
            value={dawLoopbackEnabled}
            onChange={setDawLoopback}
          />
          <ToggleRow
            label="Enable DAW host devices"
            desc="Allow selection of your DAW's own virtual audio devices. May cause signal doubling!"
            value={dawHostEnabled}
            onChange={setDawHost}
          />
          <ToggleRow
            label="Keep running when the host pauses, even with this window closed"
            desc="Off: Patchy keeps routing while the host is paused only while its window is open. On: always — but a host that keeps closed projects alive (Logic does, until you quit it) will then keep this project's DMX/network output running. Saved with the project."
            value={keepRunning}
            onChange={v => Bridge.setKeepRunningWhenHostPaused(v)}
          />
        </>
      )}
      {/* v0.0.948 — what ⚠ (and ⌘.) does besides the MIDI panic */}
      <SectionHeader label="Panic ⚠" />
      <ToggleRow
        label="Also black out DMX / ArtNet"
        desc="⚠ always sends All Notes Off, All Sound Off and Sustain off on every MIDI Out. With this on, it also sends all-zero frames to every DMX and ArtNet output, and the button stays lit until you click it again."
        value={panicBlackout}
        onChange={v => Bridge.setPanicOptions(v, panicMute)}
      />
      <ToggleRow
        label="Also mute audio"
        desc="With this on, ⚠ also silences every Audio Out and Patchy's own output (the DAW track or the Standalone's device) until you click it again."
        value={panicMute}
        onChange={v => Bridge.setPanicOptions(panicBlackout, v)}
      />
      {/* v0.0.952 — how many console faders a wrap's ⚙ panel can hold */}
      <SectionHeader label="Wraps" />
      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8, marginBottom: 10 }}>
        <div>
          <div style={{ fontSize: 10, color: 'var(--text)' }}>Console faders per wrap (max)</div>
          <div style={{ fontSize: 9, color: 'var(--text-muted)', marginTop: 2 }}>How many faders "+ fader" can add for a DMX / ArtNet console in a wrap's ⚙ panel. Default 4.</div>
        </div>
        <ValueBox value={prefs.maxWrapFaders ?? 4} min={1} max={16} accent="var(--accent)" width={40}
          onCommit={v => patch({ maxWrapFaders: v })} />
      </div>
      {/* v0.0.956 — the MIDI Keyboard's faders */}
      <SectionHeader label="MIDI Keyboard" />
      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8, marginBottom: 10 }}>
        <div>
          <div style={{ fontSize: 10, color: 'var(--text)' }}>Faders per keyboard (max)</div>
          <div style={{ fontSize: 9, color: 'var(--text-muted)', marginTop: 2 }}>How many faders "+ fader" can add in a MIDI Keyboard's ⚙ panel. Default 4.</div>
        </div>
        <ValueBox value={prefs.maxKbdFaders ?? 4} min={1} max={16} accent="var(--accent)" width={40}
          onCommit={v => patch({ maxKbdFaders: v })} />
      </div>
      {/* v0.0.992 — the Value Console's faders */}
      <SectionHeader label="Value Console" />
      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8, marginBottom: 10 }}>
        <div>
          <div style={{ fontSize: 10, color: 'var(--text)' }}>Faders per console (max)</div>
          <div style={{ fontSize: 9, color: 'var(--text-muted)', marginTop: 2 }}>How many faders "+ fader" can add on a Value Console (each has its own Value Out). It starts with 1. Default 4.</div>
        </div>
        <ValueBox value={prefs.maxValueFaders ?? 4} min={1} max={16} accent="var(--accent)" width={40}
          onCommit={v => patch({ maxValueFaders: v })} />
      </div>
      {/* v0.0.963 — several Audio In / Out nodes per device */}
      <SectionHeader label="Audio devices" />
      <ToggleRow
        label="New audio nodes start mono"
        desc="Several Audio In / Out nodes can share a device, each owning its channels. A new node starts on the next free stereo pair (1–2, 3–4…); with this on, on the next free single channel."
        value={prefs.audioNewNodeMono ?? false}
        onChange={v => { patch({ audioNewNodeMono: v }); Bridge.setAudioNewNodeMono(v); }}
      />
      {/* v0.0.958 — Pax folder autoscan */}
      <SectionHeader label="Pax folder" />
      <ToggleRow
        label="Manual rescan"
        desc="Off: Patchy watches the Pax folders (every 2 s) — a Pax copied in appears in the sidebar and its ghost nodes come back; a Pax taken out unloads and its nodes turn into ghosts; a rebuilt Pax is reloaded in place (its nodes keep their values and wires). On: nothing is watched; use the button below (handy while developing a Pax)."
        value={prefs.paxManualRescan ?? false}
        onChange={v => { patch({ paxManualRescan: v }); Bridge.setPaxAutoScan(!v); }}
      />
      {(prefs.paxManualRescan ?? false) && (
        <div style={{ display: 'flex', justifyContent: 'flex-end', marginTop: -4, marginBottom: 10 }}>
          <button onClick={() => Bridge.paxRescan()}
            style={{ fontSize: 10, padding: '4px 10px', borderRadius: 3, cursor: 'pointer', background: 'var(--surface)',
                     border: '1px solid var(--border)', color: 'var(--text)', fontFamily: "'JetBrains Mono', monospace" }}>
            ⟳ Rescan Pax now
          </button>
        </div>
      )}
      {/* v0.0.939 — where the wrap library lives */}
      <SectionHeader label="Wrap library" />
      <div style={{ marginBottom: 10 }}>
        <div title={wrapFolder} style={{ fontSize: 10, color: 'var(--text-dim)', fontFamily: "'JetBrains Mono', monospace",
                                         whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis', direction: 'rtl', textAlign: 'left' }}>
          {wrapFolder || '…'}
        </div>
        <div style={{ fontSize: 9, color: 'var(--text-muted)', margin: '3px 0 6px' }}>
          {wrapIsDefault ? 'Default folder (Documents › Patchy › Wraps)' : 'Your folder — e.g. a shared drive or a synced folder'}
        </div>
        {wrapUnreachable && (
          <div title={wrapUnreachable} style={{ fontSize: 9, color: '#f59e0b', margin: '0 0 6px', lineHeight: 1.5 }}>
            Your folder can't be reached ({wrapUnreachable.split('/').filter(Boolean).pop()}) — using the default until it's back. <i>Default</i> forgets it.
          </div>
        )}
        <div style={{ display: 'flex', gap: 6 }}>
          <button onClick={() => Bridge.wrapLibraryChooseFolder()} style={prefBtn}>Change…</button>
          <button onClick={() => Bridge.wrapLibraryDefaultFolder()} disabled={wrapIsDefault && !wrapUnreachable}
            style={{ ...prefBtn, opacity: wrapIsDefault && !wrapUnreachable ? 0.4 : 1, cursor: wrapIsDefault && !wrapUnreachable ? 'default' : 'pointer' }}>Default</button>
        </div>
      </div>

      {/* v0.0.965 — snap to grid */}
      <SectionHeader label="Grid" />
      <ToggleRow
        label="Snap to grid"
        desc="Dragged nodes land on an invisible grid. G switches it on / off; hold ⌘ while dragging to place a node freely."
        value={prefs.snapGrid ?? false}
        onChange={v => patch({ snapGrid: v })}
      />
      <SelectRow
        label="Grid size (px)"
        value={prefs.gridSize ?? 12}
        options={GRID_SIZES}
        onChange={v => patch({ gridSize: parseInt(v, 10) || 12 })}
      />
      {/* v0.0.982 — old machines (user's Garuda laptop, GTX 980M): the graph felt sluggish */}
      <SectionHeader label="Display" />
      <ToggleRow
        label="Reduce visual effects"
        desc="No shadows, glows, blur, transitions or glowing wires — a lighter UI on older machines (Linux especially). Wires still flash, meters still move."
        value={prefs.reduceEffects ?? false}
        onChange={v => patch({ reduceEffects: v })}
      />
      {/* v0.0.999 — user: keep the earlier canvas colours as an option */}
      <ToggleRow
        label="Classic Pax colours"
        desc="On the canvas, colour Pax nodes by kind, as before 0.0.999: orange for those mixing types (e.g. Envelope), fuchsia for converters. Off: by source protocol, the same colour as in the sidebar (which always sorts and colours by source)."
        value={prefs.paxColoursByKind ?? false}
        onChange={v => patch({ paxColoursByKind: v })}
      />
      {/* v0.1.14 — user: text still a bit small on a 34" screen; the sent flash as an outline */}
      <ToggleRow
        label="Node text (Normal / Large)"
        desc="Values and readouts 12 px, labels 11 px (normal: 10 / 9). Titles stay 11 px."
        value={prefs.textSize === 'large'}
        onChange={v => patch({ textSize: v ? 'large' : 'normal' })}
      />
      <ToggleRow
        label="Flash on Event (Top / Outline)"
        desc="MIDI / UDP / OSC Out and MQTT Publish flash on what they really send — off: the node's top edge; on: the whole outline."
        value={(prefs.sentFlash ?? 'outline') === 'outline'}
        onChange={v => patch({ sentFlash: v ? 'outline' : 'line' })}
      />
      {/* v0.0.994 — user: measure the UI's load on macOS and Garuda alike */}
      <ToggleRow
        label="Performance overlay"
        desc="Frames per second, frame times and what reaches the UI each second (and the time spent on it) — bottom right. ⇧⌘P / Ctrl+Shift+P switches it."
        value={prefs.perfOverlay ?? false}
        onChange={v => patch({ perfOverlay: v })}
      />
      {/* v0.1.20 — user: the FCA dropped out while the screen slept (its USB path runs through the monitor's hub) */}
      <ToggleRow
        label="Keep the screen awake while audio runs"
        desc="While an audio device is open, the screen won't go to sleep by itself. Helps when an audio interface is plugged through a monitor's USB hub. Patchy already keeps the Mac itself awake."
        value={prefs.keepDisplayAwake ?? false}
        onChange={v => { patch({ keepDisplayAwake: v }); Bridge.setKeepDisplayAwake(v); }}
      />
      {/* v0.1.19 — user: the click log behind a switch, like the performance overlay */}
      <ToggleRow
        label="Diagnostics (click log)"
        desc="Writes audio device events to Patchy.log: dropouts (STARVED), clock-drift trims, startup fades, clicks in a device's input or in Patchy's output. Handy for a bug report; off, the log stays quiet."
        value={prefs.audioDiagnostics ?? false}
        onChange={v => { patch({ audioDiagnostics: v }); Bridge.setAudioDiagnostics(v); }}
      />
      {/* v0.0.989 */}
      <SectionHeader label="Wires" />
      <ToggleRow
        label="Port menu on right-click"
        desc="Right-click a port: the list of its wires, each with a × to disconnect just that one. (Clicking a wire and pressing Delete works too.)"
        value={prefs.portMenu ?? true}
        onChange={v => patch({ portMenu: v })}
      />
      {/* v0.0.966 — ⌥⌘L */}
      <SectionHeader label="Tidy layout" />
      <ToggleRow
        label="Glide into place"
        desc="⌥⌘L (or ☰ → Edit → Tidy layout) lays the graph out left to right in signal order — one undo step. On: the nodes glide to their new places; off: they jump there."
        value={prefs.tidyAnimate ?? true}
        onChange={v => patch({ tidyAnimate: v })}
      />
      <SectionHeader label="Navigation" />
      {/* Genuinely unimplemented, not just this toggle disabled — invertZoom
          is declared in GraphPreferences and stored via localStorage, but
          nothing anywhere else in the codebase reads it back to actually
          affect zoom direction yet. */}
      <ToggleRow
        label="Invert zoom direction"
        desc="Coming soon — macOS trackpad gestures require deeper integration"
        value={false}
        onChange={() => {}}
        disabled
      />
    </>
  );
}

// ── Main panel ────────────────────────────────────────────────────────────────
export default function PreferencesPanel ({
  prefs, onChange, onClose, isStandalone, audioSettings, excludeRef,
}: {
  prefs:         GraphPreferences;
  onChange:      (p: GraphPreferences) => void;
  onClose:       () => void;
  excludeRef?:   React.RefObject<HTMLElement | null>;
  isStandalone:  boolean;
  audioSettings: AudioSettings | null;
}) {
  const ref = useRef<HTMLDivElement>(null);
  const [activeTab, setActiveTab] = useState<'graph' | 'audio'>('graph');
  const { setHint } = useContext(HintContext);

  // excludeRef points at the toggle button that opens this panel (App.tsx's
  // prefsBtnRef) — without excluding it, clicking that button to close an
  // already-open panel would register as an outside click first (closing
  // it), then the button's own onClick would immediately reopen it.
  useEffect(() => {
    const handler = (e: MouseEvent) => {
      if (excludeRef?.current?.contains(e.target as Element)) return;
      if (ref.current && !ref.current.contains(e.target as Element)) onClose();
    };
    document.addEventListener('mousedown', handler);
    return () => document.removeEventListener('mousedown', handler);
  }, [onClose]);

  const tabStyle = (active: boolean): React.CSSProperties => ({
    fontSize: 10, fontWeight: 700, letterSpacing: '0.08em',
    textTransform: 'uppercase', padding: '5px 10px',
    cursor: 'pointer', borderBottom: active ? '2px solid var(--accent)' : '2px solid transparent',
    color: active ? 'var(--accent)' : 'var(--text-muted)',
    transition: 'all 0.15s',
    fontFamily: "'JetBrains Mono', monospace",
  });

  return (
    <div
      ref={ref}
      onMouseDown={e => e.stopPropagation()}
      onPointerDown={e => e.stopPropagation()}
      onMouseEnter={() => setHint({ title: 'Preferences', body: 'Configure graph and audio settings.' })}
      onMouseLeave={() => setHint(null)}
      style={{
        position: 'absolute', top: 48, right: 0,
        width: 300, zIndex: 99999,
        // v0.1.9 — the node text scale covers nodes + wraps only: the panel's
        // ValueBoxes (shared with the nodes) keep their 10 px here
        ['--fs-value' as string]: '10px',
        // v0.0.956 — never taller than the window: the tab content scrolls
        maxHeight: 'calc(100vh - 60px)', display: 'flex', flexDirection: 'column',
        background: 'var(--surface2)',
        border: '1px solid var(--border-hi)',
        borderRadius: 'var(--radius)',
        boxShadow: '0 8px 32px rgba(0,0,0,.7)',
        fontFamily: "'JetBrains Mono', monospace",
        userSelect: 'none',
      }}
    >
      {/* Header */}
      <div style={{ display: 'flex', justifyContent: 'space-between',
                    alignItems: 'center', padding: '12px 14px 0' }}>
        <div style={{
          fontSize: 12, fontWeight: 700, color: 'var(--text)',
          letterSpacing: '0.08em', fontFamily: "'Syne', sans-serif",
        }}>PATCHY PREFERENCES</div>
        <button onClick={onClose} style={{
          background: 'none', border: 'none', color: 'var(--text-muted)',
          cursor: 'pointer', fontSize: 14, padding: '0 2px', lineHeight: 1,
        }}>✕</button>
      </div>

      {/* Tabs */}
      <div style={{ display: 'flex', borderBottom: '1px solid var(--border)',
                    padding: '0 14px', marginTop: 8 }}>
          <div style={tabStyle(activeTab === 'graph')} onClick={() => setActiveTab('graph')}>
          Graph
        </div>
        {isStandalone && (
          <div style={tabStyle(activeTab === 'audio')} onClick={() => setActiveTab('audio')}>
            Audio
          </div>
        )}
      </div>

      {/* Tab content */}
      <div style={{ padding: '0 14px 14px', overflowY: 'auto', minHeight: 0, flex: '1 1 auto' }}>
        {activeTab === 'audio' && isStandalone && <AudioTab settings={audioSettings} />}
        {activeTab === 'graph' && <GraphTab prefs={prefs} onChange={onChange} />}
      </div>
    </div>
  );
}

// ValueHubNode.tsx — v0.0.992: one node UI for the "Value hub" converters
// (X → Value, Value → X — the converter matrix, 2026-11-19). Each Pax gets a
// spec below; the component draws:
//   • the header's message selector (click: next, ⇧-click: previous) — the
//     same idea as Audio to DMX's RMS / FREQ toggle (user's pointer)
//   • a one-line summary in the body (the ports are centred on it)
//   • the ⚙ panel: the parameters that apply to the chosen message, with the
//     read-only "last" value live from the port activity (paxReadOnly)
// Settings are a flat array, one value per Pax parameter, like Envelope /
// Channel Filter, so undo / redo / wraps work the generic way.

import { VuMeter } from './VuMeter';
import { BandGraph } from './BandGraph';   // v0.1.13
import { useState, useEffect, useCallback, useContext, useRef } from 'react';
import ValueBox from './ValueBox';
import { NodeProps } from '@xyflow/react';
import { Bridge } from './Bridge';
import { FreqBandDual, NodeHandle, useNodeCollapsed, useNodeDisabled, NodeHeaderButton, NodeCollapseArrow, settingsPanelStyle,
         EditableTitle, commitModelName, SettingsPanelHeader, SliderRow, _paxInfoMap, detectPaxTheme, readoutBoxStyle, portColour , HEADER_ICON, headerBarStyle, headerTitleStyle } from './NodeUtils';
import { HintContext } from './HintPanel';
import { LearnButton } from './LearnButton';
import { useMidiLearn, LearnedEvent } from './Learn';
import { Settings, X, Power } from 'lucide-react';
import { perfCount } from './Perf';   // v0.0.994
import { paxTexts, withTexts } from './PaxSettings';   // v0.0.995

const _settingsOpen = new Map<string, boolean>();

export interface HubParam {
  idx:    number;
  label:  string;
  min:    number;
  max:    number;
  step:   number;               // 0 = continuous
  toggle?: boolean;             // drawn as an on / off button
  channels?: number;            // v0.0.993 — a channel mask: 16 buttons + "Any"; the value = the older single-channel parameter's index
  numbox?: boolean;             // drawn as a number box (+ Learn when the spec has one)
  fmt?:   (v: number) => string;
  shown?: (msg: number, v: number[]) => boolean;   // v: the values (v0.1.0)
  labels?: [string, string];    // v0.1.0 — a toggle's off / on words (default OFF / ON)
  band?:  number;               // v0.1.0 — a frequency band: this is its low (Hz), `band` its high; log rail
  choices?: string[];           // v0.1.1 — a row of buttons, value = the index (byte order, int size, terminator)
}

export interface HubSpec {
  title:     string;
  accent:    string;            // the protocol side's colour (header, controls)
  msgIdx:    number;            // parameter holding the message type (-1: none — the header shows msgNames[0])
  msgNames:  string[];          // header selector labels
  msgHints:  string[];          // one line each, for the hint panel
  params:    HubParam[];
  defaults:  number[];          // one per Pax parameter (read-only included)
  roIdx:     number;            // the read-only "last" parameter
  roLabel:   string;
  summary:   (v: number[], texts: string[]) => string;
  roFmt?:    (v: number, msg: number) => string;
  ranges?:   { lo: number; hi: number; inv?: number; label: string }[];   // min / max pairs: one rail, two heads, + invert (if inv)
  // v0.0.995 — the Pax's text parameters (OSC address, filter…), one row each, at the top
  texts?:    { idx: number; label: string; placeholder: string; hint: string; def: string }[];   // def: the Pax's default
  // MIDI learn (like Channel Filter): the next event at the MIDI input sets these parameters
  learn?:    (ev: LearnedEvent, v: number[]) => [number, number][];
  // v0.1.2 — DMX: Learn arms this Pax parameter (the Pax picks the channel that
  // moves; Channel is live-synced back). `transient`: never sent on restore /
  // reset. `onMsg`: extra changes when the header changes (8 ↔ 16-bit ranges).
  dmxLearn?:  { arm: number; channel: number };
  transient?: number[];
  onMsg?:     (from: number, to: number, v: number[]) => [number, number][];
  meter?:     { l: number; r: number };   // v0.1.8 — the body is a VU meter (two bars when the header is 0)
  // v0.1.13 — the body shows BandGraph (Audio to DMX's graphic): the parameter indices it reads
  bandGraph?: { level: number; band: number; lo: number; hi: number; sens: number };
}

// v0.1.2 — raw DMX ranges follow the resolution: × 257 to 16-bit, ÷ 257 back
const dmxRescale = (idx: number[]) => (from: number, to: number, v: number[]): [number, number][] =>
  from === to ? [] : idx.map (i => [i, Math.round (to === 1 ? v[i] * 257 : v[i] / 257)] as [number, number]);

// v0.0.992 — a min / max pair as one rail with two heads, linear, behaving
// like Audio to DMX's band (user): the heads can't cross (inverting is the
// row's INV button), ⌘ / Ctrl held while dragging a head moves both together
// (the gap kept, stopped at the rail's ends); the two boxes at the rail's ends
// take any value (one typed outside the rail widens it).
export function RangeDual ({ label, lo, hi, inverted = false, accent, onChange, onSet, onInvert, onCommit }: {
  label: string; lo: number; hi: number; inverted?: boolean; accent: string;
  onChange: (which: 'lo' | 'hi', v: number) => void;
  onSet:    (lo: number, hi: number) => void;
  onInvert?: () => void;   // no INV button without it (Value Console)
  onCommit: () => void;
}) {
  // the rail is frozen during a drag (refitted on release): shrinking under the
  // pointer made a head jump (user, wrap panel: 0–5, high head → 0 gave 1.0)
  const held = useRef<[number, number] | null> (null);
  const [wMin, wMax] = held.current ?? [Math.floor (Math.min (0, lo, hi)), Math.ceil (Math.max (1, lo, hi))];
  const hold = () => {
    held.current = [wMin, wMax];
    const up = () => { held.current = null; window.removeEventListener ('pointerup', up); };
    window.addEventListener ('pointerup', up);
  };
  const POS = 1000;
  const r2 = (v: number) => Math.round (v * 100) / 100;
  const toPos   = (v: number) => (v - wMin) / (wMax - wMin) * POS;
  const fromPos = (p: number) => r2 (wMin + p / POS * (wMax - wMin));
  const cmd = useRef (false);
  useEffect (() => {
    const k = (e: KeyboardEvent) => { if (e.key === 'Meta' || e.key === 'Control') cmd.current = e.type === 'keydown'; };
    window.addEventListener ('keydown', k); window.addEventListener ('keyup', k);
    return () => { window.removeEventListener ('keydown', k); window.removeEventListener ('keyup', k); };
  }, []);
  const head = (which: 'lo' | 'hi', v: number) => {
    if (cmd.current) {                                   // move both, keeping the gap
      const gap = hi - lo;
      let nlo = which === 'lo' ? v : v - gap;
      nlo = Math.max (wMin, Math.min (wMax - gap, nlo));
      onSet (r2 (nlo), r2 (nlo + gap));
    }
    // no crossing: a head pushes the other along (user), up to the rail's end
    else if (which === 'lo') { if (v > hi) onSet (v, v); else onChange ('lo', v); }
    else                     { if (v < lo) onSet (v, v); else onChange ('hi', v); }
  };
  const typed = (which: 'lo' | 'hi', v: number) =>   // a typed value pushes the other one too
    which === 'lo' ? (v > hi ? onSet (v, v) : onChange ('lo', v)) : (v < lo ? onSet (v, v) : onChange ('hi', v));
  const box = (which: 'lo' | 'hi') => (
    <ValueBox value={which === 'lo' ? lo : hi} min={-1000} max={1000} step={0.01} accent={accent}
      format={v => (Math.round (v * 1000) / 1000).toString ()}
      onLive={v => typed (which, v)} onCommit={v => { typed (which, v); onCommit (); }}
      width={34} style={{ ...readoutBoxStyle (accent), textAlign: 'center' }} />
  );
  return (
    <div className="nodrag" onMouseDown={e => e.stopPropagation ()} style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
      <span style={{ color: 'var(--text-muted)', minWidth: 60, fontSize: 'var(--fs-label)' }}>{label}</span>
      {box ('lo')}
      <div className="dual-range" style={{ position: 'relative', flex: 1, minWidth: 0, height: 16 }}>
        {(['lo', 'hi'] as const).map (w => (
          <input key={w} type="range" min={0} max={POS} step={1} value={toPos (w === 'lo' ? lo : hi)}
            onMouseDown={e => { cmd.current = e.metaKey || e.ctrlKey; hold (); }}
            onMouseUp={onCommit} onKeyUp={onCommit}
            onChange={e => head (w, fromPos (Number (e.target.value)))}
            onDoubleClick={e => { e.stopPropagation (); onSet (0, 1); onCommit (); }}
            style={{ width: '100%', top: 5, left: 0, ['--thumb-color' as any]: accent }} />
        ))}
      </div>
      {box ('hi')}
      {onInvert && <div onClick={onInvert} title="Invert: high in → low out"
        style={{ fontSize: 'var(--fs-label)', fontWeight: 700, padding: '1px 4px', borderRadius: 2, cursor: 'pointer',
                 background: inverted ? accent : 'var(--bg)', color: inverted ? '#000' : 'var(--text-muted)',
                 border: `1px solid ${inverted ? accent : 'var(--border)'}` }}>INV</div>}
    </div>
  );
}

// v0.0.993 — channels as a 16-bit mask (user: several channels, + "Any"):
// bit 0 = channel 1, 65535 = Any (all 16). The mask parameter at 0 = not set:
// the older single Channel parameter applies (graphs saved before 993).
export const CH_ALL = 0xFFFF;
export function channelMaskOf (v: number[], maskIdx: number, legacyIdx: number): number {
  const m = Math.round (v[maskIdx] ?? 0) & CH_ALL;
  if (m) return m;
  const ch = Math.round (v[legacyIdx] ?? 0);
  return ch >= 1 && ch <= 16 ? 1 << (ch - 1) : CH_ALL;
}
export function channelText (mask: number, anyWord = 'any'): string {
  if ((mask & CH_ALL) === CH_ALL) return anyWord;
  const on = Array.from ({ length: 16 }, (_, k) => k + 1).filter (c => (mask >> (c - 1)) & 1);
  return on.join (', ');
}
// 16 buttons, two rows, "Any" spanning both. As in MIDI Out Device: each
// click toggles a channel (from Any, a click keeps only that one; the last
// one off = Any again); "Any" clears the rest.
export function ChannelButtons ({ mask, accent, onPick, label = 'Channel' }: { mask: number; accent: string; onPick: (m: number) => void; label?: string }) {
  const all = (mask & CH_ALL) === CH_ALL;
  const cell = (key: number, text: string, on: boolean, click: () => void, extra: React.CSSProperties = {}) => (
    <div key={key} onClick={click}
      style={{ fontSize: 'var(--fs-label)', textAlign: 'center', padding: '2px 0', borderRadius: 2, cursor: 'pointer', display: 'flex',
               alignItems: 'center', justifyContent: 'center',
               background: on ? accent : 'var(--bg)', color: on ? '#000' : 'var(--text-muted)', border: `1px solid ${on ? accent : 'var(--border)'}`, ...extra }}>
      {text}
    </div>
  );
  const toggle = (c: number) => {
    const bit = 1 << (c - 1);
    const next = all ? bit : (mask ^ bit) & CH_ALL;
    onPick (next === 0 ? CH_ALL : next);
  };
  return (
    <div className="nodrag" onMouseDown={e => e.stopPropagation ()} style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
      <span style={{ color: 'var(--text-muted)', minWidth: 60, fontSize: 'var(--fs-label)' }}>{label}</span>
      <div style={{ flex: 1, display: 'grid', gridTemplateColumns: '1.4fr repeat(8, 1fr)', gap: 2 }}>
        {cell (0, 'Any', all, () => onPick (CH_ALL), { gridRow: '1 / span 2', gridColumn: 1 })}
        {Array.from ({ length: 16 }, (_, k) => cell (k + 1, String (k + 1), ! all && !! ((mask >> k) & 1), () => toggle (k + 1),
          { gridRow: k < 8 ? 1 : 2, gridColumn: (k % 8) + 2 }))}
      </div>
    </div>
  );
}

const any = (v: number, word = 'any') => v < 0 ? word : String (Math.round (v));
const NOTE = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const noteName = (n: number) => `${NOTE[((Math.round (n) % 12) + 12) % 12]}${Math.floor (Math.round (n) / 12) - 1}`;
const num = (v: number) => (Math.round (v * 1000) / 1000).toString ();

// v0.0.995 — one text parameter: typed freely, sent on Enter or when leaving
// the field (the project's rule for text fields), Esc puts the old text back
export function TextParamRow ({ label, value, placeholder, accent, onCommit, onHint, labelNode }: {
  label: string; value: string; placeholder: string; accent: string; onCommit: (t: string) => void;
  onHint?: { onMouseEnter: () => void; onMouseLeave: () => void }; labelNode?: React.ReactNode;
}) {
  const [draft, setDraft] = useState (value);
  const editing = useRef (false);
  useEffect (() => { if (! editing.current) setDraft (value); }, [value]);
  const done = () => { editing.current = false; if (draft !== value) onCommit (draft.trim ()); };
  return (
    <div className="nodrag" onMouseDown={e => e.stopPropagation ()} style={{ display: 'flex', alignItems: 'center', gap: 6 }} {...onHint}>
      {labelNode ?? <span style={{ color: 'var(--text-muted)', minWidth: 60, fontSize: 'var(--fs-label)' }}>{label}</span>}
      <input value={draft} placeholder={placeholder} spellCheck={false} autoCapitalize="off" autoCorrect="off"
        onFocus={() => { editing.current = true; }}
        onChange={e => setDraft (e.target.value)}
        onBlur={done}
        onKeyDown={e => { e.stopPropagation ();
                          if (e.key === 'Enter') (e.target as HTMLInputElement).blur ();
                          if (e.key === 'Escape') { setDraft (value); editing.current = false; (e.target as HTMLInputElement).blur (); } }}
        style={{ flex: 1, minWidth: 0, fontSize: 'var(--fs-value)', fontFamily: "'JetBrains Mono', monospace", padding: '2px 5px',
                 background: 'var(--bg)', color: 'var(--text)', border: `1px solid color-mix(in srgb, ${accent} 45%, var(--border))`, borderRadius: 3, outline: 'none' }} />
    </div>
  );
}

export const HUB_SPECS: Record<string, HubSpec> = {
  'MIDI to Value': {
    title: 'MIDI to Value', accent: 'var(--midi)', msgIdx: 0,
    msgNames: ['CC', 'VEL', 'NOTE', 'BEND', 'AT', 'PROG'],
    msgHints: ['Control change: its value', 'Note velocity (note off = 0): a gate or a level',
               'Note number of each note played', 'Pitch bend (centre = middle of the range)',
               'Channel aftertouch', 'Program change number'],
    params: [
      { idx: 1, label: 'Number',  min: -1, max: 127, step: 1, numbox: true, fmt: v => v < 0 ? 'Any' : String (Math.round (v)), shown: m => m === 0 || m === 1 },
      { idx: 7, label: 'Channel', min: 0,  max: 65535, step: 1, channels: 2 },
    ],
    ranges: [{ lo: 3, hi: 4, inv: 6, label: 'Output' }],
    defaults: [0, -1, 0, 0, 1, 0, 0, 0], roIdx: 5, roLabel: 'Last',
    learn: (ev, v) => {
      const m = Math.round (v[0]);
      const msg = ev.type === 4 ? 0 : ev.type === 2 ? (m === 2 ? 2 : 1) : ev.type === 7 ? 3 : ev.type === 6 ? 4 : ev.type === 5 ? 5 : m;
      return [[0, msg], [7, 1 << (ev.ch - 1)], ...((msg === 0 || msg === 1) ? [[1, ev.d1] as [number, number]] : [])];
    },
    summary: v => {
      const m = Math.round (v[0]), mk = channelMaskOf (v, 7, 2), ch = mk === CH_ALL ? 'any ch' : `ch ${channelText (mk)}`;
      const what = m === 0 ? `CC ${any (v[1])}` : m === 1 ? `vel ${v[1] < 0 ? 'any note' : noteName (v[1])}`
                 : m === 2 ? 'note number' : m === 3 ? 'pitch bend' : m === 4 ? 'aftertouch' : 'program';
      return `${what} · ${ch} → ${num (v[3])}…${num (v[4])}`;
    },
  },
  'Value to MIDI': {
    title: 'Value to MIDI', accent: 'var(--midi)', msgIdx: 0,
    msgNames: ['CC', 'GATE', 'NOTE', 'BEND', 'PROG'],
    msgHints: ['Control change: the value sets the CC value', 'Note gate: crossing Threshold plays the note, back under releases it',
               'Note pitch: the value picks the note (a new one releases the last)', 'Pitch bend (0.5 = centre)', 'Program change'],
    params: [
      { idx: 1, label: 'Number',    min: 0, max: 127, step: 1, numbox: true, fmt: v => String (Math.round (v)), shown: m => m === 0 || m === 1 },
      { idx: 11, label: 'Channel',  min: 0, max: 65535, step: 1, channels: 2 },
      { idx: 5, label: 'Threshold', min: 0, max: 1,   step: 0, fmt: v => v.toFixed (2), shown: m => m === 1 },
      { idx: 6, label: 'Velocity',  min: 1, max: 127, step: 1, fmt: v => String (Math.round (v)), shown: m => m === 1 || m === 2 },
      { idx: 7, label: 'On change only', min: 0, max: 1, step: 1, toggle: true, shown: m => m !== 1 },
      { idx: 8, label: 'Max rate /s', min: 0, max: 100, step: 1, fmt: v => v < 1 ? 'no limit' : String (Math.round (v)) },
    ],
    defaults: [0, 1, 1, 0, 1, 0.5, 100, 1, 50, 0, 0, 0], roIdx: 9, roLabel: 'Last sent',
    ranges: [{ lo: 3, hi: 4, inv: 10, label: 'Input' }],
    learn: (ev, v) => {   // wire a controller into its MIDI In: it learns what to send
      const m = Math.round (v[0]);
      const msg = ev.type === 4 ? 0 : ev.type === 2 ? (m === 2 ? 2 : 1) : ev.type === 7 ? 3 : ev.type === 5 ? 4 : m;
      return [[0, msg], [11, 1 << (ev.ch - 1)], ...((msg === 0 || msg === 1) ? [[1, ev.d1] as [number, number]] : [])];
    },
    summary: v => {
      const m = Math.round (v[0]), mk = channelMaskOf (v, 11, 2), ch = mk === CH_ALL ? 'all ch' : `ch ${channelText (mk)}`;
      const what = m === 0 ? `CC ${Math.round (v[1])}` : m === 1 ? `gate ${noteName (v[1])} @ ${v[5].toFixed (2)}`
                 : m === 2 ? 'note pitch' : m === 3 ? 'pitch bend' : 'program';
      return `${num (v[3])}…${num (v[4])} → ${what} · ${ch}`;
    },
    roFmt: (v, m) => m === 2 ? `${noteName (v)} (${Math.round (v)})` : String (Math.round (v)),
  },
  // v0.0.995 — the OSC side (user: address as a text parameter, float / int in the header)
  'Value to OSC': {
    title: 'Value to OSC', accent: 'var(--osc)', msgIdx: 0,
    msgNames: ['FLOAT', 'INT'],
    msgHints: ['Sent as a float (type tag f) — faders, levels, positions',
               'Sent as an int (type tag i), the mapped value rounded — for receivers that expect one (e.g. X32 / M32 switches, cue or clip numbers)'],
    texts: [{ idx: 0, label: 'Address', placeholder: "empty = the OSC Out Device's", def: '/patchy/value',
              hint: 'Where the message goes, e.g. /mixer/fader1. Empty: the OSC Out Device\'s own address. Sent on Enter or when leaving the field.' }],
    params: [
      { idx: 6, label: 'On change only', min: 0, max: 1, step: 1, toggle: true },
      { idx: 7, label: 'Max rate /s', min: 0, max: 100, step: 1, fmt: v => v < 1 ? 'no limit' : String (Math.round (v)) },
    ],
    defaults: [0, 0, 1, 0, 1, 0, 1, 50, 0], roIdx: 8, roLabel: 'Last sent',
    ranges: [{ lo: 1, hi: 2, inv: 5, label: 'Input' }, { lo: 3, hi: 4, label: 'Output' }],
    summary: (v, t) => `${num (v[1])}…${num (v[2])} → ${(t[0] ?? '/patchy/value') || '(OSC Out address)'} ${num (v[3])}…${num (v[4])} ${Math.round (v[0]) === 1 ? 'int' : 'float'}`,
    roFmt: (v, m) => m === 1 ? String (Math.round (v)) : num (v),
  },
  // v0.0.996 — the MQTT side (user: Home Assistant, Zigbee2MQTT, Tasmota, Shelly a must)
  'Value to MQTT': {
    title: 'Value to MQTT', accent: 'var(--mqtt)', msgIdx: 0,
    msgNames: ['FLOAT', 'INT', 'ON/OFF'],
    msgHints: ['Payload: the number, e.g. 23.5', 'Payload: the mapped value rounded, e.g. 24',
               'Payload: ON when the input (mapped to 0–1) is at or above Threshold, else OFF — switches and relays, Home Assistant style'],
    texts: [{ idx: 0, label: 'Topic', placeholder: "empty = the MQTT Publish node's", def: 'patchy/value',
              hint: 'Where the message goes, e.g. home/livingroom/lamp/set. Empty: the MQTT Publish node\'s own topic. QoS and retain stay on the Publish node. Sent on Enter or when leaving the field.' }],
    params: [
      { idx: 9, label: 'Threshold', min: 0, max: 1, step: 0, fmt: v => v.toFixed (2), shown: m => m === 2 },
      { idx: 6, label: 'On change only', min: 0, max: 1, step: 1, toggle: true },
      { idx: 7, label: 'Max rate /s', min: 0, max: 100, step: 1, fmt: v => v < 1 ? 'no limit' : String (Math.round (v)) },
    ],
    defaults: [0, 0, 1, 0, 1, 0, 1, 50, 0, 0.5], roIdx: 8, roLabel: 'Last sent',
    ranges: [{ lo: 1, hi: 2, inv: 5, label: 'Input' }, { lo: 3, hi: 4, label: 'Output' }],
    summary: (v, t) => {
      const m = Math.round (v[0]), topic = (t[0] ?? 'patchy/value') || '(Publish topic)';
      return m === 2 ? `${num (v[1])}…${num (v[2])} ≥ ${v[9]?.toFixed (2) ?? '0.50'} → ${topic} ON/OFF`
                     : `${num (v[1])}…${num (v[2])} → ${topic} ${num (v[3])}…${num (v[4])} ${m === 1 ? 'int' : 'float'}`;
    },
    roFmt: (v, m) => m === 2 ? (v >= 0.5 ? 'ON' : 'OFF') : m === 1 ? String (Math.round (v)) : num (v),
  },
  // v0.1.1 — the UDP side (user: Text / Float / Int, Field or Byte offset, a Prefix filter)
  'UDP to Value': {
    title: 'UDP to Value', accent: 'var(--udp)', msgIdx: 1,
    msgNames: ['TEXT', 'FLOAT', 'INT'],
    msgHints: ['ASCII numbers, e.g. 0.5 · knob1 0.5; · x=0.3 y=0.4 (Max / Pd netsend, Arduino, Python…). Field picks the nth number',
               'A 32-bit float, from Byte offset — big endian (network order) or little endian',
               'An 8 / 16 / 32-bit integer, signed or not, from Byte offset — big or little endian'],
    texts: [{ idx: 0, label: 'Prefix', placeholder: 'empty = every packet', def: '',
              hint: 'Text only: only packets starting with this word pass, e.g. cc7 takes "cc7 0.5" but not "cc70 0.5". One UDP to Value per prefix lets several values share one port. Sent on Enter or when leaving the field.' }],
    params: [
      { idx: 2, label: 'Field', min: 1, max: 16, step: 1, numbox: true, fmt: v => String (Math.round (v)), shown: m => m === 0 },
      { idx: 3, label: 'Byte offset', min: 0, max: 52, step: 1, numbox: true, fmt: v => String (Math.round (v)), shown: m => m !== 0 },
      { idx: 5, label: 'Int size', min: 0, max: 2, step: 1, choices: ['8', '16', '32'], shown: m => m === 2 },
      { idx: 6, label: 'Signed', min: 0, max: 1, step: 1, toggle: true, labels: ['NO', 'YES'], shown: m => m === 2 },
      { idx: 4, label: 'Byte order', min: 0, max: 1, step: 1, choices: ['BIG', 'LITTLE'], shown: (m, v) => m === 1 || (m === 2 && Math.round (v[5] ?? 0) > 0) },
    ],
    defaults: [0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1, 0], roIdx: 0, roLabel: 'Last',
    ranges: [{ lo: 7, hi: 8, inv: 11, label: 'Input' }, { lo: 9, hi: 10, label: 'Output' }],
    summary: (v, t) => {
      const m = Math.round (v[1]);
      const what = m === 0 ? `${t[0] ? t[0] + ' ' : ''}field ${Math.round (v[2])}`
                 : `${m === 1 ? 'float' : `${['', 'u'][Math.round (v[6]) ? 0 : 1]}int${[8, 16, 32][Math.round (v[5])]}`} @${Math.round (v[3])}`;
      return `${what} ${num (v[7])}…${num (v[8])} → ${num (v[9])}…${num (v[10])}`;
    },
    roFmt: v => num (v),
  },
  'Value to UDP': {
    title: 'Value to UDP', accent: 'var(--udp)', msgIdx: 0,
    msgNames: ['TEXT', 'FLOAT', 'INT'],
    msgHints: ['ASCII: prefix + number + terminator, e.g. cc7 0.250; (; + line end = Pd / Max FUDI)',
               'A 32-bit float — big endian (network order) or little endian',
               'The mapped value rounded, as an 8 / 16 / 32-bit integer (negative: two\'s complement) — big or little endian'],
    texts: [{ idx: 0, label: 'Prefix', placeholder: 'empty = the number alone', def: '',
              hint: 'Text only: a word sent before the number, e.g. cc7 → "cc7 0.500". Sent on Enter or when leaving the field.' }],
    params: [
      { idx: 9, label: 'Decimals', min: 0, max: 6, step: 1, fmt: v => String (Math.round (v)), shown: m => m === 0 },
      { idx: 10, label: 'Terminator', min: 0, max: 3, step: 1, choices: ['NONE', '\\n', ';', ';\\n'], shown: m => m === 0 },
      { idx: 12, label: 'Int size', min: 0, max: 2, step: 1, choices: ['8', '16', '32'], shown: m => m === 2 },
      { idx: 11, label: 'Byte order', min: 0, max: 1, step: 1, choices: ['BIG', 'LITTLE'], shown: (m, v) => m === 1 || (m === 2 && Math.round (v[12] ?? 0) > 0) },
      { idx: 6, label: 'On change only', min: 0, max: 1, step: 1, toggle: true },
      { idx: 7, label: 'Max rate /s', min: 0, max: 100, step: 1, fmt: v => v < 1 ? 'no limit' : String (Math.round (v)) },
    ],
    defaults: [0, 0, 1, 0, 1, 0, 1, 50, 0, 3, 0, 0, 0], roIdx: 8, roLabel: 'Last sent',
    ranges: [{ lo: 1, hi: 2, inv: 5, label: 'Input' }, { lo: 3, hi: 4, label: 'Output' }],
    summary: (v, t) => {
      const m = Math.round (v[0]);
      const what = m === 0 ? `text${t[0] ? ` "${t[0]}"` : ''}` : m === 1 ? 'float' : `int${[8, 16, 32][Math.round (v[12])]}`;
      return `${num (v[1])}…${num (v[2])} → ${num (v[3])}…${num (v[4])} ${what}`;
    },
    roFmt: (v, m) => m === 2 ? String (Math.round (v)) : num (v),
  },
  'MQTT to Value': {
    title: 'MQTT to Value', accent: 'var(--mqtt)', msgIdx: -1,
    msgNames: ['MQTT'], msgHints: ['The payload as a number (ON / true = 1, OFF / false = 0), or one field of a JSON payload (JSON key)'],
    texts: [{ idx: 0, label: 'Topic', placeholder: 'empty = every topic', def: '',
              hint: 'Only messages on this topic pass. Empty: all of them. + = one level (home/+/temp), # = everything below, last (home/#). Sent on Enter or when leaving the field.' },
            // v0.0.998 — JSON payloads (Zigbee2MQTT, Tasmota, Shelly…)
            { idx: 1, label: 'JSON key', placeholder: 'empty = plain payloads', def: '',
              hint: 'For JSON payloads, e.g. {"temperature": 21.5, "humidity": 48}: the field to take — temperature, or sensor.temp for a nested one. Empty: plain payloads only (a number, ON / OFF). The MQTT Monitor shows every field as topic#field. Topic + field must fit in about 55 characters.' }],
    params: [],
    defaults: [0, 0, 1, 0, 1, 0], roIdx: 0, roLabel: 'Last',
    ranges: [{ lo: 1, hi: 2, inv: 5, label: 'Input' }, { lo: 3, hi: 4, label: 'Output' }],
    summary: (v, t) => `${t[0] ? t[0] : 'every topic'}${t[1] ? ` · ${t[1]}` : ''} ${num (v[1])}…${num (v[2])} → ${num (v[3])}…${num (v[4])}`,
    roFmt: v => num (v),
  },
  // v0.1.0 — the Audio side (user: Level / Gate / Band like Audio to DMX; a VCA)
  'Audio to Value': {
    title: 'Audio to Value', accent: 'var(--audio)', msgIdx: 0,
    msgNames: ['LEVEL', 'GATE'],
    msgHints: ['The measured level, 0–1 (after Sensitivity and Damping)',
               '1 while the level is at or above Threshold, back to 0 once it has stayed below it for Hold'],
    params: [
      { idx: 1, label: 'Measure', min: 0, max: 1, step: 1, toggle: true, labels: ['RMS', 'PEAK'] },
      { idx: 2, label: 'Sensitivity', min: -20, max: 60, step: 0, fmt: v => `${v >= 0 ? '+' : ''}${v.toFixed (1)} dB` },
      { idx: 3, label: 'Band', min: 0, max: 1, step: 1, toggle: true, labels: ['WHOLE', 'BAND'] },
      { idx: 4, label: 'Band', min: 20, max: 20000, step: 1, band: 5, shown: (_m, v) => (v[3] ?? 0) >= 0.5 },
      { idx: 6, label: 'Damping', min: 0, max: 500, step: 0, fmt: v => v < 0.5 ? 'none' : `${Math.round (v)} ms` },
      { idx: 7, label: 'Threshold', min: 0, max: 1, step: 0, fmt: v => v.toFixed (2), shown: m => m === 1 },
      { idx: 8, label: 'Hold', min: 0, max: 2000, step: 0, fmt: v => `${Math.round (v)} ms`, shown: m => m === 1 },
    ],
    defaults: [0, 0, 0, 0, 40, 150, 30, 0.3, 50, 0, 1, 0, 0], roIdx: 12, roLabel: 'Level',
    bandGraph: { level: 12, band: 3, lo: 4, hi: 5, sens: 2 },   // v0.1.13 — Audio to DMX's graphic (Pax retired)
    ranges: [{ lo: 9, hi: 10, inv: 11, label: 'Output' }],
    summary: v => `${Math.round (v[1]) === 1 ? 'peak' : 'rms'}${(v[3] ?? 0) >= 0.5 ? ` ${Math.round (v[4])}–${Math.round (v[5])} Hz` : ''}${Math.round (v[0]) === 1 ? ` ≥ ${(v[7] ?? 0.3).toFixed (2)}` : ''} → ${num (v[9])}…${num (v[10])}`,
    roFmt: v => v.toFixed (2),
  },
  'Value to Audio': {
    // v0.1.0 — a VCA only (CV removed, user 2026-12-01: not audio; a Value to CV Pax may come later)
    title: 'Value to Audio', accent: 'var(--audio)', msgIdx: -1,
    msgNames: ['VCA'],
    msgHints: ['The audio input, its volume set by the value (Gain: 0 silent, 1 unchanged, 2 = +6 dB)'],
    params: [
      { idx: 5, label: 'Slew', min: 0, max: 1000, step: 0, fmt: v => v < 0.5 ? 'none' : `${Math.round (v)} ms` },
    ],
    defaults: [0, 1, 0, 0, 1, 10, 0], roIdx: 6, roLabel: 'Gain',
    ranges: [{ lo: 0, hi: 1, inv: 2, label: 'Input' }, { lo: 3, hi: 4, label: 'Gain' }],
    summary: v => `${num (v[0])}…${num (v[1])} → gain ${num (v[3])}…${num (v[4])}`,
    roFmt: v => v.toFixed (2),
  },
  // v0.1.2 — the DMX side (user: one channel per node, 8 / 16-bit, 0–255 → 0–1, on change only, Learn)
  'DMX to Value': {
    title: 'DMX to Value', accent: 'var(--dmx)', msgIdx: 1,
    msgNames: ['8-BIT', '16-BIT'],
    msgHints: ['One DMX channel: 0–255',
               'A coarse / fine pair — Channel and Channel + 1: 0–65535 (moving heads\' pan / tilt)'],
    params: [
      { idx: 2, label: 'Channel', min: 1, max: 512, step: 1, numbox: true, fmt: v => String (Math.round (v)) },
    ],
    defaults: [0, 0, 1, 0, 255, 0, 1, 0, 0], roIdx: 0, roLabel: 'Last',
    ranges: [{ lo: 3, hi: 4, inv: 7, label: 'Input' }, { lo: 5, hi: 6, label: 'Output' }],
    summary: v => `ch ${Math.round (v[2])}${Math.round (v[1]) === 1 ? `+${Math.round (v[2]) + 1}` : ''} ${num (v[3])}…${num (v[4])} → ${num (v[5])}…${num (v[6])}`,
    roFmt: v => String (Math.round (v)),
    dmxLearn: { arm: 8, channel: 2 }, transient: [8],
    onMsg: dmxRescale ([3, 4]),
  },
  // v0.1.2 — into the hub, the mirror of DMX to Value (its 4 original parameters kept)
  'Value to DMX': {
    title: 'Value to DMX', accent: 'var(--dmx)', msgIdx: 4,
    msgNames: ['8-BIT', '16-BIT'],
    msgHints: ['One DMX channel: 0–255',
               'A coarse / fine pair — Channel and Channel + 1: 0–65535 (moving heads\' pan / tilt)'],
    params: [
      { idx: 0, label: 'Channel', min: 1, max: 512, step: 1, numbox: true, fmt: v => String (Math.round (v)) },
    ],
    defaults: [1, 0, 1, 0, 0, 0, 255, 0], roIdx: 3, roLabel: 'DMX',
    ranges: [{ lo: 1, hi: 2, inv: 7, label: 'Input' }, { lo: 5, hi: 6, label: 'Output' }],
    summary: v => `${num (v[1])}…${num (v[2])} → ch ${Math.round (v[0])}${Math.round (v[4]) === 1 ? `+${Math.round (v[0]) + 1}` : ''} ${num (v[5])}…${num (v[6])}`,
    roFmt: v => String (Math.round (v)),
    onMsg: dmxRescale ([5, 6]),
  },
  // v0.1.3 — the Art-Net side: the DMX pair's Pax built for Art-Net (same parameters; Value to Art-Net adds 8 Universe)
  'Art-Net to Value': {
    title: 'Art-Net to Value', accent: 'var(--artnet)', msgIdx: 1,
    msgNames: ['8-BIT', '16-BIT'],
    msgHints: ['One channel of the universe its Art-Net In passes: 0–255',
               'A coarse / fine pair — Channel and Channel + 1: 0–65535 (moving heads\' pan / tilt)'],
    params: [
      { idx: 2, label: 'Channel', min: 1, max: 512, step: 1, numbox: true, fmt: v => String (Math.round (v)) },
    ],
    defaults: [0, 0, 1, 0, 255, 0, 1, 0, 0], roIdx: 0, roLabel: 'Last',
    ranges: [{ lo: 3, hi: 4, inv: 7, label: 'Input' }, { lo: 5, hi: 6, label: 'Output' }],
    summary: v => `ch ${Math.round (v[2])}${Math.round (v[1]) === 1 ? `+${Math.round (v[2]) + 1}` : ''} ${num (v[3])}…${num (v[4])} → ${num (v[5])}…${num (v[6])}`,
    roFmt: v => String (Math.round (v)),
    dmxLearn: { arm: 8, channel: 2 }, transient: [8],
    onMsg: dmxRescale ([3, 4]),
  },
  'Value to Art-Net': {
    title: 'Value to Art-Net', accent: 'var(--artnet)', msgIdx: 4,
    msgNames: ['8-BIT', '16-BIT'],
    msgHints: ['One channel: 0–255',
               'A coarse / fine pair — Channel and Channel + 1: 0–65535 (moving heads\' pan / tilt)'],
    params: [
      { idx: 0, label: 'Channel', min: 1, max: 512, step: 1, numbox: true, fmt: v => String (Math.round (v)) },
      { idx: 8, label: 'Universe', min: 0, max: 32767, step: 1, numbox: true, fmt: v => String (Math.round (v)) },
    ],
    defaults: [1, 0, 1, 0, 0, 0, 255, 0, 0], roIdx: 3, roLabel: 'DMX',
    ranges: [{ lo: 1, hi: 2, inv: 7, label: 'Input' }, { lo: 5, hi: 6, label: 'Output' }],
    summary: v => `${num (v[1])}…${num (v[2])} → u${Math.round (v[8])} ch ${Math.round (v[0])}${Math.round (v[4]) === 1 ? `+${Math.round (v[0]) + 1}` : ''} ${num (v[5])}…${num (v[6])}`,
    roFmt: v => String (Math.round (v)),
    onMsg: dmxRescale ([5, 6]),
  },
  // v0.1.8 — a small, light VU meter (user): audio straight through, Sensitivity + Damping, RMS
  'VU Meter': {
    title: 'VU Meter', accent: 'var(--audio)', msgIdx: 0,
    msgNames: ['STEREO', 'LEFT', 'RIGHT'],
    msgHints: ['Two bars: left and right', 'One bar: the left channel (e.g. a Stereo Splitter\'s left output)', 'One bar: the right channel'],
    params: [
      { idx: 1, label: 'Sensitivity', min: -24, max: 24, step: 0, fmt: v => `${v >= 0 ? '+' : ''}${v.toFixed (1)} dB` },
      { idx: 2, label: 'Damping', min: 10, max: 2000, step: 0, fmt: v => `${Math.round (v)} ms` },
    ],
    defaults: [0, 0, 300, 0, 0], roIdx: 3, roLabel: 'Level',
    ranges: [],
    summary: v => `RMS · ${v[1] >= 0 ? '+' : ''}${(v[1] ?? 0).toFixed (1)} dB · ${Math.round (v[2] ?? 300)} ms`,
    meter: { l: 3, r: 4 },
  },
  // v0.1.4 — the DMX ↔ Art-Net bridges: the whole universe as-is (user: "A"), a readout of the active channels; coloured / filed by source
  'DMX to Art-Net': {
    title: 'DMX to Art-Net', accent: 'var(--dmx)', msgIdx: -1,
    msgNames: ['BRIDGE'],
    msgHints: ['The whole DMX universe → Art-Net, channel n → channel n'],
    params: [
      { idx: 1, label: 'Universe', min: 0, max: 32767, step: 1, numbox: true, fmt: v => String (Math.round (v)) },
    ],
    defaults: [0, 0], roIdx: 0, roLabel: 'Active',
    ranges: [],
    summary: v => `512 ch → universe ${Math.round (v[1])}`,
    roFmt: v => `${Math.round (v)} / 512`,
  },
  'Art-Net to DMX': {
    title: 'Art-Net to DMX', accent: 'var(--artnet)', msgIdx: -1,
    msgNames: ['BRIDGE'],
    msgHints: ['The whole Art-Net universe (the one its Art-Net In passes) → DMX, channel n → channel n'],
    params: [],
    defaults: [0], roIdx: 0, roLabel: 'Active',
    ranges: [],
    summary: () => '512 ch → DMX',
    roFmt: v => `${Math.round (v)} / 512`,
  },
  'OSC to Value': {
    title: 'OSC to Value', accent: 'var(--osc)', msgIdx: -1,
    msgNames: ['OSC'], msgHints: ['The first number of each message (int or float)'],
    texts: [{ idx: 0, label: 'Address', placeholder: 'empty = every address', def: '',
              hint: 'Only messages to this address pass. Empty: all of them. * = any characters, ? = one character (e.g. /fader*, /ch/??/mix). Sent on Enter or when leaving the field.' }],
    params: [],
    defaults: [0, 0, 1, 0, 1, 0], roIdx: 0, roLabel: 'Last',
    ranges: [{ lo: 1, hi: 2, inv: 5, label: 'Input' }, { lo: 3, hi: 4, label: 'Output' }],
    summary: (v, t) => `${t[0] ? t[0] : 'every address'} ${num (v[1])}…${num (v[2])} → ${num (v[3])}…${num (v[4])}`,
    roFmt: v => num (v),
  },
};

export default function ValueHubNode ({ id, data, selected }: NodeProps) {
  perfCount ('render ValueHubNode');   // v0.0.994 — overlay: how often it re-renders
  const d = data as any;
  const spec = HUB_SPECS[d.paxName as string];
  const { setHint } = useContext (HintContext);
  const { collapsed, toggleCollapsed } = useNodeCollapsed (id, d._forceCollapsed);
  const { disabled, toggleDisabled }   = useNodeDisabled (id, d.disabled);
  const [showSettings, setShowSettings] = useState (() => _settingsOpen.get (id) ?? false);
  const [vals, setVals] = useState<number[]> (spec?.defaults ?? []);
  // v0.0.994 — the live "last" value is written straight into the DOM (it
  // re-rendered the whole node on every push)
  const ro    = useRef<number | null> (null);
  const roEl  = useRef<HTMLSpanElement | null> (null);
  const msgRef = useRef (0);
  const roText = () => ro.current === null ? '—' : (spec?.roFmt ? spec.roFmt (ro.current, msgRef.current) : String (Math.round (ro.current)));
  const paintRo = () => { if (roEl.current) roEl.current.textContent = roText (); };
  const valsRef = useRef<number[]> (vals);
  valsRef.current = vals;
  // v0.0.995 — text parameters (saved after the numbers, PaxSettings.ts)
  const [texts, setTexts] = useState<string[]> (() => paxTexts (d.paxName, d.settingsJson));
  const textsRef = useRef<string[]> (texts);
  textsRef.current = texts;
  const save = (v: number[], t: string[] = textsRef.current) => Bridge.setNodeSettings (id, withTexts (v, t));
  // v0.0.992 — Learn (as in Channel Filter): the next event at the MIDI input
  const learn = useMidiLearn<'num'> (id, (_t, ev) => {
    if (! spec?.learn) return;
    const next = [...valsRef.current];
    for (const [i, v] of spec.learn (ev, valsRef.current)) { next[i] = v; Bridge.setPaxParameter (id, i, v); }
    setVals (next);
    save (next);
    Bridge.commitNodeSettings (id);
  });

  // v0.1.2 — DMX Learn (see HubSpec.dmxLearn): armed = the channel at arm time
  const dmxArmed = useRef<number | null> (null);
  const dmxTimer = useRef<ReturnType<typeof setTimeout> | null> (null);
  const [dmxLearning, setDmxLearning] = useState (false);
  const stopDmxLearn = (cancel: boolean) => {
    if (dmxTimer.current) { clearTimeout (dmxTimer.current); dmxTimer.current = null; }
    if (cancel && spec?.dmxLearn) Bridge.setPaxParameter (id, spec.dmxLearn.arm, 0);
    dmxArmed.current = null;
    setDmxLearning (false);
  };
  const toggleDmxLearn = () => {
    if (! spec?.dmxLearn) return;
    if (dmxArmed.current !== null) { stopDmxLearn (true); return; }
    dmxArmed.current = valsRef.current[spec.dmxLearn.channel] ?? 1;
    Bridge.setPaxParameter (id, spec.dmxLearn.arm, 1);
    setDmxLearning (true);
    dmxTimer.current = setTimeout (() => stopDmxLearn (true), 10000);   // gives up after 10 s, as MIDI Learn
  };
  useEffect (() => () => { if (dmxTimer.current) clearTimeout (dmxTimer.current); }, []);

  // restore (mount, undo / redo): pad missing entries with their default
  useEffect (() => {
    if (! spec) return;
    let raw: number[] | null = null;
    try { raw = d.settingsJson ? JSON.parse (d.settingsJson) as number[] : null; } catch { raw = null; }
    const v = spec.defaults.map ((def, i) => (raw && typeof raw[i] === 'number') ? raw[i] : def);
    setVals (v);
    v.forEach ((x, i) => { if (i !== spec.roIdx && ! spec.transient?.includes (i)) Bridge.setPaxParameter (id, i, x); });
    // v0.1.2 — DMX Learn: the Pax live-syncs the channel it learned → disarm
    if (spec.dmxLearn && dmxArmed.current !== null && v[spec.dmxLearn.channel] !== dmxArmed.current) stopDmxLearn (false);
    const t = paxTexts (d.paxName, d.settingsJson);
    setTexts (t);
    t.forEach ((x, k) => Bridge.setPaxText (id, k, x));
  }, [d.settingsJson]);   // eslint-disable-line react-hooks/exhaustive-deps

  // the read-only "last" value, live
  useEffect (() => Bridge.onPortActivity ((entries: any[]) => {
    const e = entries.find (x => x.id === id);
    const r = e?.paxReadOnly?.find ((p: any) => p.index === spec?.roIdx);
    if (r && ro.current !== r.value) { ro.current = r.value; paintRo (); }
  }), [id, spec?.roIdx]);

  const setParam = useCallback ((idx: number, v: number, commit: boolean) => {
    setVals (prev => {
      const next = [...prev]; next[idx] = v;
      save (next);
      return next;
    });
    Bridge.setPaxParameter (id, idx, v);
    if (commit) Bridge.commitNodeSettings (id);
  }, [id]);

  const setText = (k: number, t: string) => {
    const next = (spec?.texts ?? []).map (x => textsRef.current[x.idx] ?? x.def); next[k] = t;
    textsRef.current = next;
    setTexts (next);
    Bridge.setPaxText (id, k, t);
    save (valsRef.current, next);
    Bridge.commitNodeSettings (id);
  };

  if (! spec) return null;
  const msg    = spec.msgIdx < 0 ? 0 : Math.round (vals[spec.msgIdx] ?? 0);
  msgRef.current = msg;
  const n      = spec.msgNames.length;
  // v0.0.992 — the converter colour, as in the sidebar (user), not the protocol's
  const accent = detectPaxTheme (d.ports ?? [], d.paxName ? _paxInfoMap.get (d.paxName)?.colourCategory : undefined).accent;
  const customName: string = d.customName ?? '';
  const ports  = (d.ports ?? []) as { id: string; label: string; direction?: string }[];
  const isIn   = (p: { id: string }) => p.id.endsWith ('_in');
  const colourOf = (p: { id: string; label: string }) => /audio/i.test (p.id + p.label) ? portColour ('audio') :   // v0.1.0 — dim like Splitter / Level / Amp; lit by the audio RMS (user)
                 /midi/i.test (p.label) ? 'var(--midi)' : /osc/i.test (p.label) ? 'var(--osc)'
                 : /mqtt/i.test (p.label) ? 'var(--mqtt)' : /udp/i.test (p.label) ? 'var(--udp)' : /artdmx/i.test (p.label) ? 'var(--artnet)' : /dmx/i.test (p.label) ? 'var(--dmx)' : 'var(--value)';
  const ins = ports.filter (isIn), outs = ports.filter (p => ! isIn (p));

  const resetAll = () => {
    setVals (spec.defaults);
    const t0 = (_paxInfoMap.get (d.paxName)?.textParams ?? []).map (t => t.defaultValue);
    setTexts (t0);
    t0.forEach ((x, k) => Bridge.setPaxText (id, k, x));
    save (spec.defaults, t0);
    spec.defaults.forEach ((x, i) => { if (i !== spec.roIdx && ! spec.transient?.includes (i)) Bridge.setPaxParameter (id, i, x); });
    Bridge.commitNodeSettings (id);
  };

  return (
    <div style={{
      display: 'inline-block', minWidth: 220, background: 'var(--surface)',
      border: `1px solid ${selected ? accent : 'var(--border)'}`,
      borderRadius: 'var(--radius)', fontFamily: "'JetBrains Mono', monospace",
      filter: disabled ? 'grayscale(0.8) opacity(0.55)' : 'none', transition: 'filter .15s', position: 'relative',
    }}>
      {ins.map ((p, i)  => <NodeHandle key={p.id} nodeId={id} portId={p.id} label={p.label} direction="in"  colour={colourOf (p)} index={i} total={ins.length}  anchor="label" />)}
      {outs.map ((p, i) => <NodeHandle key={p.id} nodeId={id} portId={p.id} label={p.label} direction="out" colour={colourOf (p)} index={i} total={outs.length} anchor="label" />)}

      <div style={headerBarStyle (collapsed, accent)}   /* v0.1.10 — shared header look (was 4/8, accent-tinted line) */
           onDoubleClick={toggleCollapsed}>
        <NodeCollapseArrow collapsed={collapsed} accent={accent} />
        <div style={{ flex: 1, minWidth: 0 }}>
          <EditableTitle display={customName || spec.title} value={customName} placeholder={spec.title}
            onCommit={commitModelName (id)}
            textStyle={headerTitleStyle (accent)} />
        </div>
        {/* message selector — click: next, ⇧-click: previous. None for a fixed input (OSC / MQTT to Value): the title says it (user, v0.0.998) */}
        {spec.msgIdx >= 0 && <div className="nodrag" onDoubleClick={e => e.stopPropagation ()}
          onClick={e => { e.stopPropagation (); const to = (msg + (e.shiftKey ? n - 1 : 1)) % n;
                          for (const [i, x] of spec.onMsg?.(msg, to, valsRef.current) ?? []) setParam (i, x, false);   // v0.1.2
                          setParam (spec.msgIdx, to, true); }}
          onMouseEnter={() => setHint ({ title: `Message: ${spec.msgNames[msg]}`,
                                         body: `${spec.msgHints[msg]}. Click: next type, ⇧-click: previous (${spec.msgNames.join (' · ')}).` })}
          onMouseLeave={() => setHint (null)}
          style={{ fontSize: 'var(--fs-value)', fontWeight: 700, padding: '1px 6px', borderRadius: 3, minWidth: 30, textAlign: 'center',
                   userSelect: 'none', cursor: 'pointer', background: accent, color: '#000' }}>
          {spec.msgNames[msg]}
        </div>}
        <div onDoubleClick={e => e.stopPropagation ()}>
          <NodeHeaderButton onClick={toggleDisabled} active={! disabled} activeAccent={accent}
            onHint={{ onMouseEnter: () => setHint ({ title: 'Disable / Enable Node', body: 'A disabled converter sends nothing.' }), onMouseLeave: () => setHint (null) }}>
            <Power size={HEADER_ICON} />
          </NodeHeaderButton>
        </div>
        <div onDoubleClick={e => e.stopPropagation ()}>
          <NodeHeaderButton onClick={() => setShowSettings (v => { const next = ! v; _settingsOpen.set (id, next); return next; })}
            active={showSettings} activeAccent={accent}
            onHint={{ onMouseEnter: () => setHint ({ title: 'Settings', body: spec.meter ? 'Sensitivity and Damping (the RMS window).' : `${spec.title}: ${spec.title.includes ('OSC') ? 'address, ' : spec.title.includes ('MQTT') ? 'topic, ' : 'number, channel, '}ranges${spec.title.startsWith ('Value') ? ', rate' : ''}.` }), onMouseLeave: () => setHint (null) }}>
            <Settings size={HEADER_ICON} />
          </NodeHeaderButton>
        </div>
        <div onDoubleClick={e => e.stopPropagation ()}>
          <NodeHeaderButton onClick={() => Bridge.removeNode (id)}
            onHint={{ onMouseEnter: () => setHint ({ title: 'Delete node', body: 'Remove this node.' }), onMouseLeave: () => setHint (null) }}>
            <X size={HEADER_ICON} color="var(--text-muted)" />
          </NodeHeaderButton>
        </div>
      </div>

      {! collapsed && (
        <div style={{ padding: '8px 12px', display: 'flex', flexDirection: 'column', alignItems: 'center', gap: 3 }}>
          {spec.meter ? (<>
            {/* v0.1.8 — VU Meter: the bar graph is the body; ports level with it */}
            <div data-port-anchor="label" style={{ width: '100%', minWidth: 140 }}>
              <VuMeter nodeId={id} l={spec.meter.l} r={spec.meter.r} bars={msg === 0 ? 2 : 1} />
            </div>
            <div style={{ fontSize: 'var(--fs-label)', color: 'var(--text-muted)', whiteSpace: 'nowrap' }}>{spec.summary (vals, texts)}</div>
          </>) : spec.bandGraph ? (<>
            {/* v0.1.13 — Audio to Value: Audio to DMX's graphic (user), always visible; ports level with it */}
            <div data-port-anchor="label" style={{ width: '100%' }}>
              <BandGraph nodeId={id} levelIdx={spec.bandGraph.level} band={(vals[spec.bandGraph.band] ?? 0) >= 0.5}
                bandLow={vals[spec.bandGraph.lo] ?? 40} bandHigh={vals[spec.bandGraph.hi] ?? 150}
                sensitivityDb={vals[spec.bandGraph.sens] ?? 0} color={accent} />
            </div>
            <div style={{ fontSize: 'var(--fs-label)', color: 'var(--text-muted)', whiteSpace: 'nowrap' }}>
              {spec.summary (vals, texts)} · {spec.roLabel}: <span ref={el => { roEl.current = el; paintRo (); }} style={{ color: accent }} />
            </div>
          </>) : (<>
          <div data-port-anchor="label" style={{ fontSize: 'var(--fs-value)', color: 'var(--text-dim)', whiteSpace: 'nowrap' }}>{spec.summary (vals, texts)}</div>
          <div style={{ fontSize: 'var(--fs-label)', color: 'var(--text-muted)' }}>
            {spec.roLabel}: <span ref={el => { roEl.current = el; paintRo (); }} style={{ color: accent }} />
          </div>
          </>)}
        </div>
      )}

      {showSettings && ! collapsed && (
        <div style={settingsPanelStyle}>
          <SettingsPanelHeader title={spec.title.toUpperCase ()} onReset={resetAll}
            onClose={() => { _settingsOpen.set (id, false); setShowSettings (false); }} />
          {/* v0.0.992 — one row per setting, separated by a line (user); the ranges last */}
          {[
            ...(spec.texts ?? []).map (t => (
              <TextParamRow key={`t${t.idx}`} label={t.label} value={texts[t.idx] ?? t.def} placeholder={t.placeholder} accent={accent}
                onCommit={v => setText (t.idx, v)}
                onHint={{ onMouseEnter: () => setHint ({ title: t.label, body: t.hint }), onMouseLeave: () => setHint (null) }} />
            )),
            ...spec.params.filter (p => ! p.shown || p.shown (msg, vals)).map (p => p.band !== undefined ? (
              <div key={p.idx} className="nodrag" onMouseDown={e => e.stopPropagation ()}>
                <div style={{ color: 'var(--text-muted)', fontSize: 'var(--fs-label)', marginBottom: 2 }}>
                  {p.label} <span style={{ color: accent }}>{Math.round (vals[p.idx] ?? spec.defaults[p.idx])}–{Math.round (vals[p.band] ?? spec.defaults[p.band])} Hz</span>
                </div>
                <FreqBandDual bandLow={vals[p.idx] ?? spec.defaults[p.idx]} bandHigh={vals[p.band] ?? spec.defaults[p.band]} zoomMin={20} zoomMax={20000} log color={accent}
                  onBandChange={(which, v) => {   // one edge pushes the other (≥ 1 Hz apart)
                    const lo0 = vals[p.idx] ?? spec.defaults[p.idx], hi0 = vals[p.band as number] ?? spec.defaults[p.band as number];
                    if (which === 'low') { const lo = Math.max (20, Math.min (v, 19999)); setParam (p.idx, lo, false); if (hi0 < lo + 1) setParam (p.band as number, lo + 1, false); }
                    else                 { const hi = Math.min (20000, Math.max (v, 21));  setParam (p.band as number, hi, false); if (lo0 > hi - 1) setParam (p.idx, hi - 1, false); }
                  }}
                  onBandSet={(lo, hi) => { setParam (p.idx, lo, false); setParam (p.band as number, hi, false); }}
                  onCommit={() => Bridge.commitNodeSettings (id)} />
              </div>
            ) : p.channels !== undefined ? (
              <ChannelButtons key={p.idx} mask={channelMaskOf (vals, p.idx, p.channels)} accent={accent}
                onPick={m => setParam (p.idx, m, true)} />
            ) : p.numbox ? (
              <div key={p.idx} className="nodrag" style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                <span style={{ color: 'var(--text-muted)', minWidth: 60, fontSize: 'var(--fs-label)' }}>{p.label}</span>
                <ValueBox value={vals[p.idx] ?? spec.defaults[p.idx]} min={p.min} max={p.max} step={1} accent={accent}
                  format={p.fmt ?? num} onLive={v => setParam (p.idx, Math.round (v), false)}
                  onCommit={v => { setParam (p.idx, Math.round (v), false); Bridge.commitNodeSettings (id); }}
                  width={40} style={{ ...readoutBoxStyle (accent), textAlign: 'center' }} />
                {spec.learn && <LearnButton armed={learn.target === 'num'} onClick={() => learn.start ('num')} accent={accent}
                                            what="the message type, number and channel" />}
                {spec.dmxLearn && <LearnButton armed={dmxLearning} onClick={toggleDmxLearn} accent={accent}
                                               what="the channel — move a fader on your DMX console" />}
              </div>
            ) : p.choices ? (
              <div key={p.idx} className="nodrag" style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                <span style={{ color: 'var(--text-muted)', minWidth: 60, fontSize: 'var(--fs-label)' }}>{p.label}</span>
                <div style={{ display: 'flex', gap: 3 }}>
                  {p.choices.map ((c, ci) => {
                    const on = Math.round (vals[p.idx] ?? spec.defaults[p.idx]) === ci;
                    return (
                      <div key={ci} onClick={() => setParam (p.idx, ci, true)}
                        style={{ fontSize: 'var(--fs-value)', padding: '1px 6px', borderRadius: 3, cursor: 'pointer',
                                 background: on ? accent : 'var(--surface)', color: on ? '#000' : 'var(--text-muted)', border: `1px solid ${accent}` }}>
                        {c}
                      </div>
                    );
                  })}
                </div>
              </div>
            ) : p.toggle ? (
              <div key={p.idx} className="nodrag" style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                <span style={{ color: 'var(--text-muted)', minWidth: 60, fontSize: 'var(--fs-label)' }}>{p.label}</span>
                <div onClick={() => setParam (p.idx, (vals[p.idx] ?? 0) >= 0.5 ? 0 : 1, true)}
                  style={{ fontSize: 'var(--fs-value)', padding: '1px 8px', borderRadius: 3, cursor: 'pointer',
                           background: (vals[p.idx] ?? 0) >= 0.5 ? accent : 'var(--surface)',
                           color: (vals[p.idx] ?? 0) >= 0.5 ? '#000' : 'var(--text-muted)', border: `1px solid ${accent}` }}>
                  {(vals[p.idx] ?? 0) >= 0.5 ? (p.labels?.[1] ?? 'ON') : (p.labels?.[0] ?? 'OFF')}
                </div>
              </div>
            ) : (
              <SliderRow key={p.idx} label={p.label} value={vals[p.idx] ?? spec.defaults[p.idx]} min={p.min} max={p.max} step={p.step}
                format={p.fmt ?? num} color={accent}
                onChange={v => setParam (p.idx, v, false)}
                onDoubleClick={() => setParam (p.idx, spec.defaults[p.idx], false)}
                onCommit={() => Bridge.commitNodeSettings (id)} />
            )),
            ...(spec.ranges ?? []).map (r => (
              <RangeDual key={`r${r.lo}`} label={r.label} lo={vals[r.lo] ?? spec.defaults[r.lo]} hi={vals[r.hi] ?? spec.defaults[r.hi]}
                inverted={r.inv !== undefined && (vals[r.inv] ?? 0) >= 0.5} accent={accent}
                onChange={(w, v) => setParam (w === 'lo' ? r.lo : r.hi, v, false)}
                onSet={(lo, hi) => { setParam (r.lo, lo, false); setParam (r.hi, hi, false); }}
                onInvert={r.inv === undefined ? undefined : () => { const iv = r.inv as number; setParam (iv, (vals[iv] ?? 0) >= 0.5 ? 0 : 1, true); }}
                onCommit={() => Bridge.commitNodeSettings (id)} />
            )),
          ].map ((row, k, all) => (
            <div key={k} style={{ padding: '5px 0', borderBottom: k < all.length - 1 ? '1px solid var(--border)' : 'none' }}>{row}</div>
          ))}
        </div>
      )}
    </div>
  );
}

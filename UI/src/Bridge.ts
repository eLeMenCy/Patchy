/**
 * Bridge.ts
 * Typed façade over the JUCE WebView native integration.
 *
 * JUCE 8 injects `window.__JUCE__.backend` with:
 *   __JUCE__.backend.emitEvent(eventId, payload)  – send JS→C++
 *
 * We expose `window.__bridge.onGraphUpdate(json)` for C++→JS.
 */

import { perfStart, perfEnd } from './Perf';   // v0.0.994

// v0.0.930 — a wrap: several nodes shown as one box (UI / project only)
export interface RawWrap {
  id:      string;
  name:    string;
  nodeIds: string[];
  ports:   string[];   // inner handle ids shown on the folded face
  x:       number;
  y:       number;
  open:    boolean;
  pins?:   RawWrapPin[];   // v0.0.932 — Pax controls pinned on the box, in order
}

// v0.0.932 — parameter `index` of member `nodeId`, shown as `label` ('' = default)
export interface RawWrapPin { nodeId: string; index: number; label: string; }

export interface GraphState {
  nodes:         RawNode[];
  connections:   RawConnection[];
  wraps?:        RawWrap[];   // v0.0.930
  viewportX?:    number;
  viewportY?:    number;
  viewportZoom?: number;
  trackName?:    string;   // v0.0.960 — the DAW track (plugin), for the virtual MIDI port names
}

// v0.0.960 — virtual MIDI ports: device id "virtual:X"; the name other apps see
let _trackName = '';
export const virtualPortNumber = (deviceId?: string) =>
  deviceId && deviceId.startsWith('virtual:') ? parseInt(deviceId.slice(8), 10) || 0 : 0;
/** isInNode: a MIDI In node (other apps send to its "Vout"). Same rule as VirtualMidiPorts.h. */
export const virtualPortName = (isInNode: boolean, x: number) => {
  const track = _trackName.trim().replace(/[:/\\]/g, ' ').slice(0, 40).trim();
  return `Patchy ${track ? track + ' ' : ''}${isInNode ? 'Vout-' : 'Vin-'}${x}`;
};

export interface RawNode {
  id: string;
  label: string;
  nodeType: number;  // 1-4 built-in, higher = Pax
  paxName?: string;
  settingsJson?: string;   // serialised UI settings blob
  x: number;
  y: number;
  ports: RawPort[];
  selectedDeviceId?: string;
  disabled?: boolean;   // Disable/Enable feature, 2026-09-12
  customName?: string;  // Phase 6 persistent rename, 2026-09-25 — empty/absent = default title
}

export interface RawPort {
  id: string;
  label: string;
  type: 'midi' | 'audio' | 'osc' | 'dmx' | 'mqtt' | 'udp' | 'value';
  direction: 'input' | 'output';
}

export interface RawConnection {
  id: string;
  sourceNodeId: string;
  sourcePortId: string;
  targetNodeId: string;
  targetPortId: string;
}

// ── Port activity types ───────────────────────────────────────────────────────
export interface PortActivityEntry {
  id:      string;    // nodeId
  midi:    number;    // event count (0 = inactive)
  paxMidi?: number;   // v0.1.14 — a Pax's own MIDI output events (its MIDI port flashes on these only)
  sent?:   number;    // v0.1.11 — MIDI Out device: events that passed its channel filter (header flash)
  l:       number;    // audio RMS left  ×1000
  r:       number;    // audio RMS right ×1000
  portRms: number[];  // per-output-port RMS ×1000 for multi-port nodes
  notes:   string;    // "status,note status,note ..." for keyboard nodes
  bytes:   number;    // bytes received since last push (UDP In only, 0 otherwise)
  portInUse?: number; // v0.0.916 — UDP/OSC/ArtNet In: port that can't be bound, 0 = fine
  dmxStatus?: number; // v0.0.916 — DMX In/Out: 0 fine, 1 in use, 2 can't open, 3 half-duplex conflict
  isMk2:   boolean;  // true if Enttec Pro Mk2 detected (DMX nodes only)
  dmxValue: number;  // current DMX channel level ×1000, for gradual intensity rendering (0 if not a DMX node)
  paxReadOnly: { index: number; value: number }[];  // live values for this node's read-only parameters (see PaxAPI.h's PAX_isParameterReadOnly), empty for every node except a Pax that has at least one
  genericValuePortValues: number[];  // current value of each declared generic ("Value" edge) output port, in the same order this node's own Value-classified ports appear in its own `ports` array — Phase 5's live readout-on-hover feature, empty for every node except a Pax with at least one generic Value output
  inChMask:  number;  // MidiChMatrixNode only — bitmask, one bit per input channel (1-16) that had any activity since the last poll, 0 for every other node
  outChMask: number;  // MidiChMatrixNode only — bitmask, one bit per output channel that genuinely emitted a message since the last poll, 0 for every other node
  // v0.0.926 — MidiMorpherNode only: events matched / passed / blocked since
  // the last poll, and the last morph packed as a decimal string (see
  // MidiMorpherNode::packMorph — decode with BigInt).
  morph?: { m: number; p: number; b: number; last: string };
  // v0.0.929 — generic MIDI Learn: the event a node just captured (decimal
  // string, see Learn.ts decodeLearned), absent when none.
  learned?: string;
}
type PortActivityCallback = (entries: PortActivityEntry[]) => void;
const _portActivitySubscribers: PortActivityCallback[] = [];

// ── Audio monitor types ───────────────────────────────────────────────────────
export interface AudioSnapshot {
  nodeId: string;
  sr:     number;   // sample rate
  n:      number;   // number of display samples
  l:      string;   // comma-separated integers (value × 1000)
  r:      string;
}
type AudioSnapshotCallback = (snapshots: AudioSnapshot[]) => void;
const _audioSnapshotSubscribers: AudioSnapshotCallback[] = [];

// ── Audio player types ──────────────────────────────────────────────────────
export interface AudioPlayerFileLoaded {
  nodeId: string;
  success: boolean;
  fileName?: string;
  filePath?: string;
  peaks?: number[];          // flat [min0, max0, min1, max1, ...] pairs
  numSamples?: number;
  sourceSampleRate?: number;
}
type AudioPlayerFileLoadedCallback = (result: AudioPlayerFileLoaded) => void;
const _audioPlayerFileLoadedSubscribers: AudioPlayerFileLoadedCallback[] = [];

export interface AudioPlayerStatus {
  nodeId: string;
  fraction: number;   // playhead position, 0.0-1.0
  playing: boolean;
}
type AudioPlayerStatusCallback = (statuses: AudioPlayerStatus[]) => void;
const _audioPlayerStatusSubscribers: AudioPlayerStatusCallback[] = [];

// v0.0.954 — MIDI File Player: 30 Hz status, `file` only after a (re)load or a request
export interface MidiFilePlayerTrack { name: string; channels: number[]; notes: number }
export interface MidiFilePlayerFileInfo {
  fileName?: string; filePath?: string; fileBpm?: number; seconds?: number;
  demo?: boolean;   // v0.0.955 — the built-in demo (no file set)
  tracks?: MidiFilePlayerTrack[];
}
export interface MidiFilePlayerStatus {
  nodeId: string; fraction: number; playing: boolean; bpm: number; host: boolean;
  file?: MidiFilePlayerFileInfo;
}
type MidiFilePlayerStatusCallback = (statuses: MidiFilePlayerStatus[]) => void;
const _midiFilePlayerStatusSubscribers: MidiFilePlayerStatusCallback[] = [];

// ── Monitor types ─────────────────────────────────────────────────────────────
export interface RawMidiMonitorEvent {
  ts: number;   // timestamp ms
  sn: string;   // source node id
  sd: string;   // source device name
  st: number;   // status byte
  d1: number;   // data byte 1
  d2: number;   // data byte 2
}
export interface MidiMonitorBatch {
  nodeId: string;
  events: RawMidiMonitorEvent[];
}
type MidiMonitorCallback = (batches: MidiMonitorBatch[]) => void;

// ── OSC Monitor types ──────────────────────────────────────────────────────────
export interface RawOscMonitorEvent {
  ts: number;   // timestamp ms
  sn: string;   // source node label
  ad: string;   // OSC address
  tt: string;   // type tags (e.g. "ffi")
  ar: string;   // formatted args display (e.g. "0.7500  42  hello")
  by: number;   // byte count
}
export interface OscMonitorBatch {
  nodeId: string;
  events: RawOscMonitorEvent[];
}
type OscMonitorCallback = (batches: OscMonitorBatch[]) => void;
const _oscMonitorSubscribers: OscMonitorCallback[] = [];

// ── UDP Monitor types ──────────────────────────────────────────────────────────
export interface RawUdpMonitorEvent {
  ts: number;   // timestamp ms
  sn: string;   // source node label
  ip: string;   // sender IP (empty if unknown — fallback path)
  pt: number;   // sender port
  by: number;   // byte count
  hx: string;   // hex preview, uppercase, no spaces (e.g. "48656C6C6F")
}
export interface UdpMonitorBatch {
  nodeId: string;
  events: RawUdpMonitorEvent[];
}
type UdpMonitorCallback = (batches: UdpMonitorBatch[]) => void;
const _udpMonitorSubscribers: UdpMonitorCallback[] = [];

// ── MQTT Monitor types ─────────────────────────────────────────────────────────
export interface RawMqttMonitorEvent {
  ts: number;   // timestamp ms
  tp: string;   // topic
  pl: string;   // payload, formatted numeric text (e.g. "23.500000")
}
export interface MqttMonitorBatch {
  nodeId: string;
  events: RawMqttMonitorEvent[];
}
type MqttMonitorCallback = (batches: MqttMonitorBatch[]) => void;
const _mqttMonitorSubscribers: MqttMonitorCallback[] = [];

type GraphUpdateCallback  = (state: GraphState)   => void;
type MidiDevicesCallback  = (devices: MidiDeviceList) => void;

export interface MidiDeviceInfo  { id: string; name: string; }
export interface MidiDeviceList  {
  midiOutDevices: MidiDeviceInfo[];
  midiInDevices:  MidiDeviceInfo[];
}
export interface AudioDeviceInfo { id: string; name: string; dawHost?: boolean; channelCount?: number; }
export interface AudioDeviceList {
  audioOutDevices: AudioDeviceInfo[];
  audioInDevices:  AudioDeviceInfo[];
}
type PaxListCallback   = (pax: PaxInfo[]) => void;

export interface PaxParamInfo {
  index:        number;
  name:         string;
  min:          number;
  max:          number;
  defaultValue: number;
  step:         number;   // 0=continuous, 1=integer, etc.
  readOnly?:    boolean;  // true = live display, no editable control (see PaxAPI.h's PAX_isParameterReadOnly)
  text?:        number;   // v0.0.995 — wrap panels only: this row is text parameter #text (not a number)
}

// v0.0.995 — a Pax text parameter (OSC address, filter, MQTT topic…), PaxAPI.h
export interface PaxTextParamInfo {
  index:        number;
  name:         string;
  defaultValue: string;
  maxLength:    number;
}

// ── DAW context (shared via React context, not Bridge) ───────────────────────
// isStandalone and dawLoopbackEnabled are managed in App.tsx via React context

export interface SpectrumBand  { lo: number; hi: number; }
export interface SpectrumSnapshot {
  id:    string;
  sr:    number;
  mags:  number[];   // 64 magnitude bins ×1000
  bands: SpectrumBand[];
}
type SpectrumCallback = (snaps: SpectrumSnapshot[]) => void;
const _spectrumSubscribers: SpectrumCallback[] = [];

export interface AudioSettings {
  sampleRate:           number;
  bufferSize:           number;
  muteFeedback:         boolean;
  availableSampleRates: number[];
  availableBufferSizes: number[];
}

export interface FileState {
  fileName: string;
  hasFile:  boolean;
  unsaved?: boolean;   // v0.0.968 — Standalone: edited since the last save / open
}

export interface UndoState {
  canUndo: boolean;
  canRedo: boolean;
}

/** A self-contained graph fragment ready to be placed on the canvas.
 *  Node positions are relative to the fragment's own bounding box origin.
 *  All IDs have already been remapped to fresh UUIDs by C++. */
export interface FragmentData {
  nodes:       RawNode[];
  connections: RawConnection[];
  /** Bounding box size of the fragment (flow units) — used for ghost sizing */
  width:  number;
  height: number;
  /** v0.0.938 — the wraps whose nodes are all in the fragment (positions relative too) */
  wraps?: RawWrap[];
}

// v0.0.938 — one saved wrap in the library (~/Documents/Patchy/Wraps)
export interface WrapLibraryItem { file: string; name: string; nodes?: number; factory?: boolean; }   // v0.1.5 — factory: built into Patchy, read-only
// v0.0.939 — + the folder it comes from (Preferences)
export interface WrapLibraryState { folder: string; isDefault: boolean; items: WrapLibraryItem[]; unreachable?: string; factory?: WrapLibraryItem[]; }
type WrapLibraryCallback = (lib: WrapLibraryState) => void;
const _wrapLibrarySubscribers: WrapLibraryCallback[] = [];
let _wrapLibraryLast: WrapLibraryState = { folder: '', isDefault: true, items: [] };

export interface PaxInfo {
  name:         string;
  vendor:       string;
  version:      string;
  nodeType:     1 | 2 | 3 | 4;
  audioInputs:  number;
  audioOutputs: number;
  midiInputs:   number;
  midiOutputs:  number;
  valueInputs:  number;
  valueOutputs: number;
  valueInputTypes:  string[];
  valueOutputTypes: string[];
  colourCategory: number;  // PAX_COLOURCAT_AUTO (-1) = auto-detect
  params:       PaxParamInfo[];
  textParams?:  PaxTextParamInfo[];   // v0.0.995
}

// ── Singleton bridge ─────────────────────────────────────────────────────────

const _graphUpdateSubscribers: GraphUpdateCallback[] = [];

const _midiMonitorSubscribers: MidiMonitorCallback[] = [];
const _paxListSubscribers: PaxListCallback[] = [];
type FileStateCallback      = (s: FileState) => void;
type AudioSettingsCallback  = (s: AudioSettings) => void;
type StandaloneModeCallback = (v: boolean) => void;
type FragmentReadyCallback  = (fragment: FragmentData) => void;
type UndoStateCallback      = (s: UndoState) => void;
type NodeSettingsCallback   = (nodeId: string, settingsJson: string) => void;
const _fileStateSubscribers: FileStateCallback[] = [];
const _audioSettingsSubscribers: AudioSettingsCallback[] = [];
const _standaloneModeSubscribers: StandaloneModeCallback[] = [];
const _fragmentReadySubscribers: FragmentReadyCallback[] = [];
const _undoStateSubscribers: UndoStateCallback[] = [];
const _nodeSettingsSubscribers: NodeSettingsCallback[] = [];
type AudioDeviceChangedCallback = (nodeId: string, settingsJson: string) => void;
const _audioDeviceChangedSubscribers: AudioDeviceChangedCallback[] = [];

// MIDI devices use a subscriber array so multiple DeviceSelector components
// can all receive updates, and a cache so late-mounting components get the
// last known list immediately on subscribe.
const _midiDeviceSubscribers: MidiDevicesCallback[] = [];
let   _midiDeviceCache: MidiDeviceList | null = null;

// Track which device IDs are already claimed: nodeId → deviceId
// v0.0.963 — audio nodes also carry their channels + name (several nodes per device, one owner per channel)
export interface DeviceClaim { deviceId: string; nodeType: number; channels?: number[]; name?: string }
const _claimedDevices = new Map<string, DeviceClaim>();

// Subscribers for claimed-device changes (same pattern as devices)
type ClaimedCallback = (claimed: Map<string, DeviceClaim>) => void;
const _claimedSubscribers: ClaimedCallback[] = [];

function _dispatchMidiDevices(list: MidiDeviceList) {
  _midiDeviceCache = list;
  _midiDeviceSubscribers.forEach(cb => cb(list));
}

// Audio devices — same subscriber+cache pattern as MIDI
type AudioDevicesCallback = (devices: AudioDeviceList) => void;
const _audioDeviceSubscribers: AudioDevicesCallback[] = [];
let   _audioDeviceCache: AudioDeviceList | null = null;

function _dispatchAudioDevices(list: AudioDeviceList) {
  _audioDeviceCache = list;
  _audioDeviceSubscribers.forEach(cb => cb(list));
}

// ── Targeted AudioIn startup fade (2026-09-24) ────────────────────────────────
// App-wide device list { deviceName: muteMs } — see the backend's
// StartupFadeRegistry.h. Same subscriber+cache pattern as audio devices.
export type StartupFadeDevices = Record<string, number>;
type StartupFadeCallback = (devices: StartupFadeDevices) => void;
const _startupFadeSubscribers: StartupFadeCallback[] = [];
let   _startupFadeCache: StartupFadeDevices | null = null;

function _dispatchStartupFadeDevices(devices: StartupFadeDevices) {
  _startupFadeCache = devices;
  _startupFadeSubscribers.forEach(cb => cb(devices));
}

// v0.0.919 — true while the host (e.g. Logic Pro) has stopped calling the
// audio engine and Patchy runs its graph on its own (see the backend's
// HostIdleDriver). Pushed on change and after every page (re)load.
type HostPausedCallback = (paused: boolean) => void;
const _hostPausedSubscribers: HostPausedCallback[] = [];
let   _hostPausedCache = false;

// v0.0.919 — per-project option (plugin builds): keep running while the host
// is paused even with Patchy's window closed. Pushed on page load and after
// each change; see the backend's PatchyProcessor::setEditorOpen().
const _keepRunningSubscribers: HostPausedCallback[] = [];
let   _keepRunningCache = false;

// v0.1.22 — Preferences → DAW Routing unlocks, kept by the plugin per project.
export interface DawRouting { loopback: boolean; hostDevices: boolean; }
type DawRoutingCallback = (r: DawRouting) => void;
const _dawRoutingSubscribers: DawRoutingCallback[] = [];
let   _dawRoutingCache: DawRouting = { loopback: false, hostDevices: false };

// v0.0.923 — recent files / reopen last project (backend: AppSettings.h).
export interface RecentFile { path: string; name: string; folder: string; }
export interface FileMissing { path: string; context: 'launch' | 'recent'; }
type RecentFilesCallback = (files: RecentFile[]) => void;
type AppSettingsCallback = (s: { reopenLastProject: number }) => void;   // -1 never asked, 0 no, 1 yes
type FileMissingCallback = (m: FileMissing) => void;
type AskReopenCallback   = () => void;
const _recentSubscribers:      RecentFilesCallback[] = [];
let   _recentCache:            RecentFile[] = [];
const _appSettingsSubscribers: AppSettingsCallback[] = [];
let   _appSettingsCache:       { reopenLastProject: number } = { reopenLastProject: -1 };
// v0.0.948 — Panic: latched state + the Preferences options
export interface PanicState { latched: boolean; blackout: boolean; mute: boolean; }
type PanicCallback = (s: PanicState) => void;
// v0.0.958 — toasts (Pax folder autoscan)
export interface ToastMessage { text: string; kind: 'ok' | 'info' | 'warn' | 'error' }
type ToastCallback = (t: ToastMessage) => void;
const _toastSubscribers: ToastCallback[] = [];
const _panicSubscribers: PanicCallback[] = [];
let   _panicCache: PanicState = { latched: false, blackout: true, mute: true };
const _fileMissingSubscribers: FileMissingCallback[] = [];
let   _fileMissingPending:     FileMissing | null = null;   // events, kept until someone listens
const _askReopenSubscribers:   AskReopenCallback[] = [];
let   _askReopenPending = false;

// ── Serial ports ──────────────────────────────────────────────────────────────
type SerialPortsCallback = (ports: string[]) => void;
const _serialPortSubscribers: SerialPortsCallback[] = [];
let   _serialPortCache: string[] | null = null;

function _dispatchSerialPorts(ports: string[]) {
  _serialPortCache = ports;
  _serialPortSubscribers.forEach(cb => cb(ports));
}

// ── DMX snapshots ─────────────────────────────────────────────────────────────
export interface DmxSnapshotEntry {
  id: string;       // nodeId
  ch: number[];     // 512 channel values (0-255)
}
type DmxSnapshotCallback = (snaps: DmxSnapshotEntry[]) => void;
const _dmxSnapshotSubscribers: DmxSnapshotCallback[] = [];

function _dispatchDmxSnapshots(snaps: DmxSnapshotEntry[]) {
  _dmxSnapshotSubscribers.forEach(cb => cb(snaps));
}

export interface ArtNetSnapshotEntry {
  id:       string;    // nodeId
  ch:       number[];  // 512 channel values (0-255)
  universe: number;    // universe number
}
type ArtNetSnapshotCallback = (snaps: ArtNetSnapshotEntry[]) => void;
const _artNetSnapshotSubscribers: ArtNetSnapshotCallback[] = [];

function _dispatchClaimed() {
  const snapshot = new Map(_claimedDevices);
  _claimedSubscribers.forEach(cb => cb(snapshot));
}



// Expose callback target for C++ to call
(window as any).__bridge = {
  onGraphUpdate: (json: string) => {
    try {
      const state: GraphState = JSON.parse(json);
      _trackName = state.trackName ?? '';   // v0.0.960
      // Rebuild claimed devices from graph state — keeps claims in sync with C++
      _claimedDevices.clear();
      for (const node of state.nodes) {
        if (node.selectedDeviceId && (node.nodeType === 3 || node.nodeType === 4)) {
          let channels: number[] = [0, 1];
          try { const s = node.settingsJson ? JSON.parse(node.settingsJson) : {}; if (Array.isArray(s.selectedChannels)) channels = s.selectedChannels; } catch { /* default */ }
          _claimedDevices.set(node.id, { deviceId: node.selectedDeviceId, nodeType: node.nodeType, channels,
                                         name: node.customName || (node.nodeType === 3 ? 'Audio In' : 'Audio Out') });
        }
      }
      // Clear stale DMX snapshots — remove entries whose node no longer exists
      // Prevents Monitor showing bargraph data from a previous session's node
      if ((window as any).__dmxSnapshots) {
        const activeIds = new Set(state.nodes.map((n: any) => n.id));
        for (const key of Object.keys((window as any).__dmxSnapshots)) {
          if (!activeIds.has(key)) delete (window as any).__dmxSnapshots[key];
        }
      }
      _dispatchClaimed();   // v0.0.963 — the channel panels follow (a move, an undo…); was never sent from here
      _graphUpdateSubscribers.forEach(cb => cb(state));
    } catch (e) {
      console.error('Bridge parse error', e);
    }
  },
  onAudioDevices: (json: string) => {
    try {
      const data: AudioDeviceList = JSON.parse(json);
      _dispatchAudioDevices(data);
    } catch (e) {
      console.error('Bridge audioDevices parse error', e);
    }
  },
  onPortActivity: (json: string) => {
    try {
      const entries: PortActivityEntry[] = JSON.parse(json);
      _portActivitySubscribers.forEach(cb => {
        try { cb(entries); } catch (e) { console.error('portActivity subscriber error', e); }
      });
    } catch (e) { console.error('Bridge portActivity parse error', e); }
  },
  onAudioSnapshot: (json: string) => {
    try {
      const snaps: AudioSnapshot[] = JSON.parse(json);
      // Call each subscriber independently so one failure can't break others
      _audioSnapshotSubscribers.forEach(cb => {
        try { cb(snaps); } catch (e) { console.error('audioSnapshot subscriber error', e); }
      });
    } catch (e) {
      console.error('Bridge audioSnapshot parse error', e);
    }
  },
  onAudioPlayerFileLoaded: (json: string) => {
    try {
      const result: AudioPlayerFileLoaded = JSON.parse(json);
      _audioPlayerFileLoadedSubscribers.forEach(cb => {
        try { cb(result); } catch (e) { console.error('audioPlayerFileLoaded subscriber error', e); }
      });
    } catch (e) {
      console.error('Bridge audioPlayerFileLoaded parse error', e);
    }
  },
  onMidiFilePlayerStatus: (json: string) => {
    try {
      const statuses: MidiFilePlayerStatus[] = JSON.parse(json);
      _midiFilePlayerStatusSubscribers.forEach(cb => {
        try { cb(statuses); } catch (e) { console.error('midiFilePlayerStatus subscriber error', e); }
      });
    } catch (e) {
      console.error('Bridge midiFilePlayerStatus parse error', e);
    }
  },
  onAudioPlayerStatus: (json: string) => {
    try {
      const statuses: AudioPlayerStatus[] = JSON.parse(json);
      _audioPlayerStatusSubscribers.forEach(cb => {
        try { cb(statuses); } catch (e) { console.error('audioPlayerStatus subscriber error', e); }
      });
    } catch (e) {
      console.error('Bridge audioPlayerStatus parse error', e);
    }
  },
  onMidiMonitorEvents: (json: string) => {
    try {
      const batches: MidiMonitorBatch[] = JSON.parse(json);
      _midiMonitorSubscribers.forEach(cb => cb(batches));
    } catch (e) {
      console.error('Bridge monitorEvents parse error', e);
    }
  },
  onOscMonitorEvents: (json: string) => {
    try {
      const batches: OscMonitorBatch[] = JSON.parse(json);
      _oscMonitorSubscribers.forEach(cb => cb(batches));
    } catch (e) {
      console.error('Bridge oscMonitorEvents parse error', e);
    }
  },
  onUdpMonitorEvents: (json: string) => {
    try {
      const batches: UdpMonitorBatch[] = JSON.parse(json);
      _udpMonitorSubscribers.forEach(cb => cb(batches));
    } catch (e) {
      console.error('Bridge udpMonitorEvents parse error', e);
    }
  },
  onMqttMonitorEvents: (json: string) => {
    try {
      const batches: MqttMonitorBatch[] = JSON.parse(json);
      _mqttMonitorSubscribers.forEach(cb => cb(batches));
    } catch (e) {
      console.error('Bridge mqttMonitorEvents parse error', e);
    }
  },
  onMidiDevices: (json: string) => {
    try {
      const data: MidiDeviceList = JSON.parse(json);
      _dispatchMidiDevices(data);
    } catch (e) {
      console.error('Bridge midiDevices parse error', e);
    }
  },
  onRecentFiles: (json: string) => {
    try { _recentCache = JSON.parse(json) as RecentFile[]; } catch { _recentCache = []; }
    _recentSubscribers.forEach(cb => cb(_recentCache));
  },
  onToast: (json: string) => {   // v0.0.958
    try { const t = JSON.parse(json) as ToastMessage; _toastSubscribers.forEach(cb => cb(t)); } catch { /* ignore */ }
  },
  onPanicState: (json: string) => {   // v0.0.948
    try { _panicCache = JSON.parse(json) as PanicState; } catch { return; }
    _panicSubscribers.forEach(cb => cb(_panicCache));
  },
  onAppSettings: (json: string) => {
    try { _appSettingsCache = JSON.parse(json); } catch { /* keep */ }
    _appSettingsSubscribers.forEach(cb => cb(_appSettingsCache));
  },
  onFileMissing: (json: string) => {
    let m: FileMissing;
    try { m = JSON.parse(json) as FileMissing; } catch { return; }
    if (_fileMissingSubscribers.length) _fileMissingSubscribers.forEach(cb => cb(m));
    else _fileMissingPending = m;
  },
  onAskReopenLastProject: (_json: string) => {
    if (_askReopenSubscribers.length) _askReopenSubscribers.forEach(cb => cb());
    else _askReopenPending = true;
  },
  onDawRouting: (json: string) => {   // v0.1.22
    try {
      const r = JSON.parse(json);
      _dawRoutingCache = { loopback: !!r.loopback, hostDevices: !!r.hostDevices };
      _dawRoutingSubscribers.forEach(cb => cb(_dawRoutingCache));
    } catch { /* ignore malformed */ }
  },
  onKeepRunningWhenHostPaused: (json: string) => {
    _keepRunningCache = json === 'true';
    _keepRunningSubscribers.forEach(cb => cb(_keepRunningCache));
  },
  onHostPaused: (json: string) => {
    _hostPausedCache = json === 'true';
    _hostPausedSubscribers.forEach(cb => cb(_hostPausedCache));
  },
  onStartupFadeDevices: (json: string) => {
    try {
      const data: StartupFadeDevices = JSON.parse(json);
      _dispatchStartupFadeDevices(data ?? {});
    } catch (e) {
      console.error('Bridge startupFadeDevices parse error', e);
    }
  },
  onSerialPorts: (json: string) => {
    try {
      const ports: string[] = JSON.parse(json);
      _dispatchSerialPorts(ports);
    } catch (e) {
      console.error('Bridge serialPorts parse error', e);
    }
  },
  onDmxSnapshot: (json: string) => {
    try {
      const raw = JSON.parse(json) as { id: string; b64?: string; ch?: number[] }[];
      (window as any).__dmxSnapshots = (window as any).__dmxSnapshots ?? {};
      (window as any).__dmxSnapshotTimes = (window as any).__dmxSnapshotTimes ?? {};   // v0.0.916 — see DmxShared's isSnapshotStale
      const nowDmx = performance.now();
      for (const s of raw) {
        (window as any).__dmxSnapshotTimes[s.id] = nowDmx;
        if (s.b64) {
          const bin = atob(s.b64);
          const ch  = new Uint8Array(512);
          for (let i = 0; i < 512; i++) ch[i] = bin.charCodeAt(i);
          (window as any).__dmxSnapshots[s.id] = ch;
        } else if (s.ch) {
          (window as any).__dmxSnapshots[s.id] = new Uint8Array(s.ch);
        }
      }
      const snaps: DmxSnapshotEntry[] = raw.map(s => ({
        id: s.id,
        ch: s.b64
          ? Array.from((window as any).__dmxSnapshots[s.id] as Uint8Array)
          : (s.ch ?? []),
      }));
      _dispatchDmxSnapshots(snaps);
    } catch (e) {
      console.error('Bridge dmxSnapshot parse error', e);
    }
  },

  onArtNetSnapshot: (json: string) => {
    try {
      const raw = JSON.parse(json) as { id: string; b64?: string; universe: number }[];
      (window as any).__artNetSnapshots = (window as any).__artNetSnapshots ?? {};
      (window as any).__artNetSnapshotTimes = (window as any).__artNetSnapshotTimes ?? {};   // v0.0.916
      const nowArt = performance.now();
      for (const s of raw) {
        if (s.b64) {
          (window as any).__artNetSnapshotTimes[s.id] = nowArt;
          const bin = atob(s.b64);
          const ch  = new Uint8Array(512);
          for (let i = 0; i < 512; i++) ch[i] = bin.charCodeAt(i);
          (window as any).__artNetSnapshots[s.id] = ch;
        }
      }
      const snaps: ArtNetSnapshotEntry[] = raw.map(s => ({
        id:       s.id,
        ch:       Array.from((window as any).__artNetSnapshots[s.id] as Uint8Array ?? new Uint8Array(512)),
        universe: s.universe,
      }));
      _artNetSnapshotSubscribers.forEach(cb => cb(snaps));
    } catch (e) {
      console.error('Bridge artNetSnapshot parse error', e);
    }
  },
  onSpectrumSnapshots: (json: string) => {
    try {
      const snaps = JSON.parse(json) as SpectrumSnapshot[];
      _spectrumSubscribers.forEach(cb => cb(snaps));
    } catch {}
  },

  onStandaloneMode: (val: string) => {
    const v = val === 'true';
    _standaloneModeSubscribers.forEach(cb => cb(v));
  },

  onAudioSettings: (json: string) => {
    try {
      const s = JSON.parse(json) as AudioSettings;
      _audioSettingsSubscribers.forEach(cb => cb(s));
    } catch {}
  },

  onFileState: (json: string) => {
    try {
      const s = JSON.parse(json) as FileState;
      _fileStateSubscribers.forEach(cb => cb(s));
    } catch {}
  },

  onNodeSettings: (json: string) => {
    try {
      const { nodeId, settingsJson } = JSON.parse(json);
      _nodeSettingsSubscribers.forEach(cb => cb(nodeId, settingsJson));
    } catch {}
  },

  onFragmentReady: (json: string) => {
    try {
      const fragment = JSON.parse(json) as FragmentData;
      _fragmentReadySubscribers.forEach(cb => cb(fragment));
    } catch (e) {
      console.error('Bridge fragment parse error', e);
    }
  },

  onUndoState: (json: string) => {
    try {
      const s = JSON.parse(json) as UndoState;
      _undoStateSubscribers.forEach(cb => cb(s));
    } catch {}
  },

  /** Forwarded key events from JUCE (e.g. Escape when WebView doesn't have focus) */
  onKeyEvent: (json: string) => {
    try {
      const key = JSON.parse(json) as string;
      window.dispatchEvent(new KeyboardEvent('keydown', { key, bubbles: true }));
    } catch {}
  },

  onWrapLibrary: (json: string) => {   // v0.0.938
    try {
      const d = JSON.parse(json);
      _wrapLibraryLast = Array.isArray(d) ? { folder: '', isDefault: true, items: d }
                                          : { folder: d.folder ?? '', isDefault: !!d.isDefault, items: d.items ?? [], unreachable: d.unreachable || '', factory: d.factory ?? [] };
      _wrapLibrarySubscribers.forEach(cb => cb(_wrapLibraryLast));
    } catch (e) { console.error('Bridge wrap library parse error', e); }
  },

  onPaxList: (json: string) => {
    try {
      const data = JSON.parse(json);
      const pax = data.paxItems ?? [];
      _paxListSubscribers.forEach(cb => cb(pax));
    } catch (e) {
      console.error('Bridge Pax list parse error', e);
    }
  },

  onAudioDeviceChanged: (json: string) => {
    try {
      const { nodeId, settingsJson } = JSON.parse(json) as { nodeId: string; settingsJson: string };
      _audioDeviceChangedSubscribers.forEach(cb => cb(nodeId, settingsJson));
    } catch {}
  },

};

// v0.0.994 — performance overlay probes: every C++ → JS push counted and timed
// (parse + all its subscribers), named after its handler ("onPortActivity" →
// "PortActivity"). No cost while the overlay is off (Perf.ts).
{
  const b = (window as any).__bridge as Record<string, (json: string) => void>;
  for (const k of Object.keys (b)) {
    const f = b[k];
    if (typeof f !== 'function') continue;
    const name = k.replace (/^on/, '');
    b[k] = (json: string) => { const t = perfStart (); f (json); perfEnd (name, t); };
  }
}

function sendToJuce(msg: object) {
  // JUCE 8 injects window.__JUCE__.backend — NOT window.Juce
  // See: https://docs.juce.com/master/classWebBrowserComponent_1_1Options.html
  const backend = (window as any).__JUCE__?.backend;
  if (backend?.emitEvent) {
    backend.emitEvent('graphMessage', msg);
  } else {
  }
}

export const Bridge = {
  onSpectrumSnapshots(cb: SpectrumCallback) {
    _spectrumSubscribers.push(cb);
    return () => {
      const idx = _spectrumSubscribers.indexOf(cb);
      if (idx >= 0) _spectrumSubscribers.splice(idx, 1);
    };
  },

  onStandaloneMode(cb: StandaloneModeCallback) {
    _standaloneModeSubscribers.push(cb);
    return () => {
      const idx = _standaloneModeSubscribers.indexOf(cb);
      if (idx >= 0) _standaloneModeSubscribers.splice(idx, 1);
    };
  },

  onAudioSettings(cb: AudioSettingsCallback) {
    _audioSettingsSubscribers.push(cb);
    return () => {
      const idx = _audioSettingsSubscribers.indexOf(cb);
      if (idx >= 0) _audioSettingsSubscribers.splice(idx, 1);
    };
  },

  setAudioEngineSettings(sampleRate: number, bufferSize: number, muteFeedback: boolean) {
    sendToJuce({ type: 'setAudioEngineSettings', sampleRate, bufferSize, muteFeedback });
  },

  onFileState(cb: FileStateCallback) {
    _fileStateSubscribers.push(cb);
    return () => {
      const idx = _fileStateSubscribers.indexOf(cb);
      if (idx >= 0) _fileStateSubscribers.splice(idx, 1);
    };
  },

  onFragmentReady(cb: FragmentReadyCallback) {
    _fragmentReadySubscribers.push(cb);
    return () => {
      const idx = _fragmentReadySubscribers.indexOf(cb);
      if (idx >= 0) _fragmentReadySubscribers.splice(idx, 1);
    };
  },

  onUndoState(cb: UndoStateCallback) {
    _undoStateSubscribers.push(cb);
    return () => {
      const idx = _undoStateSubscribers.indexOf(cb);
      if (idx >= 0) _undoStateSubscribers.splice(idx, 1);
    };
  },

  onNodeSettings(cb: NodeSettingsCallback) {
    _nodeSettingsSubscribers.push(cb);
    return () => {
      const idx = _nodeSettingsSubscribers.indexOf(cb);
      if (idx >= 0) _nodeSettingsSubscribers.splice(idx, 1);
    };
  },

  undo() { sendToJuce({ type: 'undo' }); },
  redo() { sendToJuce({ type: 'redo' }); },

  fileSave()    { sendToJuce({ type: 'fileSave' }); },
  fileSaveAs()  { sendToJuce({ type: 'fileSaveAs' }); },
  fileOpen()    { sendToJuce({ type: 'fileOpen' }); },
  fileNew()     { sendToJuce({ type: 'fileNew' }); },
  quit()        { sendToJuce({ type: 'quit' }); },   // v0.0.967 — Standalone only
  audioPlayerLoadFile(nodeId: string) { sendToJuce({ type: 'audioPlayerLoadFile', nodeId }); },
  audioPlayerRequestFileInfo(nodeId: string) { sendToJuce({ type: 'audioPlayerRequestFileInfo', nodeId }); },
  midiFilePlayerLoadFile(nodeId: string) { sendToJuce({ type: 'midiFilePlayerLoadFile', nodeId }); },

  /** Export selected nodes to a fragment file.
   *  selectedNodeIds: ReactFlow node IDs currently selected.
   *  suggestedName:   filename hint derived from node types (no extension). */
  exportSelection(selectedNodeIds: string[], suggestedName: string) {
    sendToJuce({ type: 'exportSelection', selectedNodeIds, suggestedName });
  },

  /** Ask C++ to open a file picker and load a fragment.
   *  C++ will push onFragmentReady with remapped JSON when done. */
  importFragment() {
    sendToJuce({ type: 'importFragment' });
  },

  /** Called after the user drops a fragment on the canvas.
   *  Sends the remapped nodes + connections (with final positions) to C++
   *  so the audio graph is rebuilt to match the React state. */
  importFragmentNodes(nodes: RawNode[], connections: RawConnection[], wraps: RawWrap[] = []) {
    sendToJuce({ type: 'importFragmentNodes', nodes, connections, wraps });
  },

  // ── Wrap library (v0.0.938) ──
  wrapSaveToLibrary(wrapId: string)                 { sendToJuce({ type: 'wrapSaveToLibrary', wrapId }); },
  wrapLibraryLoad(file: string, x: number, y: number) { sendToJuce({ type: 'wrapLibraryLoad', file, x, y }); },
  wrapLibraryList()                                  { sendToJuce({ type: 'wrapLibraryList' }); },
  // v0.0.939
  wrapLibraryRename(file: string, name: string)      { sendToJuce({ type: 'wrapLibraryRename', file, name }); },
  wrapLibraryDelete(file: string)                    { sendToJuce({ type: 'wrapLibraryDelete', file }); },   // asks first
  wrapLibraryChooseFolder()                          { sendToJuce({ type: 'wrapLibraryChooseFolder' }); },
  wrapLibraryDefaultFolder()                         { sendToJuce({ type: 'wrapLibraryDefaultFolder' }); },
  onWrapLibrary(cb: WrapLibraryCallback) {
    _wrapLibrarySubscribers.push(cb);
    cb(_wrapLibraryLast);
    return () => {
      const idx = _wrapLibrarySubscribers.indexOf(cb);
      if (idx >= 0) _wrapLibrarySubscribers.splice(idx, 1);
    };
  },

  onPaxList(cb: PaxListCallback) {
    _paxListSubscribers.push(cb);
    return () => {
      const idx = _paxListSubscribers.indexOf(cb);
      if (idx >= 0) _paxListSubscribers.splice(idx, 1);
    };
  },
  onPortActivity(cb: PortActivityCallback) {
    _portActivitySubscribers.push(cb);
    return () => {
      const idx = _portActivitySubscribers.indexOf(cb);
      if (idx !== -1) _portActivitySubscribers.splice(idx, 1);
    };
  },
  onAudioSnapshot(cb: AudioSnapshotCallback) {
    _audioSnapshotSubscribers.push(cb);
    return () => {
      const idx = _audioSnapshotSubscribers.indexOf(cb);
      if (idx !== -1) _audioSnapshotSubscribers.splice(idx, 1);
    };
  },
  onAudioPlayerFileLoaded(cb: AudioPlayerFileLoadedCallback) {
    _audioPlayerFileLoadedSubscribers.push(cb);
    return () => {
      const idx = _audioPlayerFileLoadedSubscribers.indexOf(cb);
      if (idx !== -1) _audioPlayerFileLoadedSubscribers.splice(idx, 1);
    };
  },
  onAudioPlayerStatus(cb: AudioPlayerStatusCallback) {
    _audioPlayerStatusSubscribers.push(cb);
    return () => {
      const idx = _audioPlayerStatusSubscribers.indexOf(cb);
      if (idx !== -1) _audioPlayerStatusSubscribers.splice(idx, 1);
    };
  },
  onMidiFilePlayerStatus(cb: MidiFilePlayerStatusCallback) {
    _midiFilePlayerStatusSubscribers.push(cb);
    return () => {
      const idx = _midiFilePlayerStatusSubscribers.indexOf(cb);
      if (idx !== -1) _midiFilePlayerStatusSubscribers.splice(idx, 1);
    };
  },
  onMidiMonitorEvents(cb: MidiMonitorCallback) {
    _midiMonitorSubscribers.push(cb);
    // Return unsubscribe function — MUST be called on unmount to prevent duplicates
    return () => {
      const idx = _midiMonitorSubscribers.indexOf(cb);
      if (idx !== -1) _midiMonitorSubscribers.splice(idx, 1);
    };
  },
  onOscMonitorEvents(cb: OscMonitorCallback) {
    _oscMonitorSubscribers.push(cb);
    return () => {
      const idx = _oscMonitorSubscribers.indexOf(cb);
      if (idx !== -1) _oscMonitorSubscribers.splice(idx, 1);
    };
  },
  onUdpMonitorEvents(cb: UdpMonitorCallback) {
    _udpMonitorSubscribers.push(cb);
    return () => {
      const idx = _udpMonitorSubscribers.indexOf(cb);
      if (idx !== -1) _udpMonitorSubscribers.splice(idx, 1);
    };
  },
  onMqttMonitorEvents(cb: MqttMonitorCallback) {
    _mqttMonitorSubscribers.push(cb);
    return () => {
      const idx = _mqttMonitorSubscribers.indexOf(cb);
      if (idx !== -1) _mqttMonitorSubscribers.splice(idx, 1);
    };
  },
  onMidiDevices(cb: MidiDevicesCallback) {
    _midiDeviceSubscribers.push(cb);
    if (_midiDeviceCache) cb(_midiDeviceCache);
    return () => {
      const idx = _midiDeviceSubscribers.indexOf(cb);
      if (idx !== -1) _midiDeviceSubscribers.splice(idx, 1);
    };
  },
  onAudioDevices(cb: AudioDevicesCallback) {
    _audioDeviceSubscribers.push(cb);
    if (_audioDeviceCache) cb(_audioDeviceCache);
    return () => {
      const idx = _audioDeviceSubscribers.indexOf(cb);
      if (idx !== -1) _audioDeviceSubscribers.splice(idx, 1);
    };
  },
  /** v0.0.919 — see _keepRunningSubscribers. Calls back at once with the current value. */
  onKeepRunningWhenHostPaused(cb: HostPausedCallback) {
    _keepRunningSubscribers.push(cb);
    cb(_keepRunningCache);
    return () => {
      const idx = _keepRunningSubscribers.indexOf(cb);
      if (idx !== -1) _keepRunningSubscribers.splice(idx, 1);
    };
  },
  /** v0.1.22 — see _dawRoutingSubscribers. Calls back at once with the current value. */
  onDawRouting(cb: DawRoutingCallback) {
    _dawRoutingSubscribers.push(cb);
    cb(_dawRoutingCache);
    return () => {
      const idx = _dawRoutingSubscribers.indexOf(cb);
      if (idx !== -1) _dawRoutingSubscribers.splice(idx, 1);
    };
  },
  setDawLoopback(enabled: boolean)    { sendToJuce({ type: 'setDawLoopback', enabled }); },
  setDawHostDevices(enabled: boolean) { sendToJuce({ type: 'setDawHostDevices', enabled }); },
  setKeepRunningWhenHostPaused(enabled: boolean) {
    sendToJuce({ type: 'setKeepRunningWhenHostPaused', enabled });
  },
  /** v0.0.923 — recent files / reopen last project. Subscriptions call back
   *  at once with the cached value (or a pending event). */
  onRecentFiles(cb: RecentFilesCallback) {
    _recentSubscribers.push(cb); cb(_recentCache);
    return () => { const i = _recentSubscribers.indexOf(cb); if (i !== -1) _recentSubscribers.splice(i, 1); };
  },
  onAppSettings(cb: AppSettingsCallback) {
    _appSettingsSubscribers.push(cb); cb(_appSettingsCache);
    return () => { const i = _appSettingsSubscribers.indexOf(cb); if (i !== -1) _appSettingsSubscribers.splice(i, 1); };
  },
  onFileMissing(cb: FileMissingCallback) {
    _fileMissingSubscribers.push(cb);
    if (_fileMissingPending) { const m = _fileMissingPending; _fileMissingPending = null; cb(m); }
    return () => { const i = _fileMissingSubscribers.indexOf(cb); if (i !== -1) _fileMissingSubscribers.splice(i, 1); };
  },
  onAskReopenLastProject(cb: AskReopenCallback) {
    _askReopenSubscribers.push(cb);
    if (_askReopenPending) { _askReopenPending = false; cb(); }
    return () => { const i = _askReopenSubscribers.indexOf(cb); if (i !== -1) _askReopenSubscribers.splice(i, 1); };
  },
  openRecentFile(path: string)          { sendToJuce({ type: 'openRecentFile', path }); },
  locateFile(path: string)              { sendToJuce({ type: 'locateFile', path }); },
  clearRecentFiles()                    { sendToJuce({ type: 'clearRecentFiles' }); },
  setReopenLastProject(enabled: boolean) { sendToJuce({ type: 'setReopenLastProject', enabled }); },
  /** v0.0.958 — toasts, and the Pax folder: autoscan on / off, rescan now */
  showToast(text: string, kind: ToastMessage['kind'] = 'info') { _toastSubscribers.forEach(cb => cb({ text, kind })); },   // v0.0.965 — from the UI itself
  onToast(cb: ToastCallback) {
    _toastSubscribers.push(cb);
    return () => { const i = _toastSubscribers.indexOf(cb); if (i !== -1) _toastSubscribers.splice(i, 1); };
  },
  setPaxAutoScan(on: boolean) { sendToJuce({ type: 'setPaxAutoScan', on }); },
  setAudioDiagnostics(on: boolean) { sendToJuce({ type: 'setAudioDiagnostics', on }); },   // v0.1.19
  setKeepDisplayAwake(on: boolean) { sendToJuce({ type: 'setKeepDisplayAwake', on }); },   // v0.1.20
  paxRescan() { sendToJuce({ type: 'paxRescan' }); },
  /** v0.0.963 — several Audio In / Out nodes per device */
  audioMoveChannel(fromNodeId: string, toNodeId: string, channel: number) { sendToJuce({ type: 'audioMoveChannel', fromNodeId, toNodeId, channel }); },
  setAudioNewNodeMono(on: boolean) { sendToJuce({ type: 'setAudioNewNodeMono', on }); },
  /** v0.0.948 — ⚠ panic (also ⌘. in the native window) and its Preferences options */
  panic() { sendToJuce({ type: 'panic' }); },
  /** v0.0.951 — the wrap's ⏻: these nodes on / off in one undo step */
  wrapSetDisabled(nodeIds: string[], disabled: boolean) { sendToJuce({ type: 'wrapSetDisabled', nodeIds, disabled }); },
  setPanicOptions(blackout: boolean, mute: boolean) { sendToJuce({ type: 'setPanicOptions', blackout, mute }); },
  onPanicState(cb: PanicCallback) {
    _panicSubscribers.push(cb); cb(_panicCache);
    return () => { const i = _panicSubscribers.indexOf(cb); if (i !== -1) _panicSubscribers.splice(i, 1); };
  },
  /** v0.0.920 — the plugin window's resize grip (see App.tsx FlowCanvas). */
  resizeEditor(w: number, h: number) {
    sendToJuce({ type: 'resizeEditor', w: Math.round(w), h: Math.round(h) });
  },
  /** v0.0.919 — see _hostPausedSubscribers. Calls back at once with the current state. */
  onHostPaused(cb: HostPausedCallback) {
    _hostPausedSubscribers.push(cb);
    cb(_hostPausedCache);
    return () => {
      const idx = _hostPausedSubscribers.indexOf(cb);
      if (idx !== -1) _hostPausedSubscribers.splice(idx, 1);
    };
  },
  onStartupFadeDevices(cb: StartupFadeCallback) {
    _startupFadeSubscribers.push(cb);
    if (_startupFadeCache) cb(_startupFadeCache);
    return () => {
      const idx = _startupFadeSubscribers.indexOf(cb);
      if (idx !== -1) _startupFadeSubscribers.splice(idx, 1);
    };
  },
  /** Add/update (enabled) or remove the node's CURRENT device from the
   *  app-wide startup-fade list. Not graph state: no undo, applies to that
   *  device in every graph from its next fresh open. */
  setAudioInStartupFade(nodeId: string, enabled: boolean, muteMs: number) {
    sendToJuce({ type: 'setNodeParam', nodeId, key: 'audioInStartupFade',
                 value: JSON.stringify({ enabled, muteMs }) });
  },
  onSerialPorts(cb: SerialPortsCallback) {
    _serialPortSubscribers.push(cb);
    if (_serialPortCache) cb(_serialPortCache);
    return () => {
      const idx = _serialPortSubscribers.indexOf(cb);
      if (idx !== -1) _serialPortSubscribers.splice(idx, 1);
    };
  },
  onDmxSnapshot(cb: DmxSnapshotCallback) {
    _dmxSnapshotSubscribers.push(cb);
    return () => {
      const idx = _dmxSnapshotSubscribers.indexOf(cb);
      if (idx !== -1) _dmxSnapshotSubscribers.splice(idx, 1);
    };
  },

  onArtNetSnapshot(cb: ArtNetSnapshotCallback) {
    _artNetSnapshotSubscribers.push(cb);
    return () => {
      const idx = _artNetSnapshotSubscribers.indexOf(cb);
      if (idx !== -1) _artNetSnapshotSubscribers.splice(idx, 1);
    };
  },
  listSerialPorts() {
    sendToJuce({ type: 'listSerialPorts' });
  },
  onAudioDeviceChanged(cb: AudioDeviceChangedCallback) {
    _audioDeviceChangedSubscribers.push(cb);
    return () => {
      const idx = _audioDeviceChangedSubscribers.indexOf(cb);
      if (idx !== -1) _audioDeviceChangedSubscribers.splice(idx, 1);
    };
  },
  setPaxParameter(nodeId: string, index: number, value: number) {
    sendToJuce({ type: 'setPaxParameter', nodeId, index, value });
  },
  // v0.0.995 — a Pax text parameter, live (saved by the caller with setNodeSettings)
  setPaxText(nodeId: string, index: number, text: string) {
    sendToJuce({ type: 'setPaxText', nodeId, index, text });
  },
  setNodeSettings(nodeId: string, settings: object) {
    sendToJuce({ type: 'setNodeSettings', nodeId, settings: JSON.stringify(settings) });
  },

  /** Atomic set+commit for discrete controls — one undo step per change */
  commitSettingsChange(nodeId: string, settings: object) {
    sendToJuce({ type: 'commitSettingsChange', nodeId, settings: JSON.stringify(settings) });
  },

  /** Call when the user finishes adjusting a slider/stepper (mouse up, key up).
   *  Pushes one clean undo snapshot for the completed interaction. */
  commitNodeSettings(nodeId: string) {
    sendToJuce({ type: 'commitNodeSettings', nodeId });
  },
  setNodeLabel(nodeId: string, label: string) {
    sendToJuce({ type: 'setNodeLabel', nodeId, label });
  },
  /** Phase 6 persistent rename, 2026-09-25 — one undoable step per call,
   *  saved with the graph. Send on commit (blur/Enter), not per keystroke. */
  setNodeCustomName(nodeId: string, name: string) {
    sendToJuce({ type: 'setNodeCustomName', nodeId, name });
  },
  /** Phase 6 rename fix, 2026-09-25 — tells C++ a text field has focus, so
   *  its Cmd+Z shortcut leaves the graph alone while the user is typing. */
  setTextEditing(editing: boolean) {
    sendToJuce({ type: 'setTextEditing', editing });
  },
  sendMidiKeyEvent(nodeId: string, status: number, data1: number, data2: number) {
    sendToJuce({ type: 'midiKeyEvent', nodeId, status, data1, data2 });
  },
  setNodeParam(nodeId: string, key: string, value: string, nodeType = 0) {
    sendToJuce({ type: 'setNodeParam', nodeId, key, value });
    // Track device claim with nodeType so direction-aware filtering works:
    // IN nodes (1, 3) only compete with other IN nodes of the same type.
    // OUT nodes (2, 4) only compete with other OUT nodes of the same type.
    if (key === 'midiDeviceId' || key === 'audioDeviceId') {
      if (value) _claimedDevices.set(nodeId, { deviceId: value, nodeType });
      else        _claimedDevices.delete(nodeId);
      _dispatchClaimed();
    }
  },

  /** Convenience wrapper for UDP IN/OUT node settings (port, mode, target/multicast). */
  setUdpSettings(nodeId: string, port: number, mode: 0 | 1 | 2, targetHost = '', multicastAddr = '') {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'udpSettings',
      value: JSON.stringify({ port, mode, targetHost, multicastAddr }),
    });
  },

  /** Convenience wrapper for OSC IN/OUT node settings (port, targetHost, oscAddress). */
  setOscSettings(nodeId: string, port: number, targetHost = '', oscAddress = '/patchy') {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'oscSettings',
      value: JSON.stringify({ port, targetHost, oscAddress }),
    });
  },

  /** Convenience wrapper for MQTT Subscribe node settings. */
  setMqttSubscribeSettings(nodeId: string, host: string, port: number, topic: string,
                            qos: 0 | 1 | 2, username = '', password = '') {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'mqttSubscribeSettings',
      value: JSON.stringify({ host, port, topic, qos, username, password }),
    });
  },

  /** Convenience wrapper for MQTT Publish node settings. */
  setMqttPublishSettings(nodeId: string, host: string, port: number, topic: string,
                          qos: 0 | 1 | 2, retain = false, username = '', password = '') {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'mqttPublishSettings',
      value: JSON.stringify({ host, port, topic, qos, retain, username, password }),
    });
  },

  /** MQTT Console's Send action — a one-shot trigger, not a persisted
   *  setting (unlike the two above), so it reuses the same setNodeParam
   *  envelope but doesn't round-trip through settingsJson on the backend. */
  sendMqttConsole(nodeId: string, topic: string, payload: number) {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'mqttConsoleSend',
      value: JSON.stringify({ topic, payload }),
    });
  },

  setArtNetSettings(nodeId: string, universe = 0, targetHost = '') {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'artNetSettings',
      value: JSON.stringify({ universe, targetHost }),
    });
  },

  setDmxSettings(nodeId: string, devicePath = '', universe = 0) {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'dmxSettings',
      value: JSON.stringify({ devicePath, universe }),
    });
  },

  setDmxConsoleChannel(nodeId: string, channel: number, value: number, commit = false) {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'dmxConsoleChannel',
      value: JSON.stringify({ channel, value, commit }),
    });
  },

  setDmxBlackout(nodeId: string, active: boolean) {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'dmxBlackout',
      value: String(active),
    });
  },

  setArtNetConsoleChannel(nodeId: string, channel: number, value: number) {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'artNetConsoleChannel',
      value: JSON.stringify({ channel, value }),
    });
  },

  setArtNetBlackout(nodeId: string, active: boolean) {
    sendToJuce({
      type: 'setNodeParam', nodeId, key: 'artNetBlackout',
      value: String(active),
    });
  },

  /** Subscribe to claimed-device changes.
   *  Callback receives a Map<nodeId, deviceId> of all current claims.
   *  Returns an unsubscribe function. */
  onClaimedDevices(cb: ClaimedCallback) {
    _claimedSubscribers.push(cb);
    cb(new Map(_claimedDevices));  // immediate replay
    return () => {
      const idx = _claimedSubscribers.indexOf(cb);
      if (idx !== -1) _claimedSubscribers.splice(idx, 1);
    };
  },

  onGraphUpdate(cb: GraphUpdateCallback) {
    _graphUpdateSubscribers.push(cb);
    return () => {
      const idx = _graphUpdateSubscribers.indexOf(cb);
      if (idx !== -1) _graphUpdateSubscribers.splice(idx, 1);
    };
  },

  ready() {
    sendToJuce({ type: 'ready' });
  },

  // wrapId (v0.0.937): created inside that wrap (dropped in its Enter view)
  addNode(nodeType: number, x: number, y: number, paxName = '', wrapId = '') {
    sendToJuce({ type: 'addNode', nodeType, x, y, paxName, wrapId });
  },

  removeNode(nodeId: string) {
    sendToJuce({ type: 'removeNode', nodeId });
    // Release any device claim held by this node
    if (_claimedDevices.has(nodeId)) {
      _claimedDevices.delete(nodeId);
      _dispatchClaimed();
    }
  },

  addConnection(
    sourceNodeId: string, sourcePortId: string,
    targetNodeId: string, targetPortId: string
  ) {
    sendToJuce({ type: 'addConnection', sourceNodeId, sourcePortId, targetNodeId, targetPortId });
  },

  removeConnection(connectionId: string) {
    sendToJuce({ type: 'removeConnection', connectionId });
  },

  // v0.0.966 — Tidy layout: every new position at once, ONE undo step
  layoutNodes(nodes: { id: string; x: number; y: number }[], wraps: { id: string; x: number; y: number }[]) {
    sendToJuce({ type: 'layoutNodes', nodes, wraps });
  },
  moveNode(nodeId: string, x: number, y: number) {
    sendToJuce({ type: 'moveNode', nodeId, x, y });
  },

  // ── Wraps (v0.0.930) ────────────────────────────────────────────────────
  wrapNodes(nodeIds: string[], name: string, ports: string[], x: number, y: number) {
    sendToJuce({ type: 'wrapNodes', nodeIds, name, ports, x, y });   // undoable
  },
  wrapUnwrap(wrapId: string)              { sendToJuce({ type: 'wrapUnwrap', wrapId }); },          // undoable
  wrapRename(wrapId: string, name: string) { sendToJuce({ type: 'wrapRename', wrapId, name }); },   // undoable
  wrapRemove(wrapId: string)              { sendToJuce({ type: 'wrapRemove', wrapId }); },          // wrap + its nodes, undoable
  wrapSetOpen(wrapId: string, open: boolean, ports?: string[]) {
    sendToJuce({ type: 'wrapSetOpen', wrapId, open, ...(ports ? { ports } : {}) });
  },
  // v0.0.935 — ⌥-drag: nodes join / leave wraps (one undo step for the lot)
  // `moves`: the drag that made the drop (start → end), undone with it
  wrapChange(changes: { wrapId: string; add: string[]; remove: string[]; ports: string[] }[],
             moves: { id: string; fromX: number; fromY: number; toX: number; toY: number; wrap?: boolean }[] = []) {
    sendToJuce({ type: 'wrapChange', changes, moves });
  },
  wrapSetPins(wrapId: string, pins: RawWrapPin[]) { sendToJuce({ type: 'wrapSetPins', wrapId, pins }); },   // pin / unpin / rename, undoable
  wrapRemovePort(wrapId: string, handleId: string) { sendToJuce({ type: 'wrapRemovePort', wrapId, handleId }); },   // v0.0.989 — an unwired port, undoable
  wrapMove(wrapId: string, x: number, y: number) { sendToJuce({ type: 'wrapMove', wrapId, x, y }); },
  setViewport(x: number, y: number, zoom: number) {
    sendToJuce({ type: 'setViewport', x, y, zoom });
  },
};

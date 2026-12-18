![Patchy](Assets/PatchyLogo.jpg)

## About

**Patchy** is a JUCE 8 VST3 / AU / Standalone node-graph audio/MIDI plugin with a React/ReactFlow UI served via `WebBrowserComponent`. It lets you build and connect audio and MIDI processing chains visually — in real time, inside your DAW or as a standalone application — and extend it with custom node types compiled as dynamic libraries (`.dylib` / `.so` / `.dll`) without recompiling the host.

> Version 0.1.17

[![Build](https://github.com/eLeMenCy/Patchy/actions/workflows/build.yml/badge.svg?branch=dev)](https://github.com/eLeMenCy/Patchy/actions/workflows/build.yml)

---

## Table of Contents

<!-- TOC -->
  * [About](#about)
  * [Table of Contents](#table-of-contents)
  * [Feature Overview](#feature-overview)
  * [Project Structure](#project-structure)
  * [Built-in Nodes](#built-in-nodes)
  * [Signal Flow Visualisation](#signal-flow-visualisation)
  * [DAW Mode](#daw-mode)
    * [Safety locks](#safety-locks)
  * [Standalone Mode](#standalone-mode)
  * [Pax System](#pax-system)
    * [Pax folder locations](#pax-folder-locations)
    * [Bundled Pax](#bundled-pax)
    * [Parameter persistence](#parameter-persistence)
    * [Dynamic port counts](#dynamic-port-counts)
    * [Building a Pax](#building-a-pax)
  * [Patch Files](#patch-files)
    * [Burger menu `☰` (top-right)](#burger-menu--top-right)
  * [Fragment Export / Import](#fragment-export--import)
    * [Export](#export)
    * [Import — Ghost Overlay UX](#import--ghost-overlay-ux)
  * [MIDI Morpher](#midi-morpher)
  * [Wraps](#wraps)
  * [Channel Selection](#channel-selection)
  * [Undo / Redo](#undo--redo)
  * [Keyboard Shortcuts](#keyboard-shortcuts)
  * [Building](#building)
    * [Prerequisites](#prerequisites)
    * [Host (VST3 / AU / Standalone)](#host-vst3--au--standalone)
    * [UI dev server (hot reload)](#ui-dev-server-hot-reload)
  * [Writing a Pax](#writing-a-pax)
    * [Optional exports](#optional-exports)
  * [API Reference](#api-reference)
    * [PAX_Descriptor](#pax_descriptor)
    * [PAX_MidiEvent](#pax_midievent)
    * [PAX_ParameterInfo](#pax_parameterinfo)
    * [PAX_Value  *(new in API v2, gained `portIndex` in API v3)*](#pax_value-new-in-api-v2-gained-portindex-in-api-v3)
    * [PAX_ProcessContext  *(new in API v2, gained a DMX universe path in API v4)*](#pax_processcontext-new-in-api-v2-gained-a-dmx-universe-path-in-api-v4)
  * [Thread Safety](#thread-safety)
  * [Performance](#performance)
  * [Licensing](#licensing)
<!-- TOC -->

---

## Feature Overview

- **Visual node graph** — drag, connect and rearrange processing nodes on a zoomable/pannable canvas
- **Strict port typing** — connections are only valid between matching protocol types (MIDI, Audio, OSC, DMX, ArtNet, MQTT, UDP); a UDP node can never be wired directly into an MQTT node or any other mismatched protocol, by design — cross-protocol bridging is meant to go through dedicated converter Pax, not a raw connection
- **Centred node drop** — nodes appear centred on the drop point, sized correctly for every node type
- **Real-time signal flow** — ports and edges animate with live MIDI flash and audio VU colour (green → yellow → red); DMX gets its own treatment, gradual amber intensity tracking the actual channel value rather than a discrete flash, matching its nature as a continuously-held signal rather than a discrete event
- **512-channel DMX universe** — a dedicated wide-payload path (`PAX_ProcessContext`'s `dmxFrameIn`/`dmxFrameOut`, API v4) separate from the general `PAX_Value` mechanism, whose 56-byte inline buffer previously truncated any DMX-carrying node — built-in and Pax alike — to its first 56 of 512 channels
- **Multi-source DMX merging** — several sources (Pax or built-in) feeding the same DMX Out combine correctly via HTP (Highest Takes Precedence), the same convention real DMX consoles/mergers use, rather than the last one silently overwriting the others
- **Colour-coded connection preview** — the dashed line shown while dragging a new connection matches the source port's own protocol colour, not a fixed generic accent
- **Per-port VU** — multi-output nodes (Splitter, Spectrumyser) colour each output dot independently
- **Per-port typed Pax flash** — a Pax with multiple differently-typed Value ports (e.g. MQTT + DMX on the same node) flashes each output in its own correct protocol colour, not one blanket colour for the whole node
- **Automatic Hybrid/Converter node colouring** — a Pax's overall colour is auto-detected from its own declared ports: a type present on only one side (input or output) marks it a Converter (fuchsia); every type mirrored on both sides gives it a single native colour if there's only one, or Hybrid (orange) if there's more than one — e.g. Envelope (Audio+MIDI, mirrored) is Hybrid, `MqttToValuePax` (MQTT in, generic out — not mirrored) is a Converter
- **Live read-only Pax parameters, folding settings for multi-param Pax** — a Pax can mark a parameter as a live display rather than an editable control (`PAX_isParameterReadOnly`), e.g. `OscToValuePax`/`ValueToDMXPax`'s own "Current Value". A Pax with exactly one such display shows it compactly in the node header, no settings toggle needed; a Pax with more than one parameter gets a settings cog instead, folding its full controls behind a click and showing a labelled summary of the rest when closed (e.g. `ValueToDMXPax` folded: "min: 0.00 - max: 1.00 - value: 0.786") — a Pax with exactly one *editable* parameter (`LevelPax`, `AmpPax`) is unaffected either way, always shown directly
- **Per-node channel selection** — Audio IN/OUT nodes expose a settings panel to select any combination of physical channels; supports devices up to 256 channels (e.g. Blackhole 16ch); several Audio In / Out nodes can share one interface, each channel owned by one node (see [Channel Selection](#channel-selection))
- **DAW mode** — full bidirectional audio and MIDI routing between Patchy and your DAW track via a virtual "DAW" device; two AU variants (Patchy instrument, Patchy FX effect); keeps running when the host pauses (Logic) while its window is open, or always as a per-project option; resizable plugin window (size saved per project)
- **Standalone mode** — full standalone app with its own audio device selection, window bounds persistence and last-folder memory; Open Recent and optional reopen-last-project at launch
- **Audio devices that behave** — hardware Audio In/Out devices follow the host's sample rate and buffer size; the Standalone restores your buffer size if the system changes it behind its back; optional startup fade per Audio In device and an automatic short fade after a device dropout (no click when an interface restarts its stream); the Mac won't idle-sleep while an audio device is open
- **Port-in-use and device status** — UDP / OSC / Art-Net In nodes show when their port is taken by another app (red summary + cog dot, retried automatically); DMX In/Out show "in use", "can't open", "disconnected" (an interface unplugged while in use — it reconnects by itself when plugged back in) and half-duplex conflicts; DMX / Art-Net Monitors show NO SIGNAL when input stops; several Art-Net In nodes share one socket on port 6454
- **Sidebar** — pinned, or auto-hide (slides out at the left edge, away again 3 s after the cursor leaves, at once on a click in the graph; stays while a hint is showing). One area per protocol (v0.0.999): the built-in nodes, then the Pax whose **source** is that protocol, by name — each Pax listed once (MIDI to Value / Value to MIDI under MIDI, Envelope under Audio, MIDI to DMX under MIDI); Pax with only generic Values (Value Console, Value Monitor…) are in **Generic**
- **Pax colours** (v0.0.999) — every Pax takes its source protocol's colour, on the canvas and in the sidebar alike: one protocol → that one; several → the main input (Audio first, then MIDI, then the others); only generic Values → the generic colour. A Pax can still set its own with `PAX_getColourCategory`. **Preferences → Display → Classic Pax colours** brings back the earlier canvas scheme (orange for Pax mixing types such as Envelope, fuchsia for converters); the sidebar always sorts and colours by source
- **Log file** — `~/Library/Logs/Patchy/Patchy.log` (lifecycle, devices, diagnostics)
- **DAW device protection** — DAW loopback and DAW host devices locked by default; unlockable via Preferences
- **Patch files** — save/load/new graph state as human-readable `.patchy` JSON files
- **Auto-save** — full graph state persisted automatically via DAW project state
- **Fragment export/import** — select any nodes, export as a reusable `.patchy` fragment, reimport with ghost-placement UX
- **50-step undo/redo** — full graph snapshot history via `⌘Z` / `⌘⇧Z`
- **Per-node Disable/Enable** — power-icon toggle in most nodes' own header (undo-tracked); most nodes cut (stop processing, output goes silent), same-type in-place Pax (Level/Amp/Transpose/StereoSplitter) pass audio/MIDI through unchanged instead, like a normal plugin bypass; not present on the 3 Console nodes, the 7 Monitor nodes, or MIDI Keyboard, since disabling them wouldn't change anything a user could see or hear
- **MIDI CH. Matrix** — a resizable (4×4 to 16×16) channel-remap grid: click a cell to route input channel N to output channel M, with one-to-many fan-out; unmapped channels either dropped or passed through unchanged via a header toggle; live per-channel label flash on activity, mirroring the same real-time flash language used for edges elsewhere; disabled state passes every channel straight through unchanged (N→N), matching Transpose's own bypass behaviour
- **MIDI Out Device channel filter** — a per-device output filter, in the same "Ch. 1, 3, 7" / "Ch. Omni" style as MIDI Monitor's own display filter, but genuinely functional here: only the selected channels actually reach the physical device, everything else is silently held back before it ever leaves the plugin. Handy for narrowing an omni-only synth down to a single receiving channel without needing a full Matrix. Empty selection = Omni (every channel sent), matching this node's own original behaviour, so nothing changes until you opt in
- **MIDI Morpher** — turns MIDI events matching one rule (channel, message, Data1/Data2 ranges) into others: change channel or message type, rescale / invert / fix values, swap Data1/Data2, pitch bend as one 14-bit value; unmatched events pass through or are blocked. Two faces on the same rule — **Basic** (the rule as a sentence, e.g. *"CC 7 on ch 3 → CC 110"*, edited in plain words: When / Send / Value) and **Advanced** (MidiDash-style IN/OUT table, full rule editor); live feedback (matching rows light up, last-morph readout, transfer curves, warnings for parts of a rule that can't apply). See [MIDI Morpher](#midi-morpher)
- **Panic ⚠** — the ⚠ button in the top bar (or ⌘.) sends All Notes Off, All Sound Off and Sustain off on every MIDI Out; with its Preferences options (both on by default) it also blacks out every DMX / ArtNet output and mutes all audio, and stays lit until clicked again
- **MIDI Learn** — click Learn, move a knob or play a key, and the node fills itself in from the next MIDI event at its input: the MIDI Morpher (type, number, channel), MIDI to DMX (CC number), Channel Filter (channel), and the MIDI Out / MIDI Monitor channel filters (the channel replaces the selection)
- **Value fields** — on every node's numeric settings: drag up/down to change a value (⇧ fine), double-click to type it, ⌥ Option + drag to set a range's low and high together (MIDI Morpher); one undo step per drag
- **Note names** — Yamaha (C3 = 60) or Roland (C4 = 60) convention, per node, in MIDI Monitor, MIDI Keyboard and MIDI Morpher
- **In-place rename** — every node, device nodes included (handy with several Audio Outs on one interface): hover a node's title, click the ✎ pencil and type a name (Enter / click away to keep, Escape to cancel); one undo step; saved with the project
- **Parameter persistence** — Pax parameters (sliders, steps) survive graph rebuilds, file loads and app restarts
- **Built-in nodes** — MIDI In/Out, Audio In/Out, MIDI Monitor, Audio Monitor (oscilloscope), Audio Player (file/sine/noise source), MIDI File Player (.mid), MIDI Keyboard (faders, aftertouch, glide), MIDI CH. Matrix (resizable channel-remap matrix), MIDI Morpher (one MIDI rule per node, Basic/Advanced, Learn), UDP In/Out, OSC In/Out, ArtNet In/Out, DMX In/Out, DMX Monitor, DMX Console, ArtNet Monitor, ArtNet Console, OSC Monitor, UDP Monitor, MQTT Subscribe, MQTT Publish, MQTT Monitor, MQTT Console
- **Protocol device nodes** — Phase 3 built-in nodes for network and hardware protocols; UDP, OSC 1.0, Art-Net (ArtDmx), DMX USB (Enttec Pro/Mk2); live byte-rate labels; change-driven activity flash
- **DMX Monitor + Console** — vertical fader bank and bargraph display for all 512 DMX channels; configurable visible count (8/16/24/32); page navigation; dec/pct/hex format; custom name; Blackout button; full undo/redo; Console is output-only
- **ArtNet Monitor + Console** — same 512-channel fader/bargraph as DMX; universe selector (0–32767); universe filter on Monitor (show all or filter by universe, "--" on mismatch); Blackout button; full undo/redo; Console is output-only
- **OSC Monitor** — scrolling message log showing the complete OSC message (address + every typed argument, not just the first); address substring filter; pause/clear; independent raw-capture path so multi-arg messages are never collapsed
- **UDP Monitor** — scrolling log of raw UDP packets with sender IP:port, byte count, and a hex/ASCII toggle display; pause/clear; same independent raw-capture rationale as OSC Monitor
- **MQTT Subscribe** — connects to a broker (via `libmosquitto`) and subscribes to a topic; host/port/topic/QoS/username/password settings; auto-generated unique client ID per instance
- **MQTT Publish** — publishes to a broker topic; topic can be overridden per-message from the incoming value (mirrors OSC Out's address override); numeric payload as plain decimal text; retain flag
- **MQTT Monitor** — pass-through display of MQTT topic+payload traffic; TIME/TOPIC/PAYLOAD scrolling log, pause/clear
- **MQTT Console** — manual topic+payload composer; topic field with a remembered-topics dropdown, numeric payload, explicit Send (button or Enter); pure value source, no broker connection of its own
- **Audio Player** — three source modes: audio file playback (WAV/AIFF always available; FLAC/OGG/MP3 also supported), a sine generator, or white/pink noise; static waveform display with click-to-seek and a moving playhead; log-scale frequency slider with a value box (drag, or type "440", "1.2k") and dB-scale level slider (both default to a conservative, safety-conscious level); source node, output only
- **MIDI File Player** — plays a standard MIDI file (.mid) out of a MIDI Out: all tracks together on their own channels, per-track mute, optional force channel; tempo from the file, the DAW (tempo and transport, in the plugin) or your own BPM; play / pause, back to start, loop, click-to-seek; sounding notes are released on pause and seek
- **Pax system** — drop a `.dylib/.so/.dll` into the Pax folder; it appears in the sidebar within a couple of seconds (the folder is watched; Preferences → Pax folder can switch to a manual "Rescan Pax now"). Taking one out unloads it and its nodes turn into ghosts; a small toast says what changed. A Pax rebuilt while Patchy runs is hot-reloaded: its nodes switch to the new build, keeping their parameter values and wires (a build whose ports changed needs a restart). Each Pax is loaded from a private temporary copy, so the original in the Pax folder can be rebuilt or overwritten at any time
- **Dynamic port counts** — Pax can change their output port count at runtime (e.g. Spectrumyser band count) without audio interruption
- **Restructured burger menu** — `☰` top-right opens File and Edit flyout submenus with keyboard shortcuts
- **Hint panel** — hover any node, button, port or edge to see a description in the sidebar hint panel; hovering a Value edge (a Pax adapter/converter's generic value port) shows its current, live numeric value, updating continuously while hovered
- **Wraps** — select a few nodes, `⌘G`, and they fold into one box showing only the connections that cross its border; its ⚙ panel shows every Pax parameter inside; open it in place to work on the nodes, fold it back, unwrap (`⌘⇧G`); saved with the project, undoable; nothing changes in the processing. See [Wraps](#wraps)
- **Reduce visual effects** — Preferences → Display: no shadows, glows, blur, transitions or glowing wires, for older machines (Linux especially); wire flashes and meters keep working
- **Performance overlay** — Preferences → Display, or ⇧⌘P / Ctrl+Shift+P: frames per second, average / worst frame time, frames over 33 ms and a strip of the last 120 frames; below, every push from the engine reaching the UI each second and the JS time spent on it
- **Snap to grid** — dragged nodes land on an invisible grid (6 / 12 / 24 / 48 px, in line with the canvas dots); `G` switches it, `⌘` held while dragging places a node freely; Preferences → Grid
- **Tidy layout** — `⌥⌘L` (or ☰ → Edit → Tidy layout) lays the graph out left to right in signal order: separate chains stacked, a folded or open wrap moved as one box (its inside is tidied in its Enter view only), nodes with no wires left where they are unless covered (then the nearest free spot); on the grid when snap is on; one undo step; nodes glide into place (Preferences → Tidy layout)
- **Fold/Unfold** — double-click header to collapse nodes; edges merge gracefully to centre
- **Crash screen** — if the UI ever hits an error it shows it (Copy error / Reload UI) instead of going blank; the patch keeps running
- **WebView UI** — React + ReactFlow running inside JUCE's `WebBrowserComponent`; all UI logic is TypeScript, all audio logic is C++

---

## Project Structure

```
Patchy/
├── Source/                          Core C++ engine
│   ├── PatchyProcessor.h/.cpp       AudioProcessor — owns all state
│   ├── PatchyEditor.h/.cpp          AudioProcessorEditor + keyboard shortcuts
│   ├── WebBridge.h                  JS↔C++ bridge — class declaration (all 5 .cpp below implement it)
│   ├── WebBridge.cpp                Browser/WebView plumbing + constructor
│   ├── WebBridge_Dispatch.cpp       Message dispatcher — handleMessage() + all its handlers
│   ├── WebBridge_Push.cpp           Push-to-UI functions + 30fps timer
│   ├── WebBridge_FileIO.cpp         File save/open/new + Undo/Redo
│   ├── WebBridge_Fragments.cpp      Fragment export/import dialogs
│   ├── GraphModel.h/.cpp            UI data model (message thread)
│   ├── ProcessingGraph.h/.cpp       Topological sort + audio/MIDI routing
│   ├── NodeProcessor.h/.cpp         Abstract base — single + multi-port buffers
│   ├── MidiDeviceNodes.h/.cpp       MIDI In (type 1) + MIDI Out (type 2)
│   ├── AudioDeviceNodes.h/.cpp      Audio In (type 3) + Audio Out (type 4)
│   │                                Includes AudioDeviceManager + multi-channel FIFO
│   ├── UdpDeviceNodes.h/.cpp        UDP In (type 8) + UDP Out (type 9) + UdpDeviceManager
│   │                                Background socket thread, lock-free FIFO, byte-rate counter
│   ├── UdpMonitorNode.h/.cpp        UDP Monitor (type 21) + UdpMonitorBuffer
│   │                                Full-detail raw capture (sender IP/port), independent of routed PAX_Value
│   ├── MqttDeviceNodes.h/.cpp       MQTT Subscribe (22) + Publish (23) + Monitor (24) + Console (25) + MqttDeviceManager
│   │                                libmosquitto — first external C library dependency in the project
│   ├── OscDeviceNodes.h/.cpp        OSC In (type 10) + OSC Out (type 11) + OscDeviceManager
│   │                                Manual OscCodec (no juce_osc), OSC 1.0, byte-rate counter
│   ├── OscMonitorNode.h/.cpp        OSC Monitor (type 20) + OscMonitorBuffer
│   │                                Full-detail raw capture, independent of routed PAX_Value
│   ├── ArtNetDeviceNodes.h/.cpp     ArtNet In (type 12) + ArtNet Out (type 13) + ArtNetDeviceManager
│   │                                Manual ArtNetCodec, ArtDmx, port 6454, change-driven flash
│   ├── SerialPort.h                 Cross-platform serial port abstraction (POSIX + Win32, no deps)
│   ├── DmxDeviceNodes.h/.cpp        DMX In (type 14) + DMX Out (type 15) + DmxDeviceManager
│   │                                EnttecProCodec, Mk2 auto-detection, universe 0/1
│   ├── DmxMonitorNode.h/.cpp        DMX Monitor (type 16) + DmxMonitorBuffer
│   ├── DmxConsoleNode.h/.cpp        DMX Console (type 17); #includes DmxMonitorNode.h
│   ├── ArtNetMonitorNode.h/.cpp     ArtNet Monitor (type 18) + ArtNetMonitorBuffer; #includes DmxMonitorNode.h
│   ├── ArtNetConsoleNode.h/.cpp     ArtNet Console (type 19); #includes ArtNetMonitorNode.h
│   │                                DmxMonitorBuffer, vertical faders, 30Hz telemetry
│   ├── MidiMonitorNode.h/.cpp       MIDI Monitor (type 5)
│   ├── AudioMonitorNode.h/.cpp      Audio Monitor (type 6)
│   ├── MidiKeyboardNode.h/.cpp      MIDI Keyboard (type 7)
│   ├── MidiChMatrixNode.h           MIDI CH. Matrix (type 27) — resizable channel-remap grid
│   ├── MidiMorpherNode.h            MIDI Morpher (type 28) — one MIDI rule per node, live feedback, Learn
│   ├── MidiFilePlayerNode.h         MIDI File Player (type 29) — .mid playback, file / host / manual tempo
│   ├── VirtualMidiPorts.h           Virtual MIDI ports (Patchy Vin-N / Vout-N), owned by the processor
│   ├── ArtNetReceiver.h/.cpp        One shared UDP 6454 socket for every Art-Net In node
│   ├── PortBindState.h              Port-in-use detection + quiet retry (UDP / OSC / Art-Net In)
│   ├── StartupFadeRegistry.h        Per-device startup fade list (Audio In), app-wide
│   ├── SleepGuard.h/.cpp            Blocks idle sleep while a hardware audio device is open (macOS)
│   ├── PatchyLog.h/.cpp             Async file logger → ~/Library/Logs/Patchy/Patchy.log
│   ├── DiagLog.h                    TEMPORARY timestamped diagnostics (audio click investigation)
│   ├── AppSettings.h                App-wide settings JSON (recent files, reopen last project)
│   ├── AudioPlayerNode.h/.cpp       Audio Player (type 26); file playback (WAV/AIFF/FLAC/OGG/MP3), sine, or noise
│   │                                AudioPlayerState survives graph rebuilds; log-scale frequency, dB level
│   └── StandaloneApp.h/.cpp         Standalone wrapper (window bounds, file location)
│
├── Pax/                          Pax ecosystem
│   ├── PaxAPI.h                   The ONLY header a Pax author needs
│   ├── PaxRegistry.h/.cpp         Loads Pax, owns DynamicLibrary handles
│   ├── PaxScanner.h/.cpp          Discovers Pax in platform folders
│   ├── CMakeLists.txt             Builds every Pax (universal on macOS) + Pax_Install target
│   ├── build_pax.sh / .bat        Build every Pax from the command line
│   ├── LevelPax/                  Audio level control (-60dB to +6dB)
│   ├── AmpPax/                    Audio amplifier (0dB to +24dB)
│   ├── TransposePax/              MIDI transpose (-24 to +24 semitones)
│   ├── ChannelFilterPax/          MIDI channel filter/force (study example, pairs with TransposePax)
│   ├── EnvelopePax/               Audio envelope → MIDI CC converter
│   ├── StereoSplitterPax/         Stereo → Left + Right split (1 in / 2 out)
│   ├── MqttToValuePax/            MQTT → Value (the Value hub's MQTT way in, topic filter)
│   ├── ValueToMqttPax/            Value → MQTT (topic, float / int / ON-OFF)
│   ├── UdpToValuePax/             UDP → Value (text / float / int, prefix filter)
│   ├── ValueToUdpPax/             Value → UDP (text / float / int)
│   ├── AudioToValuePax/           Audio → Value (level / gate, RMS / peak, band)
│   ├── ValueToAudioPax/           Value → Audio (CV / VCA)
│   ├── OscToValuePax/             OSC → Value (the Value hub's OSC way in, address filter)
│   ├── ValueToOscPax/             Value → OSC (address, float / int)
│   ├── ValueToDMXPax/             Value → DMX (8 / 16-bit, ranges)
│   ├── DmxToValuePax/             DMX → Value (one channel, 8 / 16-bit, Learn)
│   ├── ArtNetToValuePax/          Art-Net → Value (DmxToValuePax's source, built for Art-Net)
│   ├── ValueToArtNetPax/          Value → Art-Net (ValueToDMXPax's source, + Universe)
│   ├── DmxToArtNetPax/            DMX → Art-Net bridge (whole universe, + Universe)
│   ├── ArtNetToDmxPax/            Art-Net → DMX bridge (DmxToArtNetPax's source)
│   ├── SpectrumyserPax/           FFT spectrum analyser with band outputs
│   ├── MidiToDmxPax/              MIDI CC → DMX channel adapter
│   ├── MidiToValuePax/            MIDI → Value (the Value hub's MIDI way in)
│   ├── ValueToMidiPax/            Value → MIDI (CC, note gate / pitch, bend, program; rate-limited)
│   ├── ValueConsolePax/           Faders that send Values (Step, Ramp) — testing the Value hub
│   ├── ValueMonitorPax/           Shows a Value: current, min / max, count, scrolling graph
│   └── VuMeterPax/                VU meter (RMS, stereo / left / right, audio through)
│
├── UI/                              React / TypeScript frontend
│   └── src/
│       ├── App.tsx                  ReactFlow canvas, graph sync, port activity, menus
│       ├── Bridge.ts                JS↔C++ typed façade + subscriber system
│       ├── NodeUtils.tsx            Shared hooks, components + style helpers (incl. isLikelyCompleteHost, portColour)
│       ├── GenericNode.tsx          Main shell for device nodes + Pax nodes (types 1–4, 8–15, 22–23, 100+)
│       ├── AudioDeviceUI.tsx        Audio In/Out settings panel + summary
│       ├── UdpDeviceUI.tsx          UDP In/Out settings panel + summary
│       ├── OscDeviceUI.tsx          OSC In/Out settings panel + summary
│       ├── MqttDeviceUI.tsx         MQTT Subscribe/Publish settings panels + summaries
│       ├── ArtNetDeviceUI.tsx       ArtNet In/Out settings panel + summary
│       ├── DmxDeviceUI.tsx          DMX In/Out settings panel + summary
│       ├── MidiMonitorNode.tsx      MIDI Monitor node (type 5)
│       ├── AudioMonitorNode.tsx     Audio Monitor node (type 6)
│       ├── MidiKeyboardNode.tsx     MIDI Keyboard node (type 7)
│       ├── KbdFaders.ts             MIDI Keyboard faders — types, labels, MIDI out (shared with the wrap panel)
│       ├── MidiDeviceUI.tsx         MIDI In/Out device summary + MIDI Out channel filter panel
│       ├── MidiChMatrixNode.tsx     MIDI CH. Matrix node (type 27)
│       ├── MidiMorpherNode.tsx      MIDI Morpher node (type 28) — Basic/Advanced faces, live feedback, Learn
│       ├── MidiFilePlayerNode.tsx   MIDI File Player node (type 29) — transport, tempo button, track mutes
│       ├── WrapNode.tsx             Wraps — the folded box and the open-wrap frame (drawn-only, derived in App.tsx)
│       ├── MorpherCore.ts           MIDI Morpher rule logic (mirrors the C++ engine), no React
│       ├── MorpherBasic.ts          MIDI Morpher Basic mode: rule ↔ plain-words conversion, sentence, note names
│       ├── Learn.ts                 Generic MIDI Learn: decodeLearned + useMidiLearn hook
│       ├── LearnButton.tsx          Shared Learn pill ("● Listening…")
│       ├── DmxShared.tsx            Shared DMX types, constants, DmxFader, DmxSettingsPanel, NameInput
│       ├── DmxMonitorNode.tsx       DMX Monitor node (type 16)
│       ├── DmxConsoleNode.tsx       DMX Console node (type 17)
│       ├── ArtNetMonitorNode.tsx    ArtNet Monitor node (type 18)
│       ├── ArtNetConsoleNode.tsx    ArtNet Console node (type 19)
│       ├── OscMonitorNode.tsx       OSC Monitor node (type 20) — scrolling log, full multi-arg display
│       ├── UdpMonitorNode.tsx       UDP Monitor node (type 21) — scrolling log, hex/ASCII toggle
│       ├── MqttMonitorNode.tsx      MQTT Monitor node (type 24) — scrolling log, TIME/TOPIC/PAYLOAD
│       ├── MqttConsoleNode.tsx      MQTT Console node (type 25) — manual topic+payload composer
│       ├── AudioPlayerNode.tsx      Audio Player node (type 26) — waveform + click-to-seek, log-scale frequency, dB level
│       ├── SpectrumyserNode.tsx     Spectrumyser custom node with FFT canvas
│       ├── EnvelopeNode.tsx         Envelope custom node with live canvas
│       ├── ChannelFilterPaxNode.tsx Channel Filter Pax custom node (channel buttons)
│       ├── VuMeter.tsx             VU meter bar graph (the VU Meter node, and pinned on wrap boxes)
│       ├── ValueHubNode.tsx         One node UI for the Value hub converters (header message selector)
│       ├── ValueConsoleNode.tsx     Value Console Pax node (faders, Step, Ramp, + fader)
│       ├── ValueMonitorNode.tsx     Value Monitor Pax node (value, min / max / count, graph)
│       ├── HintPanel.tsx            Hint context, panel, and hint dictionaries
│       ├── Sidebar.tsx              Node palette + hint panel
│       ├── NodeSelect.tsx           Shared custom combobox with hint + warning support
│       ├── DawContext.ts            DAW mode context (loopback + host device toggles)
│       └── PreferencesPanel.tsx     Graph preferences (DAW routing, audio settings)
│
├── FYI/                             Developer notes (gitignored)
│   ├── Architecture.md             Detailed technical architecture + design decisions
│   ├── SessionLog.md               Full chronological dev diary — bug hunts, refactors, commit messages
│   └── Utils/
│       └── migrate_patch_ids.py    Migrate .patchy files: legacy node IDs to current format
│
├── Tests/                           Unit tests (JUCE UnitTest) — CMake target PatchyTests
│   ├── PatchyTestRunner.cpp         Runner (all tests, or one category as argument)
│   ├── GraphModelTests.cpp          Graph model: nodes, ports, connections, cycles, round trip
│   ├── MqttConnectionOwnershipTests.cpp
│   ├── WaitableEventCpuSpinTests.cpp
│   └── MidiMorpherTests.cpp         MIDI Morpher engine, live feedback and Learn
│
├── Tools/                           Developer utilities
│   └── migrate_patchy_v1_to_v2.py  Migrate .patchy files: addonName→paxName
│
├── cmake/
│   └── FyiBackup.cmake              Backs up the git-ignored FYI/ notes at each CMake configure
│
├── CMakeLists.txt                   Main build — host + UI bundle
└── README.md                        This file
```

---

## Built-in Nodes

| Type | Name | Ports | Description |
|------|------|-------|-------------|
| 1 | MIDI In Device | MIDI Out | Receives from a physical or virtual MIDI input, or from the DAW track ("DAW", plugin builds); a device that comes back under a new id (re-plugged on macOS, another machine) is found again by its name |
| 2 | MIDI Out Device | MIDI In | Sends to a physical or virtual MIDI output, or to the DAW ("DAW", plugin builds); optional channel filter; found again by name like MIDI In |
| 3 | Audio In Device | Audio Out | Captures from physical device or DAW track; channel-selectable |
| 4 | Audio Out Device | Audio In | Sends to physical device or DAW track; channel-selectable; speaker safety (v0.1.0): glides on graph changes, fades out when nothing plays, DC block (on by default — off only for CV into a DC-coupled interface) |
| 5 | MIDI Monitor | MIDI In + Out | Inspects MIDI events; pass-through; event table with filters; note names Yamaha (C3) / Roland (C4) |
| 6 | Audio Monitor | Audio In | Stereo oscilloscope; trigger modes; VU zoom |
| 7 | MIDI Keyboard | MIDI In + Out | Virtual keyboard; pitch/mod wheels; glide (drag across the keys); aftertouch, channel or poly (drag down on a held key, or Force Touch / pen pressure); faders (CC, program, 14-bit CC, NRPN) with Learn, pinnable in a wrap; upstream note display; note names Yamaha (C3) / Roland (C4) |
| 8 | UDP In Device | UDP Out | Listens on a UDP port; Unicast · Multicast · Broadcast; live byte-rate |
| 9 | UDP Out Device | UDP In | Sends datagrams to a configured host:port; Unicast · Multicast · Broadcast |
| 10 | OSC In Device | OSC Out | Listens on a UDP port; parses OSC 1.0 messages; live byte-rate |
| 11 | OSC Out Device | OSC In | Sends PAX_Value events as OSC messages to a configured host:port; configurable OSC address |
| 12 | ArtNet In Device | ArtDMX Out | Listens on UDP port 6454; parses ArtDmx; universe filtering; change-driven flash; live byte-rate |
| 13 | ArtNet Out Device | ArtDMX In | Sends PAX_Value blobs as ArtDmx packets to a configured host; configurable universe |
| 14 | DMX In Device | DMX Out | Receives DMX512 from an Enttec DMX USB Pro; serial port selector; Mk2 auto-detection; live byte-rate |
| 15 | DMX Out Device | DMX In | Sends DMX512 to an Enttec DMX USB Pro; universe 0 (Pro) or 1 (Mk2 port 2) |
| 16 | DMX Monitor | DMX In + DMX Out | Displays all 512 DMX channels as vertical bargraphs; pass-through; configurable visible count |
| 17 | DMX Console | DMX Out | 512-channel vertical fader bank; blackout; configurable visible count (8/16/24/32); page navigation; dec/pct/hex format; custom name; output-only (no input port) |
| 18 | ArtNet Monitor | ArtDMX In + ArtDMX Out | Displays all 512 ArtNet channels as vertical bargraphs; pass-through; universe filter; "--" on mismatch |
| 19 | ArtNet Console | ArtDMX Out | 512-channel vertical fader bank; universe selector (0–32767); blackout; configurable visible count; output-only |
| 20 | OSC Monitor | OSC In + OSC Out | Scrolling log of complete OSC messages (address + every typed arg); pass-through; address substring filter; pause/clear |
| 21 | UDP Monitor | UDP In + UDP Out | Scrolling log of raw UDP packets (sender IP:port, byte count, hex/ASCII toggle); pass-through; pause/clear |
| 22 | MQTT Subscribe | MQTT Out | Connects to a broker and subscribes to a topic (`libmosquitto`); host/port/topic/QoS/username/password; payloads: numbers, and ON / true = 1, OFF / false = 0 (v0.0.996); a JSON payload is split into one value per field, tagged `topic#field` (nested `a.b`, arrays `a.0`; numbers, true / false, ON / OFF — other text skipped; v0.0.998) for MQTT to Value's JSON key; source node, output only |
| 23 | MQTT Publish | MQTT In | Publishes to a broker topic (`libmosquitto`); topic overridable per-message from incoming value; payload as plain decimal text ("23.5"), a whole number or ON / OFF when Value to MQTT asks for it (v0.0.996); retain flag; sink node, input only |
| 24 | MQTT Monitor | MQTT In + MQTT Out | Pass-through display of MQTT topic+payload traffic; TIME/TOPIC/PAYLOAD scrolling log |
| 25 | MQTT Console | MQTT Out | Manual topic+payload composer; topic history dropdown, explicit Send; source node, output only, no broker connection of its own |
| 26 | Audio Player | Audio Out | File playback (WAV/AIFF/FLAC/OGG/MP3), sine generator, or white/pink noise; static waveform with click-to-seek, log-scale frequency slider, dB level slider; source node, output only |
| 27 | MIDI CH. Matrix | MIDI In + MIDI Out | Resizable (4×4 to 16×16) channel-remap grid with one-to-many fan-out; unmapped channels dropped or passed (funnel); per-channel activity flash |
| 28 | MIDI Morpher | MIDI In + MIDI Out | One MIDI rule per node: match channel / message / Data1-Data2 ranges, send another channel / message / values (scaled, inverted, fixed, swapped); Basic (sentence) and Advanced (table) faces; live feedback; Learn. See [MIDI Morpher](#midi-morpher) |
| 100+ | Pax nodes | Per descriptor | Dynamically loaded from `.dylib/.so/.dll` |

---

## Signal Flow Visualisation

All ports and edges animate live at 30fps:

**MIDI activity** — flashes bright cyan-white (80ms) on OUT port, edge and downstream IN port

**UDP activity** — flashes steel blue (80ms) on UDP Out port, edge and downstream IN port; live byte-rate label (B/s or kB/s) displayed inline on UDP In nodes while packets are flowing

**OSC activity** — flashes cyan/teal (80ms) on OSC Out port, edge and downstream IN port; live byte-rate label displayed inline on OSC In nodes while messages are arriving

**ArtNet activity** — flashes pale amber (80ms) on ArtDMX Out port, edge and downstream IN port; change-driven (no flash on 44Hz heartbeat refresh, only on DMX value changes); live byte-rate label on ArtNet In nodes

**MQTT activity** — flashes coral/salmon (80ms) on MQTT Out port, edge and downstream IN port; applies to Subscribe, Publish, Monitor and Console alike

**Audio level** — continuously reflects RMS level via colour:
- Silence → dim base colour
- Low → green · Mid → yellow · High → red
- Glow intensity scales with level

**Multi-output nodes** (Splitter, Spectrumyser) colour each output dot independently using per-port RMS.

**Important:** only explicitly connected audio paths produce sound. Observer nodes (AudioMonitor, Spectrumyser) do not route audio to the output unless connected to an AudioOut device node.

---

## DAW Mode

When loaded as a VST3/AU plugin, Patchy operates in DAW mode:

- **"DAW" virtual device** appears at the top of Audio In/Out and MIDI In/Out device combos
- **Several audio nodes per device** — any number of Audio In / Out nodes can share an interface, each owning its channels (a new node starts on the next free stereo pair, or mono per Preferences); a channel owned by another node is greyed in the panel and can be moved over in one click ("move it here?", undoable). On the DAW device (the plugin's stereo track) several nodes share the track as a bus, summed
- **Virtual MIDI ports** (macOS, Linux) — pick **Virtual port** in a MIDI In or MIDI Out node and Patchy appears in every other MIDI app: a MIDI In node becomes **MIDI VIN (N)** and other apps can send to the output **Patchy Vout-N**; a MIDI Out node becomes **MIDI VOUT (N)** and other apps receive from the input **Patchy Vin-N**. In the plugin the DAW track's name is part of the port name ("Patchy Bass Vout-1"), so several Patchy instances never clash. Ports live as long as their node and survive every graph edit. Windows has no virtual ports of its own (use loopMIDI and pick it like any device)
- Selecting "DAW" on AudioIN routes the DAW track's audio into the graph
- Selecting "DAW" on AudioOUT routes processed audio back to the DAW track
- Selecting "DAW" on MIDI In / MIDI Out receives the track's MIDI / sends MIDI back to the host (in Logic, sending to a track works through MIDI Out → "Logic Pro Virtual In")
- **Empty graph** → audio passes through transparently (DAW track unaffected)
- **Two AU variants** — **Patchy** (instrument) and **Patchy FX** (MIDI-controlled effect, AU only — gets the track's audio in Logic); VST3 has the single Patchy
- **Host paused** — some hosts (Logic) stop calling a plugin whose track isn't live; Patchy then keeps its graph running by itself while its window is open (a discreet "Host paused — Patchy running independently" note appears bottom-left), or always if **Preferences → DAW Routing → Keep running when the host pauses, even with this window closed** is on (saved per project)
- **Resizable window** — drag the grip in the bottom-right corner; the size is saved with the project (default 900×600)

### Safety locks

| Setting | Default | Risk if enabled |
|---------|---------|-----------------| 
| DAW loopback (AudioOUT → DAW) | 🔒 Locked | Feedback loop |
| DAW host devices (Bitwig, Ableton, etc.) | 🔒 Locked | Signal doubling |

Both can be unlocked via **Preferences → Graph → DAW Routing**.

---

## Standalone Mode

When launched as a standalone application, Patchy:

- Opens with its own `AudioDeviceManager` — select input/output devices per node
- **Remembers window position and size** across sessions
- **Remembers last file location** — file dialogs reopen in the last used folder
- Audio settings (sample rate, buffer size, feedback mute) configurable via Preferences; if macOS restarts the audio device at another buffer size (e.g. when a second device opens), Patchy puts yours back
- Supports the same patch file workflow as DAW mode, plus **☰ → File → Open Recent** (last 10) and **Preferences → Startup → Reopen last project at launch** (asked on first launch; a moved file can be located)
- Keeps the Mac from idle-sleeping while a hardware audio device is open

---

## Pax System

Pax are shared libraries implementing the `PAX_Descriptor` C API in `Pax/PaxAPI.h`. Discovered at startup by `PaxScanner`, loaded by `PaxRegistry`.

### Pax folder locations

| Platform | Path |
|----------|------|
| macOS | `~/Library/Patchy/Pax/` |
| Windows | `%APPDATA%\Patchy\Pax\` |
| Linux | `~/.patchy/pax/` |

### Bundled Pax

| Pax | Type | Ports | Parameters |
|-------|------|-------|------------|
| Level | Audio | 1in/1out | Level: -60dB to +6dB |
| Amp | Audio | 1in/1out | Amp: 0dB to +24dB |
| Transpose | MIDI | 1in/1out | Semitones: -24 to +24 |
| Channel Filter | MIDI | 1in/1out | Channel (1-16), Mode (Filter: keep only that channel / Force: move everything to it); channel-less messages always pass; a small study example next to Transpose |
| Envelope | AV Hybrid | 1m+1a in / 1m+1a out | Mode, CC, Attack, Release, Band filters |
| Splitter | Audio | 1in/2out | — (L→out1, R→out2) |
| Spectrumyser | Audio | 1in/1-5out | Band count (1-5), per-band frequency range |
| MQTT to Value | Converter | 1 MQTT in / 1 Value out | (v0.0.996, the Value hub's MQTT side) Topic filter (text: empty = all, MQTT wildcards `+` one level, `#` everything below), Input range → Output range (two heads each, linear, not clamped — defaults pass the number through) + INV, Last (read-only). Payloads: numbers; ON / true = 1, OFF / false = 0. **JSON key** (text, v0.0.998): one field of a JSON payload — e.g. `temperature`, `sensor.temp` (Zigbee2MQTT, Tasmota, Shelly…); empty = plain payloads only |
| Audio to Value | Converter | 1 audio in (passed through) / 1 Value out | (v0.1.0, the Value hub's Audio side) LEVEL / GATE in the header; Measure RMS / PEAK; Sensitivity (dB); WHOLE signal or a BAND (low–high Hz, log rail); Damping (ms, one knob); GATE: Threshold + Hold; Output range (two heads) + INV; Level (read-only). Body: a band graphic (live level wave, band, Sensitivity line — v0.1.13, from the retired Audio to DMX). Sends on change only |
| Value to Audio | Converter | 1 Value in + 1 audio in / 1 audio out | (v0.1.0) A VCA: the audio in, its gain set by the value (0 silent, 1 unchanged, 2 = +6 dB); Input range + INV, Gain range, Slew (ms), Gain (read-only). Starts closed |
| Value to MQTT | Converter | 1 Value in / 1 MQTT out | (v0.0.996) Topic (text: empty = the MQTT Publish node's), FLOAT / INT / ON/OFF in the header (ON/OFF: input mapped to 0–1 against Threshold — Home Assistant style switches), Input range → Output range + INV, On change only, Max rate, Last sent (read-only). QoS / retain stay on the Publish node |
| UDP to Value | Converter | 1 UDP in / 1 Value out | (v0.1.1, the Value hub's UDP side) TEXT / FLOAT / INT in the header. TEXT: ASCII numbers (`0.5`, `knob1 0.5;`, `x=0.3 y=0.4` — Max / Pd netsend, Arduino, Python), Field = the nth number, **Prefix** filter (text: `cc7` takes `cc7 0.5`, not `cc70 …`). FLOAT: 32-bit, big / little endian. INT: 8 / 16 / 32-bit, signed or not, big / little endian. Byte offset for both. Input range → Output range + INV, Last (read-only). Replaces UDP Value to MIDI CC (with Value to MIDI) |
| Value to UDP | Converter | 1 Value in / 1 UDP out | (v0.1.1) TEXT / FLOAT / INT in the header. TEXT: Prefix + number (Decimals) + Terminator (none, `\n`, `;`, `;\n` = Pd / Max FUDI). FLOAT: 32-bit, big / little endian. INT: rounded, 8 / 16 / 32-bit, big / little endian. Input range → Output range + INV, On change only, Max rate, Last sent (read-only) |
| UDP to MIDI | Converter | 1 UDP in (+ MIDI merge) / 1 MIDI out | (v0.1.14, the UDP ↔ MIDI bridge) MIDI carried raw in UDP packets — several messages per packet, running status accepted. Format: Raw bytes / Hex text ("90 3C 64"). Messages (read-only). SysEx skipped (Pax MIDI events are 3 bytes) |
| MIDI to UDP | Converter | 1 MIDI in / 1 UDP out (+ MIDI thru) | (v0.1.14) Every MIDI message out in a UDP packet. Format: Raw / Hex; Packing: one message per packet, or one packet per block (56 bytes max, continues in the next). Sent (read-only). SysEx skipped |
| OSC to Value | Converter | 1 OSC in / 1 Value out | (v0.0.995, the Value hub's OSC side) Address filter (text: empty = all, `*` / `?` wildcards, e.g. `/fader*`), Input range → Output range (two heads each, linear, not clamped — the defaults pass the number through unchanged) + INV, Last (read-only) |
| Value to OSC | Converter | 1 Value in / 1 OSC out | (v0.0.995) Address (text: empty = the OSC Out Device's), FLOAT / INT in the header (int = rounded, type tag `i` — for receivers that expect one, e.g. X32 / M32 switches), Input range → Output range (two heads each) + INV, On change only, Max rate, Last sent (read-only) |
| DMX to Value | Converter | 1 DMX in / 1 Value out | (v0.1.2, the Value hub's DMX side) 8-BIT / 16-BIT in the header (16-bit: Channel = coarse, Channel + 1 = fine — moving heads' pan / tilt); Channel (1–512) + **Learn** (move a fader on your console: the channel that moves is picked); Input range in raw steps (0–255 / 0–65535, rescaled when switching) → Output range (default 0–1) + INV; Last (read-only). Sends on change only. One node per channel |
| Value to DMX | Converter | 1 Value in / 1 DMX out | (v0.1.2: in the Value hub, the mirror of DMX to Value — older projects load unchanged) 8-BIT / 16-BIT in the header; DMX Channel (1–512); Input range (default 0–1, clamped) + INV → Output range in raw steps (default 0–255); DMX (read-only, the raw value sent) |
| Art-Net to Value | Converter | 1 Art-Net in / 1 Value out | (v0.1.3, the Value hub's Art-Net side) DMX to Value for Art-Net — same source, same controls: 8 / 16-bit, Channel + Learn, Input → Output + INV, on change only. Reads the universe its Art-Net In passes (the In node filters) |
| Value to Art-Net | Converter | 1 Value in / 1 Art-Net out | (v0.1.3) Value to DMX for Art-Net — same source, same controls, + **Universe** (tags the frame: sources feeding one Art-Net Out merge only within one universe; Art-Net Out sends on its own) |
| DMX to Art-Net | Bridge | 1 DMX in / 1 Art-Net out | (v0.1.4) The whole universe as-is, channel n → channel n — DMX and Art-Net ports can't be wired together directly. Universe (the frame's merge tag, as Value to Art-Net); Active readout (channels above 0, x / 512) |
| Art-Net to DMX | Bridge | 1 Art-Net in / 1 DMX out | (v0.1.4) The same, the other way round (same source); no universe filter — the Art-Net In decides |
| MIDI to DMX | Converter | 1 MIDI in / 1 DMX out | MIDI CC (0-127), DMX Channel (1-512), Current Value (read-only live display) |
| Value Console | Value | 16 Value outs (one per fader shown) | 1 fader to start, + / − fader (up to Preferences → Value Console, default 4); per fader: value, Low / High range (⚙), STEP (jumps Low ↔ High), RAMP (sweeps Low → High → Low on its own; period in ⚙); sends on change, once on load, continuously while ramping; **Ramps on open** (⚙, default Off: a file or session opens with every ramp stopped — v0.0.996) |
| Value Monitor | Value | 1 Value in | Current value (large), min / max / count (⟲ clears), scrolling graph of the last ~6 s, ⏸ |
| MIDI to Value | Converter | 1 MIDI in (passed through) / 1 Value out | Message in the header (click to step, ⇧-click back): CC · Vel (note velocity, note off = 0) · Note (number) · Bend · AT (channel aftertouch) · Prog; Number (box, Any or a CC / note) + **Learn** (the next event sets message, number, channel), Channel (16 buttons + Any, several at once — click toggles, Any clears the rest), Output range (two heads that don't cross, ⌘ drags both) + INV, Last (read-only) |
| Value to MIDI | Converter | 1 Value in / 1 MIDI out | Message in the header: CC · Gate (crossing Threshold plays note #Number at Velocity, back under releases it) · Note (the value picks the note) · Bend · Prog; Number (box) + Learn (from a controller wired into its MIDI In), Channel (16 buttons + Any, several at once: each message goes out on every channel selected — Any = all 16, omni), Input range (two heads) + INV, Threshold, Velocity, On change only, Max rate (per second, 0 = no limit — a value held back is sent as soon as allowed, so the last one always lands), Last sent (read-only) |
| VU Meter | Meter | 1 Audio in / 1 Audio out | (v0.1.8) Small and light: audio straight through; STEREO (two bars) / LEFT / RIGHT in the header (one bar — e.g. a Stereo Splitter's outputs into two meters); RMS; Sensitivity (dB), Damping (ms, the RMS window); green → red bar graph (−60 … +3 dBFS) with a peak line that falls back after a second. Pinned on a wrap box, its level shows as the meter. Replaces Audio Peak to OSC (retired) — the *Audio → OSC* built-in wrap is VU Meter → Audio to Value → Value to OSC |

### Parameter persistence

Pax parameters are automatically saved in `settingsJson` on every change and restored when:
- A patch file is loaded
- The graph is rebuilt (adding/connecting nodes)
- The app is restarted (via DAW project state or patch file)

### Dynamic port counts

Pax can change their output port count at runtime by exporting `PAX_getAudioOutputCount`. Patchy updates the node's ports and routing live — without a full graph rebuild or audio interruption — only when the count actually changes.

### Building a Pax

Recommended — `Pax/build_pax.sh` (macOS/Linux) or `Pax/build_pax.bat` (Windows) builds every bundled Pax in one go:

```bash
cd Pax
./build_pax.sh              # build only, binaries land in Pax/build/pax/
./build_pax.sh --install    # build + copy straight to the Pax folder for your platform
./build_pax.sh --clean      # wipe the build directory first
```

Manual single-Pax build (what the script does under the hood, macOS example):

```bash
cd Pax/SpectrumyserPax
clang++ -std=c++20 -shared -fPIC SpectrumyserPax.cpp \
        -o SpectrumyserPax.dylib
cp SpectrumyserPax.dylib ~/Library/Patchy/Pax/
```

---

## Patch Files

Patches are saved as `.patchy` files — plain JSON containing nodes, connections, viewport and settings. Fully human-readable and tweakable in any text editor.

### Burger menu `☰` (top-right)

The menu is organised into two flyout submenus, opening to the left on hover:

**File ▸**
- **New** `⌘N` — clear the graph (Standalone) · **Clear graph…** in the plugin: asks first, one undo step
- **Open…** `⌘O` — load a `.patchy` file; in the plugin it replaces the graph (one undo step, no shortcut)
- **Open Recent ▸** — the last 10 projects (shared by the Standalone and the plugin); a missing file can be located or removed; **Clear Recent**
- **Save** `⌘S` — save to current file, or prompt if unsaved (Standalone)
- **Save As…** `⌘⇧S` — always prompt for location (Standalone)
- **Export…** — export selected nodes as a fragment (enabled when nodes are selected)
- **Import…** — import a `.patchy` fragment with ghost-placement UX (adds to the graph, replaces nothing)
- **Quit Patchy** `⌘Q` — Standalone only

**Unsaved changes (Standalone):** any edit (an undo step, undo / redo, a node moved) marks the patch edited — a **•** after its name under the menu and in the window's title (*Patchy v0.0.9xx — MyPatch ●*). New, Open…, Open Recent, Quit (`⌘Q`) and the window's close button then ask *"Save changes to …?"* — **Save** (a never-saved patch asks for a name first) / **Don't Save** / **Cancel**. Saving or opening makes it clean again.

**Plugin:** Open… / Open Recent ask *"Replace the current graph?"* — **Export first…** (a .patchy copy, then replace) / **Replace** / **Cancel**; Clear graph… asks *"Clear the whole graph?"* — **Clear** / **Cancel** (only when the graph has nodes; ⌘Z brings it back either way).

In the plugin the DAW saves the graph with the song: there is no Save / Save As, and `⌘N`, `⌘O`, `⌘S`, `⌘⇧S` go to the DAW. On a narrow window, a submenu with no room on the left opens below its row.

**Edit ▸**
- **Undo** `⌘Z` — step back through 50-step history
- **Redo** `⌘⇧Z` — step forward
- **Cut / Copy / Paste** — reserved, coming soon
- **Wrap** `⌘G` — wrap the selected nodes (2 or more)
- **Unwrap** `⌘⇧G` — unwrap the selected wrap (or the open wrap holding a selected node)
- **Delete** `⌫` — remove selected nodes (enabled when nodes are selected)

---

## Fragment Export / Import

Sub-graphs can be saved and reused as `.patchy` fragment files.

### Export
1. Select nodes on the canvas (`⌘`-click on node headers)
2. **☰ → File → Export…** — enabled when nodes are selected, showing count
3. Choose a filename — suggested name is derived from selected node types
4. Only connections between selected nodes are included; external connections are silently dropped

### Import — Ghost Overlay UX
1. **☰ → File → Import…** → file picker opens
2. A dashed bounding box follows the cursor showing node count and "click to place · esc to cancel"
3. The canvas remains fully pannable/zoomable while holding the ghost
4. **Click** → places nodes at cursor position
5. **Escape** or **right-click** → cancels

---

## MIDI Morpher

One rule per node — the node shows the whole route at a glance; chain several Morphers for more. Inspired by MidiDash's Map.

**The rule**
- **IN:** channel (Omni / 1–16), message (Any, Note Off, Note On, Poly AT, CC, Program, Channel AT, Pitch), Data1 range, Data2 range
- **OUT:** channel (Copy / 1–16), message (Copy / a type), Data1 range, Data2 range, **Pull** (OUT Data1 takes the incoming Data2, OUT Data2 takes the incoming Data1)
- An OUT range left at **Min–Max** keeps the value (rescaled only across type ranges, e.g. Pitch 0–16383 → CC 0–127); any other OUT range rescales the IN range onto it (high < low inverts, a single IN value gives a fixed one)
- Pitch bend is one 14-bit value in Data1; Program and Channel AT have no Data2
- Events outside the rule (out-of-range values included — ignored, never clamped) **pass through** (default) or are **blocked** (funnel button); system messages (clock…) always pass; disabled = everything passes unchanged

**Basic and Advanced** — the same rule, two faces; switch in the panel (Basic | Advanced) or with the **B / A** badge in the header. New nodes start in Basic.
- **Basic:** the body reads as a sentence (*"Any Note On → CC 74, value = velocity"*); the panel speaks plain words — **When** (Note On, Note Off, Knob-slider (CC), Pitch bend, Program change, Aftertouch (channel / poly), Any event; which number or any; channel), **Send** (same or another kind, number, channel) and **Value** (same, inverted, fixed at, limited to). Basic sets the ranges and Pull itself. A rule too complex for Basic is shown read-only with **Edit in Advanced**.
- **Advanced:** MidiDash-style IN/OUT table in the body; full editor with transfer curves (how each OUT value follows its IN source) and warnings for settings that can't apply.

**Live feedback** — the IN / OUT row (or sentence half) lights up when an event is morphed; the funnel gets a grey ring when unmatched events pass, red when they're blocked; the last morph is shown under the rule (`ch3 CC 7 = 64 → ch3 CC 110 = 64`); a folded node shows the rule in its header.

**Learn** — click **Learn** in When / Send (Basic) or Input / Output (Advanced), then move a knob or play a key on a controller connected to the Morpher: the type, number and channel are filled in. Incoming events are held back while listening; a key press learns its Note On; click again to cancel, or it gives up after 10 s. One undo step per learned event.

**Value fields** — drag up/down; double-click to type (a number, `min`, `max`, or a note name like `C3`); ⌥ Option + drag sets a row's low and high together (press / release ⌥ during the drag to link / unlink).

---

## Wraps

Several nodes shown as one box, to tidy a busy canvas. A wrap is display and project state only: the nodes inside stay ordinary nodes with ordinary connections, so wrapping never changes what Patchy does with the signal.

- **Wrap** — select 2 or more nodes and press `⌘G` (or **☰ → Edit → Wrap**). The box takes the place of the nodes, named *WRAP* (click the ✎ to rename it).
- **The box's ports** are the connections crossing its border when it was wrapped or folded, plus any made since; each shows the port name and the node it belongs to. Connecting to one connects to that inner port. Signal flashes and VU show on the box as on the nodes inside.
- **Open in place** — the ⤢ button or double-click the box: the nodes come back where they are, inside a dashed frame; fold them back with the frame's ⤡ button. Moving the box moves its nodes; drag the frame by its title bar to move them all.
- **The open frame's ports** — the frame shows the same ports as the folded box (inputs on its left edge, outputs on its right, labelled, ordered by their node from top to bottom, each side centred on the frame's height — the folded box keeps them at the top): wires from outside stop at the frame, and continue inside to their node — far less spaghetti. Both halves flash with the signal; connecting to a frame port connects to the inner port; a port with nothing connected outside keeps its inside part (dimmed) — a port is remembered as soon as a wire from outside crosses the border (open or folded), and stays on the wrap until you remove it: hover its label and click the red **×** (box or frame; undoable). The frame's sides leave room for the labels, and the box and the frame list the ports in the same order.
- **Pax controls** — the box shows a summary of the values of the Pax inside — live read-only values first, in the colour of their Pax's output wires (*● Current Value 0.786*; when several Pax share a name, the node's name is shown instead: *● OSC TO VALUE 0.5*), then the settings (*Min 0.00 · Max 1.00*), up to two lines — hover it to see all of them, live, right there (and in the hint panel); its ⚙ opens a panel with every Pax parameter inside, grouped by node — the same sliders / switches as on the nodes, one undo step per change. Every Pax is listed, the bespoke ones (Spectrumyser, Envelope, Audio→DMX, Audio Peak→OSC, Channel Filter) included — with their mode buttons (Amp / Band, RMS / Freq…) and their Low/High bands as one two-head slider within the node's zoom range (shown only in Band / Freq mode; Spectrumyser: only the bands in use). **Built-in nodes** are listed too, each with its ⏻ where it has one: Audio Player and MIDI File Player (transport, level), DMX / Art-Net Console (blackout, 1–4 faders on a channel of your choice), MIDI Keyboard (its faders), MIDI Out (channel filter), MIDI / Audio In / Out (the selected device, read-only — red when it's missing), MIDI Morpher (its rule as a sentence), Audio Monitor (a small live wave), MIDI Monitor (the last 3 events), MQTT Console (pick a remembered topic, type a value, Send), and the UDP / OSC / Art-Net / DMX / MQTT devices, their monitors and MIDI CH. Matrix (see the table below).
- **📌 Pins** — in the ⚙ panel, the pin next to a parameter puts that control on the folded box itself, ready to use (a live value shows as a large readout); hover its label and click the ✎ to rename it (e.g. *Drive* instead of *Level · AMP*), click its 📌 to unpin it. Pinned values leave the summary; while ⚙ is open the pinned controls hide (like the summary), so pinning never moves the list. Pin, unpin and rename are each one undo step and are saved with the project.
- **⚙ on the open frame** — folds the wrap and opens its ⚙ panel in one click (the way back from the open frame to the box's controls).

  **What can be pinned, node by node** (each listed in the ⚙ panel; ⏻ = its on / off switch can be pinned too):

  | Node | Pinnable controls | ⏻ |
  |------|-------------------|---|
  | Any **Pax** | Every parameter (live read-only values show as a large readout) | ✓ |
  | MIDI In Device | Device (name, read-only; red when missing) | ✓ |
  | MIDI Out Device | Channels (channel filter), Device | ✓ |
  | Audio In / Out Device | Device | ✓ |
  | MIDI Monitor | MIDI (the last 3 events) | — |
  | Audio Monitor | Wave (small live wave) | — |
  | MIDI Keyboard | Its faders (CC, Program, CC 14-bit, NRPN — the ones it shows) | — |
  | DMX Console / ArtNet Console | Blackout, Fader 1–4 (◀ channel ▶ each; how many: Preferences) | — |
  | MQTT Console | Send (one of its remembered topics + a value) | — |
  | Audio Player | Transport, Level | ✓ |
  | MIDI File Player | Transport | ✓ |
  | MIDI Morpher | Rule (its sentence, read-only) | ✓ (bypass) |
  | UDP In / OSC In | Listening (port, mode; read-only) — red when the port is taken | ✓ |
  | UDP Out / OSC Out | Target (host:port, mode / OSC address; read-only) | ✓ |
  | Art-Net In / Out | Listening: universe — red when port 6454 is taken / Target: universe → host — red with no host | ✓ |
  | DMX In / Out | Port (the serial port; read-only) — red when it's disconnected, in use or can't open | ✓ |
  | MQTT Subscribe / Publish | Broker (host:port · topic; read-only) | ✓ |
  | OSC / UDP / MQTT Monitor | Messages (the last 3) | — |
  | DMX / Art-Net Monitor | Levels (the channels the node shows, as small bars) | — |
  | MIDI CH. Matrix | Mapping (read-only, e.g. *1→2 · 3→3+4 · others dropped*) | ✓ |

  Every built-in node can now be listed in a wrap's ⚙ panel. (MQTT's connection state isn't shown in red yet: the UI doesn't get it.)
- **Enter** — the → button on the folded box or the open frame, or `⌘↑` with a wrap (or a node in an open wrap) selected: the canvas shows **only this wrap's nodes**, its outside connections on two rails (left: from outside, right: to outside, flashing with the signal). Each rail entry is the **outside** port at the other end of a wire ("Synth · MIDI In"): drag it to any inner port of the same type to wire it there — a real wire, as if made in the main view. Remove a wire inside and its entry stays on the rail, dimmed, until you leave, so you can rewire it to another inner node. Work as usual inside — a node dropped from the sidebar is created in the wrap. Back with **Main** in the breadcrumb at the top-left, `⌘↓` or `Esc`; the wrap stays folded or open as it was, and each view keeps its own zoom / position.
- **Unwrap** — `⌘⇧G`, **☰ → Edit → Unwrap**, or the box / frame's unwrap button: the wrap goes, the nodes stay.
- **✕** on the box deletes the wrap **and** its nodes (undoable).
- **Add / take out nodes** — hold **⌥ Option** while dragging: drop a node inside an open wrap's frame to add it (the frame lights up, "drop to add"), drop a member outside its frame to take it out (red, "drop to take out"). Its wires stay as they are. ⌥-drop a **folded wrap** into an open one to merge them: its nodes (and their pins) join, it goes. One undo step per drop — ⌘Z puts everything back where the drag began. Without ⌥, dragging works as usual (the frame just grows with its nodes).
- A node belongs to one wrap at most; wraps don't nest. Wrapping nodes from an open wrap, or ⌥-dropping them into another, moves them to the new one.
- **Wrap library** — the 🔖 button on a wrap (folded box or open frame) saves it to `~/Documents/Patchy/Wraps` under its name (asks before replacing one of the same name): its nodes, inner wires, settings, pins and pin labels — not its outside wires. The sidebar's **Wraps** section lists the library; drag one onto the canvas and an independent copy lands there, folded. Hover an item for ✎ rename and 🗑 delete (asks, moves the file to the Trash; wraps already placed aren't affected). The library folder can be changed in **Preferences → Wrap library** (e.g. a shared or synced folder; *Default* goes back to Documents › Patchy › Wraps). If it uses a Pax that isn't installed, that node is placed as a **ghost** (see below) and a warning names what's missing. Device nodes keep their device (pick another if it's busy or absent).
- **Built-in wraps** (v0.1.5; named Factory until v0.1.13) — ready-made converters that come with Patchy, read-only, listed in their source's sidebar section (MIDI → OSC under MIDI…) after its Pax: MIDI ↔ OSC, MIDI ↔ DMX, OSC ↔ DMX, MIDI ↔ MQTT, OSC ↔ MQTT, Audio → DMX / MIDI / MQTT / OSC. Each is *X to Value → Value to Y* (Audio ones start with a VU Meter, its level shown on the box) (the Value hub) in a folded wrap whose box shows the essentials — what it listens to (MIDI type / number / channel, OSC address, MQTT topic, DMX channel, Audio mode), what it sends, the Output range; open it for everything else, 🔖 to keep your edited version in your own library. Generated by `Tools/make_factory_wraps.py` → `Source/FactoryWraps.h`.
- **Ghost nodes** — a node whose Pax isn't installed (a project, fragment or library wrap made on another machine) shows as a greyed, dashed **MISSING: NAME** node. It keeps its place, ports and wires and passes nothing; its settings are kept and saved with the project. Copy the Pax into the Pax folder and the real node comes back by itself (or Preferences → Pax folder → Rescan Pax now in manual mode). Wraps and ghosts fold to their header like any node (double-click the header, or the global fold button); an open wrap folds straight to its header, and unfolding it opens it again. A warning lists the missing Pax when the project opens or the fragment / wrap is dropped.
- Export… of a selected folded wrap exports its nodes — and any wrap whose nodes are all exported goes into the file with them; Import… brings it back as a wrap.

---

## Channel Selection

Audio IN and OUT device nodes support per-node channel selection for multi-channel devices (e.g. Blackhole 16ch, up to 256 channels).

- Click the **⚙ gear icon** on any Audio IN or OUT node header to open the channel settings panel
- Check any combination of channels — the selection is shown as a summary above the device combobox (e.g. `Ch 1, Ch 3, Ch 5`)
- The settings panel adapts its layout (2 / 3 / 4 columns) for 16 / 32 / 128+ channel devices
- **Warn + reset** — if the device is changed and the current channel selection is no longer valid, the selection resets to `Ch 1, Ch 2` and a warning badge appears on the gear icon
- Channel selections are persisted in the patch file and are undo/redo aware

**Several nodes on one interface:**
- Each channel of a device belongs to **one node** (per direction). A new node on a device takes the next free stereo pair (Ch 1–2, 3–4…), or one channel with **Preferences → Audio devices → New audio nodes start mono**
- Channels owned by another node are greyed in the panel (`· Out B`); click one → *"Ch 3 is used by Out B — move it here?"* **✓ Move / ✕ Cancel** (one undo step)
- A device is greyed in the device list only once all its channels are taken
- Pasted fragments, library wraps and opened projects that clash: the earlier node keeps its channels, the later one moves to free ones (a toast says so when none are left)
- **DAW device** — exempt: its track channels are a shared bus; several DAW Outs on the same channels are summed, every DAW In reads the track

**Routing semantics:**
- **Audio IN** — selected physical input channels are captured and wrapped into contiguous graph channels (0, 1, 2…) for downstream nodes
- **Audio OUT** — graph channels (0, 1, 2…) from upstream nodes are routed to the selected physical output channels

---

## Undo / Redo

Patchy maintains a **50-step snapshot history** of the full graph state.

| Action | Snapshot taken |
|--------|---------------|
| Drop a node | ✅ |
| Delete a node | ✅ |
| Draw a connection | ✅ |
| Delete a connection | ✅ |
| Change device selection | ✅ |
| Change node settings | ✅ |
| Import a fragment | ✅ |
| Tidy layout (`⌥⌘L`) | ✅ |
| Rename a node | ✅ |
| Disable / enable a node | ✅ |
| MIDI Learn (a learned event) | ✅ |
| Wrap / unwrap / rename a wrap / delete a wrap | ✅ |
| Pin / unpin / rename a pinned control | ✅ |
| ⌥-drag a node into / out of a wrap | ✅ |
| A value drag (whole drag = one step) | ✅ |
| Move a node | ❌ (intentional — keeps history clean) |
| Move a wrap, open / fold it | ❌ (same reason) |

Undo/Redo is accessible via `⌘Z` / `⌘⇧Z`, or via **☰ → Edit → Undo / Redo**.

---

## Keyboard Shortcuts

**Linux / Windows:** `⌘` is **Ctrl**, `⌥` is **Alt**, `⇧` is **Shift** (e.g. `⌥⌘L` = Ctrl+Alt+L); the menus show them that way.

**Plugin on Linux:** while the Patchy window has the keyboard focus, the DAW's own shortcuts (e.g. Ctrl+O / Ctrl+N in Reaper) don't reach it — the web view keeps the keystrokes. Click the DAW's window first.

| Shortcut | Action |
|----------|--------|
| `⌘N` | New graph (Standalone) |
| `⌘O` | Open patch file (Standalone) |
| `⌘S` | Save (Standalone) |
| `⌘⇧S` | Save As (Standalone) |
| `⌘Q` | Quit (Standalone) |
| `⌘Z` | Undo |
| `⌘⇧Z` | Redo |
| `⌘G` | Wrap the selected nodes |
| `⌘⇧G` | Unwrap the selected wrap |
| `⌘↑` / `⌘↓` (or `Esc`) | Enter the selected wrap / back to the main graph |
| `⌥ Option` + drag a node | Add it to an open wrap (drop inside its frame) / take it out (drop outside) |
| `F` | Fold / unfold all nodes |
| `⌥⌘L` | Tidy layout (also ☰ → Edit) |
| `G` | Snap to grid on / off |
| `⌘` held while dragging a node | Place it freely (snap to grid on) |
| `Space` | Play / Pause the selected Audio Player node |
| `Space Space` (within 400ms) | Return the selected Audio Player node to the start |
| `⌫` (or `Delete`) | Delete the selected node(s) or wire(s) — a selected wire is highlighted |
| Right-click a port | The wires on that port, each with a **×** to disconnect just that one (hovering a row highlights its wire). Works on wrap ports too. Off in Preferences → Wires |
| Double-click header | Collapse / expand node |
| `Escape` | Cancel fragment import ghost / cancel a rename |
| `Shift` + drag on the canvas | Box-select several nodes |
| `⌘` + click on a node | Add / remove a node from the selection |
| Drag a value field up/down | Change it (`⇧` fine steps) |
| `⌥ Option` + drag a value field | Set a range's low and high together |
| Double-click a value field | Type a value (`min`, `max`, a note name…) |

---

## Building

### Prerequisites
- CMake 3.22+
- JUCE 8 (fetched automatically via CMake FetchContent)
- Node.js 18+ and npm (for UI build)
- C++20 compiler
- Runs on macOS 11 (Big Sur) or later (`CMAKE_OSX_DEPLOYMENT_TARGET`, 11.0 by default), Windows 10 or later, Linux with WebKitGTK 4.1
- `libmosquitto` (MQTT support) — fetched and built from source by CMake as a static library (client only, no TLS) and linked into Patchy; nothing to install. The macOS build is universal (arm64 + x86_64) by default; `-DPATCHY_UNIVERSAL=OFF` builds for the host architecture only (faster debug builds).

**Linux** (Ubuntu / Debian names; Arch: `alsa-lib jack2 freetype2 fontconfig libx11 libxcomposite libxcursor libxext libxinerama libxrandr libxrender gtk3 webkit2gtk-4.1 glu mesa`):
`libasound2-dev libjack-jackd2-dev libfreetype-dev libfontconfig1-dev libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev libxrandr-dev libxrender-dev libgtk-3-dev libwebkit2gtk-4.1-dev libglu1-mesa-dev mesa-common-dev`

**Windows** — Visual Studio 2022, the Edge WebView2 SDK (NuGet, where JUCE's CMake looks for it) and pthreads for libmosquitto (vcpkg):
`Install-Package Microsoft.Web.WebView2 -Scope CurrentUser -RequiredVersion 1.0.1901.177 -Source https://www.nuget.org/api/v2`
`vcpkg install pthreads:x64-windows-static-md`, then configure with `-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static-md`

**Linux** — building the LV2 loads Patchy and opens its window once (JUCE writes the plug-in's description), so it needs a display (headless: `xvfb-run -a cmake --build …`).

### Formats

| | Standalone | VST3 | AU (+ Patchy FX) | LV2 | CLAP |
|---|:---:|:---:|:---:|:---:|:---:|
| macOS | ✅ | ✅ | ✅ | ✅ | ✅ |
| Windows | ✅ | ✅ | — | ✅ | ✅ |
| Linux | ✅ | ✅ | — | ✅ | ✅ |

CLAP comes from [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions) (target `Patchy_CLAP`, option `PATCHY_CLAP`, ON). `-DPATCHY_COPY_PLUGINS=OFF` builds without copying the plug-ins to the system folders.

**CI** — every push builds everything (plug-ins, Pax, unit tests) on macOS, Windows, Ubuntu and Arch Linux with GitHub Actions (`.github/workflows/build.yml`); the badge at the top shows the result for `dev`. Pass / fail only — no public downloads. **Private test builds:** Actions → Build → *Run workflow* → tick *private release* — the same builds are zipped per OS (every format + the Pax) and attached to a **draft** release, visible only to the repo owner (delete it once tested). Windows needs Windows 10 or later (JUCE 8, WebView2). The macOS zip is ad-hoc signed (no Developer ID yet): the first launch needs right-click → *Open*, or `xattr -dr com.apple.quarantine` on the unzipped folder. **Linux:** put the Pax in `~/.patchy/pax` (or a `PatchyPax` folder next to the Patchy binary).

### Host (VST3 / AU / LV2 / CLAP / Standalone)

```bash
cmake -B cmake-build-release -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-release -j$(nproc)
```

Useful targets:

| Target | Builds |
|--------|--------|
| `Patchy_All` | Standalone + VST3 + LV2 (+ AU instrument on macOS) |
| `Patchy_CLAP` | CLAP |
| `PatchyFX_All` | Patchy FX (AU MIDI-controlled effect, macOS only) |
| `Pax_Install` | Every bundled Pax, copied to `~/Library/Patchy/Pax/` (Windows: `%APPDATA%\Patchy\Pax`, Linux: `~/.patchy/pax`) |
| `Patchy_Everything` | All of the above in one go |
| `PatchyTests` | Unit tests (`PATCHY_BUILD_TESTS`, ON by default); run the binary, optionally with a category name |

**FYI notes backup** — `FYI/` (developer notes) is git-ignored, so every CMake configure saves it as a timestamped zip (`YYYY-MM-DD_HHMMSS_vX.Y.Z.zip`), only when something changed, keeping the newest 10. Default destination: iCloud Drive `Patchy-FYI-backups` (or `~/Documents/Patchy-FYI-backups`). Options: `PATCHY_FYI_BACKUP` (ON), `PATCHY_FYI_BACKUP_DIR` (any folder, e.g. on a NAS — when it isn't reachable, e.g. NAS not mounted, the backup goes to `~/Documents/Patchy-FYI-backups` instead and the NAS catches up at the next configure once mounted), `PATCHY_FYI_BACKUP_KEEP` (10). See `cmake/FyiBackup.cmake`.

### UI dev server (hot reload)

```bash
cd UI && npm install && npm run dev
```

Configure the host with `-DNODEGRAPH_DEV_MODE=ON` (e.g. in a Debug build): the UI build is skipped and Patchy loads its UI from the Vite dev server (`localhost:5173`), so UI changes show up without rebuilding the plugin.

Patchy is plain CMake, with no presets: open the folder in CLion (its CMake profiles, e.g. `cmake-build-debug`, are per-user in `.idea/`), VS Code (CMake Tools), or generate an Xcode project with `cmake -G Xcode`. Personal presets can go in `CMakeUserPresets.json` (git-ignored).

---

## Writing a Pax

Include only `Pax/PaxAPI.h`. No JUCE dependency required.

```cpp
#include "PaxAPI.h"
#include <cstring>

struct MyPax {};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor() {
    static PAX_Descriptor d {
        "My Pax", "My Studio", "1.0.0",
        2,               // nodeType: 1=MIDI, 2=Audio, 3=AV, 4=Value only
        PAX_API_VERSION,
        1, 1, 0, 0       // audioIn, audioOut, midiIn, midiOut
    };
    return &d;
}

PAX_Instance* PAX_create()           { return new MyPax(); }
void PAX_destroy (PAX_Instance* i)   { delete (MyPax*)i; }
void PAX_prepare (PAX_Instance*, double, int) {}

void PAX_process (PAX_Instance*, const PAX_ProcessContext* ctx)
{
    // Audio pass-through example
    if (ctx->audioIn && ctx->audioOut)
        for (int ch = 0; ch < ctx->numChannels; ++ch)
            if (ctx->audioIn[ch] && ctx->audioOut[ch])
                std::memcpy (ctx->audioOut[ch], ctx->audioIn[ch],
                             (size_t) ctx->numSamples * sizeof (float));

    // MIDI pass-through
    *ctx->midiOutCount = 0;
    for (int e = 0; e < ctx->midiInCount && e < ctx->midiMaxCount; ++e)
        ctx->midiOut[(*ctx->midiOutCount)++] = ctx->midiIn[e];

    // Value ports — live, routed by the host the same way audio/MIDI are:
    // if (ctx->valuesOut && ctx->valueMaxCount > 0) { ... }
}

int   PAX_getParameterCount (PAX_Instance*)                          { return 0; }
void  PAX_getParameterInfo  (PAX_Instance*, int, PAX_ParameterInfo*) {}
float PAX_getParameter      (PAX_Instance*, int)                     { return 0.f; }
void  PAX_setParameter      (PAX_Instance*, int, float)              {}

} // extern "C"
```

### Optional exports

| Symbol | Description |
|--------|-------------|
| `PAX_getAudioOutputCount` | Return current output port count (dynamic ports) |
| `PAX_getValueInputCount` / `PAX_getValueOutputCount` | Return Value port counts (nodeType 4, cross-protocol adapters) — static, no instance needed, fixed at scan time |
| `PAX_getValueInputType` / `PAX_getValueOutputType` | Return the specific type (`PAX_VALUETYPE_*` — MQTT/OSC/DMX/UDP/ArtNet/MIDI/generic) of the Value port at a given index, so a Pax can mix multiple differently-typed ports on one node rather than only generic Value — indexed, static, defaults to generic if not exported |
| `PAX_isParameterReadOnly` | Render a parameter as a live-updating display rather than a draggable control — the host still calls `PAX_getParameter()` to read it, but never calls `PAX_setParameter()` on it from user interaction. For values a Pax wants to surface for visibility (e.g. the last value it received on a Value input) without inviting the user to edit what's actually just a live mirror of incoming data |
| `PAX_isParameterLiveSynced` | Mark an *editable* parameter as also live-synced to the frontend — stays a normal, draggable control, but when the Pax changes its value internally (via `PAX_setParameter` from its own `PAX_process()`, not user interaction), the host also pushes that value to the frontend live so the control's on-screen position visually follows it. Deliberately opt-in per parameter, not a blanket watch-everything mechanism, to avoid racing a user's own in-progress drag on an unrelated control |
| `PAX_getColourCategory` | Override the node's auto-detected colour category (Hybrid/Converter/native-type) — only consulted for a pure-source or pure-sink Pax, the one case the automatic rule can't resolve on its own |
| `PAX_getFFTSize` | Return FFT magnitude bin count (for spectrum display) |
| `PAX_getFFTMagnitudes` | Return pointer to FFT magnitude array |

---

## API Reference

### PAX_Descriptor

```c
typedef struct {
    const char* name;        // Display name in sidebar
    const char* vendor;      // Author/studio
    const char* version;     // Semver string e.g. "1.0.0"
    int         nodeType;    // 1=MIDI, 2=Audio, 3=AV, 4=Value only (see PAX_getValueInputCount/OutputCount below)
    int         apiVersion;  // Must equal PAX_API_VERSION
    int         audioInputs;
    int         audioOutputs;
    int         midiInputs;
    int         midiOutputs;
} PAX_Descriptor;
```

### PAX_MidiEvent

```c
typedef struct {
    int     sampleOffset;
    uint8_t byteCount;
    uint8_t bytes[3];
} PAX_MidiEvent;
```

### PAX_ParameterInfo

```c
typedef struct {
    const char* name;
    float       minValue;
    float       maxValue;
    float       defaultValue;
    float       step;   // 0 = continuous, ≥1 = integer steps
} PAX_ParameterInfo;
```

### Text parameters  *(optional, v0.0.995 — no API version change)*

Next to its numeric parameters, a Pax may have text ones (an OSC address, an address filter, an MQTT topic). Not exporting them means none; nothing else changes.

```c
typedef struct {
    const char* name;          // e.g. "Address"
    const char* defaultValue;  // "" for none
    int         maxLength;     // bytes the Pax keeps (the host truncates longer text)
} PAX_TextParameterInfo;

int  PAX_getTextParameterCount (PAX_Instance*);
void PAX_getTextParameterInfo  (PAX_Instance*, int index, PAX_TextParameterInfo*);
void PAX_setTextParameter      (PAX_Instance*, int index, const char* utf8);
```

The host never calls `PAX_setTextParameter` while `PAX_process` runs on that instance, so the Pax can simply copy the text into its own buffer. The texts are saved with the node (projects, undo / redo) and set again after a rebuild. `PAX_DATA_INT` (also v0.0.995) marks a `PAX_Value` whose number should be sent as an integer where the protocol tells them apart (OSC: type tag `i`).

### PAX_Value  *(new in API v2, gained `portIndex` in API v3)*

```c
typedef struct {
    uint32_t key;        // Integer key resolved from name at setup time
    uint8_t  type;       // Domain: PAX_TYPE_GENERIC/DMX/OSC/MQTT/UDP/ARTNET
    uint8_t  dataType;   // PAX_DATA_FLOAT / PAX_DATA_STRING / PAX_DATA_BLOB
    uint16_t dataSize;   // Byte length of data[] when dataType != PAX_DATA_FLOAT
    float    value;      // Primary payload (default)
    uint8_t  data[56];   // Inline buffer for strings/blobs
    uint8_t  portIndex;  // Which declared Value output port this belongs to
                          // (API v3) — 0 is always a safe default for a Pax
                          // with only one Value output; only matters once
                          // PAX_getValueOutputCount() > 1
} PAX_Value;
```

### PAX_ProcessContext  *(new in API v2, gained a DMX universe path in API v4)*

```c
typedef struct {
    float**              audioIn;        // [numChannels] input channel pointers
    float**              audioOut;       // [numChannels] output channel pointers
    int                  numChannels;    // Always 2 (stereo)
    int                  numSamples;     // Block size
    const PAX_MidiEvent* midiIn;
    int                  midiInCount;
    PAX_MidiEvent*       midiOut;
    int*                 midiOutCount;
    int                  midiMaxCount;
    const PAX_Value*     valuesIn;
    int                  valueInCount;
    PAX_Value*           valuesOut;
    int*                 valueOutCount;
    int                  valueMaxCount;

    // DMX universe (API v4) — a separate wide-payload path from Values
    // above; PAX_Value.data[] is only 56 bytes, nowhere near enough for a
    // full 512-channel universe. Always 512 bytes when non-NULL. Host
    // zero-fills dmxFrameOut and clears *dmxFrameOutValid before each
    // block, so a Pax only needs to touch the channel(s) it actually
    // writes, not all 512. See `ValueToDMXPax` for a worked example.
    const uint8_t* dmxFrameIn;
    bool           dmxFrameInValid;
    uint8_t*       dmxFrameOut;
    bool*          dmxFrameOutValid;
} PAX_ProcessContext;
```

---

## Thread Safety

| Operation | Thread | Mechanism |
|-----------|--------|-----------|
| `NodeProcessor::process()` | Audio | Lock-free per-node buffers |
| `MidiMonitorBuffer::push()` | Audio | Atomic read/write indices |
| `AudioMonitorBuffer::push()` | Audio | Atomic write position |
| `AudioFifo::write/read()` | Audio + Device callback | Pre-allocated ring, `SpinLock` on channel selection |
| `AudioPlayerNode` seek | Message → Audio | Request/consume: UI writes a target sample index to a separate atomic slot; only the audio thread ever writes the actual playback position, consuming (and clearing) the request at the top of its own block — avoids a read-modify-write race a plain cross-thread store into the position itself would hit |
| Graph rebuild | Message | `pendingGraph` atomic swap in `processBlock` |
| Old graph destruction | Message | `graphTrash` deferred bin |
| Dynamic port resize | Message | `suspendProcessing` only when reducing ports |
| `updateNodeAudioOutputCount` | Message | `suspendNotificationsQuiet` to avoid rebuild |
| DAW host audio injection | Audio | Step 2 of `ProcessingGraph::process()` |

**Rule:** no `std::mutex` on the audio thread. All audio↔message communication uses `std::atomic` or lock-free ring buffers / FIFOs.

---

## Performance

Tested on MacBook Air (Apple Silicon), 44100 Hz / 512 samples:

| Scenario | Result |
|----------|--------|
| 200 nodes added in batches | ~52ms total |
| Audio chain: AudioIN → 400 chained Level nodes → AudioOUT | Smooth, no crackle |
| Audio chain: AudioIN → 500 chained Level nodes → AudioOUT | Begins to break down |
| Blackhole 16ch IN → OUT (all 16 channels active) | Smooth, no crackle |

Practical patches rarely exceed 20–50 nodes. The bottleneck at scale is the 30fps port activity CSS injection across all nodes — not the audio processing itself.

---

## Licensing

Patchy uses a **source-open, binary-paid** model:

| What | Cost | Terms |
|------|------|-------|
| Source code | Free | GPL v3 — compile it yourself |
| Official pre-built binary | Paid | Convenience fee — supports development |
| Pax API (`PaxAPI.h`) | Free | MIT — no strings attached |
| Bundled example Pax | Free | MIT — use as reference |

Pax developers are free to license their Pax under any terms — proprietary, MIT, GPL, or anything else.

---

*Patchy v0.1.17 — JUCE 8 · React 19 · ReactFlow · Vite · TypeScript · Lucide*

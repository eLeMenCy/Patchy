#pragma once
#include <juce_audio_devices/juce_audio_devices.h>   // v0.0.960 — MidiDeviceListConnection
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>
#include <optional>
#include <vector>
#include <atomic>
#include "GraphModel.h"
#include "../Pax/PaxRegistry.h"

#include "MidiMonitorNode.h"
#include "AudioMonitorNode.h"
#include "ArtNetConsoleNode.h"
#include "OscMonitorNode.h"
#include "UdpMonitorNode.h"
#include "MqttDeviceNodes.h"

/**
 * WebBridge
 *
 * Follows the exact pattern from JUCE's own WebViewPluginDemo.h and
 * Jan Wilczek's tutorial:
 *
 *  Release  – assets are bundled as a zip in BinaryData.
 *              A resource provider opens the zip via juce::ZipFile and
 *              serves each file by path.
 *              goToURL(WebBrowserComponent::getResourceProviderRoot()) loads the UI.
 *
 *  Dev mode – goToURL("http://localhost:5173") directly.
 *              pageAboutToLoad only allows the dev server URL and the
 *              resource root to prevent accidental navigation.
 */
// Per-node port activity — sent at 30fps alongside audio snapshots
// Small, dedicated status struct for AudioPlayerNode's own periodic push —
// deliberately kept separate from PortActivity below (which already covers
// every other node type) rather than extending it, to avoid any risk to
// that larger, already-established mechanism.
struct AudioPlayerStatus
{
    juce::String nodeId;
    double       fraction = 0.0;   // playhead position, 0.0-1.0
    bool         playing  = false;
};

// Reports a fresh file load that happened via the restore-on-rebuild path
// (project reload, or a graph rebuild after a settings commit) — that path
// loads the file correctly on the backend directly, with no way to push an
// event to the UI itself, unlike the manual browse path's own dedicated
// callback. Collected and consumed (flag cleared) once per load by
// PatchyProcessor::collectPendingAudioPlayerFileLoads(), then reported to
// the frontend the same way the manual browse path's own result already is.
struct AudioPlayerFileLoadedInfo
{
    juce::String nodeId;
    juce::String fileName;
    juce::String filePath;
    std::vector<std::pair<float, float>> peaks;
    int    numSamples = 0;
    double sourceSampleRate = 0.0;
};

struct PortActivity
{
    juce::String      nodeId;
    int               midiOutEvents = 0;   // MIDI events since last push
    int               deviceSent    = 0;
    int               paxMidiOut    = 0;   // v0.1.14 — a Pax's own MIDI output events (its MIDI port's flash)   // v0.1.11 — MIDI Out device: events that passed its channel filter (header flash)
    float             audioRmsL     = 0.f;
    float             audioRmsR     = 0.f;
    std::vector<float> portRms;           // per-output-port RMS for multi-port nodes
    // For keyboard nodes: active notes in inputMidi this frame
    std::vector<std::pair<uint8_t,uint8_t>> incomingNotes; // {status, note}
    int               udpBytes      = 0;   // bytes received since last push (UDP In nodes only)
    int               portInUse     = 0;   // v0.0.916 — UDP/OSC/ArtNet In: port that can't be bound, 0 = fine
    int               dmxStatus     = 0;   // v0.0.916 — DMX In/Out: 0 fine, 1 in use, 2 can't open, 3 half-duplex conflict
    bool              dmxIsMk2      = false; // true if Enttec Pro Mk2 detected
    // Current DMX channel level (0.0-1.0), read straight from the node's own
    // lightweight PAX_Value mirror (outputValues[0].value when its type is
    // PAX_TYPE_DMX) — works uniformly for built-in DMX nodes and any DMX-
    // emitting Pax alike, no per-class special-casing needed. Persists
    // between change-detected updates (built-in nodes only touch
    // outputValues[0] on an actual change, leaving the slot's last real
    // value in place otherwise), so this reflects "current channel level",
    // not "did something just happen" — the two are different questions,
    // see Architecture.md for why that distinction matters here.
    float             dmxValue      = 0.f;
    // {parameterIndex, currentValue} for each of this node's read-only
    // parameters (see PaxAPI.h's PAX_isParameterReadOnly) — empty for
    // every node except a Pax that has at least one. Deliberately
    // separate from the editable-parameter sync path (settingsJson),
    // which the user may be actively dragging — this only ever carries
    // values nothing in the UI lets the user set, so there's no risk of
    // this live poll racing against a user's own in-progress edit.
    std::vector<std::pair<int, float>> paxReadOnlyValues;
    // Set (to the node's freshly-updated settingsJson) when a parameter
    // marked live-synced (see PaxAPI.h's PAX_isParameterLiveSynced) has
    // just been changed by the Pax's own backend logic, not by the user —
    // e.g. UdpValueToMidiCCPax's "MIDI CC" following an incoming 5-byte
    // packet's own CC-number override. Empty otherwise (the overwhelming
    // majority of pushes). Deliberately narrow, opt-in per parameter —
    // unlike paxReadOnlyValues above, this DOES go through the same
    // settingsJson path a user's own edits use, since the point here is
    // moving a still-editable slider's on-screen position, not a
    // display-only mirror — so only a Pax that explicitly opts a specific
    // parameter in can ever trigger this, keeping every other parameter
    // free of any risk of racing a user's own in-progress drag.
    juce::String      liveSyncedSettingsJson;
    // Current value of each declared GENERIC-typed ("Value" edge — fuchsia/
    // Converter colour) output port, in declared-port order — Phase 5's own
    // "live numeric readout on hover" feature. Deliberately NOT keyed by an
    // explicit port index: ordered to match exactly how the frontend's own
    // already-available `ports` array orders this node's Value-classified
    // ports (both ultimately iterate the same underlying declared-port-index
    // sequence, filtering on the same "generic type" criterion), so the
    // frontend can correlate the Nth Value-labelled port in its own port
    // list to the Nth entry here directly, with no label-text parsing
    // needed. Empty for every node except a Pax with at least one declared
    // generic value output. Persists between writes, same "current value"
    // (not "did it just change") reasoning as dmxValue above.
    std::vector<float> genericValuePortValues;
    // Channel-flash feature, 2026-09-20 — one bit per channel (1-16),
    // MidiChMatrixNode only, empty (0) for every other node. Mirrors the
    // node-level midiOutEvents flash above, but at channel granularity —
    // see MidiChMatrixNode.h's own drainInputChannelActivity()/
    // drainOutputChannelActivity() for the full story.
    std::uint16_t     inputChannelActivity  = 0;
    std::uint16_t     outputChannelActivity = 0;
    // v0.0.926 — MidiMorpherNode only (isMorpher): events matched / passed /
    // blocked since the last poll, and the last morph (MidiMorpherNode::packMorph).
    bool              isMorpher     = false;
    int               morphMatched  = 0;
    int               morphPassed   = 0;
    int               morphBlocked  = 0;
    std::uint64_t     morphLast     = 0;
    // v0.0.929 — generic MIDI Learn: the event a node captured since the last
    // poll (NodeProcessor::captureLearn packing), 0 = none.
    std::uint64_t     learned       = 0;
};

struct SpectrumSnapshot
{
    juce::String       nodeId;
    double             sampleRate  = 44100.0;
    int                bandCount   = 3;
    std::vector<float> magnitudes; // FFT_SIZE/2 magnitude bins
    std::vector<float> bandLow;    // Hz
    std::vector<float> bandHigh;   // Hz
};

// Free struct — used by both WebBridge and PatchyProcessor
struct AudioSnapshot
{
    juce::String        nodeId;
    double              sampleRate = 48000.0;
    std::vector<float>  left;
    std::vector<float>  right;
};

class WebBridge : public juce::Component,
                  private juce::Timer
{
public:
    explicit WebBridge (GraphModel& model,
                       PaxRegistry* registry = nullptr,
                       std::function<void(const juce::String&, const juce::String&)> onSetMidiDevice  = nullptr,
                       std::function<void(const juce::String&, const juce::String&)> onSetAudioDevice = nullptr,
                       std::function<std::vector<MidiMonitorBatch>()> drainMonitor = nullptr,
                       std::function<std::vector<AudioSnapshot>()> getAudioSnapshots = nullptr,
                       std::function<void()>                      clearGraphTrash   = nullptr,
                       std::function<std::vector<PortActivity>()>  getPortActivity   = nullptr,
                       std::function<void(const juce::String&, uint8_t, uint8_t, uint8_t)> onMidiKeyEvent = nullptr,
                       std::function<void(const juce::String&, const juce::String&)>          onSetNodeLabel = nullptr,
                       std::function<void(const juce::String&, int, float)>                      onSetPaxParameter = nullptr,
                       std::function<void()>                                                          onNewGraph          = nullptr,
                       std::function<void(const juce::String&)>                                       onLoadGraph         = nullptr);
    ~WebBridge() override
    {
        stopTimer(); graph.onEdited = prevOnEdited;   // v0.0.968 — give the processor its hook back
        // v0.0.980 — the web view's own teardown (on Linux: WebKitGTK's helper
        // process) logged on its own: a suspect for the Linux quit hang
        juce::Logger::writeToLog ("Quit 3/6: closing the web view");
        webView.reset();
        juce::Logger::writeToLog ("Quit 3/6: web view closed");
    }

    // v0.0.968 — unsaved changes (Standalone only; in the plugin the DAW asks).
    // Any edit (undo step, undo / redo, a node moved) marks the patch edited;
    // New / Open / Save make it clean. guardUnsaved() runs `proceed` at once
    // when clean, else asks "Save changes to <name>?" — Save (then proceed once
    // saved) / Don't Save (proceed) / Cancel (nothing).
    bool hasUnsavedChanges() const { return unsaved; }
    /** `clearing`: the plugin's Clear graph (else a replace: Open / Open Recent).
        Plugin (user, 2026-11-06): no unsaved state — asks whenever the graph
        has nodes: "Replace the current graph?" Export first… / Replace / Cancel,
        or "Clear the whole graph?" Clear / Cancel. */
    void guardUnsaved (std::function<void()> proceed, bool clearing = false);

    // v0.1.15 — auto-save on quit, like Notepad++ (user, 2026-12-15;
    // Standalone only). Quitting never asks: an edited patch goes to a
    // session backup (AppSettings' folder, SessionBackup.json — the patch
    // and the file it belongs to, if any); the user's file only changes on
    // Save. Next launch reopens the backup exactly as left, still marked
    // unsaved (•), Untitled ones too. While edited, the backup is also
    // rewritten every minute (crash recovery). A clean patch (saved, opened,
    // New) has no backup. New / Open / Open Recent still ask (they replace
    // the patch).
    void writeSessionBackupForQuit();       // edited: write it; clean: remove it
    static juce::File sessionBackupFile();
    /** v0.0.968 — file name / unsaved changed (the Standalone window's title shows them) */
    std::function<void (const juce::String& name, bool hasFile, bool unsaved)> onFileStateChanged;
    juce::String currentFileName() const { return currentFile.existsAsFile() ? currentFile.getFileNameWithoutExtension() : juce::String ("Untitled"); }

    // Phase 6 rename fix, 2026-09-25 — true while a text field in the UI has
    // focus (the frontend reports focusin/focusout). PatchyEditor::keyPressed()
    // checks it so Cmd+Z / Cmd+Shift+Z don't undo/redo the GRAPH while the
    // user is typing (which removed a just-dropped node mid-rename).
    bool isTextEditing() const { return textEditing; }

    void resized() override;
    void loadUI();
    void pushGraphToUI();
    // v0.0.958 — Pax folder autoscan: the Pax list again, and a short toast
    void refreshPaxList() { pushPaxList(); }
    void pushToast (const juce::String& text, const juce::String& kind);   // kind: ok / info / warn / error
    std::function<void(bool)> onSetPaxAutoScan;   // Preferences: false = manual rescan
    std::function<void()>     onPaxRescan;
    std::function<juce::StringArray()> getOwnVirtualMidiPorts;   // v0.0.960 — left out of the MIDI device lists
    std::function<bool()> onRebindMidiDevices;   // v0.0.986 — a MIDI device back under a new id: true when a node was rebound
    std::function<juce::String()>      getTrackName;             // v0.0.960 — the DAW track (empty in the Standalone)
    void refreshMidiDevices() { pushMidiDevices(); }              // v0.0.960 — after a virtual port appears / goes
    // v0.0.960 — the system's MIDI device list changed (another Patchy's
    // virtual port, another app's, a device plugged in / out): lists refreshed
    juce::MidiDeviceListConnection midiDeviceListConnection;
    void pushUndoState();
    void pushSettingsToUI (const juce::String& nodeId, const juce::String& settingsJson);

    /** Snapshot captured at the start of a slider drag — pushed on commitNodeSettings. */
    juce::var  pendingSettingsSnapshot;
    juce::String pendingSettingsNodeId;

    // Called directly from C++ (e.g. keyboard shortcuts in PatchyEditor)
    void handleFileNew();
    void handleQuit();   // v0.0.967 — Standalone: File → Quit / ⌘Q (the window's close path: bounds saved)
    /** v0.0.948 — ⚠ / ⌘.: trigger (or release) the panic and tell the UI. */
    void handlePanic();
    void handleFileOpen();
    void handleFileSave();
    void handleFileSaveAs();
    void handleUndo();
    void handleRedo();
    void setLastOpenDir (const juce::File& dir) { lastOpenDir = dir; }
    juce::File getLastOpenDir() const { return lastOpenDir; }
    void pushToUI (const juce::String& bridgeFn, juce::String json);
    bool isStandalone = false;  // true only in standalone app
    std::function<std::vector<SpectrumSnapshot>()> getSpectrumSnapshots;
    std::function<std::vector<AudioPlayerStatus>()> getAudioPlayerStatuses;
    std::function<std::vector<AudioPlayerFileLoadedInfo>()> getPendingAudioPlayerFileLoads;
    std::function<int(const juce::String&)>        onGetPaxAudioOutCount;
    std::function<void(const juce::String&)>       onPrunePaxEdges;
    std::function<void(double, int, bool)> onSetAudioEngineSettings;
    std::function<void()>                  onUIReady;
    std::function<void(const juce::String&, const std::vector<int>&)> onSetAudioDeviceChannels;
    std::function<void(const juce::String&, bool)> onSetAudioOutDcBlock;   // v0.1.0
    // v0.0.963 — channel ownership (several Audio In / Out nodes per device)
    std::function<std::optional<std::vector<int>>(const juce::String&)>       onAssignAudioChannels;   // after a device choice
    std::function<std::vector<int>(const juce::String&, std::vector<int>)>    onFilterAudioChannels;   // others' channels out
    std::function<bool(const juce::String&, const juce::String&, int)>         onMoveAudioChannel;      // from, to, channel
    std::function<void(bool)>                                                  onSetAudioNewNodeMono;
    std::function<void(const juce::String&, int, int, const juce::String&, const juce::String&)> onSetUdpSettings;
    std::function<void(const juce::String&, int, const juce::String&, const juce::String&)>      onSetOscSettings;
    std::function<void(const juce::String&, const juce::String&, int, const juce::String&, int,
                       const juce::String&, const juce::String&)>                                onSetMqttSubscribeSettings;
    std::function<void(const juce::String&, const juce::String&, int, const juce::String&, int, bool,
                       const juce::String&, const juce::String&)>                                onSetMqttPublishSettings;
    /** MQTT Console's Send action — a discrete trigger, not a persisted
     *  setting like the two above (nodeId, topic, payload). */
    std::function<void(const juce::String&, const juce::String&, float)>                         onMqttConsoleSend;
    std::function<void(const juce::String&, int, const juce::String&)>                           onSetArtNetSettings;
    std::function<void(const juce::String&, const juce::String&, int)>                          onSetDmxSettings;
    std::function<std::vector<DmxSnapshot>()>                                                    drainDmxSnapshots;
    std::function<bool()>                                                                        isHostPaused;   // v0.0.919
    std::function<bool()>                                                                        getKeepRunning; // v0.0.919 — per-project option
    std::function<void (bool)>                                                                   setKeepRunning; // v0.0.919
    std::function<bool()>                                                                        getDawLoopback;      // v0.1.22 — per-project option
    std::function<void (bool)>                                                                   setDawLoopback;      // v0.1.22
    std::function<bool()>                                                                        getDawHostDevices;   // v0.1.22 — per-project option
    std::function<void (bool)>                                                                   setDawHostDevices;   // v0.1.22
    void pushDawRouting();   // v0.1.22 — onDawRouting {loopback, hostDevices}
    std::function<void (int, int)>                                                               resizeEditor;   // v0.0.920 — UI resize grip
    std::function<void(const juce::String&, int, uint8_t)>                                       onSetDmxConsoleChannel;
    // MidiChMatrixNode's own controls — same "live update, no full rebuild"
    // reasoning as onSetDmxConsoleChannel above.
    std::function<void(const juce::String&, int, int)>                                            onSetMidiChMatrixCell;
    std::function<void(const juce::String&, int)>                                                 onSetMidiChMatrixGridSize;
    std::function<void(const juce::String&, bool)>                                                onSetMidiChMatrixDropUnmapped;
    std::function<void(const juce::String&)>                                                       onMidiChMatrixReset;
    std::function<void(const juce::String&, int)>                                                  onMidiChMatrixTest;   // v0.1.14
    // MidiOutDeviceNode's own channel filter — same "live update, no full
    // rebuild" reasoning as the above; mask is a bitmask (bit N-1 set for
    // channel N), 0 = omni.
    std::function<void(const juce::String&, std::uint16_t)>                                        onSetMidiOutDeviceChannelFilter;
    // v0.0.925 — every settingsJson the UI commits (setNodeSettings /
    // commitSettingsChange / undo-free pushes) also goes to the running
    // nodes that apply their settings live (MidiMorpherNode). Called from
    // pushSettingsToUI(); nodes it doesn't concern simply ignore it.
    std::function<void(const juce::String&, const juce::String&)>                                  onNodeSettingsChanged;
    // v0.0.929 — generic MIDI Learn: arm / disarm a node (setNodeParam key
    // "learnArm", "1"/"0"). Not graph state: no undo snapshot, no graph push.
    std::function<void(const juce::String&, bool)>                                                 onSetLearnArm;
    std::function<bool()> onPanic;            // v0.0.948 — returns the latched state
    std::function<bool()> getPanicLatched;    // v0.0.948
    // AudioPlayerNode's own controls — playback (play/pause/stop/seek/
    // return-to-start) is real-time/discrete, handled separately from the
    // small, discrete settings (mode/frequency/noise type/level/loop),
    // which flow through the existing generic setNodeSettings mechanism
    // (see React's own AudioPlayerNode.tsx) exactly like AudioMonitorNode's
    // own settings already do — no new mechanism needed for those.
    std::function<void(const juce::String&, const juce::String&)>                                onAudioPlayerLoadFile;   // (nodeId, chosen file path) — called AFTER the async chooser resolves
    std::function<void(const juce::String&)>                                                      onAudioPlayerRequestFileInfo;   // direct pull, no timer/rebuild involved
    std::function<void(const juce::String&, bool)>                                                onAudioPlayerSetPlaying;
    std::function<void(const juce::String&, double)>                                              onAudioPlayerSeek;       // 0.0-1.0 fraction of the loaded file
    std::function<void(const juce::String&)>                                                      onAudioPlayerReturnToStart;
    std::function<void(const juce::String&, const juce::String&, const juce::String&)>             onAudioPlayerSetLiveParam;   // (nodeId, key, value)
    // Disable/Enable feature, 2026-09-12 — a live update, bypassing the
    // rebuild requirement entirely, same reasoning as
    // onAudioPlayerSetLiveParam right above: disabled genuinely drives
    // real-time processing (see ProcessingGraph::process()'s own main
    // loop), so it needs to reach the currently-running node instance
    // directly rather than waiting for the next, unrelated rebuild —
    // which would also be needlessly disruptive, destroying and
    // recreating every node in the graph just to toggle one.
    std::function<void(const juce::String&, bool)>                                                 onSetNodeDisabled;   // (nodeId, disabled)
    // MidiFilePlayerNode (v0.0.954): every midiFilePlayer* key is live (no rebuild, no undo step);
    // the file comes from a native chooser; status (position, bpm, file info) is pulled by the timer
    std::function<void(const juce::String&, const juce::String&, const juce::String&)>             onMidiFilePlayerParam;     // (nodeId, key, value)
    std::function<void(const juce::String&, const juce::String&)>                                onMidiFilePlayerLoadFile;  // (nodeId, file path)
    std::function<void(const juce::String&, int, const juce::String&)>                           onSetPaxText;   // v0.0.995 — (nodeId, text index, text)
    std::function<juce::var()>                                                                     getMidiFilePlayerStatus;
    std::function<void(const juce::String&, bool)>                                               onSetDmxBlackout;
    std::function<void(const juce::String&, bool)>                                               onRestoreDmxBlackout;
    std::function<void(const juce::String&, const juce::String&)>                                onRestoreDmxConsoleChannels;
    std::function<void(const juce::String&)>                                                     onResetDmxConsoleChannels;

    // ArtNet Console callbacks (mirrors DMX Console pattern)
    std::function<std::vector<ArtNetSnapshot>()>                                                 drainArtNetSnapshots;
    std::function<void(const juce::String&, int, uint8_t)>                                       onSetArtNetConsoleChannel;
    std::function<void(const juce::String&, bool)>                                               onSetArtNetBlackout;
    std::function<void(const juce::String&, bool)>                                               onRestoreArtNetBlackout;
    std::function<void(const juce::String&, const juce::String&)>                                onRestoreArtNetConsoleChannels;
    std::function<void(const juce::String&)>                                                     onResetArtNetConsoleChannels;
    std::function<void(const juce::String&, int)>                                                onSetArtNetUniverseFilter;

    // OSC Monitor
    std::function<std::vector<OscMonitorBatch>()>                                                 drainOscMonitor;

    // UDP Monitor
    std::function<std::vector<UdpMonitorBatch>()>                                                 drainUdpMonitor;
    std::function<std::vector<MqttMonitorBatch>()>                                                drainMqttMonitor;

private:
    // ── Resource provider (release) ───────────────────────────────────────
    std::optional<juce::WebBrowserComponent::Resource>
    getResource (const juce::String& url);

    // ── SinglePageBrowser — locks navigation to our app URL ───────────────
    struct Browser final : public juce::WebBrowserComponent
    {
        explicit Browser (WebBridge& ownerRef,
                          juce::WebBrowserComponent::Options options)
            : juce::WebBrowserComponent (std::move (options)),
              owner (ownerRef) {}

        bool pageAboutToLoad (const juce::String& newURL) override;

        WebBridge& owner;
    };

    // ── Message handler ───────────────────────────────────────────────────
    void handleMessage (const juce::String& json);

    // Extracted from handleMessage()'s dispatch chain (2026-08-09) — each
    // was a branch body inline in that one giant function; now a named
    // method per message type, verified via exact string-literal-aware
    // brace-matched extraction (no logic changes, purely mechanical). Kept
    // in the same relative order as the dispatch chain in handleMessage()
    // itself, for easy side-by-side navigation.
    void handleReady ();
    void handleAddNode (const juce::DynamicObject* obj);
    void handleSetPaxParameter (const juce::DynamicObject* obj);
    void handleSetPaxText      (const juce::DynamicObject* obj);   // v0.0.995
    void handleSetNodeSettings (const juce::DynamicObject* obj);
    void handleCommitNodeSettings ();
    void handleCommitSettingsChange (const juce::DynamicObject* obj);
    void handleSetNodeLabel (const juce::DynamicObject* obj);
    void handleSetNodeCustomName (const juce::DynamicObject* obj);   // Phase 6 rename, 2026-09-25
    void handleMidiKeyEvent (const juce::DynamicObject* obj);
    void handleRemoveNode (const juce::DynamicObject* obj);
    void handleAddConnection (const juce::DynamicObject* obj);
    void handleRemoveConnection (const juce::DynamicObject* obj);
    void handleMoveNode (const juce::DynamicObject* obj);
    void handleLayoutNodes (const juce::DynamicObject* obj);   // v0.0.966 — Tidy layout: many positions, ONE undo step
    void handleSetViewport (const juce::DynamicObject* obj);
    void handleSetNodeParam (const juce::DynamicObject* obj);

    // Extracted from handleSetNodeParam()'s own internal nested dispatch on
    // `key` (2026-08-09, Phase B — same method as the top-level extraction
    // above). Five of these preserve an early `return;` in the dispatcher
    // itself (dmxConsoleChannel/dmxBlackout/artNetConsoleChannel/
    // artNetBlackout/artNetUniverseFilter all deliberately skip the trailing
    // pushGraphToUI()/pushUndoState() calls in the original) — verified
    // against the exact original control flow, not just the extracted
    // bodies, before this was applied.
    void handleSetNodeParam_MidiDeviceId (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_AudioDeviceId (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_AudioDeviceChannels (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_UdpSettings (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_OscSettings (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_MqttSubscribeSettings (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_MqttPublishSettings (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_MqttConsoleSend (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_ArtNetSettings (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_DmxSettings (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_DmxConsoleChannel (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_MidiChMatrixCell (const juce::String& nodeId, const juce::String& value);
    void handleWrapMessage (const juce::String& type, const juce::DynamicObject* obj);   // v0.0.930
    void handleSetNodeParam_MidiOutDeviceChannelFilter (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_DmxBlackout (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_ArtNetConsoleChannel (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_ArtNetBlackout (const juce::String& nodeId, const juce::String& value);
    void handleSetNodeParam_ArtNetUniverseFilter (const juce::String& nodeId, const juce::String& value);
    void handleExportSelection (const juce::DynamicObject* obj);
    void handleImportFragmentNodes (const juce::DynamicObject* obj);
    void handleSetAudioEngineSettings (const juce::DynamicObject* obj);

    GraphModel& graph;

    // Owned zip data (release mode) – keep alive as long as the browser lives
    std::unique_ptr<juce::MemoryInputStream> zipStream;
    std::unique_ptr<juce::ZipFile>           zipFile;

    std::unique_ptr<Browser> webView;

    bool         connected = false;
    int          lastPushedHostPaused = -1;   // v0.0.919 — -1 = push on next tick (page (re)load)
    juce::String devServerUrl;
    PaxRegistry*  registry         = nullptr;
    std::function<std::vector<MidiMonitorBatch>()> drainMonitor;

    std::function<std::vector<AudioSnapshot>()>    getAudioSnapshots;
    std::function<std::vector<PortActivity>()>  getPortActivity;
    std::function<void()> clearGraphTrash;
    std::function<void(const juce::String&, uint8_t, uint8_t, uint8_t)> onMidiKeyEvent;
    std::function<void(const juce::String&, const juce::String&)>          onSetNodeLabel;
    bool textEditing = false;   // Phase 6 rename fix, 2026-09-25 — see isTextEditing()
    std::function<void(const juce::String&, int, float)> onSetPaxParameter;
    std::function<void(const juce::String&, const juce::String&)> onSetMidiDevice;
    std::function<void(const juce::String&, const juce::String&)> onSetAudioDevice;

    void timerCallback() override;
    void pushMidiMonitorEvents();
    void pushAudioSnapshots();
    void pushSpectrumSnapshots();
    void pushPortActivity();
    void pushAudioPlayerStatus();
    void pushPendingAudioPlayerFileLoads();
    void pushMidiFilePlayerStatus();
    void pushDmxSnapshots();
    void pushArtNetSnapshots();
    void pushOscMonitorEvents();
    void pushUdpMonitorEvents();
    void pushMqttMonitorEvents();

    void pushPaxList();

    // ── File operations ───────────────────────────────────────────────────────
    void saveToFile     (const juce::File& file);
    void showSaveDialog (std::function<void()> onSaved = {});   // v0.0.968 — onSaved: after a successful save
    void showOpenDialog (const juce::File& startDirOverride = {});
    juce::String buildFileStateJson ();
    // v0.0.923 — recent files / reopen last project (see AppSettings.h)
    bool openFile (const juce::File& file);   // load + make current + recent list; false if unreadable
    void pushRecentFiles();
    void pushAppSettings();
    void pushPanicState (bool latched);   // v0.0.948
    void handleLaunchActions();               // Standalone, once per process: ask / reopen / report missing
    void handleAudioPlayerLoadFile (const juce::DynamicObject* obj);
    void handleAudioPlayerRequestFileInfo (const juce::DynamicObject* obj);
    void handleMidiFilePlayerLoadFile (const juce::DynamicObject* obj);

    // ── Fragment export / import ──────────────────────────────────────────────
    void showExportDialog (const juce::StringArray& selectedNodeIds,
                           const juce::String& suggestedName);
    void showImportDialog ();
    /** Remap all node/connection/port IDs to fresh UUIDs and strip
     *  connections that cross the fragment boundary. */
    // v0.0.938 — fragments carry wraps; the wrap library
    juce::var  buildFragment    (const juce::StringArray& selectedNodeIds, const juce::String& originWrapId = {});
    void       commitFragment   (const juce::DynamicObject& frag, float dx, float dy);
    // v0.0.941 — ghost nodes (a Pax that isn't installed)
    bool       isPaxInstalled   (const juce::String& name) const;
    void       warnMissingPax   (const juce::StringArray& missing);
    void       warnMissingPaxInGraph();
    juce::File wrapLibraryDir   () const;
    static juce::File defaultWrapLibraryDir ();
    void       pushWrapLibrary  ();
    void       handleWrapLibrary (const juce::String& type, const juce::DynamicObject* obj);
    static juce::var remapFragmentIds (const juce::var& fragment,
                                       const juce::StringArray& selectedNodeIds);

    juce::File currentFile;
    // v0.0.968 — unsaved changes
    bool unsaved   = false;
    bool guardOpen = false;                      // the question is on screen: a 2nd ⌘Q / click waits for it
    juce::uint32 trackEditsFrom = 0;             // edits before this (ms counter) don't count: a load's own settling
    std::function<void()> prevOnEdited;          // the processor's hook (host "project changed") — chained
    void setUnsaved (bool u);
    void pushFileState();                        // UI + onFileStateChanged
    void exportGraphThen (std::function<void()> next);   // plugin: "Export first…" — a .patchy copy, then next
    void startClean();                           // after New / Open / launch: clean, and ignore the next 1.5 s of settling
    // v0.1.15 — session backup (see writeSessionBackupForQuit)
    bool writeSessionBackup();
    void removeSessionBackup();
    bool restoreSessionBackup();                 // at launch: true if a backup was reopened
    struct BackupTimer : juce::Timer { std::function<void()> tick; void timerCallback() override { if (tick) tick(); } };
    BackupTimer backupTimer;
    bool editedSinceBackup = false;   // v0.1.16 — the minute backup is written only after a new edit
    juce::File lastOpenDir;

    std::function<void()>                    onNewGraph;
    std::function<void(const juce::String&)> onLoadGraph;
    void pushMidiDevices();
    void pushAudioDevices();
    void pushStartupFadeDevices();   // targeted AudioIn startup fade, 2026-09-24 — see StartupFadeRegistry.h
    void pushSerialPorts();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WebBridge)
};

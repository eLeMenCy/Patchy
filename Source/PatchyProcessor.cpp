#include "PatchyProcessor.h"
#include "AppSettings.h"   // v0.0.948
#include "DiagLog.h"   // timestamped lifecycle / host-idle driver log lines (v0.0.919)
#include "PatchyEditor.h"
#include "AudioDeviceNodes.h"
#include <utility>
#include <algorithm>
#include <set>
#include <chrono>

// ─────────────────────────────────────────────────────────────────────────────

struct PatchyProcessor::StateDirtyTimer : public juce::Timer   // v0.0.966 — see the constructor
{
    explicit StateDirtyTimer (PatchyProcessor& o) : owner (o) {}
    void timerCallback() override
    {
        stopTimer();
        owner.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
    }
    PatchyProcessor& owner;
};

PatchyProcessor::PatchyProcessor()
    : AudioProcessor (BusesProperties()
          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    // v0.0.919 — session header in the log file (see PatchyLog.h). The home
    // folder shows whether the host sandboxes us: inside a sandbox it is
    // the container (~/Library/Containers/<id>/Data), not ~.
    {
        // Plugin type and host are NOT known yet here (logged "Undefined in
        // Unknown" in Logic, 2026-09-30) — they're logged on the first
        // prepareToPlay() instead.
        juce::Logger::writeToLog ("===== Patchy " + juce::String (JucePlugin_VersionString)
                                  + " started, " + juce::Time::getCurrentTime().toString (true, true));
        juce::Logger::writeToLog ("Patchy: home folder seen by this process: "
                                  + juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName());
        juce::Logger::writeToLog ("Patchy: log file: " + PatchyLog::getLogFile().getFullPathName());
    }

    // Scan for dynamic Pax at startup (v0.0.959 — each opened from a private
    // copy; copies left by earlier sessions are cleaned first)
    PaxScanner::cleanStaleShadowCopies();
    auto scanResults = PaxScanner::scan();
    registry.load (scanResults);
    juce::Logger::writeToLog (
        juce::String ("PatchyProcessor: ")
        + juce::String ((int) registry.getEntries().size())
        + juce::String (" Pax loaded"));

    liveInstances().add (this);   // v0.0.960

    // v0.0.958 — what the startup scan saw; the autoscan then reacts to changes
    for (const auto& r : scanResults)
        paxKnown[r.file.getFullPathName()] = { r.file.getSize(), r.file.getLastModificationTime().toMilliseconds() };
    setPaxAutoScan (true);
    audioDiagnosticsOn().store (AppSettings::getAudioDiagnostics());   // v0.1.19 — Preferences → Diagnostics
    SleepGuard::setKeepDisplayAwake (AppSettings::getKeepDisplayAwake());   // v0.1.20

    // v0.0.966 — tell the host the project changed after every edit (Bitwig
    // kept the positions from before a Tidy layout: no plugin ever said the
    // state changed). Coalesced: a node drag sends a move per frame.
    stateDirty = std::make_unique<StateDirtyTimer> (*this);
    graphModel.onEdited = [this] { if (stateDirty && ! stateDirty->isTimerRunning()) stateDirty->startTimer (300); };

    // When the graph changes: rebuild processing graph AND push to UI
    graphModel.onChange = [this]
    {
        // Clear any old trashed graph first (safe on message thread)
        if (graphTrashPending.load())
        {
            graphTrashPending.store (false);
            graphTrash.reset();
        }
        rebuildProcessingGraph();
        // Notify the editor to push updated graph to the WebView
        if (auto* ed = dynamic_cast<PatchyEditor*> (getActiveEditor()))
        {
            ed->getBridge().pushGraphToUI();
            ed->getBridge().pushUndoState();
        }
    };

    // After undo/redo restores a snapshot, resync device managers so
    // applyDeviceSelections() uses the restored selectedDeviceId values
    // rather than the stale pre-undo selections.
    // onAfterRestore is not needed — rebuildProcessingGraph syncs device
    // selections directly from graphModel before applying them.
}

// ─────────────────────────────────────────────────────────────────────────────

void PatchyProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    diagLog ("PatchyProcessor: prepareToPlay (" + juce::String (sampleRate) + " Hz, "
                              + juce::String (samplesPerBlock) + ")");   // v0.0.919 — lifecycle visibility (hosts)
    // v0.0.919 — the idle driver must not run the graph while it's being
    // re-prepared; restarted at the end of this function.
    stopHostIdleDriver();

    // v0.0.919 — once per instance: plugin type + host (see the constructor).
    if (! hostInfoLogged)
    {
        hostInfoLogged = true;
        juce::PluginHostType host;
        // v0.1.15 — Patchy's own Standalone app (StandaloneApp.cpp) isn't JUCE's
        // wrapper, so wrapperType stays Undefined there: use isStandalone
        juce::Logger::writeToLog ("Patchy: running as " + (isStandalone ? juce::String ("Standalone") : juce::String (juce::AudioProcessor::getWrapperTypeDescription (wrapperType)))
                                  + (isStandalone || wrapperType == wrapperType_Standalone ? juce::String()
                                                                           : " in " + juce::String (host.getHostDescription())));
    }

    lastSampleRate = sampleRate;
    lastBlockSize  = samplesPerBlock;
    rebuildProcessingGraph();

    startHostIdleDriver (sampleRate, samplesPerBlock);   // v0.0.919 — plugin builds only
}

// ─────────────────────────────────────────────────────────────────────────────

bool PatchyProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // Accept stereo in/out or mono in/out
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    if (layouts.getMainInputChannelSet() != layouts.getMainOutputChannelSet())
        return false;

    return true;
}

// ─────────────────────────────────────────────────────────────────────────────

// ─────────────────────────────────────────────────────────────────────────────
//  Host-idle driver — v0.0.919 (2026-10-01)
//
//  Why: Logic Pro stops calling processBlock() for an instrument plugin whose
//  track isn't "live" (idle, Logic in the background, focus in Patchy's own
//  out-of-process window…), and nothing on the plugin side prevents it — a
//  24 h tail was tried and made no difference (SessionLog 2026-10-01). Patchy
//  runs its WHOLE graph in processBlock(), so network, DMX, MIDI-device and
//  monitor routing all froze while the UI kept running.
//
//  How: plugin builds only. The host's processBlock() stamps lastHostCallMs.
//  This thread ticks at the block rate; when the host hasn't called for
//  kIdleMs (or 4 block periods, whichever is longer) it runs the graph itself
//  with a silent input buffer and discards the host-side audio/MIDI output.
//  The moment the host calls again, processBlock() takes over. processLock
//  makes the two mutually exclusive: the host's audio thread only ever waits
//  for the end of the driver's current block (well under a millisecond), and
//  the driver re-checks the stamp under the lock before each block. Graph
//  swaps after edits happen inside processGraphBlock(), so they work here too.
// ─────────────────────────────────────────────────────────────────────────────

struct PatchyProcessor::HostIdleDriver : public juce::Thread
{
    explicit HostIdleDriver (PatchyProcessor& o) : juce::Thread ("PatchyHostIdle"), owner (o) {}

    void run() override
    {
        static constexpr double kIdleMs = 100.0;
        double next = juce::Time::getMillisecondCounterHiRes();

        while (! threadShouldExit())
        {
            const double periodMs = 1000.0 * owner.idleBlockSize / owner.idleSampleRate;
            const double idleMs   = juce::jmax (kIdleMs, 4.0 * periodMs);

            next += periodMs;
            const double now = juce::Time::getMillisecondCounterHiRes();
            if (next < now - 100.0) next = now;            // fell behind (sleep, debugger…) — resync
            if (next - now >= 1.0) wait ((int) (next - now));
            if (threadShouldExit()) break;

            bool ran = false;
            // v0.0.919 — only while Patchy's window is open, unless the
            // project opted in to "always" (see setEditorOpen()).
            const bool allowed = owner.editorOpen.load() || owner.keepRunningWhenHostPaused.load();
            if (allowed && juce::Time::getMillisecondCounterHiRes() - owner.lastHostCallMs.load() > idleMs)
            {
                const juce::SpinLock::ScopedLockType sl (owner.processLock);
                // Re-check under the lock: the host may have resumed meanwhile.
                if (juce::Time::getMillisecondCounterHiRes() - owner.lastHostCallMs.load() > idleMs)
                {
                    owner.idleBuffer.clear();
                    owner.idleMidi.clear();
                    owner.processGraphBlock (owner.idleBuffer, owner.idleMidi);
                    ran = true;
                }
            }

            if (! ran && ! allowed && owner.runningIndependently.exchange (false))
                diagLog ("PatchyProcessor: window closed while host paused - idle until the host calls again");
            if (ran && ! owner.runningIndependently.exchange (true))
                diagLog ("PatchyProcessor: host stopped calling - running independently");
        }
        owner.runningIndependently.store (false);
    }

    PatchyProcessor& owner;
};

PatchyProcessor::~PatchyProcessor()
{
    diagLog ("PatchyProcessor: destroyed");   // v0.0.919 — lifecycle visibility (hosts)
    paxWatch.reset();       // v0.0.958 — no more folder checks
    graphModel.onEdited = nullptr; stateDirty.reset();   // v0.0.966
    retiredPortsTimer.reset();   // v0.0.960
    liveInstances().removeAllInstancesOf (this);
    virtualInPorts.clear(); virtualOutPorts.clear(); purgeRetiredPorts (true);
    refreshAllMidiDeviceLists();   // the others drop this one's ports
    stopHostIdleDriver();   // before any member it uses goes away
}

void PatchyProcessor::reset()
{
    diagLog ("PatchyProcessor: reset()");   // v0.0.919 — lifecycle visibility (hosts); base does nothing
}

void PatchyProcessor::releaseResources()
{
    diagLog ("PatchyProcessor: releaseResources()");   // v0.0.919 — lifecycle visibility (hosts)
    stopHostIdleDriver();
    processingGraph.closeAllProtocolDeviceSockets();
}

void PatchyProcessor::startHostIdleDriver (double sampleRate, int blockSize)
{
    stopHostIdleDriver();
    if (wrapperType == wrapperType_Standalone) return;   // the Standalone always drives itself

    idleSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    idleBlockSize  = blockSize  > 0   ? blockSize  : 512;
    idleBuffer.setSize (juce::jmax (1, getTotalNumInputChannels(), getTotalNumOutputChannels()), idleBlockSize);
    idleMidi.ensureSize (2048);
    lastHostCallMs.store (juce::Time::getMillisecondCounterHiRes());   // don't take over before the host's first call

    hostIdleDriver = std::make_unique<HostIdleDriver> (*this);
    hostIdleDriver->startThread (juce::Thread::Priority::highest);
}

void PatchyProcessor::stopHostIdleDriver()
{
    if (hostIdleDriver != nullptr)
    {
        hostIdleDriver->stopThread (2000);
        hostIdleDriver.reset();
    }
    runningIndependently.store (false);
}

// v0.0.919 (2026-10-01) — the host's bypass (Logic's power button on the
// plugin window) keeps the host rendering, but JUCE then calls this instead
// of processBlock(). Without this override the HostIdleDriver read bypass as
// "host paused", took over and kept the whole graph running ("Host paused"
// indicator shown, loop still going). Now bypass counts as the host being
// present — no takeover — and Patchy's graph simply doesn't run: off is off.
// Audio is handled by JUCE's default bypass.
void PatchyProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer,
                                            juce::MidiBuffer& midiMessages)
{
    lastHostCallMs.store (juce::Time::getMillisecondCounterHiRes());
    if (runningIndependently.exchange (false))
        diagLog ("PatchyProcessor: host bypassed Patchy - graph stopped");
    juce::AudioProcessor::processBlockBypassed (buffer, midiMessages);
}

void PatchyProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                    juce::MidiBuffer& midiMessages)
{
    lastHostCallMs.store (juce::Time::getMillisecondCounterHiRes());

    const juce::SpinLock::ScopedLockType sl (processLock);
    if (runningIndependently.exchange (false))
        diagLog ("PatchyProcessor: host resumed calling - back under host control");
    processGraphBlock (buffer, midiMessages);
}

// v0.0.919 (2026-10-01) — the graph-processing body, formerly processBlock()
// itself. Called by the host (processBlock() below) or, while the host has
// stopped calling us, by the HostIdleDriver — never both at once (processLock).
void PatchyProcessor::processGraphBlock (juce::AudioBuffer<float>& buffer,
                                         juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    // Swap in a newly built graph if one is pending
    if (graphPending.exchange (false))
    {
        // Real bug found and fixed 2026-09-02 — the previous version of
        // this swap called std::make_unique<ProcessingGraph>(...) directly
        // here, on the audio thread, every single time a graph rebuild's
        // own swap happened — a genuine, classic real-time-audio
        // anti-pattern: heap allocation is not guaranteed lock-free/
        // wait-free by the underlying allocator, and its timing can be
        // genuinely, unpredictably variable depending on the allocator's
        // own internal state and contention with other threads at that
        // exact moment. std::swap on two already-existing ProcessingGraph
        // objects (this member itself, and the one pendingGraph already
        // points to, both already fully constructed beforehand) only
        // needs a single stack-allocated temporary internally — genuinely
        // predictable, real-time-safe stack allocation, not a heap
        // allocation at all — since ProcessingGraph's own members are all
        // cheaply-movable standard containers (see its own defaulted move
        // constructor/assignment). pendingGraph itself, now correctly
        // holding the OLD graph's own contents after the swap, is moved
        // directly into graphTrash — no new allocation there either, just
        // a transfer of an already-existing unique_ptr's own ownership.
        std::swap (processingGraph, *pendingGraph);

        // Shared-fifo fix, 2026-09-24 — the swap-time fifo copy that used
        // to live here (transferFifoFrom(), 2026-09-03 3rd revision) is
        // gone. It allocated on the audio thread, and processingGraph.
        // prepare() just below immediately reset the fifo it had filled,
        // so it never actually carried any audio across. Old and new
        // device nodes now share one fifo from the moment the device's
        // callback is handed over (see AudioOutDeviceNode::
        // transferCallbackTo()), and prepare() no longer resets a fifo
        // whose audio config hasn't changed (AudioFifo::prepareFor()).

        graphTrash = std::move (pendingGraph);
        graphTrashPending.store (true);

        processingGraph.isStandaloneMode = isStandalone;
        processingGraph.graphModel        = &graphModel;
        // Real fix, 2026-09-02 — the actual, expensive buffer allocation
        // work this call used to do now already happened on the message
        // thread, before this graph was ever handed over (see
        // rebuildProcessingGraph()'s own matching call and its own
        // comment for the full story) — every buffer here should already
        // be the exact right size, so this now correctly, cheaply no-ops
        // via setSize()'s own size-matches-already check. Kept as a
        // genuine safety net (e.g. if sample rate/block size somehow
        // changed between the rebuild and this exact moment), not removed
        // — the cost of keeping it is negligible once it's a no-op.
        processingGraph.prepare (lastSampleRate, lastBlockSize);
    }

    // Clear any output channels that aren't used by inputs
    auto totalNumInputChannels  = getTotalNumInputChannels();
    auto totalNumOutputChannels = getTotalNumOutputChannels();
    for (int i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear (i, 0, buffer.getNumSamples());

    // v0.0.948 — Panic: hand this block's flags to the current graph (the
    // MIDI request is consumed once; blackout / mute follow the latch and
    // the user's Preferences options)
    // v0.0.954 — the host's transport, for the MIDI File Player's Host tempo
    // mode (plugin only; the Standalone has no real playhead)
    processingGraph.hostValid = false;
    if (! isStandalone)
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
            {
                processingGraph.hostValid   = pos->getBpm().hasValue() && pos->getPpqPosition().hasValue();
                processingGraph.hostPlaying = pos->getIsPlaying();
                processingGraph.hostBpm     = pos->getBpm().orFallback (120.0);
                processingGraph.hostPpq     = pos->getPpqPosition().orFallback (0.0);
            }

    const bool latched = panicLatched.load (std::memory_order_relaxed);
    processingGraph.panicMidi     = panicMidiRequest.exchange (false, std::memory_order_relaxed);
    processingGraph.panicBlackout = latched && panicOptBlackout.load (std::memory_order_relaxed);
    processingGraph.panicMute     = latched && panicOptMute.load (std::memory_order_relaxed);
    processingGraph.panicRelease  = panicReleaseRequest.exchange (false, std::memory_order_relaxed);

    if (processingGraph.isEmpty())
    {
        // No nodes — pass audio through silently, pass MIDI through
        if (processingGraph.panicMute) buffer.clear();
        return;
    }

    processingGraph.process (buffer, midiMessages);
    if (processingGraph.panicMute) buffer.clear();   // the host output too (incl. DAW pass-through)
}

// v0.0.948 — the ⚠ button / ⌘. (message thread). Engaging always sends the
// MIDI panic; with a Preferences option on, the button latches (blackout /
// mute) until pressed again. Returns the new latched state.
bool PatchyProcessor::triggerPanic()
{
    panicOptBlackout.store (AppSettings::getPanicBlackout(), std::memory_order_relaxed);
    panicOptMute.store     (AppSettings::getPanicMute(),     std::memory_order_relaxed);
    const bool latching = panicOptBlackout.load() || panicOptMute.load();

    if (panicLatched.load())                     // second press: release
    {
        panicLatched.store (false);
        panicReleaseRequest.store (true);   // consoles re-send their state
        diagLog ("Panic: released");
        return false;
    }
    panicMidiRequest.store (true);
    panicLatched.store (latching);
    diagLog (juce::String ("Panic: MIDI all notes / sound off")
             + (latching ? juce::String (" + ") + (panicOptBlackout.load() ? "DMX/ArtNet blackout " : "")
                           + (panicOptMute.load() ? "audio muted " : "") + "(latched)" : juce::String()));
    return latching;
}

// ─────────────────────────────────────────────────────────────────────────────

void PatchyProcessor::rebuildProcessingGraph()
{
    rebindMidiDevicesByName();   // v0.0.986 — ids that changed (re-plug, another machine): found again by name before the selections are applied

    // Pre-create monitor buffers for type-5 (MIDI) and type-6 (Audio) nodes.
    auto snapshot = graphModel.toVar();
    if (auto* root = snapshot.getDynamicObject())
    {
        if (auto* nodesArr = root->getProperty ("nodes").getArray())
        {
            for (const auto& nv : *nodesArr)
            {
                if (auto* nd = nv.getDynamicObject())
                {
                    int t = (int) nd->getProperty ("nodeType");
                    juce::String nid = nd->getProperty ("id").toString();
                    if (t == 5) getOrCreateMidiMonitorBuffer      (nid);
                    if (t == 6) getOrCreateAudioMonitorBuffer (nid);
                    if (t == 20) getOrCreateOscMonitorBuffer  (nid);
                    if (t == 21) getOrCreateUdpMonitorBuffer  (nid);
                    if (t == 24) getOrCreateMqttMonitorBuffer (nid);
                }
            }
        }
    }

    // Clear any previously trashed graph now (message thread — safe for destructors)
    if (graphTrashPending.load()) { graphTrashPending.store(false); graphTrash.reset(); }

    // Fix, v0.0.915 (2026-09-28) — claim a not-yet-swapped pendingGraph
    // before touching it: once graphPending is cleared, processBlock() won't
    // swap it in (it only swaps after its own exchange() returns true), so
    // this rebuild can safely read it (device transfer below, and the
    // existing MIDI/ArtNet/DMX/console reads) and then replace it. The flag
    // is set again at the end, with the new graph. The audio thread keeps
    // playing the current live graph meanwhile — the claimed pending graph
    // is being superseded anyway. (Only an already-running swap, a window of
    // a few microseconds, remains unprotected — as before.)
    graphPending.store (false);

    // A pendingGraph that was never swapped in: close its UDP/OSC sockets
    // before newGraph binds the same ports.
    //
    // Fix, v0.0.915 (2026-09-28) — its AUDIO devices are no longer closed
    // here. Two rebuilds before the audio thread swaps (seen on a host
    // sample-rate change, where the host is stopped for ~0.5 s) used to
    // close the pending graph's devices here, then transfer from
    // processingGraph, whose devices had already been handed to that pending
    // graph — nothing left to transfer, so every hardware device was
    // reopened FRESH (new fifo, ~0.5 s gap, FCA1616 startup pop). The
    // transfer below now takes them from pendingGraph instead, and
    // transferAudioDevicesFrom() still closes whatever it didn't transfer.
    if (pendingGraph != nullptr)
        pendingGraph->closeUdpBasedProtocolDeviceSockets();

    // Close the CURRENT graph's UDP-based protocol device sockets (UDP/OSC)
    // before newGraph binds its own — prevents a bind race where the new
    // graph's socket loses to this graph's still-open one on the same port
    // and silently goes dead. See ProcessingGraph::closeAllProtocolDeviceSockets().
    //
    // Real bug found and fixed 2026-09-02 — this used to call the FULL
    // closeAllProtocolDeviceSockets(), which also closed ArtNet and DMX
    // devices here, unconditionally, on every single graph rebuild — but
    // both gained their own genuine connection-transfer mechanism the same
    // week (see DmxIn/OutDeviceNode's own transferOrConfigure()), and this
    // early, unconditional close was silently defeating it every time,
    // before the transfer ever got a chance to run. Confirmed as the exact
    // cause via precise diagnostic logging showing "old node's serial not
    // open" on every single graph edit without exception — the very
    // connection the transfer was trying to reuse had already been closed
    // moments earlier, right here. Switched to the narrower,
    // UDP/OSC-only version — see its own declaration in ProcessingGraph.h
    // for the full reasoning on why ArtNet/DMX genuinely don't need this
    // pre-emptive close the way UDP/OSC still do.
    processingGraph.closeUdpBasedProtocolDeviceSockets();

    auto newGraph = std::make_unique<ProcessingGraph>();
    newGraph->rebuild (graphModel, &registry,
                       [this](const juce::String& nid) { return getOrCreateMidiMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateAudioMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateKeyboardMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateDmxMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateDmxConsoleBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateArtNetMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateArtNetConsoleBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateOscMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateUdpMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateMqttMonitorBuffer(nid); },
                       [this](const juce::String& nid) { return getOrCreateAudioPlayerState(nid); },
                       [this](const juce::String& nid) { return getOrCreateMidiFilePlayerState(nid); });   // v0.0.954

    // Transfer existing open audio device connections to the new graph nodes
    // rather than closing and reopening — this avoids the ~1 second audio gap.
    // Only nodes that exist in both graphs get their callback transferred.
    // Fix, v0.0.915 (2026-09-28) — from the not-yet-swapped pendingGraph when
    // there is one (it holds the devices by now; see the comment above), the
    // same pattern MIDI/ArtNet/DMX already use below.
    newGraph->transferAudioDevicesFrom (pendingGraph != nullptr ? *pendingGraph : processingGraph);

    // Sync device manager selections from current graphModel state.
    // This ensures undo/redo restores correctly — the model has already been
    // updated before rebuildProcessingGraph runs, so we always apply the
    // right selections including empty ones (which trigger closeDevice).
    // v0.0.940 — the nodes whose audio device really changed (only those
    // are closed below; a newly added node isn't transferred anyway).
    juce::StringArray changedAudioNodes;
    resolveAudioChannelConflicts();   // v0.0.963 — before the selections below are read
    struct ChannelRestore { juce::String nodeId, settingsJson; int nodeType = 17; };
    std::vector<ChannelRestore> channelRestores;
    for (const auto& n : graphModel.getNodes())
    {
        if (n.nodeType == 1 || n.nodeType == 2)
        {
            midiDeviceManager.storeSelection (n.id, n.selectedDeviceId);
            // Restore MidiOutDeviceNode's own channel filter from
            // settingsJson — same "survive a rebuild" reasoning as the
            // others below. MidiInDeviceNode (nodeType 1) has no channel
            // filter at all, so this only ever applies to nodeType 2.
            if (n.nodeType == 2 && n.settingsJson.isNotEmpty())
                channelRestores.push_back ({ n.id, n.settingsJson, 2 });
        }
        else if (n.nodeType == 3 || n.nodeType == 4)
        {
            juce::String devName = n.selectedDeviceId;
            if (! isStandalone && devName.isNotEmpty()) devName = "DAW";
            juce::String prev = audioDeviceManager.getSelection (n.id);
            if (prev != devName)
            {
                audioDeviceManager.storeSelection (n.id, devName);
                changedAudioNodes.add (n.id);
            }

            // Restore selectedChannels from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty())
            {
                try
                {
                    auto parsed = juce::JSON::parse (n.settingsJson);
                    if (auto* arr = parsed["selectedChannels"].getArray())
                    {
                        std::vector<int> channels;
                        channels.reserve (static_cast<size_t>(arr->size()));
                        for (auto& v : *arr)
                            channels.push_back ((int) v);
                        // v0.0.963 — empty is real now (a node on a full device)
                        audioDeviceManager.storeChannelSelection (n.id, channels);
                    }
                }
                catch (...) {}
            }
        }
        else if (n.nodeType == 8 || n.nodeType == 9)
        {
            // Restore UDP settings from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty())
            {
                try
                {
                    auto parsed = juce::JSON::parse (n.settingsJson);
                    UdpDeviceManager::Settings s;
                    s.port          = (int) parsed["udpPort"];
                    s.mode          = static_cast<UdpMode> ((int) parsed["udpMode"]);
                    s.targetHost    = parsed["udpTargetHost"].toString();
                    s.multicastAddr = parsed["udpMulticastAddr"].toString();
                    if (s.port > 0)
                        udpDeviceManager.storeSettings (n.id, s);
                }
                catch (...) {}
            }
        }
        else if (n.nodeType == 10 || n.nodeType == 11)
        {
            // Restore OSC settings from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty())
            {
                try
                {
                    auto parsed = juce::JSON::parse (n.settingsJson);
                    OscDeviceManager::Settings s;
                    s.port       = (int) parsed["oscPort"];
                    s.targetHost = parsed["oscTargetHost"].toString();
                    s.oscAddress = parsed["oscAddress"].toString();
                    if (s.oscAddress.isEmpty()) s.oscAddress = "/patchy";
                    if (s.port > 0)
                        oscDeviceManager.storeSettings (n.id, s);
                }
                catch (...) {}
            }
        }
        else if (n.nodeType == 22)
        {
            // Restore MQTT Subscribe settings from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty())
            {
                try
                {
                    auto parsed = juce::JSON::parse (n.settingsJson);
                    MqttDeviceManager::Settings s;
                    s.host     = parsed["mqttHost"].toString();
                    s.port     = (int) parsed["mqttPort"];
                    s.topic    = parsed["mqttTopic"].toString();
                    s.qos      = (int) parsed["mqttQos"];
                    s.username = parsed["mqttUsername"].toString();
                    s.password = parsed["mqttPassword"].toString();
                    if (s.port <= 0) s.port = 1883;
                    if (s.host.isNotEmpty() && s.topic.isNotEmpty())
                        mqttDeviceManager.storeSettings (n.id, s);
                }
                catch (...) {}
            }
        }
        else if (n.nodeType == 23)
        {
            // Restore MQTT Publish settings from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty())
            {
                try
                {
                    auto parsed = juce::JSON::parse (n.settingsJson);
                    MqttDeviceManager::Settings s;
                    s.host     = parsed["mqttHost"].toString();
                    s.port     = (int) parsed["mqttPort"];
                    s.topic    = parsed["mqttTopic"].toString();
                    s.qos      = (int) parsed["mqttQos"];
                    s.retain   = (bool) parsed["mqttRetain"];
                    s.username = parsed["mqttUsername"].toString();
                    s.password = parsed["mqttPassword"].toString();
                    if (s.port <= 0) s.port = 1883;
                    if (s.host.isNotEmpty() && s.topic.isNotEmpty())
                        mqttDeviceManager.storeSettings (n.id, s);
                }
                catch (...) {}
            }
        }
        else if (n.nodeType == 12 || n.nodeType == 13)
        {
            // Restore ArtNet settings from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty())
            {
                try
                {
                    auto parsed = juce::JSON::parse (n.settingsJson);
                    ArtNetDeviceManager::Settings s;
                    s.universe   = (int) parsed["artNetUniverse"];
                    s.targetHost = parsed["artNetTargetHost"].toString();
                    artNetDeviceManager.storeSettings (n.id, s);
                }
                catch (...) {}
            }
        }
        else if (n.nodeType == 14 || n.nodeType == 15)
        {
            // Restore DMX settings from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty())
            {
                try
                {
                    auto parsed = juce::JSON::parse (n.settingsJson);
                    DmxDeviceManager::Settings s;
                    s.devicePath = parsed["dmxDevicePath"].toString();
                    s.universe   = (int) parsed["dmxUniverse"];
                    if (s.devicePath.isNotEmpty())
                        dmxDeviceManager.storeSettings (n.id, s);
                }
                catch (...) {}
            }
        }
        else if (n.nodeType == 17)
        {
            // Restore DMX Console channel values from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty() && n.settingsJson.contains ("dmxChannels"))
                channelRestores.push_back ({ n.id, n.settingsJson, 17 });
        }
        else if (n.nodeType == 19)
        {
            // Restore ArtNet Console channel values from settingsJson (undo/redo safe)
            if (n.settingsJson.isNotEmpty() && n.settingsJson.contains ("artNetChannels"))
                channelRestores.push_back ({ n.id, n.settingsJson, 19 });
        }
        else if (n.nodeType == 26)
        {
            // Restore AudioPlayerNode's own small, discrete settings (mode,
            // sine frequency, noise type, level, loop, file path) from
            // settingsJson — same "survive a rebuild" reasoning as DMX/
            // ArtNet Console's own channel restoration above, but simpler:
            // a handful of scalar values, not a base64-encoded channel
            // array, so no dedicated encoding needed.
            if (n.settingsJson.isNotEmpty())
                channelRestores.push_back ({ n.id, n.settingsJson, 26 });
        }
        else if (n.nodeType == 27)
        {
            // Restore MidiChMatrixNode's own grid size, drop/pass-through
            // mode, and lit-cell list from settingsJson — same "survive a
            // rebuild" reasoning as the others above.
            if (n.settingsJson.isNotEmpty())
                channelRestores.push_back ({ n.id, n.settingsJson, 27 });
        }
        else if (n.nodeType == 29)
        {
            // v0.0.954 — MIDI File Player: file path, tempo mode / BPM, loop,
            // force channel, muted tracks (the loaded file itself survives
            // rebuilds in its MidiFilePlayerState)
            if (n.settingsJson.isNotEmpty())
                channelRestores.push_back ({ n.id, n.settingsJson, 29 });
        }
        else if (n.nodeType == 28)
        {
            // v0.0.925 — MIDI Morpher's rule lives entirely in settingsJson;
            // a fresh node starts at the default rule (copy everything).
            if (n.settingsJson.isNotEmpty())
                channelRestores.push_back ({ n.id, n.settingsJson, 28 });
        }
        else if (n.nodeType == 18)
        {
            // Fix, v0.0.916 (2026-09-28) — ArtNet Monitor's universe filter
            // lives in the backend node (universeFilter, default -1 = all),
            // but the UI only sends it when the user CHANGES it. Every
            // rebuild (any graph edit, file load, undo/redo) creates a fresh
            // node at -1, so the monitor silently went back to showing all
            // universes while its panel still showed the filter as active.
            // Restored from the UI's own settingsJson keys instead.
            if (n.settingsJson.isNotEmpty())
                channelRestores.push_back ({ n.id, n.settingsJson, 18 });
        }
    }

    // If a node's selection changed (e.g. after undo), close that node's
    // transferred device so applyDeviceSelections can open the right one.
    // Fix, v0.0.940 (2026-10-17) — this used to close ALL transferred audio
    // devices whenever any selection changed, so dropping a wrap / fragment
    // holding an Audio In or Out node (a new selection) reopened every
    // device in the graph: ~0.5-1 s of silence on audio already playing.
    if (! changedAudioNodes.isEmpty())
        newGraph->closeTransferredAudioDevices (changedAudioNodes);

    // Apply selections to new graph (opens/closes devices as needed)
    midiDeviceManager.applyDeviceSelections  (*newGraph, pendingGraph ? pendingGraph.get() : &processingGraph);
    syncVirtualMidiPorts (*newGraph);   // v0.0.960 — the persistent virtual ports, to their nodes
    // v0.0.915 (Side finding 1, 2026-09-27) — hardware audio devices open
    // at, and transferred ones follow, the host's current rate/block. Must
    // come before applyDeviceSelections(), which runs before newGraph->
    // prepare() below (so the nodes' own config is still the defaults).
    audioDeviceManager.setTargetAudioConfig (lastSampleRate, lastBlockSize);
    audioDeviceManager.applyDeviceSelections (*newGraph);
    audioDeviceManager.pruneDeletedNodeManagers  (*newGraph, pendingGraph ? pendingGraph.get() : &processingGraph);
    audioDeviceManager.applyAllChannelSelections (*newGraph);
    // v0.1.0 — Audio Out's DC block (speaker safety; on unless switched off)
    for (const auto& n : graphModel.getNodes())
        if (n.nodeType == 4)
            if (auto* out = newGraph->findAudioOutNode (n.id))
            {
                auto parsed = juce::JSON::parse (n.settingsJson);
                out->setDcBlock (! (parsed.isObject() && parsed.getDynamicObject()->hasProperty ("dcBlock")) || (bool) parsed["dcBlock"]);
            }
    udpDeviceManager.applyAllSettings            (*newGraph);
    oscDeviceManager.applyAllSettings            (*newGraph);
    mqttDeviceManager.applyAllSettings           (*newGraph, pendingGraph ? pendingGraph.get() : &processingGraph);   // v0.0.919 — connection handover
    artNetDeviceManager.applyAllSettings         (*newGraph, pendingGraph ? pendingGraph.get() : &processingGraph);
    dmxDeviceManager.applyAllSettings            (*newGraph, pendingGraph ? pendingGraph.get() : &processingGraph);

    // Transfer lastSent from most recent graph to ALL DMX/ArtNet Console nodes
    for (const auto& n : graphModel.getNodes())
    {
        if (n.nodeType == 17)
        {
            auto* oldNode = pendingGraph ? pendingGraph->findDmxConsoleNode (n.id)
                                         : processingGraph.findDmxConsoleNode (n.id);
            if (!oldNode) oldNode = processingGraph.findDmxConsoleNode (n.id);
            if (auto* newNode = newGraph->findDmxConsoleNode (n.id))
                if (oldNode)
                {
                    newNode->transferLastSent (oldNode->getLastSent());
                    // Read blackout from settingsJson (always up to date) not from node atomic
                    bool bo = false;
                    try { bo = (bool) juce::JSON::parse (n.settingsJson)["blackout"]; } catch (...) {}
                    newNode->transferBlackout (bo);

                    // Real bug found 2026-08-30, first fix attempt found
                    // NOT to work by the user's own direct testing, real
                    // root cause found and properly fixed 2026-08-31 —
                    // reconnecting a console after changing its value
                    // while disconnected left the monitor stuck at the
                    // OLD value; only a further, genuinely new change
                    // (a nudge) fixed it. First attempt directly
                    // transferred outputDmxFrame/outputDmxFrameValid here
                    // (reasoning: a fresh instance starts those at their
                    // own defaults, since only lastSent above was ever
                    // transferred) — that reasoning was correct as far as
                    // it went, but missed that ProcessingGraph::process()'s
                    // own resetBuffers() unconditionally clears
                    // outputDmxFrameValid at the START of every single
                    // block, for every node — including the very next
                    // block after this transfer runs, before anything
                    // downstream ever gets to read it. Since this
                    // console's own lastSent now already matches its
                    // current fader state (transferred above), process()'s
                    // own change-detection correctly, silently sees
                    // "nothing changed" and never re-sets the flag back to
                    // true — so the direct transfer got wiped before it
                    // could ever matter.
                    //
                    // The real fix uses the mechanism this project already
                    // built for exactly this situation: pendingOutput,
                    // which restoreChannels() below already sets when ITS
                    // OWN comparison detects a genuine settingsJson-vs-
                    // lastSent difference — process()'s own change-
                    // detection already checks this flag and forces a
                    // re-emission even when current==lastSent. The gap was
                    // that lastSent gets transferred to already match the
                    // restored value in this exact reconnection scenario,
                    // so restoreChannels()'s own comparison also correctly
                    // sees "no difference" and never sets pendingOutput
                    // either — nothing in the whole chain realises a fresh
                    // re-population is needed regardless, since any
                    // reconnection means a downstream node's own source
                    // cache was pruned to empty during the disconnection.
                    // Forcing it unconditionally on every reconnection
                    // closes that gap directly, verified against the
                    // user's own exact diagnostic with a standalone
                    // simulation before considering this correct.
                    newNode->forceReEmit();
                }
        }
        else if (n.nodeType == 19)
        {
            auto* oldNode = pendingGraph ? pendingGraph->findArtNetConsoleNode (n.id)
                                         : processingGraph.findArtNetConsoleNode (n.id);
            if (!oldNode) oldNode = processingGraph.findArtNetConsoleNode (n.id);
            if (auto* newNode = newGraph->findArtNetConsoleNode (n.id))
                if (oldNode)
                {
                    newNode->transferLastSent (oldNode->getLastSent());
                    bool bo = false;
                    try { bo = (bool) juce::JSON::parse (n.settingsJson)["blackout"]; } catch (...) {}
                    newNode->transferBlackout (bo);

                    // Same real bug and same fix as DmxConsoleNode's own
                    // above (see that block's own comment for the full
                    // story).
                    newNode->forceReEmit();
                }
        }
    }

    // Restore Console channel values AFTER rebuild
    for (const auto& r : channelRestores)
    {
        if (r.nodeType == 17)
            restoreDmxConsoleChannels (r.nodeId, r.settingsJson, newGraph.get());
        else if (r.nodeType == 19)
            restoreArtNetConsoleChannels (r.nodeId, r.settingsJson, newGraph.get());
        else if (r.nodeType == 26)
            restoreAudioPlayerSettings (r.nodeId, r.settingsJson, newGraph.get());
        else if (r.nodeType == 27)
            restoreMidiChMatrixState (r.nodeId, r.settingsJson, newGraph.get());
        else if (r.nodeType == 28)
            applyMidiMorpherSettings (r.nodeId, r.settingsJson, newGraph.get());
        else if (r.nodeType == 29)
            restoreMidiFilePlayerSettings (r.nodeId, r.settingsJson);   // v0.0.954
        else if (r.nodeType == 18)
        {
            // Fix, v0.0.916 — see the nodeType 18 branch above. Same keys and
            // -1 sentinel as ArtNetMonitorNode.tsx's commitPatch().
            if (auto* mon = newGraph->findArtNetMonitorNode (r.nodeId))
            {
                try
                {
                    auto parsed = juce::JSON::parse (r.settingsJson);
                    const bool on = (bool) parsed["filterUniverse"];
                    mon->setUniverseFilter (on ? (int) parsed["filterUniverseValue"] : -1);
                }
                catch (...) {}
            }
        }
        else if (r.nodeType == 2)
            restoreMidiOutDeviceChannelFilter (r.nodeId, r.settingsJson, newGraph.get());
    }

    // Real bug found and fixed 2026-09-02 — prepare() calls
    // juce::AudioBuffer::setSize() on every node's own input/output audio
    // buffers, for every single node in the graph. Every node instance is
    // freshly constructed on every single rebuild (this project's own
    // established, unavoidable pattern — see ProcessingGraph::rebuild()'s
    // own "destroys and recreates every node" behaviour), meaning each
    // one's own audio buffers start completely empty — confirmed directly
    // against JUCE's own real source: setSize() only skips its own
    // allocation when the requested size already exactly matches the
    // buffer's current size, which can never be true for a buffer that
    // starts at zero. This meant every node's own prepare() call was
    // GENUINELY, unavoidably allocating memory — and this whole sequence
    // used to run entirely on the audio thread, right after the graph
    // swap in processBlock() — for potentially dozens of nodes, every
    // single graph edit. Investigated while chasing a user report of a
    // longstanding, general, variable-severity audio-stream glitch
    // specifically and ONLY on graph edits (drop/remove/connect/
    // disconnect), confirmed via the user's own precise, methodical
    // testing to never happen on purely visual actions (moving nodes,
    // zooming, opening settings) that don't trigger a rebuild at all —
    // exactly the signature this mechanism would produce, and a stronger,
    // more complete match than either of this same day's two earlier
    // fixes. Doing this real allocation work here instead — on the
    // message thread, before this graph is ever handed to the audio
    // thread at all — means the identical prepare() call that still runs
    // on the audio thread afterwards (see processBlock()'s own swap
    // logic) finds every buffer already the exact right size, and
    // setSize()'s own check correctly, genuinely skips any further
    // allocation entirely.
    newGraph->isStandaloneMode = isStandalone;
    newGraph->graphModel        = &graphModel;
    newGraph->prepare (lastSampleRate, lastBlockSize);

    pendingGraph = std::move (newGraph);
    graphPending.store (true);
}
juce::AudioProcessorEditor* PatchyProcessor::createEditor()
{
    auto* ed = new PatchyEditor (*this);
    ed->getBridge().isStandalone = isStandalone;
    return ed;
}

// ─────────────────────────────────────────────────────────────────────────────

void PatchyProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    // Serialise the graph model to JSON and store it
    // v0.0.919 — plus the per-project "keep running when the host pauses"
    // option: a top-level property next to the graph, NOT inside the graph
    // model (undo snapshots restore the whole model and would flip it back).
    auto stateVar = graphModel.toVar();
    if (auto* o = stateVar.getDynamicObject())
    {
        o->setProperty ("keepRunningWhenHostPaused", keepRunningWhenHostPaused.load());
        o->setProperty ("dawLoopback",    dawLoopback.load());      // v0.1.22
        o->setProperty ("dawHostDevices", dawHostDevices.load());   // v0.1.22
    }
    if (auto* o = stateVar.getDynamicObject())   // v0.0.920 — plugin window size
    {
        o->setProperty ("editorWidth",  editorWidth.load());
        o->setProperty ("editorHeight", editorHeight.load());
    }
    auto json = juce::JSON::toString (stateVar, true);
    destData.replaceAll (json.toRawUTF8(), static_cast<size_t>(json.getNumBytesAsUTF8()));
}

// ─────────────────────────────────────────────────────────────────────────────
/** Migrates a legacy port ID that used the old generic "Value In"/"Value Out"
 *  label to the new protocol-specific label (e.g. "UDP Out", "MQTT In"),
 *  based on the owning node's current nodeType.
 *
 *  Needed because Port::id embeds the label text directly (see
 *  GraphModel::portsForType's mk() helper: `id = nodeId + "_" + label + "_"
 *  + dir`) — a saved connection referencing the old "..._Value Out_out"
 *  string would otherwise silently fail to reconnect once the label was
 *  changed to fix the cross-protocol port-typing gap (UDP and MQTT nodes
 *  used to share the generic PortType::Value, allowing them to be wired
 *  directly together — see Architecture.md's locked decisions for the full
 *  story). This keeps existing saved .patchy projects working unchanged. */
static juce::String migrateLegacyPortId (const juce::String& portId, int nodeType)
{
    static const std::unordered_map<int, juce::String> newOutLabel = {
        { 8,  "UDP Out"  },   // UdpInDeviceNode
        { 21, "UDP Out"  },   // UdpMonitorNode (also has an In, handled below)
        { 22, "MQTT Out" },   // MqttSubscribeNode
    };
    static const std::unordered_map<int, juce::String> newInLabel = {
        { 9,  "UDP In"  },    // UdpOutDeviceNode
        { 21, "UDP In"  },    // UdpMonitorNode
        { 23, "MQTT In" },    // MqttPublishNode
    };

    if (portId.endsWith ("_Value Out_out"))
    {
        auto it = newOutLabel.find (nodeType);
        if (it != newOutLabel.end())
            return portId.upToLastOccurrenceOf ("_Value Out_out", false, false) + "_" + it->second + "_out";
    }
    else if (portId.endsWith ("_Value In_in"))
    {
        auto it = newInLabel.find (nodeType);
        if (it != newInLabel.end())
            return portId.upToLastOccurrenceOf ("_Value In_in", false, false) + "_" + it->second + "_in";
    }
    return portId;   // unchanged — not a legacy Value port, or node isn't UDP/MQTT
}

void PatchyProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    // v0.1.6 — read as UTF-8 (getStateInformation writes UTF-8): the plain
    // char* constructor took the bytes as Latin-1, so every save / restore
    // re-encoded any non-ASCII text once more (user: a Factory wrap's "→"
    // became "Ã¢ÂÂ"…, growing at each save + reload)
    const auto json = juce::String::fromUTF8 (static_cast<const char*> (data), sizeInBytes);
    auto v = juce::JSON::parse (json);
    if (! v.isObject()) return;

    auto* root = v.getDynamicObject();
    if (root != nullptr)   // v0.0.919 — see getStateInformation(); absent = off
    {
        keepRunningWhenHostPaused.store ((bool) root->getProperty ("keepRunningWhenHostPaused"));
        dawLoopback.store    ((bool) root->getProperty ("dawLoopback"));      // v0.1.22 — absent = off
        dawHostDevices.store ((bool) root->getProperty ("dawHostDevices"));   // v0.1.22
        editorWidth.store  ((int) root->getProperty ("editorWidth"));    // v0.0.920 — absent = 0 = default size
        editorHeight.store ((int) root->getProperty ("editorHeight"));
    }
    if (root == nullptr) return;

    // v0.0.957 — a project (re)opened in the same session keeps its node IDs,
    // so the players' states (kept across rebuilds) would carry on playing:
    // every player starts stopped, back at the start
    for (auto& [nodeId, st] : midiFilePlayerStates)
    {
        st->playing.store (false);
        st->panicHold.store (false);
        st->seekFraction.store (0.0);
        st->notesOffRequest.store (true);
    }
    for (auto& [nodeId, st] : audioPlayerStates)
    {
        st->playing.store (false);
        st->seekRequest.store (0);
    }

    // Suspend onChange — resumeNotifications() MUST be called before any return.
    // We use a ScopeGuard to guarantee this even on early exit.
    graphModel.suspendNotifications();
    struct ResumeGuard {
        GraphModel& m;
        ~ResumeGuard() { m.resumeNotifications(); }
    } guard { graphModel };

    // Clear history — a freshly loaded graph starts with a clean undo stack.
    graphModel.clearHistory();

    // Restore nodes using their original saved IDs so connections match.
    const auto& nodesArr = *root->getProperty ("nodes").getArray();
    for (const auto& nv : nodesArr)
    {
        auto* nd = nv.getDynamicObject();
        if (nd == nullptr) continue;
        juce::String paxName = nd->getProperty ("paxName").toString();
        PaxPortSpec portSpec;
        if (paxName.isNotEmpty())
        {
            for (const auto& e : registry.getEntries())
            {
                if (e.name == paxName)
                {
                    portSpec.audioIn  = e.audioInputs;
                    portSpec.audioOut = e.audioOutputs;
                    portSpec.midiIn   = e.midiInputs;
                    portSpec.midiOut  = e.midiOutputs;
                    portSpec.valueIn  = e.valueInputs;
                    portSpec.valueOut = e.valueOutputs;
                    for (int tag : e.valueInputTypes)  portSpec.valueInTypes.push_back  (paxValueTypeFromTag (tag));
                    for (int tag : e.valueOutputTypes) portSpec.valueOutTypes.push_back (paxValueTypeFromTag (tag));
                    break;
                }
            }
        }
        auto& restoredNode = graphModel.restoreNode (
            nd->getProperty ("id").toString(),
            (int)   nd->getProperty ("nodeType"),
            (float) nd->getProperty ("x"),
            (float) nd->getProperty ("y"),
            paxName, portSpec);
        restoredNode.selectedDeviceId = nd->getProperty ("selectedDeviceId").toString();
        restoredNode.selectedDeviceName = nd->getProperty ("selectedDeviceName").toString();   // v0.0.986
        restoredNode.settingsJson     = nd->getProperty ("settingsJson").toString();
        // v0.0.996 — a Value Console opens with its ramps off (user: nothing
        // should start moving on its own when a file or a session opens —
        // it could drive lights or devices), unless its "Ramps on open"
        // (parameter 97) is on. Only here (file / plugin state), never on
        // undo / redo or a rebuild, where a running ramp keeps running.
        if (paxName == "Value Console")
        {
            auto arr = juce::JSON::parse (restoredNode.settingsJson);
            if (auto* a = arr.getArray())
                if (! (a->size() > 97 && ! (*a)[97].isObject() && (double) (*a)[97] >= 0.5))
                {
                    for (int k = 0; k < 16; ++k)
                        if (4 + 6 * k < a->size() && ! (*a)[4 + 6 * k].isObject()) a->set (4 + 6 * k, 0.0);
                    restoredNode.settingsJson = juce::JSON::toString (arr, true);
                }
            // v0.1.12 — Out (6 + 6k) = "unknown" on file / session open, so each
            // fader sends once (a rebuild restores the real Out: nothing re-sent)
            arr = juce::JSON::parse (restoredNode.settingsJson);
            if (auto* a = arr.getArray())
            {
                for (int k = 0; k < 16; ++k)
                    if (6 + 6 * k < a->size() && ! (*a)[6 + 6 * k].isObject()) a->set (6 + 6 * k, 1.0e9);
                restoredNode.settingsJson = juce::JSON::toString (arr, true);
            }
        }
        restoredNode.disabled         = (bool) nd->getProperty ("disabled");
        // Phase 6 rename fix, 2026-09-25 — this is the file-open / plugin-
        // state restore path (onLoadGraph, setStateInformation), separate
        // from GraphModel::fromVar() and WebBridge's own loader; it was
        // missed in the first pass, so names didn't survive save/reload.
        restoredNode.customName       = nd->getProperty ("customName").toString();
    }

    // Restore connections (IDs now match because we used restoreNode)
    const auto& connsArr = *root->getProperty ("connections").getArray();
    for (const auto& cv : connsArr)
    {
        auto* cd = cv.getDynamicObject();
        if (cd == nullptr) continue;

        juce::String srcNodeId = cd->getProperty ("sourceNodeId").toString();
        juce::String srcPortId = cd->getProperty ("sourcePortId").toString();
        juce::String tgtNodeId = cd->getProperty ("targetNodeId").toString();
        juce::String tgtPortId = cd->getProperty ("targetPortId").toString();

        if (auto* srcNode = graphModel.findNode (srcNodeId))
            srcPortId = migrateLegacyPortId (srcPortId, srcNode->nodeType);
        if (auto* tgtNode = graphModel.findNode (tgtNodeId))
            tgtPortId = migrateLegacyPortId (tgtPortId, tgtNode->nodeType);

        graphModel.addConnection (srcNodeId, srcPortId, tgtNodeId, tgtPortId);
    }

    graphModel.restoreWraps (GraphModel::wrapsOf (*root));   // v0.0.930 — absent in older files → none

    // Restore viewport
    graphModel.viewportX    = (float) root->getProperty ("viewportX");
    graphModel.viewportY    = (float) root->getProperty ("viewportY");
    graphModel.viewportZoom = (float) root->getProperty ("viewportZoom");
    if (graphModel.viewportZoom <= 0.0f) graphModel.viewportZoom = 1.0f;

    // (resumeNotifications called by ResumeGuard destructor at end of scope)

    // Re-open any saved device selections now that the graph is built
    const auto& nodesArr2 = *root->getProperty ("nodes").getArray();
    for (const auto& nv : nodesArr2)
    {
        auto* nd = nv.getDynamicObject();
        if (nd == nullptr) continue;
        int type = (int) nd->getProperty ("nodeType");
        if (type == 1 || type == 2)
        {
            juce::String devId = nd->getProperty ("selectedDeviceId").toString();
            if (devId.isNotEmpty())
                setMidiDevice (nd->getProperty ("id").toString(), devId);
        }
        if (type == 3 || type == 4)
        {
            juce::String devName = nd->getProperty ("selectedDeviceId").toString();
            // In DAW mode, always use DAW device (override any saved hardware device)
            if (! isStandalone)
                devName = "DAW";
            if (devName.isNotEmpty())
                setAudioDevice (nd->getProperty ("id").toString(), devName);
        }
        if (type == 6)
            getOrCreateAudioMonitorBuffer (nd->getProperty ("id").toString());
    }
}

// ─────────────────────────────────────────────────────────────────────────────

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PatchyProcessor();
}

// ─────────────────────────────────────────────────────────────────────────────
//  v0.0.958 — Pax folder autoscan
//
//  Every 2 s (message thread) the Pax folders are listed and compared with
//  what was handled before (path → size + modification time):
//   • a new file is loaded once it has stopped changing (two checks with the
//     same stamp — a copy in progress isn't read half-written); its Pax goes
//     into the registry and the sidebar, and its ghost nodes come back;
//   • a file that disappeared unloads its Pax: the graph is rebuilt without
//     it, its nodes turn into ghosts (settings and wires kept). Nodes still
//     running hold the library until that rebuild, so nothing is pulled from
//     under the audio thread;
//   • v0.0.959 — a loaded Pax whose file changed (rebuilt) is hot-reloaded:
//     the new build (opened from its own private copy) replaces the entry, the
//     rebuild gives its nodes new processors — parameter values come back
//     from their settings, wires untouched. A build with different ports is
//     refused (restart), a build that fails keeps the old one running, a
//     renamed one counts as removed + added. A file that had failed to load is
//     simply tried again.
//  Manual mode (Preferences): no timer; "Rescan Pax now" does the same check
//  at once, without waiting for files to settle.
// ─────────────────────────────────────────────────────────────────────────────

struct PatchyProcessor::PaxWatchTimer : public juce::Timer
{
    explicit PaxWatchTimer (PatchyProcessor& o) : owner (o) {}
    void timerCallback() override { owner.checkPaxFolders (false); }
    PatchyProcessor& owner;
};

void PatchyProcessor::setPaxAutoScan (bool on)
{
    if (on)
    {
        if (paxWatch == nullptr) paxWatch = std::make_unique<PaxWatchTimer> (*this);
        if (! paxWatch->isTimerRunning()) paxWatch->startTimer (2000);
    }
    else if (paxWatch != nullptr)
    {
        paxWatch->stopTimer();
    }
    paxPending.clear();
    diagLog (juce::String ("Pax folder: ") + (on ? "autoscan on" : "manual rescan"));
}

void PatchyProcessor::paxToast (const juce::String& text, const juce::String& kind)
{
    juce::Logger::writeToLog ("Pax folder: " + text);
    if (auto* ed = dynamic_cast<PatchyEditor*> (getActiveEditor()))
        ed->getBridge().pushToast (text, kind);
}

void PatchyProcessor::checkPaxFolders (bool manual)
{
    const auto ext = PaxScanner::getPaxExtension();
    std::map<juce::String, PaxStamp> now;
    std::map<juce::String, juce::File> files;
    for (const auto& folder : PaxScanner::getPaxFolders())
    {
        if (! folder.isDirectory()) continue;
        for (const auto& f : folder.findChildFiles (juce::File::findFiles, false, "*" + ext))
        {
            now[f.getFullPathName()]   = { f.getSize(), f.getLastModificationTime().toMilliseconds() };
            files[f.getFullPathName()] = f;
        }
    }

    std::vector<PaxScanner::ScanResult> toAdd;
    std::vector<juce::String> removedNames, reloadedNames;
    juce::StringArray notes;   // toasts after the change is applied

    // Gone
    for (auto it = paxKnown.begin(); it != paxKnown.end();)
    {
        if (now.count (it->first) == 0)
        {
            for (const auto& n : registry.removeFile (juce::File (it->first))) removedNames.push_back (n);
            paxPending.erase (it->first);
            it = paxKnown.erase (it);
        }
        else ++it;
    }

    // New or changed
    for (const auto& [path, stamp] : now)
    {
        auto known = paxKnown.find (path);
        if (known != paxKnown.end() && known->second == stamp) { paxPending.erase (path); continue; }

        // wait until the file stops changing (unless asked to rescan now)
        if (! manual)
        {
            auto p = paxPending.find (path);
            if (p == paxPending.end() || p->second != stamp) { paxPending[path] = stamp; continue; }
        }
        paxPending.erase (path);
        const auto& file = files[path];

        if (known != paxKnown.end())
        {
            known->second = stamp;
            if (const auto* e = registry.findByFile (file))
            {
                // v0.0.959 — hot-reload: the rebuilt Pax replaces the loaded one
                const auto oldName = e->name;
                auto r = PaxScanner::tryLoad (file);
                if (! r.valid)
                {
                    notes.add ("error|" + oldName + ": the new build couldn't load (" + r.errorMsg + ") — the loaded version keeps running");
                    continue;
                }
                if (r.name != oldName)   // renamed in the new build: out with the old name, in with the new
                {
                    for (const auto& n : registry.removeFile (file)) removedNames.push_back (n);
                    toAdd.push_back (r);
                    continue;
                }
                switch (registry.reload (r))
                {
                    case PaxRegistry::ReloadResult::Reloaded:
                        reloadedNames.push_back (oldName); break;
                    case PaxRegistry::ReloadResult::SameImage:
                        notes.add ("warn|" + oldName + ": the system kept the build already loaded — restart Patchy to use the new one"); break;
                    case PaxRegistry::ReloadResult::PortsChanged:
                        notes.add ("warn|" + oldName + ": the new build has different ports — restart Patchy to use it (the loaded version keeps running)"); break;
                    case PaxRegistry::ReloadResult::NotLoaded:
                    case PaxRegistry::ReloadResult::Failed:
                        notes.add ("error|" + oldName + ": the new build couldn't load — the loaded version keeps running"); break;
                }
                continue;
            }
            // it had failed (or was skipped) before: try again below
        }
        paxKnown[path] = stamp;

        auto r = PaxScanner::tryLoad (file);
        if (! r.valid)
        {
            notes.add ("error|Couldn't load " + file.getFileName() + ": " + r.errorMsg);
            continue;
        }
        bool clash = false;
        for (const auto& e : registry.getEntries()) if (e.name == r.name) clash = true;
        for (const auto& q : toAdd)                  if (q.name == r.name) clash = true;
        if (clash)
        {
            PaxScanner::releaseShadowCopy (r.loadedFrom, r.file);
            notes.add ("info|" + file.getFileName() + ": a Pax named '" + r.name + "' is already loaded — skipped");
            continue;
        }
        toAdd.push_back (r);
    }

    const auto addedNames = registry.add (toAdd);
    if (! addedNames.empty() || ! removedNames.empty() || ! reloadedNames.empty())
    {
        // Ghosts of an added Pax get their processor back; nodes of a removed
        // one lose it (they pass nothing, like any ghost)
        auto countNodes = [this] (const juce::String& paxName)
        {
            int c = 0;
            for (const auto& n : graphModel.getNodes()) if (n.paxName == paxName) ++c;
            return c;
        };
        for (const auto& n : addedNames)
        {
            const int c = countNodes (n);
            notes.insert (0, "ok|Pax added: " + n + (c > 0 ? " (" + juce::String (c) + (c == 1 ? " node" : " nodes") + " back)" : juce::String()));
        }
        for (const auto& n : reloadedNames)
        {
            const int c = countNodes (n);
            juce::String ver;
            for (const auto& e : registry.getEntries()) if (e.name == n && e.version.isNotEmpty()) ver = " v" + e.version;
            notes.insert (0, "ok|Pax reloaded: " + n + ver + (c > 0 ? " (" + juce::String (c) + (c == 1 ? " node" : " nodes") + " now on the new build)" : juce::String()));
        }
        for (const auto& n : removedNames)
        {
            const int c = countNodes (n);
            notes.insert (0, "warn|Pax removed: " + n + (c > 0 ? " (" + juce::String (c) + (c == 1 ? " node is" : " nodes are") + " now a ghost)" : juce::String()));
        }
        rebuildProcessingGraph();
        if (auto* ed = dynamic_cast<PatchyEditor*> (getActiveEditor()))
        {
            ed->getBridge().refreshPaxList();   // first: the UI decides ghost / real from this list
            ed->getBridge().pushGraphToUI();
        }
    }
    else if (manual && notes.isEmpty())
        notes.add ("info|Pax folder: no changes (" + juce::String ((int) registry.getEntries().size()) + " Pax loaded)");

    for (const auto& n : notes)
        paxToast (n.fromFirstOccurrenceOf ("|", false, false), n.upToFirstOccurrenceOf ("|", false, false));
}

// ─────────────────────────────────────────────────────────────────────────────
//  v0.0.960 — virtual MIDI ports (see VirtualMidiPorts.h)
//
//  Message thread, after every rebuild / device change / track rename: the
//  ports wanted are the MIDI In / Out nodes set to "virtual:X". Missing ones
//  are created, ones whose name changed (track renamed) re-created, unused
//  ones retired — destroyed at the NEXT sync, when no graph uses them any
//  more — and each node of `g` gets its port's pointer.
// ─────────────────────────────────────────────────────────────────────────────

struct PatchyProcessor::RetiredPortsTimer : public juce::Timer
{
    explicit RetiredPortsTimer (PatchyProcessor& o) : owner (o) {}
    void timerCallback() override
    {
        owner.purgeRetiredPorts (false);
        if (owner.retiredInPorts.empty() && owner.retiredOutPorts.empty()) stopTimer();
    }
    PatchyProcessor& owner;
};

int PatchyProcessor::nextVirtualPortNumber (const juce::String& nodeId)
{
    const auto* me = graphModel.findNode (nodeId);
    if (me == nullptr) return 1;
    if (const int x = virtualPortNumber (me->selectedDeviceId); x > 0) return x;
    std::set<int> used;
    for (const auto& n : graphModel.getNodes())
        if (n.id != nodeId && n.nodeType == me->nodeType)
            if (const int x = virtualPortNumber (n.selectedDeviceId); x > 0) used.insert (x);
    int x = 1;
    while (used.count (x) > 0) ++x;
    return x;
}

void PatchyProcessor::syncVirtualMidiPorts (ProcessingGraph& g)
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    purgeRetiredPorts (false);
    if (! virtualMidiPortsSupported()) return;

    std::map<int, juce::String> wantIn, wantOut;   // X → node id
    for (const auto& n : graphModel.getNodes())
    {
        if (n.nodeType != 1 && n.nodeType != 2) continue;
        const int x = virtualPortNumber (n.selectedDeviceId);
        if (x <= 0) continue;
        auto& want = n.nodeType == 1 ? wantIn : wantOut;
        if (want.count (x) > 0) { diagLog ("Virtual MIDI: two nodes on number " + juce::String (x) + " — only the first gets the port"); continue; }
        want[x] = n.id;
    }

    bool changed = false;
    // MIDI In nodes ← other apps send to "Patchy … Vout-X"
    for (auto it = virtualInPorts.begin(); it != virtualInPorts.end();)
    {
        const bool keep = wantIn.count (it->first) > 0 && it->second->name == virtualPortName (true, it->first, trackName);
        if (keep) { ++it; continue; }
        retiredInPorts.emplace_back (now, std::move (it->second));
        it = virtualInPorts.erase (it);
        changed = true;
    }
    for (const auto& [x, nodeId] : wantIn)
    {
        if (virtualInPorts.count (x) == 0)
        {
            auto p = std::make_unique<VirtualMidiInPort> (virtualPortName (true, x, trackName));
            diagLog ("Virtual MIDI: " + p->name + (p->isOpen() ? " created" : " could not be created"));
            if (! p->isOpen()) continue;
            virtualInPorts[x] = std::move (p);
            changed = true;
        }
        if (auto* node = g.findMidiInNode (nodeId))
        {
            node->setVirtualPort (virtualInPorts[x].get());
            node->selectedDeviceName = virtualInPorts[x]->name;
        }
    }
    // MIDI Out nodes → other apps receive from "Patchy … Vin-X"
    for (auto it = virtualOutPorts.begin(); it != virtualOutPorts.end();)
    {
        const bool keep = wantOut.count (it->first) > 0 && it->second->name == virtualPortName (false, it->first, trackName);
        if (keep) { ++it; continue; }
        retiredOutPorts.emplace_back (now, std::move (it->second));
        it = virtualOutPorts.erase (it);
        changed = true;
    }
    for (const auto& [x, nodeId] : wantOut)
    {
        if (virtualOutPorts.count (x) == 0)
        {
            auto p = std::make_unique<VirtualMidiOutPort> (virtualPortName (false, x, trackName));
            diagLog ("Virtual MIDI: " + p->name + (p->isOpen() ? " created" : " could not be created"));
            if (! p->isOpen()) continue;
            virtualOutPorts[x] = std::move (p);
            changed = true;
        }
        if (auto* node = g.findMidiOutNode (nodeId))
            node->setVirtualPort (virtualOutPorts[x].get());
    }
    // the graph still running (a rebuild only swaps in later) drops ports retired here
    if (&g != &processingGraph)
    {
        for (const auto& [x, nodeId] : wantIn)  if (auto* node = processingGraph.findMidiInNode (nodeId))  node->setVirtualPort (virtualInPorts.count (x) ? virtualInPorts[x].get() : nullptr);
        for (const auto& [x, nodeId] : wantOut) if (auto* node = processingGraph.findMidiOutNode (nodeId)) node->setVirtualPort (virtualOutPorts.count (x) ? virtualOutPorts[x].get() : nullptr);
    }

    if (changed)
        refreshAllMidiDeviceLists();   // this Patchy's lists and every other instance's

    // retired ports leave the system shortly (not only at the next edit)
    if (! retiredInPorts.empty() || ! retiredOutPorts.empty())
    {
        if (retiredPortsTimer == nullptr) retiredPortsTimer = std::make_unique<RetiredPortsTimer> (*this);
        retiredPortsTimer->startTimer (2500);
    }
}

void PatchyProcessor::purgeRetiredPorts (bool all)
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    auto old = [now, all] (const auto& r) { return all || now - r.first > 2000.0; };
    const auto before = retiredInPorts.size() + retiredOutPorts.size();
    retiredInPorts.erase  (std::remove_if (retiredInPorts.begin(),  retiredInPorts.end(),  old), retiredInPorts.end());
    retiredOutPorts.erase (std::remove_if (retiredOutPorts.begin(), retiredOutPorts.end(), old), retiredOutPorts.end());
    if (! all && retiredInPorts.size() + retiredOutPorts.size() != before)
        refreshAllMidiDeviceLists();   // the old names are gone from the system now
}

juce::Array<PatchyProcessor*>& PatchyProcessor::liveInstances()
{
    static juce::Array<PatchyProcessor*> list;
    return list;
}

void PatchyProcessor::refreshAllMidiDeviceLists()
{
    for (auto* p : liveInstances())
        if (auto* ed = dynamic_cast<PatchyEditor*> (p->getActiveEditor()))
            ed->getBridge().refreshMidiDevices();
}

void PatchyProcessor::updateTrackProperties (const TrackProperties& props)
{
    const auto name = props.name.value_or (juce::String());
    if (name == trackName) return;
    trackName = name;
    diagLog ("Track name: '" + trackName + "'");
    syncVirtualMidiPorts (processingGraph);
    if (auto* ed = dynamic_cast<PatchyEditor*> (getActiveEditor()))
        ed->getBridge().pushGraphToUI();   // the nodes show the new port names
}

// ─────────────────────────────────────────────────────────────────────────────
//  v0.0.963 — several Audio In / Out nodes per device: channel ownership
//
//  One owner per channel, per direction (In = type 3, Out = type 4) and per
//  device (the DAW device in the plugin, where every audio node is on it).
//  A node with no "selectedChannels" yet is new (it starts on the next free
//  stereo pair, or one channel per Preferences); an old project's nodes
//  without the key keep the old default, channels 1–2.
// ─────────────────────────────────────────────────────────────────────────────

namespace
{
    bool hasChannelKey (const NodeData& n)
    {
        auto v = juce::JSON::parse (n.settingsJson);
        return v.isObject() && v.getDynamicObject()->hasProperty ("selectedChannels");
    }
    std::vector<int> channelsOf (const NodeData& n)
    {
        std::vector<int> out;
        const auto v = juce::JSON::parse (n.settingsJson);
        if (auto* a = v["selectedChannels"].getArray())
            for (auto& x : *a) out.push_back ((int) x);
        else
            out = { 0, 1 };   // never set: the long-standing default
        return out;
    }
    int channelCountOf (const NodeData& n, const juce::String& device)
    {
        if (device == "DAW") return 2;   // the plugin's track: stereo
        const auto v = juce::JSON::parse (n.settingsJson);
        const int c = (int) v["deviceChannelCount"];
        return c > 0 ? c : 2;
    }
    /** `want` channels (1, 2 or more) among the free ones: a pair on an odd
        boundary (1–2, 3–4…) when 2 are wanted, else the lowest free ones;
        2 wanted and no pair free → 1. Empty = the device is full. */
    std::vector<int> pickFree (const std::set<int>& used, int want, int count)
    {
        std::vector<int> out;
        if (want == 2)
        {
            for (int c = 0; c + 1 < count; c += 2)
                if (used.count (c) == 0 && used.count (c + 1) == 0) return { c, c + 1 };
            want = 1;
        }
        for (int c = 0; c < count && (int) out.size() < want; ++c)
            if (used.count (c) == 0) out.push_back (c);
        return out;
    }
    juce::String chanText (const std::vector<int>& ch)
    {
        if (ch.empty()) return "no channels";
        juce::StringArray s;
        for (int c : ch) s.add (juce::String (c + 1));
        return (ch.size() == 1 ? "channel " : "channels ") + s.joinIntoString (", ");
    }
    juce::String nodeName (const NodeData& n)
    {
        return n.customName.isNotEmpty() ? n.customName : (n.nodeType == 3 ? juce::String ("Audio In") : juce::String ("Audio Out"));
    }
}

void PatchyProcessor::toast (const juce::String& text, const juce::String& kind)
{
    juce::Logger::writeToLog (text);
    if (auto* ed = dynamic_cast<PatchyEditor*> (getActiveEditor()))
        ed->getBridge().pushToast (text, kind);
}

juce::String PatchyProcessor::effectiveAudioDevice (const NodeData& n) const
{
    if (n.selectedDeviceId.isEmpty()) return {};
    return isStandalone ? n.selectedDeviceId : juce::String ("DAW");
}

std::set<int> PatchyProcessor::audioChannelsUsedByOthers (const NodeData& n) const
{
    std::set<int> used;
    const auto dev = effectiveAudioDevice (n);
    // user, 2026-11-02 (option B): the DAW device is exempt — its 2 track
    // channels are a shared bus: DAW Outs are summed, DAW Ins all read it
    if (dev.isEmpty() || dev == "DAW") return used;
    for (const auto& o : graphModel.getNodes())
        if (o.id != n.id && o.nodeType == n.nodeType && effectiveAudioDevice (o) == dev)
            for (int c : channelsOf (o)) used.insert (c);
    return used;
}

void PatchyProcessor::persistAudioChannels (NodeData& n, const std::vector<int>& channels)
{
    juce::var v;
    try { v = juce::JSON::parse (n.settingsJson); } catch (...) {}
    if (v.getDynamicObject() == nullptr) v = new juce::DynamicObject();
    juce::Array<juce::var> arr;
    for (int c : channels) arr.add (c);
    v.getDynamicObject()->setProperty ("selectedChannels", arr);
    n.settingsJson = juce::JSON::toString (v, true);
    setAudioDeviceChannels (n.id, channels);   // the running graph (and the pending one)
}

std::optional<std::vector<int>> PatchyProcessor::assignAudioChannels (const juce::String& nodeId)
{
    auto* n = graphModel.findNode (nodeId);
    if (n == nullptr || (n->nodeType != 3 && n->nodeType != 4)) return std::nullopt;
    const auto dev = effectiveAudioDevice (*n);
    if (dev.isEmpty()) return std::nullopt;
    const auto used  = audioChannelsUsedByOthers (*n);
    const int  count = channelCountOf (*n, dev);
    if (! hasChannelKey (*n))
        return pickFree (used, audioNewNodeMono ? 1 : 2, count);
    const auto cur = channelsOf (*n);
    bool clash = cur.empty();
    for (int c : cur) if (used.count (c) > 0 || c >= count) clash = true;
    if (! clash) return std::nullopt;
    return pickFree (used, cur.size() >= 2 ? 2 : 1, count);
}

std::vector<int> PatchyProcessor::filterAudioChannels (const juce::String& nodeId, std::vector<int> channels)
{
    auto* n = graphModel.findNode (nodeId);
    if (n == nullptr || (n->nodeType != 3 && n->nodeType != 4)) return channels;
    const auto used = audioChannelsUsedByOthers (*n);
    channels.erase (std::remove_if (channels.begin(), channels.end(), [&used] (int c) { return used.count (c) > 0; }), channels.end());
    return channels;
}

bool PatchyProcessor::moveAudioChannel (const juce::String& fromNodeId, const juce::String& toNodeId, int ch)
{
    auto* from = graphModel.findNode (fromNodeId);
    auto* to   = graphModel.findNode (toNodeId);
    if (from == nullptr || to == nullptr || from == to || from->nodeType != to->nodeType) return false;
    if (effectiveAudioDevice (*from).isEmpty() || effectiveAudioDevice (*from) != effectiveAudioDevice (*to)) return false;
    auto a = channelsOf (*from), b = channelsOf (*to);
    if (std::find (a.begin(), a.end(), ch) == a.end()) return false;
    a.erase (std::remove (a.begin(), a.end(), ch), a.end());
    if (std::find (b.begin(), b.end(), ch) == b.end()) b.push_back (ch);
    std::sort (b.begin(), b.end());
    persistAudioChannels (*from, a);
    persistAudioChannels (*to, b);
    diagLog ("Audio: channel " + juce::String (ch + 1) + " moved from " + nodeName (*from) + " to " + nodeName (*to));
    return true;
}

void PatchyProcessor::resolveAudioChannelConflicts()
{
    // A copied node, a dropped library wrap, an opened project: the nodes
    // earlier in the model keep their channels; a later one that finds them
    // taken moves to free ones, or gets none when the device is full.
    std::map<juce::String, std::set<int>> taken;   // "<type>|<device>" → channels
    juce::StringArray notes;
    std::vector<juce::String> ids;
    for (const auto& n : graphModel.getNodes())
        if (n.nodeType == 3 || n.nodeType == 4) ids.push_back (n.id);
    for (const auto& id : ids)
    {
        auto* n = graphModel.findNode (id);
        if (n == nullptr) continue;
        const auto dev = effectiveAudioDevice (*n);
        if (dev.isEmpty() || dev == "DAW") continue;   // DAW: a shared bus (see audioChannelsUsedByOthers)
        auto& used = taken[juce::String (n->nodeType) + "|" + dev];
        auto cur = channelsOf (*n);
        bool clash = false;
        for (int c : cur) if (used.count (c) > 0) clash = true;
        if (clash)
        {
            const int count = channelCountOf (*n, dev);
            const auto next = pickFree (used, cur.size() >= 2 ? 2 : 1, count);
            juce::var v;
            try { v = juce::JSON::parse (n->settingsJson); } catch (...) {}
            if (v.getDynamicObject() == nullptr) v = new juce::DynamicObject();
            juce::Array<juce::var> arr;
            for (int c : next) arr.add (c);
            v.getDynamicObject()->setProperty ("selectedChannels", arr);
            n->settingsJson = juce::JSON::toString (v, true);
            const auto where = dev == "DAW" ? juce::String ("the DAW track") : dev;
            notes.add (next.empty() ? "warn|" + nodeName (*n) + ": no free channels on " + where
                                    : "info|" + nodeName (*n) + ": channels taken, moved to " + chanText (next));
            cur = next;
        }
        for (int c : cur) used.insert (c);
    }
    for (const auto& s : notes)
        toast (s.fromFirstOccurrenceOf ("|", false, false), s.upToFirstOccurrenceOf ("|", false, false));
}

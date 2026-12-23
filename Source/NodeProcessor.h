#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <unordered_map>
#include "../Pax/PaxAPI.h"

/**
 * NodeProcessor — base class for all processing nodes.
 *
 * Each node owns its own input/output audio and MIDI buffers.
 * The ProcessingGraph copies data between connected nodes before
 * calling process() on each node in topological order.
 *
 * All audio/MIDI processing is currently STUB (pass-through / silence).
 * Replace the process() bodies with real DSP when ready.
 */
class NodeProcessor
{
public:
    // Lightweight activity counter — incremented on audio thread, read+reset on message thread
    std::atomic<int> midiEventsSinceLastPoll { 0 };
    void recordMidiActivity (int count) { midiEventsSinceLastPoll.fetch_add (count, std::memory_order_relaxed); }
    int  drainMidiActivity()            { return midiEventsSinceLastPoll.exchange (0, std::memory_order_relaxed); }

    // v0.1.11 / v0.1.12 — Out devices: what really left (MIDI Out: passed its
    // channel filter; UDP / OSC Out: socket write succeeded; MQTT Publish:
    // published while connected). Drives the header-strip flash ("sent").
    // v0.1.14 — a Pax's own MIDI output events (its activity counter also
    // counts value events, so a Pax writing DMX every block lit its MIDI
    // port constantly — user, MIDI to DMX). Drained as PortActivity::paxMidiOut.
    std::atomic<int> paxMidiOutSinceLastPoll { 0 };
    void recordPaxMidiOut (int count) { paxMidiOutSinceLastPoll.fetch_add (count, std::memory_order_relaxed); }
    int  drainPaxMidiOut()            { return paxMidiOutSinceLastPoll.exchange (0, std::memory_order_relaxed); }
    std::atomic<int> deviceSentSinceLastPoll { 0 };
    void recordDeviceSent (int count)   { deviceSentSinceLastPoll.fetch_add (count, std::memory_order_relaxed); }
    virtual int drainDeviceSent()       { return deviceSentSinceLastPoll.exchange (0, std::memory_order_relaxed); }

    // ── Generic MIDI Learn (v0.0.929) ────────────────────────────────────
    // Any node can offer Learn: the UI arms it (WebBridge key "learnArm"),
    // the node calls captureLearn() at the top of its process(), the first
    // channel-voice event that arrives is stored here and the node disarms;
    // the 30 Hz activity poll drains it (drainLearned) and pushes it to the
    // UI as "learned". Note Offs (and Note On velocity 0) are skipped, so a
    // key press learns its Note On. First user: MidiMorpherNode.
    // Packed: status (bits 0-7) | data1 (8-14) | data2 (15-21) | valid (63).
    std::atomic<bool>          learnArmed   { false };
    std::atomic<std::uint64_t> learnedEvent { 0 };
    void armLearn (bool on)
    {
        if (on) learnedEvent.store (0, std::memory_order_relaxed);
        learnArmed.store (on, std::memory_order_relaxed);
    }
    std::uint64_t drainLearned() { return learnedEvent.exchange (0, std::memory_order_relaxed); }

    /** Audio thread. Returns true while Learn is armed (including the block
        that captures): the caller then holds its MIDI input back. */
    bool captureLearn (const juce::MidiBuffer& in)
    {
        if (! learnArmed.load (std::memory_order_relaxed)) return false;
        for (const auto meta : in)
        {
            const auto* raw  = meta.data;
            const int   size = meta.numBytes;
            if (size < 2) continue;
            const int st = raw[0] & 0xF0;
            if (st < 0x80 || st > 0xE0) continue;                          // channel voice only
            if (st == 0x80 || (st == 0x90 && size > 2 && raw[2] == 0)) continue;   // a release, not a press
            const std::uint64_t packed = (std::uint64_t) raw[0]
                                       | ((std::uint64_t) (raw[1] & 0x7F) << 8)
                                       | ((std::uint64_t) (size > 2 ? raw[2] & 0x7F : 0) << 15)
                                       | (std::uint64_t (1) << 63);
            learnedEvent.store (packed, std::memory_order_relaxed);
            learnArmed.store (false, std::memory_order_relaxed);
            break;
        }
        return true;
    }

    enum class Type { Midi = 1, Audio = 2, AV = 3 };

    explicit NodeProcessor (const juce::String& nodeId, Type type)
        : id (nodeId), nodeType (type) {}

    virtual ~NodeProcessor() = default;

    //─────────────────────────────────────────────────────────────────────────
    virtual void prepare (double sampleRate, int maxBlockSize)
    {
        currentSampleRate  = sampleRate;
        currentBlockSize   = maxBlockSize;

        // Resize primary buffers (used by built-in nodes)
        inputAudio.setSize  (2, maxBlockSize, false, true, true);
        outputAudio.setSize (2, maxBlockSize, false, true, true);
        inputMidi.clear();
        outputMidi.clear();

        // Resize per-port buffers for Pax nodes with variable port counts
        for (auto& buf : inputAudioBuffers)
            buf.setSize (2, maxBlockSize, false, true, true);
        for (auto& buf : outputAudioBuffers)
            buf.setSize (2, maxBlockSize, false, true, true);
    }

    void resetBuffers (int numSamples)
    {
        inputAudio.clear();
        outputAudio.clear();
        inputMidi.clear();
        outputMidi.clear();
        lastNumSamples = numSamples;

        for (auto& buf : inputAudioBuffers)  buf.clear();
        for (auto& buf : outputAudioBuffers) buf.clear();

        // Reset value buffers — clear events from previous block
        inputValueCount  = 0;
        outputValueCount = 0;

        // Reset DMX frame valid flags — a stale frame byte array left over
        // from a previous block is harmless as long as the valid flag says
        // not to trust it; the flag is the actual reset, not the bytes.
        inputDmxFrameValid  = false;
        outputDmxFrameValid = false;

        // Same for ArtNet — universe numbers are left alone deliberately,
        // same as the byte arrays: harmless stale data as long as the
        // valid flags say not to trust it.
        inputArtNetFrameValid  = false;
        outputArtNetFrameValid = false;
    }

    /** Allocate per-port audio buffers (called when port count is known). */
    void allocatePortBuffers (int numAudioIn, int numAudioOut, int maxBlockSize)
    {
        inputAudioBuffers.resize  (static_cast<size_t>(numAudioIn));
        outputAudioBuffers.resize (static_cast<size_t>(numAudioOut));
        for (auto& buf : inputAudioBuffers)
            buf.setSize (2, maxBlockSize, false, true, true);
        for (auto& buf : outputAudioBuffers)
            buf.setSize (2, maxBlockSize, false, true, true);
    }

    virtual void process (int numSamples) = 0;

    // Disable/Enable feature, 2026-09-11. Default: false ("cut" — see
    // this class's own `disabled` member comment above for the full
    // reasoning). Overridden to return true only by the specific,
    // explicit set of pass-through-style nodes (Monitors, MIDI Keyboard)
    // — for those, ProcessingGraph::process() calls this node's own
    // process() normally even while disabled (since their own pass-
    // through is already how they work day to day), and it's each such
    // node's own responsibility to check `disabled` itself internally to
    // skip only its own side-effect (e.g. a Monitor's own buffer push),
    // never the pass-through itself.
    virtual bool passesThroughWhenDisabled() const { return false; }

    juce::AudioBuffer<float> inputAudio,  outputAudio;   // single-port (built-ins)
    juce::MidiBuffer         inputMidi,   outputMidi;

    // Multi-port audio buffers (Pax nodes with variable port counts)
    std::vector<juce::AudioBuffer<float>> inputAudioBuffers;
    std::vector<juce::AudioBuffer<float>> outputAudioBuffers;

    // ── Value buffers (PAX_Value — DMX, OSC, MQTT, UDP etc.) ─────────────────
    static constexpr int kMaxValueEvents = 256;
    std::array<PAX_Value, kMaxValueEvents> inputValues  {};
    std::array<PAX_Value, kMaxValueEvents> outputValues {};
    int inputValueCount  = 0;
    int outputValueCount = 0;

    // ── DMX universe buffer — separate wide-payload path (PaxAPI.h v4) ───────
    // PAX_Value.data[] (56 bytes) can't carry a full 512-channel universe;
    // this is a parallel, purpose-built path so DMX nodes (built-in and Pax)
    // aren't squeezed through that cap. Single slot per direction — matches
    // today's one-DMX-port-per-node reality (see DmxDeviceNodes.h's own
    // "single universe per device" convention); can grow to an array keyed
    // by port index later if a node ever needs more than one DMX port.
    std::array<uint8_t, 512> inputDmxFrame  {};
    std::array<uint8_t, 512> outputDmxFrame {};
    bool inputDmxFrameValid  = false;
    bool outputDmxFrameValid = false;

    // Per-source DMX frame cache, keyed by the upstream node's own id.
    // Needed for correct HTP merging across multiple sources feeding one
    // destination (see ProcessingGraph.cpp's routing) — some sources emit
    // a fresh frame every single block (e.g. AudioToDmxPax, audio-rate),
    // others only on an actual change (e.g. DmxConsoleNode, discrete
    // fader moves). Without this cache, merging only "whatever's valid
    // this exact block" meant a discrete source's contribution vanished
    // the instant a continuously-emitting source re-initialised the merge
    // on the very next block — a real bug found via DAW testing: moving a
    // console fader flashed the new value for one block, then it was
    // immediately overridden back to 0. Deliberately NOT cleared by
    // resetBuffers() — the whole point is to persist between a source's
    // own emission events; ProcessingGraph.cpp prunes entries whose
    // source is no longer actually connected, each block, so a
    // disconnected source's last value doesn't linger forever.
    std::unordered_map<juce::String, std::array<uint8_t, 512>> dmxSourceFrames;

    // ── ArtNet universe buffer — same wide-payload path as DMX above, plus
    // a universe number alongside each frame. ArtNet genuinely addresses
    // multiple universes (PAX_Value::key carries it today), unlike plain
    // DMX — but that's handled the same way DMX's own 2-universe Enttec
    // Mk2 case already is: one universe is a fixed property of a given
    // node *instance* (ArtNetConsoleNode's own `universe`,
    // ArtNetOutDeviceNode's own target), not something one instance juggles
    // several of internally. So this mirrors the DMX fields exactly, one
    // slot per direction, with a paired universe number recording which
    // universe that slot represents — not a universe-keyed map.
    std::array<uint8_t, 512> inputArtNetFrame  {};
    std::array<uint8_t, 512> outputArtNetFrame {};
    bool inputArtNetFrameValid  = false;
    bool outputArtNetFrameValid = false;
    int  inputArtNetUniverse    = 0;
    int  outputArtNetUniverse   = 0;

    // v0.0.916 (2026-09-28) — PERSISTENT (not reset per block): set by a
    // source that deliberately has NOTHING to hold, so downstream nodes
    // drop its cached frame (see artNetSourceFrames below) instead of
    // holding it — i.e. the same as disconnecting the edge. Currently only
    // ArtNetInDeviceNode, from a universe change until the new universe's
    // first packet. Sources that emit only on change (consoles) never set
    // it: their cached frame IS their current state and must keep holding.
    bool outputArtNetWithdrawn  = false;

    // Per-source ArtNet frame cache — same reasoning as dmxSourceFrames
    // (persists between a discrete source's emission events, pruned each
    // block against currently-connected sources by ProcessingGraph.cpp),
    // plus each entry's own universe number. Merging must only ever
    // combine cached entries that share the SAME universe — two different
    // universes' bytes have no meaningful combination, the same reason
    // DMX itself would never wire two different Enttec ports' sources
    // into one destination. A mismatched-universe entry stays cached
    // (so it's ready the moment something matching connects) but is
    // simply excluded from the current merge, not blended in wrong.
    struct ArtNetSourceFrame { int universe = 0; std::array<uint8_t, 512> data {}; };
    std::unordered_map<juce::String, ArtNetSourceFrame> artNetSourceFrames;

    const juce::String id;
    const Type         nodeType;
    // Disable/Enable toggle, 2026-09-11 — copied from GraphModel::NodeData
    // during ProcessingGraph::rebuild(), checked directly in
    // ProcessingGraph::process()'s own main per-block loop. Default
    // ("cut") behaviour clears every one of this node's own output
    // buffers and skips calling its own process() entirely — safe and
    // correct for the vast majority of node types (sources, sinks,
    // cross-type converters). A small, explicit, opt-in set of
    // pass-through-style nodes (Monitors, MIDI Keyboard, and specific
    // same-type Pax like Level/Amp/Transpose/StereoSplitter) override
    // this default — see passesThroughWhenDisabled() below.
    bool                disabled = false;

    // v0.1.19 — on/off fade (user, 2026-12-21: a faint click when a node is
    // switched off / on — the live signal was cut / restarted at once). The
    // message thread now only REQUESTS (disableRequested); the graph turns it
    // into `disabled` (audio thread, start of each block) and fades the node's
    // audio over kOnOffFadeSeconds: on → fades in, off → keeps running while
    // it fades out, then cut. Central, every node with audio (see
    // ProcessingGraph::process, step 0). onOffFrom / onOffTo: this block's
    // ramp, set by the graph before process().
    static constexpr double kOnOffFadeSeconds = 0.020;
    std::atomic<bool>   disableRequested { false };
    float               onOffGain = 1.0f;                 // audio thread
    float               onOffFrom = 1.0f, onOffTo = 1.0f; // audio thread
    /** Graph build (not yet running): on / off at once, no fade. */
    void setDisabledNow (bool d)
    {
        disabled = d;
        disableRequested.store (d, std::memory_order_relaxed);
        onOffGain = onOffFrom = onOffTo = d ? 0.0f : 1.0f;
    }
    bool onOffRamping() const { return onOffFrom != 1.0f || onOffTo != 1.0f; }
    void applyOnOffRamp (juce::AudioBuffer<float>& b, int numSamples) const
    {
        if (onOffRamping() && numSamples > 0 && numSamples <= b.getNumSamples())
            b.applyGainRamp (0, numSamples, onOffFrom, onOffTo);
    }
    /** true: the node applies onOffFrom → onOffTo to its own output inside
     *  process() (Audio In: before its click detector, so the fade itself is
     *  never logged as a click). */
    virtual bool appliesOnOffRampItself() const { return false; }

protected:
    double currentSampleRate = 44100.0;
    int    currentBlockSize  = 512;
    int    lastNumSamples    = 0;
};

// Built-in stub node types removed — all built-in nodes are now device nodes.
// Dynamic Pax nodes use DynamicPaxProcessor (see PaxRegistry.h).

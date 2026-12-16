#include "PaxRegistry.h"
#include <algorithm>

PaxValueType paxValueTypeFromTag (int tag)
{
    switch (tag)
    {
        case PAX_VALUETYPE_MQTT:   return PaxValueType::Mqtt;
        case PAX_VALUETYPE_OSC:    return PaxValueType::Osc;
        case PAX_VALUETYPE_DMX:    return PaxValueType::Dmx;
        case PAX_VALUETYPE_UDP:    return PaxValueType::Udp;
        case PAX_VALUETYPE_ARTNET: return PaxValueType::ArtNet;
        case PAX_VALUETYPE_MIDI:   return PaxValueType::Midi;
        default:                   return PaxValueType::Generic;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  PaxRegistry
// ─────────────────────────────────────────────────────────────────────────────

void PaxRegistry::load (const std::vector<PaxScanner::ScanResult>& results)
{
    entries.clear();
    nameToIndex.clear();
    for (const auto& r : results)
        addOne (r);
}

// v0.0.958 — Pax folder autoscan: Pax added / removed while Patchy runs
std::vector<juce::String> PaxRegistry::add (const std::vector<PaxScanner::ScanResult>& results)
{
    std::vector<juce::String> added;
    for (const auto& r : results)
        if (addOne (r)) added.push_back (r.name);
    return added;
}

std::vector<juce::String> PaxRegistry::removeFile (const juce::File& file)
{
    std::vector<juce::String> removed;
    for (auto it = entries.begin(); it != entries.end();)
    {
        if (it->file == file) { removed.push_back (it->name); it = entries.erase (it); }
        else ++it;
    }
    if (! removed.empty())
    {
        // Nodes still running keep their own reference to the library (a
        // shared_ptr): it closes when the last of them is gone (next rebuild)
        nameToIndex.clear();
        for (size_t i = 0; i < entries.size(); ++i) nameToIndex[entries[i].name] = (int) i;
        for (const auto& n : removed) juce::Logger::writeToLog ("Registry: removed Pax '" + n + "'");
    }
    return removed;
}

const PaxRegistry::Entry* PaxRegistry::findByFile (const juce::File& file) const
{
    for (const auto& e : entries) if (e.file == file) return &e;
    return nullptr;
}

bool PaxRegistry::addOne (const PaxScanner::ScanResult& r)
{
    if (! r.valid) return false;
    if (nameToIndex.count (r.name) > 0)
    {
        juce::Logger::writeToLog ("Registry: '" + r.name + "' already loaded — " + r.file.getFileName() + " ignored");
        PaxScanner::releaseShadowCopy (r.loadedFrom, r.file);
        return false;
    }
    Entry e;
    if (! makeEntry (r, e)) return false;
    nameToIndex[e.name] = static_cast<int>(entries.size());
    entries.push_back (std::move (e));
    juce::Logger::writeToLog ("Registry: loaded Pax '" + r.name + "'");
    return true;
}

// v0.0.959 — same ports as the loaded build? (otherwise the saved nodes'
// ports no longer match: a restart re-derives them)
static bool samePorts (const PaxRegistry::Entry& a, const PaxRegistry::Entry& b)
{
    return a.nodeType == b.nodeType
        && a.audioInputs == b.audioInputs && a.audioOutputs == b.audioOutputs
        && a.midiInputs  == b.midiInputs  && a.midiOutputs  == b.midiOutputs
        && a.valueInputs == b.valueInputs && a.valueOutputs == b.valueOutputs
        && a.valueInputTypes == b.valueInputTypes && a.valueOutputTypes == b.valueOutputTypes;
}

PaxRegistry::ReloadResult PaxRegistry::reload (const PaxScanner::ScanResult& r)
{
    auto it = nameToIndex.find (r.name);
    if (it == nameToIndex.end()) { PaxScanner::releaseShadowCopy (r.loadedFrom, r.file); return ReloadResult::NotLoaded; }
    Entry e;
    if (! makeEntry (r, e)) return ReloadResult::Failed;
    auto& old = entries[(size_t) it->second];
    if (! samePorts (old, e)) return ReloadResult::PortsChanged;   // e (and its library) dropped here
    if (e.create == old.create)   // same code address: the OS returned the image already loaded, not the new build
    {
        juce::Logger::writeToLog ("Registry: reload of '" + r.name + "' gave back the build already loaded (" + r.loadedFrom.getFileName() + ")");
        return ReloadResult::SameImage;
    }
    old = std::move (e);
    juce::Logger::writeToLog ("Registry: reloaded Pax '" + r.name + "'");
    return ReloadResult::Reloaded;
}

bool PaxRegistry::makeEntry (const PaxScanner::ScanResult& r, Entry& e)
{
    {
        // Open the library (its private copy) and resolve all function pointers
        auto lib = std::make_shared<juce::DynamicLibrary>();
        const auto from = r.loadedFrom != juce::File() ? r.loadedFrom : r.file;
        if (! lib->open (from.getFullPathName()))
        {
            juce::Logger::writeToLog ("Registry: failed to reopen " + r.file.getFileName());
            PaxScanner::releaseShadowCopy (r.loadedFrom, r.file);
            return false;
        }
        PaxScanner::releaseShadowCopy (r.loadedFrom, r.file);   // open: the copy can go (not on Windows)

        e.name     = r.name;
        e.vendor   = r.vendor;
        e.version  = r.version;
        e.nodeType = r.nodeType;
        e.file     = r.file;
        e.lib      = lib;

        // Read optional port counts from descriptor
        if (auto* getDesc = (const PAX_Descriptor*(*)()) lib->getFunction ("PAX_getDescriptor"))
        {
            if (auto* desc = getDesc())
            {
                e.audioInputs  = desc->audioInputs;
                e.audioOutputs = desc->audioOutputs;
                e.midiInputs   = desc->midiInputs;
                e.midiOutputs  = desc->midiOutputs;
            }
        }

        // Value port counts — separate optional exports, not descriptor fields
        // (avoids an ABI-breaking struct change for already-compiled Pax
        // binaries; see PaxAPI.h's PAX_Descriptor nodeType=4 comment).
        // Static, no instance needed — called once here at scan time.
        if (auto* getValIn = (int(*)()) lib->getFunction ("PAX_getValueInputCount"))
            e.valueInputs = getValIn();
        if (auto* getValOut = (int(*)()) lib->getFunction ("PAX_getValueOutputCount"))
            e.valueOutputs = getValOut();

        // Per-port value types — one more optional export beyond the counts
        // above, indexed by port position. Not exporting this (or an older
        // Pax that only has the count functions) means every value port
        // defaults to PAX_VALUETYPE_GENERIC (0), same as before per-port
        // typing existed.
        //
        // Always populate with exactly one entry per declared port, even
        // when the optional export isn't present at all — a Pax that
        // deliberately relies on the generic default (like MqttToValuePax's
        // output) must still get e.g. valueOutputTypes = [0], not an empty
        // array. An empty array here was a real bug: anything reconstructing
        // ports from this array (rather than from a live process() context,
        // which has its own separate in-code default) would see zero
        // output ports at all for such a Pax, not one generic one —
        // found via the sidebar showing MqttToValuePax as MQTT's own
        // colour instead of Converter/fuchsia, because with an empty
        // valueOutputTypes it looked like a pure-MQTT-source with no
        // output side to compare against at all.
        auto* getValInType  = (int(*)(int)) lib->getFunction ("PAX_getValueInputType");
        for (int i = 0; i < e.valueInputs; ++i)
            e.valueInputTypes.push_back (getValInType ? getValInType (i) : PAX_VALUETYPE_GENERIC);
        auto* getValOutType = (int(*)(int)) lib->getFunction ("PAX_getValueOutputType");
        for (int i = 0; i < e.valueOutputs; ++i)
            e.valueOutputTypes.push_back (getValOutType ? getValOutType (i) : PAX_VALUETYPE_GENERIC);

        // Colour category override — see PaxAPI.h's PAX_getColourCategory
        // doc for the full rule (only consulted for the one case the
        // auto-detection genuinely can't resolve: a pure source/sink Pax).
        if (auto* getColourCat = (int(*)()) lib->getFunction ("PAX_getColourCategory"))
            e.colourCategory = getColourCat();

        e.create  = (Entry::CreateFn)  lib->getFunction ("PAX_create");
        e.destroy = (Entry::DestroyFn) lib->getFunction ("PAX_destroy");
        e.prepare       = (Entry::PrepareFn)       lib->getFunction ("PAX_prepare");
        e.process       = (Entry::ProcessFn)       lib->getFunction ("PAX_process");
        e.getParamCount = (Entry::GetParamCountFn) lib->getFunction ("PAX_getParameterCount");
        e.getParamInfo  = (Entry::GetParamInfoFn)  lib->getFunction ("PAX_getParameterInfo");
        e.getParam      = (Entry::GetParamFn)      lib->getFunction ("PAX_getParameter");
        e.setParam          = (Entry::SetParamFn)          lib->getFunction ("PAX_setParameter");
        e.getAudioOutCount  = (Entry::GetAudioOutCountFn) lib->getFunction ("PAX_getAudioOutputCount");
        e.isParamReadOnly   = (Entry::IsParamReadOnlyFn)  lib->getFunction ("PAX_isParameterReadOnly");
        e.isParamLiveSynced = (Entry::IsParamLiveSyncedFn) lib->getFunction ("PAX_isParameterLiveSynced");
        e.audioPassthroughInput = (Entry::AudioPassthroughInputFn) lib->getFunction ("PAX_getAudioPassthroughInput");
        e.midiPassthrough = (Entry::MidiPassthroughFn) lib->getFunction ("PAX_getMidiPassthrough");
        e.getTextCount = (Entry::GetTextCountFn) lib->getFunction ("PAX_getTextParameterCount");   // v0.0.995
        e.getTextInfo  = (Entry::GetTextInfoFn)  lib->getFunction ("PAX_getTextParameterInfo");
        e.setText      = (Entry::SetTextFn)      lib->getFunction ("PAX_setTextParameter");

        if (! e.create || ! e.destroy || ! e.prepare || ! e.process)
        {
            juce::Logger::writeToLog ("Registry: symbol missing in " + r.file.getFileName());
            return false;
        }

        return true;
    }
}

std::unique_ptr<NodeProcessor>
PaxRegistry::createNode (const juce::String& nodeId,
                                 const juce::String& paxName)
{
    auto it = nameToIndex.find (paxName);
    if (it == nameToIndex.end())
    {
        juce::Logger::writeToLog ("Registry: unknown Pax '" + paxName + "'");
        return nullptr;
    }
    return std::make_unique<DynamicPaxProcessor> (nodeId, entries[static_cast<size_t>(it->second)]);
}

std::vector<juce::String>
PaxRegistry::getPaxNames (int nodeType) const
{
    std::vector<juce::String> names;
    for (const auto& e : entries)
        if (nodeType == 0 || e.nodeType == nodeType)
            names.push_back (e.name);
    return names;
}

// ─────────────────────────────────────────────────────────────────────────────
//  DynamicPaxProcessor
// ─────────────────────────────────────────────────────────────────────────────

DynamicPaxProcessor::DynamicPaxProcessor (const juce::String&             nodeId,
                                             const PaxRegistry::Entry& e)
    : NodeProcessor (nodeId, static_cast<NodeProcessor::Type> (e.nodeType)),
      lib             (e.lib),
      fnCreate        (e.create),
      fnDestroy       (e.destroy),
      fnPrepare       (e.prepare),
      fnProcess       (e.process),
      fnGetParamCount (e.getParamCount),
      fnGetParamInfo  (e.getParamInfo),
      fnGetParam      (e.getParam),
      fnSetParam          (e.setParam),
      fnGetAudioOutCount  (e.getAudioOutCount),
      fnIsParamReadOnly   (e.isParamReadOnly),
      fnIsParamLiveSynced (e.isParamLiveSynced),
      fnAudioPassthroughInput (e.audioPassthroughInput),
      fnMidiPassthrough (e.midiPassthrough),
      fnGetTextCount (e.getTextCount), fnGetTextInfo (e.getTextInfo), fnSetText (e.setText),
      paxName       (e.name),
      valueOutputTypes (e.valueOutputTypes),
      artNetIn  (! e.valueInputTypes.empty()  && e.valueInputTypes[0]  == PAX_VALUETYPE_ARTNET),
      artNetOut (! e.valueOutputTypes.empty() && e.valueOutputTypes[0] == PAX_VALUETYPE_ARTNET),
      lastGenericValueValues (e.valueOutputTypes.size(), 0.0f)
{
    jassert (fnCreate != nullptr);
    instance = fnCreate();
    jassert (instance != nullptr);

    // Set effective audio port counts
    int paxType = e.nodeType;
    audioInputCount  = e.audioInputs  > 0 ? e.audioInputs  : (paxType == 2 || paxType == 3 ? 1 : 0);
    audioOutputCount = e.audioOutputs > 0 ? e.audioOutputs : (paxType == 2 || paxType == 3 ? 1 : 0);

    // Allocate per-port audio buffers (size set properly in prepare())
    allocatePortBuffers (audioInputCount, audioOutputCount, 512);
}

DynamicPaxProcessor::~DynamicPaxProcessor()
{
    if (instance != nullptr && fnDestroy != nullptr)
    {
        fnDestroy (instance);
        instance = nullptr;
    }
    // lib shared_ptr releases here — .dylib unloaded when last processor is gone
}

void DynamicPaxProcessor::prepare (double sampleRate, int maxBlockSize)
{
    NodeProcessor::prepare (sampleRate, maxBlockSize);
    allocatePortBuffers (audioInputCount, audioOutputCount, maxBlockSize);
    if (instance != nullptr && fnPrepare != nullptr)
        fnPrepare (instance, sampleRate, maxBlockSize);
}

void DynamicPaxProcessor::process (int numSamples)
{
    if (instance == nullptr) return;

    // Disable/Enable feature, 2026-09-11 — see PaxAPI.h's own
    // PAX_getAudioPassthroughInput doc comment for the full reasoning.
    // Never calls this Pax's own fnProcess() while disabled — for each
    // declared audio output port, either copies the input this Pax
    // itself declared as that output's pass-through source, or leaves it
    // silently cleared (the default "cut" — already correctly empty from
    // resetBuffers(), nothing more to do). Handles both the per-port and
    // single-port buffer storage styles, matching the same "prefer
    // per-port, fall back to single-buffer" pattern the normal,
    // non-disabled path below already establishes.
    if (disabled)
    {
        for (int p = 0; p < audioOutputCount; ++p)
        {
            const int inIdx = getAudioPassthroughInput (p);
            if (inIdx < 0) continue;   // no mapping for this output — stays cut

            const bool perPortOut = ! outputAudioBuffers.empty() && p < (int) outputAudioBuffers.size();
            const bool perPortIn  = ! inputAudioBuffers.empty()  && inIdx < (int) inputAudioBuffers.size();

            juce::AudioBuffer<float>& out = perPortOut ? outputAudioBuffers[(size_t) p]    : outputAudio;
            juce::AudioBuffer<float>& in  = perPortIn  ? inputAudioBuffers[(size_t) inIdx] : inputAudio;

            const int ch = std::min (in.getNumChannels(), out.getNumChannels());

            for (int c = 0; c < ch; ++c)
                out.copyFrom (c, 0, in, c, 0, numSamples);
        }

        // MIDI side — deliberately simple/single-port (see
        // PAX_getMidiPassthrough's own doc comment in PaxAPI.h): either
        // the whole MIDI stream passes through unchanged, or it stays cut
        // (already correctly empty from resetBuffers()).
        if (getMidiPassthrough())
            outputMidi = inputMidi;

        return;
    }

    // ── Generic MIDI Learn (v0.0.947) — once here for every Pax with a MIDI
    // input (DRY: no Pax code involved). While armed the MIDI input is held
    // back (same as the Morpher): the learned event isn't processed too.
    const bool learning = captureLearn (inputMidi);

    // ── Convert juce::MidiBuffer → PAX_MidiEvent array ───────────────────
    int inCount = 0;
    for (const auto& meta : inputMidi)
    {
        if (learning) break;
        if (inCount >= kMaxMidiEvents) break;
        const auto& msg = meta.getMessage();
        auto& ev = midiInBuf[inCount++];
        ev.sampleOffset = meta.samplePosition;
        ev.byteCount    = (uint8_t) std::min (msg.getRawDataSize(), 3);
        std::memcpy (ev.bytes, msg.getRawData(), ev.byteCount);
    }

    // ── Set up audio channel pointers (per-port, 2ch each) ───────────────
    const int maxPorts = 8;
    float* audioInPtrs [maxPorts * 2] = {};
    float* audioOutPtrs[maxPorts * 2] = {};

    if (nodeType != NodeProcessor::Type::Midi)
    {
        // Use per-port buffers if available, otherwise fall back to single buffer
        if (!inputAudioBuffers.empty())
        {
            for (int p = 0; p < static_cast<int>(inputAudioBuffers.size()) && p < maxPorts; ++p)
                for (int ch = 0; ch < 2; ++ch)
                    audioInPtrs[p * 2 + ch] = inputAudioBuffers[static_cast<size_t>(p)].getWritePointer (ch);
        }
        else if (audioInputCount > 0)
        {
            for (int ch = 0; ch < std::min(2, static_cast<int>(inputAudio.getNumChannels())); ++ch)
                audioInPtrs[ch] = inputAudio.getWritePointer (ch);
        }

        if (!outputAudioBuffers.empty())
        {
            for (int p = 0; p < static_cast<int>(outputAudioBuffers.size()) && p < maxPorts; ++p)
                for (int ch = 0; ch < 2; ++ch)
                    audioOutPtrs[p * 2 + ch] = outputAudioBuffers[static_cast<size_t>(p)].getWritePointer (ch);
        }
        else if (audioOutputCount > 0)
        {
            for (int ch = 0; ch < std::min(2, static_cast<int>(outputAudio.getNumChannels())); ++ch)
                audioOutPtrs[ch] = outputAudio.getWritePointer (ch);
        }
    }

    // ── Call into the Pax ──────────────────────────────────────────────
    int outCount      = 0;
    int valueOutCount = 0;
    PAX_ProcessContext ctx {};
    ctx.audioIn        = audioInPtrs;
    ctx.audioOut       = audioOutPtrs;
    ctx.numChannels    = 2;
    ctx.numSamples     = numSamples;
    ctx.midiIn         = midiInBuf;
    ctx.midiInCount    = inCount;
    ctx.midiOut        = midiOutBuf;
    ctx.midiOutCount   = &outCount;
    ctx.midiMaxCount   = kMaxMidiEvents;
    // Value buffers — now live
    // Reset before each block so an unset PAX_Value::portIndex (or any
    // other field a Pax doesn't explicitly write) always reads as a safe
    // zero, never a stale value left over from a previous block's write
    // to that same array slot. Matches the guarantee documented in
    // PaxAPI.h's PAX_Value comment.
    outputValues.fill (PAX_Value {});
    ctx.valuesIn       = inputValues.data();
    ctx.valueInCount   = inputValueCount;
    ctx.valuesOut      = outputValues.data();
    ctx.valueOutCount  = &valueOutCount;
    ctx.valueMaxCount  = kMaxValueEvents;

    // DMX universe (API v4) — separate wide-payload path from Values above.
    // Zero the output frame and clear the valid flag before each call, same
    // reasoning as outputValues.fill() just above: a Pax that only writes
    // one or two channels shouldn't need to zero the other 510 itself, and
    // an unset flag must never read as "holds real data" left over from a
    // previous block.
    outputDmxFrame.fill (0);
    outputDmxFrameValid = false;
    ctx.dmxFrameIn        = inputDmxFrameValid ? inputDmxFrame.data() : nullptr;
    ctx.dmxFrameInValid   = inputDmxFrameValid;
    ctx.dmxFrameOut       = outputDmxFrame.data();
    ctx.dmxFrameOutValid  = &outputDmxFrameValid;
    if (artNetIn)   // v0.1.3 — Art-Net to Value: the Art-Net frame, through the DMX one
    {
        ctx.dmxFrameIn      = inputArtNetFrameValid ? inputArtNetFrame.data() : nullptr;
        ctx.dmxFrameInValid = inputArtNetFrameValid;
    }

    if (fnSetText != nullptr)   // v0.0.995 — a text change waits for the block to end
    {
        const juce::SpinLock::ScopedLockType tl (textLock);
        fnProcess (instance, &ctx);
    }
    else
        fnProcess (instance, &ctx);
    outputValueCount = valueOutCount;

    if (artNetOut)   // v0.1.3 — Value to Art-Net: the frame it wrote goes out as Art-Net
    {
        outputArtNetFrameValid = outputDmxFrameValid;
        if (outputDmxFrameValid)
        {
            outputArtNetFrame = outputDmxFrame;
            for (int i = 0; i < valueOutCount; ++i)
                if (outputValues[(size_t) i].portIndex == 0) { outputArtNetUniverse = (int) outputValues[(size_t) i].key; break; }
        }
        outputDmxFrameValid = false;
    }

    // Capture any freshly-written generic value into the persistent
    // lastGenericValueValues mirror, before outputValues[] itself gets
    // wiped again at the top of the NEXT call to this function (see
    // outputValues.fill() above). Without this, Phase 5's own live
    // readout-on-hover feature reads 0 almost all the time even for a
    // Pax sending continuously-changing values — found via a user's own
    // real-world OSC test, 2026-09-10. Deliberately bounded to
    // outputValues[0 .. valueOutCount-1] — the genuinely-written prefix
    // this specific block — rather than scanning the whole (fixed-size,
    // 256-slot) array: every untouched slot beyond valueOutCount also
    // defaults to type=GENERIC(0)/portIndex=0 after the fill above,
    // indistinguishable from a genuine write at index 0 — scanning the
    // whole array (an earlier, wrong version of this same fix) would
    // "match" an untouched slot just as readily as a real one, silently
    // overwriting the persisted value with 0 every single block and
    // defeating this fix's own entire purpose.
    for (size_t p = 0; p < valueOutputTypes.size(); ++p)
    {
        if (valueOutputTypes[p] != PAX_VALUETYPE_GENERIC) continue;
        for (int i = 0; i < valueOutCount; ++i)
        {
            if (outputValues[(size_t) i].type == PAX_TYPE_GENERIC
                && outputValues[(size_t) i].portIndex == (uint8_t) p)
            {
                lastGenericValueValues[p] = outputValues[(size_t) i].value;
                break;
            }
        }
    }

    // Value events also count as activity for flash purposes — this was
    // missing until now, which meant a Pax that only ever writes value
    // events (e.g. MqttToValuePax) never registered any activity at all,
    // not even with the wrong colour. recordMidiActivity() is already the
    // de facto generic "this node had discrete-event activity" signal in
    // practice — every non-MIDI protocol node (DMX/ArtNet/OSC/UDP/MQTT)
    // already calls this exact same counter for its own activity, despite
    // none of them being MIDI either, so this is consistent with existing
    // precedent, not a special case.
    if (valueOutCount > 0)
        recordMidiActivity (valueOutCount);

    // ── Convert PAX_MidiEvent array → juce::MidiBuffer ───────────────────
    outputMidi.clear();
    for (int i = 0; i < outCount; ++i)
    {
        const auto& ev = midiOutBuf[i];

        // Guard: skip empty or obviously invalid events
        if (ev.byteCount == 0 || ev.bytes[0] == 0)
            continue;

        const int clampedLen = std::max (1, std::min ((int) ev.byteCount, 3));

        // Use createRaw so JUCE builds the message from the exact bytes
        // without the 3-byte constructor asserting on 1/2-byte messages
        outputMidi.addEvent (
            juce::MidiMessage (ev.bytes, clampedLen, 0.0),
            ev.sampleOffset);
    }
    if (outCount > 0)
    {
        recordMidiActivity (outCount);
        recordPaxMidiOut (outCount);   // v0.1.14 — its MIDI port flashes on MIDI only
    }

}

int DynamicPaxProcessor::getParameterCount() const
{
    return (fnGetParamCount && instance) ? fnGetParamCount (instance) : 0;
}

void DynamicPaxProcessor::getParameterInfo (int index, PAX_ParameterInfo& info) const
{
    if (fnGetParamInfo && instance)
        fnGetParamInfo (instance, index, &info);
}

float DynamicPaxProcessor::getParameter (int index) const
{
    return (fnGetParam && instance) ? fnGetParam (instance, index) : 0.f;
}

int DynamicPaxProcessor::getTextParameterCount() const
{
    return (fnGetTextCount && fnSetText && instance) ? fnGetTextCount (instance) : 0;
}

void DynamicPaxProcessor::setTextParameter (int index, const juce::String& text)
{
    if (! fnSetText || ! instance || index < 0 || index >= getTextParameterCount()) return;
    PAX_TextParameterInfo info {};
    if (fnGetTextInfo) fnGetTextInfo (instance, index, &info);
    juce::String t = text;
    if (info.maxLength > 0)
        while (t.getNumBytesAsUTF8() > (size_t) info.maxLength) t = t.dropLastCharacters (1);
    const juce::SpinLock::ScopedLockType tl (textLock);
    fnSetText (instance, index, t.toRawUTF8());
}

void DynamicPaxProcessor::setParameter (int index, float value)
{
    if (fnSetParam && instance)
        fnSetParam (instance, index, value);

    // Check if audio output count changed (e.g. band count in Spectrumyser)
    if (fnGetAudioOutCount && instance)
    {
        int newCount = fnGetAudioOutCount (instance);
        if (newCount > 0 && newCount != audioOutputCount)
        {
            audioOutputCount = newCount;
            if (onPortCountChanged) onPortCountChanged();
        }
    }
}

bool DynamicPaxProcessor::isParameterReadOnly (int index) const
{
    return (fnIsParamReadOnly && instance) ? (fnIsParamReadOnly (instance, index) != 0) : false;
}

bool DynamicPaxProcessor::isParameterLiveSynced (int index) const
{
    return (fnIsParamLiveSynced && instance) ? (fnIsParamLiveSynced (instance, index) != 0) : false;
}

int DynamicPaxProcessor::getAudioPassthroughInput (int outputIndex) const
{
    return (fnAudioPassthroughInput && instance) ? fnAudioPassthroughInput (instance, outputIndex) : -1;
}

bool DynamicPaxProcessor::getMidiPassthrough() const
{
    return (fnMidiPassthrough && instance) ? (fnMidiPassthrough (instance) != 0) : false;
}

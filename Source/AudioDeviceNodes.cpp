#include "AudioDeviceNodes.h"
#include <set>

#include "ProcessingGraph.h"


// ─────────────────────────────────────────────────────────────────────────────
//  AudioDeviceManager
// ─────────────────────────────────────────────────────────────────────────────

AudioDeviceManager::AudioDeviceManager()
{
    // Deliberately empty now — see this class's own outputManagers/
    // inputManagers member comments in AudioDeviceNodes.h for the full
    // story. Each node's own manager is created lazily, on first use, by
    // getOrCreateOutputManager()/getOrCreateInputManager() below — there
    // is no longer a single, shared manager to eagerly initialise here.
}

bool AudioDeviceManager::applyToGraph (const juce::String& nodeId,
                                        const juce::String& deviceName,
                                        ProcessingGraph& graph)
{
    // v0.0.915 (Side finding 1, 2026-09-27) — fresh opens get the host's
    // target config; transferred devices (previously skipped entirely, so
    // they never followed a host buffer/rate change) are synced to it.
    if (auto* n = graph.findAudioOutNode (nodeId))
    {
        // v0.0.961 — a node handed over by a rebuild (transferred) now set to
        // ANOTHER device: close it and open the new one (it used to only
        // resync its config and kept playing on the old device)
        if (n->wasTransferred() && deviceName != n->getSelectedDeviceName())
            n->closeDevice();
        if (deviceName.isEmpty())
            n->closeDevice();           // always close, even if transferred
        else if (! n->wasTransferred())
            // Fix, v0.0.922 — "DAW" never touches hardware: give it the
            // never-initialised placeholder instead of creating a per-node
            // manager, whose initialiseWithDefaultDevices() OPENED the default
            // devices for nothing (in the host's process under Rosetta: Logic's
            // own output — see getAvailableDevicesVar()).
            n->openDevice (deviceName, deviceName == "DAW" ? dawPlaceholderManager : getOrCreateOutputManager (deviceName),
                           targetSampleRate, targetBlockSize);
        else
            n->syncDeviceConfig (targetSampleRate, targetBlockSize);
        return true;
    }
    if (auto* n = graph.findAudioInNode (nodeId))
    {
        if (n->wasTransferred() && deviceName != n->getSelectedDeviceName())   // see the Out branch
            n->closeDevice();
        if (deviceName.isEmpty())
            n->closeDevice();           // always close, even if transferred
        else if (! n->wasTransferred())
            n->openDevice (deviceName, deviceName == "DAW" ? dawPlaceholderManager : getOrCreateInputManager (deviceName),
                           targetSampleRate, targetBlockSize);   // see the Out branch above
        else
            n->syncDeviceConfig (targetSampleRate, targetBlockSize);
        return true;
    }
    return false;
}

void AudioDeviceManager::pruneDeletedNodeManagers (ProcessingGraph& graph, ProcessingGraph* other)
{
    // v0.0.961 — managers are per DEVICE now (one shared connection per
    // device and direction; the nodes on it are its callbacks, which JUCE
    // calls in turn — outputs summed, inputs handed to each). A device's
    // manager goes when no node in the graph(s) still has it open.
    std::set<juce::String> outUsed, inUsed;
    auto collect = [&] (ProcessingGraph& g)
    {
        for (auto& node : g.getNodes())
        {
            if (auto* o = dynamic_cast<AudioOutDeviceNode*> (node.get())) outUsed.insert (o->getSelectedDeviceName());
            if (auto* i = dynamic_cast<AudioInDeviceNode*>  (node.get())) inUsed.insert  (i->getSelectedDeviceName());
        }
    };
    collect (graph);
    if (other != nullptr) collect (*other);
    for (auto it = outputManagers.begin(); it != outputManagers.end(); )
        it = outUsed.count (it->first) == 0 ? outputManagers.erase (it) : std::next (it);
    for (auto it = inputManagers.begin(); it != inputManagers.end(); )
        it = inUsed.count (it->first) == 0 ? inputManagers.erase (it) : std::next (it);
}

void AudioDeviceManager::applyDeviceSelections (ProcessingGraph& graph)
{
    for (const auto& [nodeId, deviceName] : selections)
        applyToGraph (nodeId, deviceName, graph);
}

void AudioDeviceManager::applyChannelsToGraph (const juce::String& nodeId,
                                                const std::vector<int>& channels,
                                                ProcessingGraph& graph)
{
    if (auto* n = graph.findAudioOutNode (nodeId))
        n->setSelectedChannels (channels);
    else if (auto* nIn = graph.findAudioInNode (nodeId))
        nIn->setSelectedChannels (channels);
}

void AudioDeviceManager::applyAllChannelSelections (ProcessingGraph& graph)
{
    for (const auto& [nodeId, channels] : channelSelections)
        applyChannelsToGraph (nodeId, channels, graph);
}

juce::var AudioDeviceManager::getAvailableDevicesVar (bool isStandalone)
{
    // Enumerate all available audio device types and their devices
    juce::Array<juce::var> outArr, inArr;

    // In DAW mode, add virtual DAW device at the top of both lists
    if (! isStandalone)
    {
        auto makeDaw = [](const char* label) -> juce::var {
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("id",   "DAW");
            obj->setProperty ("name", label);
            return obj;
        };
        outArr.add (makeDaw ("DAW"));
        inArr.add  (makeDaw ("DAW"));
    }

    // Fix, v0.0.922 (2026-10-03) — this used to call
    // tempManager.initialiseWithDefaultDevices (2, 2), which OPENS and starts
    // the default input + output devices just to read a list. In a plug-in
    // hosted in the host's own process (Logic under Rosetta loads Intel
    // plug-ins in-process) that opened Logic's own output device with JUCE's
    // default buffer settings — "Sample Rate 10 986 recognized / check
    // conflict with external device", Logic's engine running 4× too slow
    // (callbacks every ~93 ms instead of ~23 ms). Listing needs no open
    // device: getAvailableDeviceTypes() creates and scans the types itself,
    // and createDevice() below only builds device objects to read channel
    // names, without opening them.
    juce::AudioDeviceManager tempManager;

    // Known DAW virtual device patterns — confusing and potentially dangerous
    auto isDawVirtualDevice = [](const juce::String& name) -> bool {
        return name.containsIgnoreCase ("Bitwig")
            || name.containsIgnoreCase ("Ableton")
            || name.containsIgnoreCase ("Logic Pro")
            || name.containsIgnoreCase ("Pro Tools")
            || name.containsIgnoreCase ("Reaper")
            || name.containsIgnoreCase ("Cubase")
            || name.containsIgnoreCase ("Studio One")
            || name.containsIgnoreCase ("FL Studio")
            || name.containsIgnoreCase ("Ardour");
    };

    for (auto* type : tempManager.getAvailableDeviceTypes())
    {
        type->scanForDevices();
        // Output devices
        for (const auto& name : type->getDeviceNames (false))
        {
            int chCount = 2;
            // Fix, v0.0.963 — createDevice (OUTPUT name, INPUT name): the two
            // were swapped, so every device was listed with 2 channels (the
            // fallback) — invisible until channels started being shared
            if (auto* dev = type->createDevice (name, {}))
            {
                chCount = dev->getOutputChannelNames().size();
                delete dev;
            }
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("id",           name);
            obj->setProperty ("name",         name);
            obj->setProperty ("dawHost",      isDawVirtualDevice (name));
            obj->setProperty ("channelCount", chCount > 0 ? chCount : 2);
            outArr.add (obj);
        }
        // Input devices
        for (const auto& name : type->getDeviceNames (true))
        {
            int chCount = 2;
            if (auto* dev = type->createDevice ({}, name))   // v0.0.963 — see the output list above
            {
                chCount = dev->getInputChannelNames().size();
                delete dev;
            }
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("id",           name);
            obj->setProperty ("name",         name);
            obj->setProperty ("dawHost",      isDawVirtualDevice (name));
            obj->setProperty ("channelCount", chCount > 0 ? chCount : 2);
            inArr.add (obj);
        }
    }

    auto* root = new juce::DynamicObject();
    root->setProperty ("audioOutDevices", outArr);
    root->setProperty ("audioInDevices",  inArr);
    return root;
}

// ─────────────────────────────────────────────────────────────────────────────
//  v0.0.915 (Side finding 1, 2026-09-27) — shared device-config helpers
// ─────────────────────────────────────────────────────────────────────────────

/** Falls back to the old NodeProcessor-style defaults only if no valid
 *  target was passed (should not happen once the processor is set up). */
static double validRate  (double sr) { return sr > 0.0 ? sr : 44100.0; }
static int    validBlock (int bs)    { return bs > 0   ? bs : 512; }

/** Reconfigures an already-open device to sampleRate/blockSize, keeping its
 *  channel setup. Skips the restart when the device already runs at that
 *  config — e.g. the same physical device as the standalone host's own,
 *  which already follows the host (seen on the MacBook, 2026-09-23).
 *  Returns true only if the device was actually restarted. */
static bool reconfigureDevice (juce::AudioDeviceManager& manager,
                               double sampleRate, int blockSize,
                               const juce::String& who)
{
    auto* dev = manager.getCurrentAudioDevice();
    if (dev == nullptr)
        return false;
    if (std::abs (dev->getCurrentSampleRate() - sampleRate) < 0.01
        && dev->getCurrentBufferSizeSamples() == blockSize)
        return false;

    juce::AudioDeviceManager::AudioDeviceSetup setup;
    manager.getAudioDeviceSetup (setup);
    setup.sampleRate = sampleRate;
    setup.bufferSize = blockSize;
    auto err = manager.setAudioDeviceSetup (setup, true);
    if (err.isNotEmpty())
    {
        juce::Logger::writeToLog (who + ": reconfigure failed: " + err);
        return false;
    }
    if (auto* d = manager.getCurrentAudioDevice())
        juce::Logger::writeToLog (who + ": reconfigured " + d->getName() + " to "
                                  + juce::String ((int) d->getCurrentSampleRate()) + " Hz / "
                                  + juce::String (d->getCurrentBufferSizeSamples())
                                  + " (requested " + juce::String ((int) sampleRate) + " / "
                                  + juce::String (blockSize) + ")");
    return true;
}

static juce::String describeDeviceConfig (juce::AudioDeviceManager& manager)
{
    if (auto* d = manager.getCurrentAudioDevice())
        return " at " + juce::String ((int) d->getCurrentSampleRate()) + " Hz / "
               + juce::String (d->getCurrentBufferSizeSamples());
    return {};
}

// ─────────────────────────────────────────────────────────────────────────────
//  AudioOutDeviceNode
// ─────────────────────────────────────────────────────────────────────────────

void AudioOutDeviceNode::openDevice (const juce::String& deviceName,
                                      juce::AudioDeviceManager& manager,
                                      double targetSampleRate, int targetBlockSize)
{

    closeDevice();
    selectedDeviceName = deviceName;
    isDawDevice = (deviceName == "DAW");
    if (deviceName.isEmpty() || isDawDevice) { return; }  // DAW handled by ProcessingGraph

    devManager           = &manager;
    registeredDeviceName = deviceName;

    // v0.0.961 — the device is shared: already open (another node on it)
    // → just join it as one more callback; reopening would restart it
    if (auto* dev = manager.getCurrentAudioDevice(); dev != nullptr && dev->isOpen() && dev->getName() == deviceName)
    {
        deviceChannelCount = dev->getOutputChannelNames().size();
        requestedSampleRate = validRate  (targetSampleRate);
        requestedBlockSize  = validBlock (targetBlockSize);
        if (! holdsSleepGuard) { SleepGuard::acquire(); holdsSleepGuard = true; }
        manager.addAudioCallback (this);
        juce::Logger::writeToLog ("AudioOutDeviceNode: joined " + deviceName + " (shared, " + juce::String (deviceChannelCount) + " ch)");
        return;
    }

    // Find the device type that has this device name
    for (auto* type : manager.getAvailableDeviceTypes())
    {
        auto names = type->getDeviceNames (false); // output devices
        if (names.contains (deviceName))
        {
            juce::AudioDeviceManager::AudioDeviceSetup setup;
            setup.outputDeviceName  = deviceName;
            setup.inputDeviceName   = {};
            // v0.0.915 (Side finding 1) — host target, not this node's
            // not-yet-prepared defaults. See openDevice()'s declaration.
            setup.sampleRate        = validRate  (targetSampleRate);
            setup.bufferSize        = validBlock (targetBlockSize);
            setup.useDefaultInputChannels  = false;
            setup.useDefaultOutputChannels = false;
            // Activate all possible channels upfront — real count read back after open
            setup.outputChannels.setRange (0, kMaxFifoChans, true);

            auto err = manager.setAudioDeviceSetup (setup, true);
            if (err.isNotEmpty())
                juce::Logger::writeToLog ("AudioOutDeviceNode: " + err);
            else
            {
                if (auto* dev = manager.getCurrentAudioDevice())
                    deviceChannelCount = dev->getOutputChannelNames().size();
                requestedSampleRate = setup.sampleRate;   // v0.0.915
                requestedBlockSize  = setup.bufferSize;
                if (! holdsSleepGuard) { SleepGuard::acquire(); holdsSleepGuard = true; }   // v0.0.915
                manager.addAudioCallback (this);
                juce::Logger::writeToLog ("AudioOutDeviceNode: opened " + deviceName
                                          + " (" + juce::String (deviceChannelCount) + " ch)"
                                          + describeDeviceConfig (manager));
            }
            return;
        }
    }
    juce::Logger::writeToLog ("AudioOutDeviceNode: device not found: " + deviceName);
}

void AudioOutDeviceNode::closeDevice()
{
    if (devManager != nullptr)
    {
        // v0.1.0 — speaker safety: let the output's fade-out (AudioFifo::
        // readTail, 40 ms) finish before this callback goes — only when it
        // was still sounding, at most 400 ms (message thread).
        if (! callbackHandedOver.load (std::memory_order_acquire))
            for (int waited = 0; waited < 400 && ! audioFifo->quiet.load (std::memory_order_relaxed); waited += 5)
                juce::Thread::sleep (5);
        devManager->removeAudioCallback (this);
        devManager = nullptr;
    }
    if (holdsSleepGuard) { SleepGuard::release(); holdsSleepGuard = false; }   // v0.0.915
    requestedSampleRate = 0.0;   // v0.0.915 — next open starts clean
    requestedBlockSize  = 0;
    registeredDeviceName.clear();
    transferred = false;  // allow openDevice() to work after close
}

void AudioOutDeviceNode::syncDeviceConfig (double targetSampleRate, int targetBlockSize)
{
    // v0.0.915 (Side finding 1, 2026-09-27) — a transferred device was never
    // reconfigured, so after a host buffer/rate change it kept its old
    // config (studio: SYSTEM-8 stayed at 44100/512 with the graph at 32).
    // Only acts when the target differs from what was last REQUESTED, so an
    // ordinary graph edit (same config) never touches the device, and a
    // device that can't honour a block size exactly isn't restarted on
    // every rebuild.
    if (devManager == nullptr || isDawDevice) return;
    const double sr = validRate  (targetSampleRate);
    const int    bs = validBlock (targetBlockSize);
    if (std::abs (sr - requestedSampleRate) < 0.01 && bs == requestedBlockSize) return;
    requestedSampleRate = sr;
    requestedBlockSize  = bs;
    reconfigureDevice (*devManager, sr, bs, "AudioOutDeviceNode");
}

void AudioOutDeviceNode::prepare (double sampleRate, int maxBlockSize)
{
    NodeProcessor::prepare (sampleRate, maxBlockSize);
    audioFifo->prepareFor (deviceChannelCount, (int) sampleRate, maxBlockSize);   // Shared-fifo fix, 2026-09-24
}

void AudioOutDeviceNode::process (int numSamples)
{
    for (int ch = 0; ch < outputAudio.getNumChannels(); ++ch)
        outputAudio.copyFrom (ch, 0, inputAudio, ch, 0, numSamples);

    std::vector<int> chans;
    { juce::SpinLock::ScopedLockType sl (channelLock); chans = selectedChannels; }
    audioFifo->write (inputAudio, numSamples, chans, freshInstance, dcBlock.load (std::memory_order_relaxed), currentSampleRate);
    freshInstance = false;
}

void AudioOutDeviceNode::audioDeviceIOCallbackWithContext (
    const float* const*, int,
    float* const* outputChannelData, int numOutputChannels,
    int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    // Shared-fifo fix, 2026-09-24 — handed over: output silence, never
    // touch the shared fifo (JUCE sums overlapping callbacks' outputs).
    if (callbackHandedOver.load (std::memory_order_acquire))
    {
        for (int ch = 0; ch < numOutputChannels; ++ch)
            if (outputChannelData[ch] != nullptr)
                juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);
        return;
    }

    std::vector<int> chans;
    { juce::SpinLock::ScopedLockType sl (channelLock); chans = selectedChannels; }
    audioFifo->read (outputChannelData, numOutputChannels, numSamples, chans);
}

// ─────────────────────────────────────────────────────────────────────────────
//  AudioInDeviceNode
// ─────────────────────────────────────────────────────────────────────────────

void AudioInDeviceNode::openDevice (const juce::String& deviceName,
                                     juce::AudioDeviceManager& manager,
                                     double targetSampleRate, int targetBlockSize)
{
    closeDevice();
    selectedDeviceName = deviceName;
    isDawDevice = (deviceName == "DAW");
    if (deviceName.isEmpty() || isDawDevice) { return; }  // DAW handled by ProcessingGraph

    devManager           = &manager;
    registeredDeviceName = deviceName;

    // v0.0.961 — shared device already open: join it (see AudioOutDeviceNode)
    if (auto* dev = manager.getCurrentAudioDevice(); dev != nullptr && dev->isOpen() && dev->getName() == deviceName)
    {
        deviceChannelCount = dev->getInputChannelNames().size();
        requestedSampleRate = validRate  (targetSampleRate);
        requestedBlockSize  = validBlock (targetBlockSize);
        fadeListed.store (StartupFadeRegistry::getMuteMs (deviceName) >= 0, std::memory_order_relaxed);
        // v0.1.14 — joining a device opened moments ago is a fresh start too
        // (user's log, 2026-12-15: two Audio In nodes on the FCA1616; on file
        // open the second one joined the stream the first had just opened,
        // never armed its fade, and let the FCA's pop at 0.83 s through —
        // "CLICK in Patchy's output <-- heard"). Armed when the device was
        // opened less than its mute time + 1 s ago; a node joining a stream
        // that's long been running starts unmuted, as before.
        {
            const auto it = freshOpenMs().find (deviceName);
            const int  muteMs = StartupFadeRegistry::getMuteMs (deviceName);
            if (it != freshOpenMs().end() && muteMs >= 0
                && juce::Time::getMillisecondCounter() - it->second < (juce::uint32) (muteMs + 1000))
                armStartupFade (deviceName);
        }
        if (! holdsSleepGuard) { SleepGuard::acquire(); holdsSleepGuard = true; }
        manager.addAudioCallback (this);
        juce::Logger::writeToLog ("AudioInDeviceNode: joined " + deviceName + " (shared, " + juce::String (deviceChannelCount) + " ch)");
        return;
    }

    for (auto* type : manager.getAvailableDeviceTypes())
    {
        auto names = type->getDeviceNames (true); // input devices
        if (names.contains (deviceName))
        {
            juce::AudioDeviceManager::AudioDeviceSetup setup;
            setup.inputDeviceName   = deviceName;
            setup.outputDeviceName  = {};
            // v0.0.915 (Side finding 1) — host target, not this node's
            // not-yet-prepared defaults. See openDevice()'s declaration.
            setup.sampleRate        = validRate  (targetSampleRate);
            setup.bufferSize        = validBlock (targetBlockSize);
            setup.useDefaultInputChannels  = false;
            setup.useDefaultOutputChannels = false;
            // Activate all possible channels upfront — real count read back after open
            setup.inputChannels.setRange (0, kMaxFifoChans, true);

            auto err = manager.setAudioDeviceSetup (setup, true);
            if (err.isNotEmpty())
                juce::Logger::writeToLog ("AudioInDeviceNode: " + err);
            else
            {
                if (auto* dev = manager.getCurrentAudioDevice())
                    deviceChannelCount = dev->getInputChannelNames().size();
                // Fix, 2026-09-24 — see fadeInArmed's own comment; armed BEFORE
                // the callback starts writing. Targeted: only for devices listed
                // in StartupFadeRegistry, with that device's own mute duration.
                armStartupFade (deviceName);
                freshOpenMs()[deviceName] = juce::Time::getMillisecondCounter();   // v0.1.14 — for nodes joining it
                requestedSampleRate = setup.sampleRate;   // v0.0.915
                requestedBlockSize  = setup.bufferSize;
                if (! holdsSleepGuard) { SleepGuard::acquire(); holdsSleepGuard = true; }   // v0.0.915
                manager.addAudioCallback (this);
                juce::Logger::writeToLog ("AudioInDeviceNode: opened " + deviceName
                                          + " (" + juce::String (deviceChannelCount) + " ch)"
                                          + describeDeviceConfig (manager));
            }
            return;
        }
    }
    juce::Logger::writeToLog ("AudioInDeviceNode: device not found: " + deviceName);
}

void AudioInDeviceNode::closeDevice()
{
    if (devManager != nullptr)
    {
        devManager->removeAudioCallback (this);
        devManager = nullptr;
    }
    if (holdsSleepGuard) { SleepGuard::release(); holdsSleepGuard = false; }   // v0.0.915
    requestedSampleRate = 0.0;   // v0.0.915 — next open starts clean
    requestedBlockSize  = 0;
    registeredDeviceName.clear();
    transferred = false;  // allow openDevice() to work after close
}

void AudioInDeviceNode::armStartupFade (const juce::String& deviceName)
{
    // Moved here unchanged from openDevice() (v0.0.915) so a reconfigure
    // restart can arm it too — see syncDeviceConfig().
    const int muteMs = StartupFadeRegistry::getMuteMs (deviceName);
    fadeListed.store (muteMs >= 0, std::memory_order_relaxed);   // v0.0.923 — dropout fade
    if (muteMs >= 0)
    {
        fadeInMuteMs.store (muteMs, std::memory_order_relaxed);
        fadeInArmed.store (true, std::memory_order_relaxed);
        audioDiagLog ("AudioIn[" + deviceName + " #" + id.getLastCharacters (4) + "] startup fade armed (" + juce::String (muteMs) + " ms), starts at the first audio");   // v0.1.14
    }
    else
    {
        // Not listed: clear any arm left over from a previous,
        // listed device on this node that never got to start.
        fadeInArmed.store (false, std::memory_order_relaxed);
    }
}

void AudioInDeviceNode::refreshStartupFadeListing()
{
    drainDiag();   // v0.1.14 — message thread, 30 Hz
    const int muteMs = registeredDeviceName.isEmpty() ? -1 : StartupFadeRegistry::getMuteMs (registeredDeviceName);
    fadeListed.store (muteMs >= 0, std::memory_order_relaxed);
    if (muteMs >= 0)
        fadeInMuteMs.store (muteMs, std::memory_order_relaxed);
}

void AudioInDeviceNode::syncDeviceConfig (double targetSampleRate, int targetBlockSize)
{
    // v0.0.915 (Side finding 1, 2026-09-27) — same as AudioOutDeviceNode's
    // own syncDeviceConfig(); see its comment. Plus: reconfiguring restarts
    // the device's stream, and a listed device (FCA1616) pops on every
    // stream start, so the startup fade is re-armed when a restart actually
    // happened. Armed after the restart; the pop lands ~1 s after the first
    // audio, and the fade only starts counting at the first real read.
    if (devManager == nullptr || isDawDevice) return;
    const double sr = validRate  (targetSampleRate);
    const int    bs = validBlock (targetBlockSize);
    if (std::abs (sr - requestedSampleRate) < 0.01 && bs == requestedBlockSize) return;
    requestedSampleRate = sr;
    requestedBlockSize  = bs;
    if (reconfigureDevice (*devManager, sr, bs, "AudioInDeviceNode"))
        armStartupFade (registeredDeviceName);
}

void AudioInDeviceNode::prepare (double sampleRate, int maxBlockSize)
{
    NodeProcessor::prepare (sampleRate, maxBlockSize);
    audioFifo->prepareFor (deviceChannelCount, (int) sampleRate, maxBlockSize);   // Shared-fifo fix, 2026-09-24
    disabledDrain.setSize (juce::jmax (1, outputAudio.getNumChannels()), juce::jmax (1, maxBlockSize), false, true, true);
    // v0.1.14 — declick state, one value per output channel
    const auto nCh = (size_t) juce::jmax (1, outputAudio.getNumChannels());
    lastOut.assign (nCh, 0.0f);
    heldOut.assign (nCh, 0.0f);
    lastRaw.assign (nCh, 0.0f);
    tailPos = 0;
    xfPos   = -1;
}

// v0.1.14 — diagnostic event kinds (see DiagEvent in the header)
namespace AudioInDiag
{
    enum Kind { StarveStart = 1, StarveEnd, Trim, FadeOpen, FadeDropout, FadeEnd, RawClick, OutClick };
    constexpr float kClickJump = 0.5f;     // sample-to-sample jump counted as a click
}

void AudioInDeviceNode::pushDiag (int kind, float a, int b, int nCh) noexcept
{
    int s1, n1, s2, n2;
    diagFifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 + n2 == 0) return;                                   // full: drop (the log is best-effort)
    auto& e = diagEvents[(size_t) (n1 > 0 ? s1 : s2)];
    e.kind = kind; e.pos = streamPos; e.a = a; e.b = b;
    e.nCh = juce::jmin (nCh, kDiagCh);
    for (int k = 0; k < e.nCh; ++k) e.jump[(size_t) k] = blockJump[(size_t) k];
    diagFifo.finishedWrite (1);
}

void AudioInDeviceNode::drainDiag()
{
    using namespace AudioInDiag;
    int s1, n1, s2, n2;
    diagFifo.prepareToRead (diagFifo.getNumReady(), s1, n1, s2, n2);
    const double sr = currentSampleRate > 0.0 ? currentSampleRate : 44100.0;
    // v0.1.18 — every channel that jumped in that block: "ch 1 0.807, ch 4 0.512 …"
    auto chans = [] (const DiagEvent& e)
    {
        juce::String s; int shown = 0;
        for (int k = 0; k < e.nCh; ++k)
            if (e.jump[(size_t) k] > 0.1f)
            { s << (shown++ ? ", " : "") << "ch " << (k + 1) << " " << juce::String (e.jump[(size_t) k], 3); }
        return s + "  (" + juce::String (shown) + " of " + juce::String (e.nCh) + " channels)";
    };
    auto line = [&] (const DiagEvent& e)
    {
        const juce::String t = juce::String ((double) e.pos / sr, 3) + " s";
        // v0.1.14 — node tag (last 4 of its id): two nodes on one device are told apart
        const juce::String who = "AudioIn[" + (registeredDeviceName.isEmpty() ? juce::String ("?") : registeredDeviceName)
                               + " #" + id.getLastCharacters (4) + "] " + t + " ";
        switch (e.kind)
        {
            case StarveStart: audioDiagLog (who + "STARVED - stream stopped (tail 5 ms to 0)"); break;
            case StarveEnd:   audioDiagLog (who + "stream back after " + juce::String (e.b) + " ms"); break;
            case Trim:        audioDiagLog (who + "TRIM - clock drift, samples dropped (crossfaded)"); break;
            case FadeOpen:    audioDiagLog (who + "fade start (device opened / restarted), mute " + juce::String (e.b) + " ms"); break;
            case FadeDropout: audioDiagLog (who + "fade start (dropout of " + juce::String (e.b) + " ms), mute " + juce::String (fadeInMuteMs.load()) + " ms"); break;
            case FadeEnd:     audioDiagLog (who + "fade end"); break;
            case RawClick:    audioDiagLog (who + "CLICK in the device's input: " + chans (e)
                                       + (e.b >= 1000 ? " (inside the fade: not heard)" : "")); break;
            case OutClick:    audioDiagLog (who + "CLICK in Patchy's output: " + chans (e) + "  <-- heard"); break;
            default: break;
        }
    };
    for (int i = 0; i < n1; ++i) line (diagEvents[(size_t) (s1 + i)]);
    for (int i = 0; i < n2; ++i) line (diagEvents[(size_t) (s2 + i)]);
    diagFifo.finishedRead (n1 + n2);
    // v0.1.20 — once a minute: the drift the resampler is absorbing
    // (only for a device that delivers audio — not a listed device that isn't connected)
    if (audioFifo != nullptr && audioFifo->lastWriteFrames.load (std::memory_order_relaxed) > 0)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (now - lastDriftLog > 60000u)
        {
            lastDriftLog = now;
            audioDiagLog ("AudioIn[" + (registeredDeviceName.isEmpty() ? juce::String ("?") : registeredDeviceName)
                          + " #" + id.getLastCharacters (4) + "] drift "
                          + juce::String (audioFifo->driftPpm.load (std::memory_order_relaxed), 1) + " ppm (absorbed by resampling)");
        }
    }
    // v0.1.19 — the device-side scan (every input)
    jumpScan.drain ("AudioIn[" + (registeredDeviceName.isEmpty() ? juce::String ("?") : registeredDeviceName)
                    + " #" + id.getLastCharacters (4) + "] DEVICE ", sr, "the device (all inputs)");
}

void AudioInDeviceNode::process (int numSamples)
{
    // See passesThroughWhenDisabled()'s own comment in AudioDeviceNodes.h
    // for the full story. Always drains audioFifo (never backlogs), but
    // only actually populates outputAudio when enabled — while disabled,
    // drained audio is simply discarded, keeping this node correctly
    // "cut" (silent) rather than accidentally pass-through. Reuses the
    // already-allocated outputAudio member as the drain destination even
    // while disabled (rather than a new scratch buffer) — this project's
    // own established rule against heap allocation on the audio thread.
    // v0.1.8 — while disabled, drain into disabledDrain so outputAudio never
    // holds real audio, even briefly (the UI's level poll could catch it).
    const bool canDrain = disabled && disabledDrain.getNumChannels() >= outputAudio.getNumChannels()
                                   && disabledDrain.getNumSamples()  >= numSamples;
    const int  trimsBefore = audioFifo->trimCount.load (std::memory_order_relaxed);   // v0.1.14
    // v0.1.19 — this block's channels (no allocation); a change crossfades 10 ms
    {
        std::array<int, kSelMax> now { -1, -1 };
        int nNow = 0;
        {
            juce::SpinLock::ScopedLockType sl (channelLock);
            nNow = juce::jmin (kSelMax, (int) selectedChannels.size());
            for (int k = 0; k < nNow; ++k) now[(size_t) k] = selectedChannels[(size_t) k];
        }
        selXfLen = juce::jmax (1, (int) (currentSampleRate * 0.010));
        if (! selInit) { curSel = prevSel = now; nCurSel = nPrevSel = nNow; selXfPos = selXfLen; selInit = true; }
        else if (nNow != nCurSel || now != curSel)
        {
            prevSel = curSel; nPrevSel = nCurSel;
            curSel  = now;    nCurSel  = nNow;
            selXfPos = 0;
        }
    }
    const bool gotAudio = audioFifo->read (canDrain ? disabledDrain : outputAudio, numSamples,
                                           curSel.data(), nCurSel, prevSel.data(), nPrevSel, selXfPos, selXfLen);
    const bool trimmed  = audioFifo->trimCount.load (std::memory_order_relaxed) != trimsBefore;
    if (disabled)
        outputAudio.clear();

    using namespace AudioInDiag;
    const int nCh = juce::jmin (outputAudio.getNumChannels(), (int) lastOut.size());
    const int declickLen = juce::jmax (1, (int) (currentSampleRate * kDeclickSeconds));
    const juce::int64 clickGap = (juce::int64) (currentSampleRate * 0.05);   // ≤ 1 click line per 50 ms

    // v0.1.14 — diagnostics: a click already in what the device delivered
    // (before any fade / declick)
    if (gotAudio && ! disabled)
    {
        float worstAll = 0.0f;
        for (int ch = 0; ch < nCh; ++ch)
        {
            const float* d = outputAudio.getReadPointer (ch);
            // after a gap the boundary jump is expected (and declicked): not counted
            float prev = starvedSamples > 0 && numSamples > 0 ? d[0] : lastRaw[(size_t) ch], worst = 0.0f;
            for (int i = 0; i < numSamples; ++i) { worst = juce::jmax (worst, std::abs (d[i] - prev)); prev = d[i]; }
            lastRaw[(size_t) ch] = prev;
            if (ch < kDiagCh) blockJump[(size_t) ch] = worst;
            worstAll = juce::jmax (worstAll, worst);
        }
        if (worstAll > kClickJump && streamPos - lastRawClickPos > clickGap)
        { pushDiag (RawClick, worstAll, fadeInPos >= 0 ? 1000 : 0, nCh); lastRawClickPos = streamPos; }
    }

    // Fix, 2026-09-24 — open-time click: mute-then-ramp after a fresh open.
    // See fadeInArmed's own comment in AudioDeviceNodes.h.
    if (gotAudio && fadeInArmed.exchange (false, std::memory_order_relaxed))
    {
        fadeInPos = 0;
        pushDiag (FadeOpen, 0.0f, fadeInMuteMs.load (std::memory_order_relaxed));
    }

    // v0.0.923 — dropout fade: audio back after a gap of at least
    // kDropoutSeconds → the same mute-then-ramp, for listed devices. See
    // fadeListed's own comment in AudioDeviceNodes.h.
    if (! gotAudio)
    {
        if (starvedSamples == 0 && streamPos > 0) pushDiag (StarveStart);
        starvedSamples += numSamples;
        // v0.1.14 — declick (1): no drop straight to zero; carry on from the
        // last output value down to zero over declickLen
        if (! disabled)
            for (int ch = 0; ch < nCh; ++ch)
            {
                float* d = outputAudio.getWritePointer (ch);
                const float from = lastOut[(size_t) ch];
                for (int i = 0; i < numSamples; ++i)
                {
                    const int pos = tailPos + i;
                    d[i] = pos < declickLen ? from * (1.0f - (float) pos / (float) declickLen) : 0.0f;
                }
            }
        tailPos += numSamples;
        if (tailPos >= declickLen) for (auto& v : lastOut) v = 0.0f;   // fully down
        xfPos = -1;
    }
    else
    {
        const int gapMs = (int) (1000.0 * (double) starvedSamples / currentSampleRate);
        if (starvedSamples > 0 && streamPos > 0) pushDiag (StarveEnd, 0.0f, gapMs);
        // v0.0.962 — also while a fade is still running: a second dropout
        // inside the first one's window (user log 2026-11-02, 18:35:58)
        // used to be ignored, and the pop ~1 s after it came through
        if (fadeListed.load (std::memory_order_relaxed)
            && starvedSamples >= (juce::int64) (currentSampleRate * kDropoutSeconds))
        {
            fadeInPos = 0;
            pushDiag (FadeDropout, 0.0f, gapMs);   // v0.1.14 — was a diagLog on the audio thread
        }
        // v0.1.14 — declick (2): after a gap or a trim, crossfade from the
        // held output value into the new audio
        if ((starvedSamples > 0 || trimmed) && ! disabled)
        {
            for (int ch = 0; ch < nCh; ++ch) heldOut[(size_t) ch] = lastOut[(size_t) ch];
            xfPos = 0;
        }
        if (trimmed) pushDiag (Trim);
        starvedSamples = 0;
        tailPos = 0;
    }

    if (xfPos >= 0)
    {
        for (int ch = 0; ch < nCh; ++ch)
        {
            float* d = outputAudio.getWritePointer (ch);
            const float from = heldOut[(size_t) ch];
            for (int i = 0; i < numSamples && xfPos + i < declickLen; ++i)
            {
                const float t = (float) (xfPos + i) / (float) declickLen;
                d[i] = from * (1.0f - t) + d[i] * t;
            }
        }
        xfPos += numSamples;
        if (xfPos >= declickLen) xfPos = -1;
    }

    if (fadeInPos >= 0)
    {
        const int muteLen = (int) (currentSampleRate * 0.001 * fadeInMuteMs.load (std::memory_order_relaxed));
        const int rampLen = juce::jmax (1, (int) (currentSampleRate * kFadeInRampSeconds));
        for (int ch = 0; ch < outputAudio.getNumChannels(); ++ch)
        {
            float* d = outputAudio.getWritePointer (ch);
            for (int i = 0; i < numSamples; ++i)
            {
                const int pos = fadeInPos + i;
                if (pos < muteLen)                d[i] = 0.0f;
                else if (pos < muteLen + rampLen) d[i] *= (float) (pos - muteLen) / (float) rampLen;
            }
        }
        fadeInPos += numSamples;
        if (fadeInPos >= muteLen + rampLen)
        {
            fadeInPos = -1;
            pushDiag (FadeEnd);
        }
    }

    // v0.1.19 — on/off fade (set by the graph), before the detector below
    if (! disabled) applyOnOffRamp (outputAudio, numSamples);

    // v0.1.14 — what leaves this node: diagnostics (a click that will be
    // heard) and the last value per channel, for the declick
    if (! disabled)
    {
        float worstAll = 0.0f;
        for (int ch = 0; ch < nCh; ++ch)
        {
            const float* d = outputAudio.getReadPointer (ch);
            float prev = lastOut[(size_t) ch], worst = 0.0f;
            for (int i = 0; i < numSamples; ++i) { worst = juce::jmax (worst, std::abs (d[i] - prev)); prev = d[i]; }
            if (numSamples > 0) lastOut[(size_t) ch] = prev;
            if (ch < kDiagCh) blockJump[(size_t) ch] = worst;
            worstAll = juce::jmax (worstAll, worst);
        }
        if (worstAll > kClickJump && streamPos - lastOutClickPos > clickGap)
        { pushDiag (OutClick, worstAll, 0, nCh); lastOutClickPos = streamPos; }
    }
    streamPos += numSamples;
}

void AudioInDeviceNode::audioDeviceIOCallbackWithContext (
    const float* const* inputChannelData, int numInputChannels,
    float* const*, int, int numSamples,
    const juce::AudioIODeviceCallbackContext&)
{
    // Shared-fifo fix, 2026-09-24 — handed over: the new node's callback
    // is the only writer now (see transferCallbackTo()).
    if (callbackHandedOver.load (std::memory_order_acquire))
        return;

    audioFifo->write (inputChannelData, numInputChannels, numSamples);   // v0.1.19 — every input; the node picks at read time
    // v0.1.19 — all the device's inputs, all session. (A small-jump mode for the
    // first 10 s was tried and dropped: music has jumps > 0.02 all the time —
    // ~230 lines in the user's first test.)
    jumpScan.scan (inputChannelData, numInputChannels, numSamples, currentSampleRate, 0.5f, 0.5f, 0.0);
}

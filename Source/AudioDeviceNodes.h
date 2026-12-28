#pragma once
#include <map>
#include <juce_audio_devices/juce_audio_devices.h>
#include "NodeProcessor.h"
#include "GraphModel.h"
#include "StartupFadeRegistry.h"
#include "SleepGuard.h"
#include "DiagLog.h"   // v0.0.962 — counters kept (cheap), no longer logged; were the 2026-09-25 click diagnostic
#include <atomic>
#include <array>
#include <cmath>
#include <vector>
#include <mutex>
#include <unordered_map>
#include <memory>
#include <array>

class ProcessingGraph;

// ─────────────────────────────────────────────────────────────────────────────
/**
 * AudioOutDeviceNode  (nodeType 6)
 *
 * 1 stereo Audio input port — receives audio from upstream graph nodes.
 * Sends that audio to the selected physical audio output device.
 */
// v0.1.20 — clock-drift correction by resampling (user, 2026-12-24: a
// "subtle plonk" at each TRIM — two devices on their own clocks drift apart,
// and a trim dropped a block of samples: on the Audio Out side with no
// crossfade at all, on the Audio In side crossfaded but still audible on a
// held synth note). Now each fifo's reader plays its audio very slightly
// faster or slower — at most ±0.1 % (1.7 cents), in steady state ~0.01 % —
// steered by the fifo's fill: the drift is absorbed continuously, nothing
// is dropped. 4-point (Catmull-Rom) interpolation; at ratio 1 and position 0
// it passes samples through untouched. The old trim stays only as a safety
// net for a huge surplus (after a stall). Reader thread only; no allocation
// after construction.
struct DriftReader
{
    static constexpr int    kMaxCh   = 256;
    static constexpr int    kMaxNeed = 8192 + 16;
    static constexpr double kMaxDev  = 0.001;    // ±0.1 %
    static constexpr double kGain    = 1.0e-5;   // ratio per frame of surplus (~2 s to settle; v0.1.20 fix: 4e-6 let a slow writer starve)
    static constexpr double kAvg     = 0.005;    // fill smoothing per block (~0.5 s)

    double pos = 0.0, ratio = 1.0, fillAvg = -1.0;
    std::vector<std::array<float, 3>> hist;      // per fifo slot: frames -3, -2, -1
    std::vector<float>                scratch;

    DriftReader() { hist.resize ((size_t) kMaxCh); scratch.resize ((size_t) kMaxNeed + 3); }

    void reset() { pos = 0.0; ratio = 1.0; fillAvg = -1.0; for (auto& h : hist) h.fill (0.0f); }

    /** Once per block, before needFor(): steer the ratio from the fill. */
    void steer (int ready, double target)
    {
        if (fillAvg < 0.0) fillAvg = (double) ready;
        fillAvg += ((double) ready - fillAvg) * kAvg;
        ratio = 1.0 + juce::jlimit (-kMaxDev, kMaxDev, (fillAvg - target) * kGain);
    }
    /** Frames the fifo must hold to make n output samples. v0.1.20 fix
     *  (user, 2026-12-25: bursts of Audio Out STARVED = faint crackles): the
     *  output runs 2 samples behind (42 µs at 48 k), so the 4-point
     *  interpolation needs no frame beyond the block — at ratio ≤ 1 exactly
     *  n frames, as before resampling. It needed n + 3, so an output fifo
     *  holding exactly one block (normal when writer and reader are in step)
     *  starved. */
    int needFor (int n) const   { return juce::jmin (kMaxNeed, (int) std::floor (pos + (double) (n - 1) * ratio) + 1); }
    /** Frames consumed by n output samples. */
    int consumedBy (int n) const { return (int) std::floor (pos + (double) n * ratio); }

    /** One fifo slot: n output samples into out (nullptr = only keep its
     *  history), from the `need` frames given by prepareToRead(). */
    void channel (const float* rd, int s1, int n1, int s2, int n2, int need,
                  int n, int consumed, size_t slot, float* out)
    {
        juce::ignoreUnused (n2);
        float* A = scratch.data();          // A[j] = frame j - 3
        auto&  h = hist[slot];
        A[0] = h[0]; A[1] = h[1]; A[2] = h[2];
        for (int i = 0; i < need; ++i)
            A[3 + i] = rd[i < n1 ? s1 + i : s2 + (i - n1)];
        if (out != nullptr)
        {
            for (int k = 0; k < n; ++k)
            {
                const double p = pos + (double) k * ratio;
                const int    i = (int) p;
                const float  t = (float) (p - (double) i);
                // frames i-3 … i (2 behind): between i-2 and i-1
                const float x0 = A[i], x1 = A[i + 1], x2 = A[i + 2], x3 = A[i + 3];
                out[k] = x1 + 0.5f * t * (x2 - x0 + t * (2.0f * x0 - 5.0f * x1 + 4.0f * x2 - x3
                                                       + t * (3.0f * (x1 - x2) + x3 - x0)));
            }
        }
        h = { A[consumed], A[consumed + 1], A[consumed + 2] };
    }
    void advance (int n, int consumed) { pos = pos + (double) n * ratio - (double) consumed; }
};

// v0.1.21 — the drift lines, quieter (user, 2026-12-27: "loads of drift @
// 0.0 ppm, maybe these could be hidden"). Message thread. Fed the current
// ratio at every diagnostics drain; once a minute a line only if the drift is
// at least 1 ppm, and every 10 minutes one summary: average and peak.
struct DriftLog
{
    juce::uint32 lastMinute  = juce::Time::getMillisecondCounter();
    juce::uint32 lastSummary = juce::Time::getMillisecondCounter();
    double       sum = 0.0;
    int          count = 0;
    float        peak = 0.0f;

    void tick (float ppm, const juce::String& who)
    {
        sum += ppm; ++count;
        peak = juce::jmax (peak, std::abs (ppm));
        const auto now = juce::Time::getMillisecondCounter();
        if (now - lastMinute > 60000u)
        {
            lastMinute = now;
            if (std::abs (ppm) >= 1.0f)
                audioDiagLog (who + "drift " + juce::String (ppm, 1) + " ppm (absorbed by resampling)");
        }
        if (now - lastSummary > 600000u && count > 0)
        {
            lastSummary = now;
            audioDiagLog (who + "drift, last 10 min: average " + juce::String (sum / count, 1)
                          + " ppm, peak " + juce::String (peak, 1) + " ppm (absorbed by resampling)");
            sum = 0.0; count = 0; peak = 0.0f;
        }
    }
};

// v0.1.19 — device-side jump scan (user, 2026-12-21). Runs in a device
// callback over EVERY channel the device delivers (Audio In: all its inputs,
// not just the node's pair — "does the pop hit all 10 FCA inputs?"; Audio
// Out: what actually goes to the device). Big jumps (> bigJump) are recorded
// all session; for the first smallWindowSec, small ones too (> smallJump) —
// the faint launch clicks were under the 0.5 detector. One producer thread
// (the device callback), drained by the message thread. No allocation.
struct JumpScan
{
    static constexpr int kCh = 16, kCap = 128;
    struct Ev { juce::int64 pos = 0; int nCh = 0; int total = 0; float peak = 0.0f; bool early = false; std::array<float, kCh> jump {}; };
    std::array<Ev, kCap>         ev {};
    juce::AbstractFifo           fifo { kCap };
    juce::int64                  pos = 0, lastPush = -1000000;
    std::array<float, kCh>       last {};
    bool                         primed = false;

    void scan (const float* const* d, int numCh, int n, double sr,
               float bigJump, float smallJump, double smallWindowSec) noexcept
    {
        const int nCh = juce::jmin (numCh, kCh);
        std::array<float, kCh> j {};
        float worst = 0.0f, peak = 0.0f;
        for (int ch = 0; ch < nCh; ++ch)
        {
            if (d[ch] == nullptr || n <= 0) continue;
            float prev = primed ? last[(size_t) ch] : d[ch][0], w = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                w    = juce::jmax (w, std::abs (d[ch][i] - prev));
                peak = juce::jmax (peak, std::abs (d[ch][i]));
                prev = d[ch][i];
            }
            last[(size_t) ch] = prev;
            j[(size_t) ch] = w;
            worst = juce::jmax (worst, w);
        }
        primed = true;
        const bool  early = pos < (juce::int64) (smallWindowSec * sr);
        const float thr   = early ? smallJump : bigJump;
        if (worst > thr && pos - lastPush > (juce::int64) (sr * 0.02))
        {
            int s1, n1, s2, n2;
            fifo.prepareToWrite (1, s1, n1, s2, n2);
            if (n1 + n2 > 0)
            {
                auto& e = ev[(size_t) (n1 > 0 ? s1 : s2)];
                e.pos = pos; e.nCh = nCh; e.total = numCh; e.peak = peak; e.early = early; e.jump = j;
                fifo.finishedWrite (1);
            }
            lastPush = pos;
        }
        pos += n;
    }

    /** Message thread: one log line per event. */
    void drain (const juce::String& who, double sr, const juce::String& what)
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (fifo.getNumReady(), s1, n1, s2, n2);
        auto line = [&] (const Ev& e)
        {
            juce::String chans; int shown = 0;
            for (int k = 0; k < e.nCh; ++k)
                if (e.jump[(size_t) k] > 0.01f)
                    chans << (shown++ ? ", " : "") << "ch " << (k + 1) << " " << juce::String (e.jump[(size_t) k], 3);
            audioDiagLog (who + juce::String ((double) e.pos / (sr > 0.0 ? sr : 44100.0), 3) + " s "
                     + (e.early ? "small jump in " : "CLICK in ") + what + ": " + chans
                     + "  (" + juce::String (shown) + " of " + juce::String (e.total) + ", peak " + juce::String (e.peak, 3) + ")");
        };
        for (int i = 0; i < n1; ++i) line (ev[(size_t) (s1 + i)]);
        for (int i = 0; i < n2; ++i) line (ev[(size_t) (s2 + i)]);
        fifo.finishedRead (n1 + n2);
    }
};

class AudioOutDeviceNode : public NodeProcessor,
                            private juce::AudioIODeviceCallback
{
public:
    explicit AudioOutDeviceNode (const juce::String& nodeId)
        : NodeProcessor (nodeId, Type::Audio) {}

    ~AudioOutDeviceNode() override { closeDevice(); }  // closeDevice() is idempotent

    // v0.0.915 (Side finding 1, 2026-09-27) — the device now opens at the
    // graph's TARGET config (host rate/block, passed in by Patchy's own
    // AudioDeviceManager) instead of this node's currentSampleRate/
    // currentBlockSize, which are still NodeProcessor's 44100/512 defaults
    // at open time (openDevice() runs before the new graph's prepare()).
    void openDevice (const juce::String& deviceName,
                     juce::AudioDeviceManager& deviceManager,
                     double targetSampleRate, int targetBlockSize);
    void closeDevice();
    // v0.0.915 (Side finding 1) — for a TRANSFERRED device (never reopened):
    // reconfigure it to the target config if that differs from what was last
    // requested for it. See the definition for the full reasoning.
    void syncDeviceConfig (double targetSampleRate, int targetBlockSize);

    juce::String getSelectedDeviceName() const { return registeredDeviceName; }
    void markTransferred() { transferred = true; }
    bool wasTransferred()  const { return transferred; }

    bool getIsDawDevice()  const { return isDawDevice; }
    template <typename NodeT>
    void transferCallbackTo (NodeT& dst)
    {
        if (devManager == nullptr) return;

        // Real bug found and fixed 2026-09-03, revised twice more the
        // same day as deeper root causes kept surfacing — see this
        // project's own SessionLog.md for the full, multi-stage story.
        // This method now handles ONLY the callback registration itself
        // — register the new callback FIRST, then remove the old one,
        // per JUCE's own documented support for briefly overlapping
        // callbacks, avoiding any "nothing registered" window at all.
        //
        // [Superseded 2026-09-24 by the shared-fifo fix further down —
        // the paragraphs below are kept for history.]
        // The audio content itself — this node's own audioFifo — is
        // deliberately NOT transferred here anymore. An earlier version
        // of this fix did it right here, on the message thread, but that
        // left a genuine, if small, gap: the OLD node keeps being
        // actively processed (and keeps writing fresh audio into its own
        // fifo) for a real stretch of this same rebuild's own remaining
        // work, happening entirely AFTER this transfer runs — any audio
        // written during that window was simply lost, never making it
        // into the new fifo's own snapshot. Doing the fifo transfer here
        // also risked a genuine cross-thread race: this call runs on the
        // message thread, while the OLD node — still live, still part of
        // the graph the audio thread is actively processing until the
        // swap — could be concurrently writing to that exact same fifo
        // via its own process() call, violating AbstractFifo's own
        // single-reader/single-writer contract.
        //
        // Both problems are solved by doing the fifo transfer separately,
        // on the audio thread itself, immediately after the swap in
        // processBlock() — see that function's own comment for where and
        // why. At that exact moment, the audio thread is the only thread
        // touching either fifo at all, with the old graph no longer live
        // and the message thread's own rebuild long since finished —
        // eliminating both the lost-audio window and the cross-thread
        // race entirely, rather than merely shrinking either one.
        dst.devManager           = devManager;
        dst.registeredDeviceName = registeredDeviceName;
        dst.currentSampleRate    = currentSampleRate;
        dst.currentBlockSize     = currentBlockSize;
        // v0.0.915 — the device's last requested config and the idle-sleep
        // hold follow the device to its new node (the device stays open).
        dst.requestedSampleRate  = requestedSampleRate;
        dst.requestedBlockSize   = requestedBlockSize;
        dst.holdsSleepGuard      = holdsSleepGuard;
        holdsSleepGuard          = false;
        // Shared-fifo fix, 2026-09-24 — the new node takes over THIS
        // node's own fifo (shared, not copied) before its callback is
        // registered. From here until processBlock()'s swap, the device
        // talks to the new node while the graph still runs this old one —
        // with separate fifos that window was a real gap (the device read
        // an empty fifo / wrote into one nobody read). Sharing one fifo
        // makes the handover seamless by construction: old graph and
        // device keep meeting in the same fifo, and after the swap the new
        // node simply carries on in it. Still single-producer/single-
        // consumer: the graph side is one audio thread processing either
        // the old node or (after the swap) the new one, never both.
        // Replaces the old swap-time transferFifoFrom() copy, which
        // allocated on the audio thread and was immediately wiped by the
        // swap's own prepare() anyway.
        dst.audioFifo = audioFifo;
        dst.loggedStarves = loggedStarves; dst.loggedTrims = loggedTrims;   // v0.1.19 — the fifo's counters carry on
        devManager->addAudioCallback (&dst);
        // Shared-fifo fix, 2026-09-24 — JUCE may call both callbacks for
        // a block while they overlap (add-then-remove, above/below). With
        // one shared fifo, the old callback must stop touching it the
        // moment the new one is live, or that block would be consumed
        // (Out) or written (In) twice.
        callbackHandedOver.store (true, std::memory_order_release);
        devManager->removeAudioCallback (this);
        devManager = nullptr; registeredDeviceName = {};
    }

    // NodeProcessor
    void prepare (double sampleRate, int maxBlockSize) override;
    void process (int numSamples) override;

    juce::String selectedDeviceName;

private:
    // AudioIODeviceCallback — called by the output device thread
    void audioDeviceIOCallbackWithContext (const float* const*,
                                           int,
                                           float* const* outputChannelData,
                                           int numOutputChannels,
                                           int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
    void audioDeviceStopped()                            override {}

    // Lock-free multi-channel audio FIFO (graph thread writes, device thread reads)
    static constexpr int kFifoFrames    = 8192;
    static constexpr int kMaxFifoChans  = 256;

    struct AudioFifo
    {
        // Pre-allocate all channels at construction — never reallocates at runtime.
        AudioFifo()
        {
            data.resize (kMaxFifoChans, std::vector<float> (kFifoFrames, 0.0f));
        }

        // Safe to call from prepare() — only updates numChannels and zeroes slots.
        // Does NOT resize data, so device-callback thread is never racing a realloc.
        void reset (int numPhysical, int /*sampleRate*/)
        {
            numChannels = juce::jlimit (1, kMaxFifoChans, numPhysical);
            fifo.reset();
            primed = false;
            drift.reset();   // v0.1.20
            for (int i = 0; i < numChannels; ++i)
                std::fill (data[static_cast<size_t>(i)].begin(),
                           data[static_cast<size_t>(i)].end(), 0.0f);
        }

        // Shared-fifo fix, 2026-09-24 — see transferCallbackTo()'s own
        // comment. A fifo handed over from an old node (same device, same
        // audio config) must keep its content and state: resetting it here
        // was exactly what wiped the audio on every graph edit. Only a real
        // config change (sample rate or block size — the same criterion as
        // ProcessingGraph::hasSameAudioConfigAs()) still resets it, keeping
        // the 2026-09-18 "no stale content across a buffer/rate change"
        // behaviour. A fresh node's fifo starts unconfigured, so it always
        // resets on its first prepare, exactly as before.
        void prepareFor (int numPhysical, int sampleRate, int blockSize)
        {
            if (sampleRate == configuredRate && blockSize == configuredBlock)
                return;
            reset (numPhysical, sampleRate);
            configuredRate  = sampleRate;
            configuredBlock = blockSize;
        }
        int configuredRate  = 0;
        int configuredBlock = 0;

        // Write graph channels 0,1,2… into contiguous FIFO slots.
        // selected[slot] = physical output channel — used by read() for routing.
        //
        // v0.1.0 — speaker safety (user, 2026-11-30: a DC level from Value to
        // Audio's CV mode "plonked" on New). Both stages live here, in the
        // fifo, because the fifo is what survives a graph rebuild:
        //  · glide — `fresh` = the first write of a new node instance (every
        //    rebuild): whatever this output was playing glides (100 ms) to
        //    the new graph's signal instead of jumping (a deleted source, a
        //    pulled cable, a cut song).
        //  · DC block (`blockDc`, on by default per Audio Out): a 5 Hz
        //    high-pass, so a steady level never reaches the speakers. Turned
        //    on / off with a 300 ms crossfade (no step either way). Off = for
        //    CV into a DC-coupled interface.
        void write (const juce::AudioBuffer<float>& src,
                    int numFrames,
                    const std::vector<int>& selected,
                    bool fresh = false, bool blockDc = false, double sampleRate = 48000.0)
        {
            const int slots = juce::jlimit (1, kMaxFifoChans, (int) selected.size());
            numChannels = slots;

            const float sr      = (float) juce::jmax (8000.0, sampleRate);
            const float glideK  = std::exp (-1.0f / (0.100f * sr));
            const float hpR     = 1.0f - juce::MathConstants<float>::twoPi * 5.0f / sr;
            const float mixStep = 1.0f / (0.300f * sr);
            const float mixTgt  = blockDc ? 0.0f : 1.0f;

            int s1, n1, s2, n2;
            fifo.prepareToWrite (numFrames, s1, n1, s2, n2);
            for (int slot = 0; slot < slots; ++slot)
            {
                float* wr = data[static_cast<size_t>(slot)].data();
                // Always read from contiguous graph channel 'slot', not from physical index
                const float* rd = slot < src.getNumChannels() ? src.getReadPointer (slot) : nullptr;
                const auto k = static_cast<size_t>(slot);
                float g = glide[k], x1 = hpX1[k], y1 = hpY1[k], m = dcMix[k], last = lastRaw[k];
                if (fresh) g = last - (rd != nullptr && n1 + n2 > 0 ? rd[0] : 0.0f);
                for (int i = 0; i < n1 + n2; ++i)
                {
                    const float x  = (rd != nullptr ? rd[i] : 0.0f) + g;
                    g *= glideK;
                    const float hp = x - x1 + hpR * y1;
                    x1 = x; y1 = hp;
                    m  = m < mixTgt ? juce::jmin (mixTgt, m + mixStep) : juce::jmax (mixTgt, m - mixStep);
                    wr[i < n1 ? s1 + i : s2 + (i - n1)] = hp + m * (x - hp);
                    last = x;
                }
                if (std::abs (g)  < 1.0e-9f) g  = 0.0f;   // no denormals
                if (std::abs (y1) < 1.0e-9f) y1 = 0.0f;
                glide[k] = g; hpX1[k] = x1; hpY1[k] = y1; dcMix[k] = m; lastRaw[k] = last;
            }
            fifo.finishedWrite (n1 + n2);
            lastWriteFrames.store (numFrames, std::memory_order_relaxed);
            if (! primed && fifo.getNumReady() >= numFrames * 2)
                primed = true;
        }

        // Read FIFO slots into the selected physical output channels.
        void read (float* const* dst,
                   int numOutputChannels,
                   int numFrames,
                   const std::vector<int>& selected)
        {
            for (int ch = 0; ch < numOutputChannels; ++ch)
                if (dst[ch]) std::memset (dst[ch], 0, static_cast<size_t>(numFrames) * sizeof(float));

            // v0.1.20 — drift absorbed by resampling (DriftReader); the
            // trim below is only a safety net for a huge surplus now.
            const int writer = juce::jmax (1, lastWriteFrames.load (std::memory_order_relaxed));
            bool have = primed;
            int  need = numFrames;
            if (have)
            {
                drift.steer (fifo.getNumReady(), (double) (numFrames + writer));
                need = drift.needFor (numFrames);
                // a block that's there but one frame short of a faster read:
                // play it at ratio 1 rather than starve
                if (fifo.getNumReady() < need && fifo.getNumReady() >= numFrames)
                {
                    drift.ratio = 1.0;
                    need = drift.needFor (numFrames);
                }
            }
            if (have && fifo.getNumReady() < need)
            {
                starvedCount.fetch_add (1, std::memory_order_relaxed);   // v0.0.962 — counters kept (cheap)
                fifo.reset();
                drift.reset();
                primed = false;
                have = false;
            }
            if (! have) { readTail (dst, numOutputChannels, numFrames, selected); return; }

            // Real fix, 2026-09-23 — buffer-size/sample-rate lag: a standing
            // surplus is trimmed back to a target. v0.1.20: the resampler
            // keeps the fill at its target, so this only fires after a stall
            // (limit widened from one block to four).
            {
                const int target = numFrames + 2 * writer;
                const int limit  = target + 4 * juce::jmax (numFrames, writer);
                const int ready  = fifo.getNumReady();
                if (ready > limit)
                {
                    int t1, tn1, t2, tn2;
                    fifo.prepareToRead (ready - target, t1, tn1, t2, tn2);
                    fifo.finishedRead (tn1 + tn2);
                    trimCount.fetch_add (1, std::memory_order_relaxed);   // v0.0.962 — counters kept (cheap)
                    drift.fillAvg = -1.0;
                    need = drift.needFor (numFrames);
                }
            }

            int s1, n1, s2, n2;
            fifo.prepareToRead (need, s1, n1, s2, n2);
            need = n1 + n2;
            const int consumed = juce::jmin (need, drift.consumedBy (numFrames));
            const int slots = juce::jlimit (0, numChannels, (int) selected.size());
            const float k = tailK();
            float* buf = resampled.data();
            for (int slot = 0; slot < numChannels; ++slot)
            {
                const auto q = static_cast<size_t>(slot);
                const bool used = slot < slots;
                drift.channel (data[q].data(), s1, n1, s2, n2, need, numFrames, consumed, q, used ? buf : nullptr);
                if (! used) continue;
                // v0.1.0 — back from silence / a tail: glide from where the output was
                if (! readHad) readOff[q] = lastOut[q] - buf[0];
                int phys = selected[q];
                float* out = (phys >= 0 && phys < numOutputChannels) ? dst[phys] : nullptr;
                float off = readOff[q], v = lastOut[q];
                for (int i = 0; i < numFrames; ++i)
                {
                    v = buf[i] + off;
                    off *= k;
                    if (out != nullptr) out[i] = v;
                }
                readOff[q] = std::abs (off) < 1.0e-9f ? 0.0f : off;
                lastOut[q] = v;
            }
            drift.advance (numFrames, consumed);
            driftPpm.store ((float) ((drift.ratio - 1.0) * 1.0e6), std::memory_order_relaxed);   // v0.1.20 — for the log
            fifo.finishedRead (consumed);
            readHad = true;
            quiet.store (false, std::memory_order_relaxed);
        }

        // v0.1.0 — nothing to play (starved, not primed yet, the writer gone:
        // a deleted Audio Out, New): the output decays from where it was
        // (40 ms) instead of dropping to 0 in one sample.
        void readTail (float* const* dst, int numOutputChannels, int numFrames, const std::vector<int>& selected)
        {
            const int slots = juce::jlimit (0, kMaxFifoChans, (int) selected.size());
            const float k = tailK();
            bool still = false;
            for (int slot = 0; slot < slots; ++slot)
            {
                const auto q = static_cast<size_t>(slot);
                if (readHad) readOff[q] = lastOut[q];
                int phys = selected[q];
                float* out = (phys >= 0 && phys < numOutputChannels) ? dst[phys] : nullptr;
                float v = readOff[q];
                for (int i = 0; i < numFrames; ++i) { if (out != nullptr) out[i] = v; v *= k; }
                if (std::abs (v) < 1.0e-9f) v = 0.0f;
                readOff[q] = v; lastOut[q] = v;
                still = still || std::abs (v) > 1.0e-3f;
            }
            readHad = false;
            quiet.store (! still, std::memory_order_relaxed);
        }
        float tailK() const { return std::exp (-1.0f / (0.040f * (float) juce::jmax (8000, configuredRate))); }

        // v0.1.0 — speaker-safety state, per slot (see write() / readTail())
        std::array<float, kMaxFifoChans> lastRaw {}, glide {}, hpX1 {}, hpY1 {}, dcMix {};   // writer
        std::array<float, kMaxFifoChans> lastOut {}, readOff {};                              // reader
        bool readHad = false;
        std::atomic<bool> quiet { true };   // reader: nothing left to fade out
        // v0.1.20 — clock-drift resampler (reader thread) + its output block
        DriftReader        drift;
        std::atomic<float> driftPpm { 0.0f };
        std::vector<float> resampled = std::vector<float> ((size_t) DriftReader::kMaxNeed, 0.0f);

        juce::AbstractFifo                          fifo { kFifoFrames };
        std::vector<std::vector<float>>             data;   // kMaxFifoChans × kFifoFrames, fixed after ctor
        int  numChannels = 2;
        bool primed      = false;
        // Real fix, 2026-09-23 — see read()'s own trim comment.
        // lastWriteFrames: writer's most recent block size (writer thread
        // stores, reader thread loads).
        std::atomic<int> lastWriteFrames { 0 };
        // v0.0.962 — counters kept (cheap), no longer logged; were the 2026-09-25 click diagnostic — random-click investigation.
        // Bumped on the reader thread when a read finds less than one block
        // (starved) or the trim fires; the owning node logs each change.
        std::atomic<int> starvedCount    { 0 };
        std::atomic<int> trimCount       { 0 };
    };
    // Shared-fifo fix, 2026-09-24: held by shared_ptr so an old and a new
    // node for the same device can share ONE fifo across a graph rebuild
    // (see transferCallbackTo()). Only ever reassigned in
    // transferCallbackTo(), on the message thread, before the new node's
    // callback is registered and before the new node is ever processed.
    std::shared_ptr<AudioFifo> audioFifo { std::make_shared<AudioFifo>() };
    // Shared-fifo fix, 2026-09-24 — set in transferCallbackTo() once the
    // new node's callback is registered; this node's own device callback
    // then leaves the shared fifo alone (see that function's comment).
    std::atomic<bool> callbackHandedOver { false };


    juce::AudioDeviceManager* devManager = nullptr;
    juce::String              registeredDeviceName;
    bool                      transferred = false;
    bool                      isDawDevice = false;
    // v0.0.915 (Side finding 1, 2026-09-27) — the rate/block last REQUESTED
    // for this device (not what it reports back: a device that can't honour
    // a block size exactly must not be re-requested, i.e. restarted, on
    // every rebuild). 0 = nothing requested yet.
    double                    requestedSampleRate = 0.0;
    int                       requestedBlockSize  = 0;
    // v0.0.915 — true while this node owns one SleepGuard hold (acquired on
    // a successful open, released in closeDevice(), moved on transfer).
    bool                      holdsSleepGuard     = false;

    // selectedChannels is written from the message thread and read from the
    // device callback thread — protect with a SpinLock.
    std::vector<int>    selectedChannels { 0, 1 };
    juce::SpinLock      channelLock;
    int                 deviceChannelCount = 2;
    // v0.1.0 — speaker safety (see AudioFifo::write)
    std::atomic<bool>   dcBlock { true };
    bool                freshInstance = true;   // graph thread: the first process() of this instance
    // v0.1.19 — the output side's own gaps / trims (counted since v0.0.962, never
    // logged): a gap here plays a short glide — a candidate for the faint
    // launch clicks heard only with signal. Message thread only.
    int                 loggedStarves = 0, loggedTrims = 0;
    DriftLog            driftLog;   // v0.1.21
public:
    /** v0.1.19 — message thread (activity timer): logs new output gaps / trims. */
    void drainDiag()
    {
        if (audioFifo == nullptr) return;
        const int st = audioFifo->starvedCount.load (std::memory_order_relaxed);
        const int tr = audioFifo->trimCount.load (std::memory_order_relaxed);
        const juce::String who = "AudioOut[" + (registeredDeviceName.isEmpty() ? juce::String ("?") : registeredDeviceName)
                               + " #" + id.getLastCharacters (4) + "] ";
        if (st != loggedStarves) audioDiagLog (who + "STARVED x" + juce::String (st - loggedStarves) + " - the device asked for audio Patchy hadn't made yet (glide)");
        if (tr != loggedTrims)   audioDiagLog (who + "TRIM x" + juce::String (tr - loggedTrims) + " - clock drift, samples dropped");
        loggedStarves = st; loggedTrims = tr;
        // v0.1.20 / v0.1.21 — the drift the resampler is absorbing (see DriftLog)
        driftLog.tick (audioFifo->driftPpm.load (std::memory_order_relaxed), who);
    }
private:

public:
    void setDcBlock (bool on) { dcBlock.store (on, std::memory_order_relaxed); }
    void setSelectedChannels (std::vector<int> chans)
    {
        juce::SpinLock::ScopedLockType sl (channelLock);
        selectedChannels = std::move (chans);
    }
    std::vector<int> getSelectedChannels() const
    {
        juce::SpinLock::ScopedLockType sl (channelLock);
        return selectedChannels;
    }
    int getDeviceChannelCount() const { return deviceChannelCount; }
    /** v0.0.963 — audio thread (the DAW device): the selected channels into
        `dst` (no allocation); returns how many. */
    int copySelectedChannels (int* dst, int maxCount) const
    {
        juce::SpinLock::ScopedLockType sl (channelLock);
        const int n = juce::jmin (maxCount, (int) selectedChannels.size());
        for (int i = 0; i < n; ++i) dst[i] = selectedChannels[(size_t) i];
        return n;
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioOutDeviceNode)
};

// ─────────────────────────────────────────────────────────────────────────────
/**
 * AudioInDeviceNode  (nodeType 7)
 *
 * 1 stereo Audio output port — feeds audio to downstream graph nodes.
 * Receives audio asynchronously from a physical audio input device via a
 * lock-free FIFO; drains it into outputAudio each process() call.
 */
class AudioInDeviceNode : public NodeProcessor,
                           private juce::AudioIODeviceCallback
{
public:
    explicit AudioInDeviceNode (const juce::String& nodeId)
        : NodeProcessor (nodeId, Type::Audio) {}

    ~AudioInDeviceNode() override { closeDevice(); }   // closeDevice() is idempotent

    // v0.0.915 (Side finding 1, 2026-09-27) — the device now opens at the
    // graph's TARGET config (host rate/block, passed in by Patchy's own
    // AudioDeviceManager) instead of this node's currentSampleRate/
    // currentBlockSize, which are still NodeProcessor's 44100/512 defaults
    // at open time (openDevice() runs before the new graph's prepare()).
    void openDevice (const juce::String& deviceName,
                     juce::AudioDeviceManager& deviceManager,
                     double targetSampleRate, int targetBlockSize);
    void closeDevice();
    // v0.0.915 (Side finding 1) — for a TRANSFERRED device (never reopened):
    // reconfigure it to the target config if that differs from what was last
    // requested for it. See the definition for the full reasoning.
    void syncDeviceConfig (double targetSampleRate, int targetBlockSize);

    juce::String getSelectedDeviceName() const { return registeredDeviceName; }
    void markTransferred() { transferred = true; }
    bool wasTransferred()  const { return transferred; }

    bool getIsDawDevice()  const { return isDawDevice; }
    template <typename NodeT>
    void transferCallbackTo (NodeT& dst)
    {
        if (devManager == nullptr) return;

        // Real bug found and fixed 2026-09-03, revised twice more the
        // same day as deeper root causes kept surfacing — see this
        // project's own SessionLog.md for the full, multi-stage story.
        // This method now handles ONLY the callback registration itself
        // — register the new callback FIRST, then remove the old one,
        // per JUCE's own documented support for briefly overlapping
        // callbacks, avoiding any "nothing registered" window at all.
        //
        // [Superseded 2026-09-24 by the shared-fifo fix further down —
        // the paragraphs below are kept for history.]
        // The audio content itself — this node's own audioFifo — is
        // deliberately NOT transferred here anymore. An earlier version
        // of this fix did it right here, on the message thread, but that
        // left a genuine, if small, gap: the OLD node keeps being
        // actively processed (and keeps writing fresh audio into its own
        // fifo) for a real stretch of this same rebuild's own remaining
        // work, happening entirely AFTER this transfer runs — any audio
        // written during that window was simply lost, never making it
        // into the new fifo's own snapshot. Doing the fifo transfer here
        // also risked a genuine cross-thread race: this call runs on the
        // message thread, while the OLD node — still live, still part of
        // the graph the audio thread is actively processing until the
        // swap — could be concurrently writing to that exact same fifo
        // via its own process() call, violating AbstractFifo's own
        // single-reader/single-writer contract.
        //
        // Both problems are solved by doing the fifo transfer separately,
        // on the audio thread itself, immediately after the swap in
        // processBlock() — see that function's own comment for where and
        // why. At that exact moment, the audio thread is the only thread
        // touching either fifo at all, with the old graph no longer live
        // and the message thread's own rebuild long since finished —
        // eliminating both the lost-audio window and the cross-thread
        // race entirely, rather than merely shrinking either one.
        dst.devManager           = devManager;
        dst.registeredDeviceName = registeredDeviceName;
        dst.currentSampleRate    = currentSampleRate;
        dst.currentBlockSize     = currentBlockSize;
        // v0.0.915 — the device's last requested config and the idle-sleep
        // hold follow the device to its new node (the device stays open).
        dst.requestedSampleRate  = requestedSampleRate;
        dst.requestedBlockSize   = requestedBlockSize;
        dst.holdsSleepGuard      = holdsSleepGuard;
        holdsSleepGuard          = false;
        // Fix, 2026-09-24 — a fade-in armed by openDevice() but not yet
        // started (no real audio read yet) must follow the device to its
        // new node, or a rebuild landing in that window would skip it.
        dst.fadeInMuteMs.store (fadeInMuteMs.load (std::memory_order_relaxed), std::memory_order_relaxed);
        dst.fadeInArmed.store (fadeInArmed.load (std::memory_order_relaxed), std::memory_order_relaxed);
        dst.fadeListed.store  (fadeListed.load  (std::memory_order_relaxed), std::memory_order_relaxed);   // v0.0.923
        // Shared-fifo fix, 2026-09-24 — same as AudioOutDeviceNode's own
        // transferCallbackTo(); see its comment.
        dst.audioFifo = audioFifo;
        devManager->addAudioCallback (&dst);
        // Shared-fifo fix, 2026-09-24 — JUCE may call both callbacks for
        // a block while they overlap (add-then-remove, above/below). With
        // one shared fifo, the old callback must stop touching it the
        // moment the new one is live, or that block would be consumed
        // (Out) or written (In) twice.
        callbackHandedOver.store (true, std::memory_order_release);
        devManager->removeAudioCallback (this);
        devManager = nullptr; registeredDeviceName = {};
    }

    // NodeProcessor
    void prepare (double sampleRate, int maxBlockSize) override;
    void process (int numSamples) override;

    // Real bug found 2026-09-15 (same root cause as MidiInDeviceNode's own
    // identical fix — see that class's own process() comment for the full
    // story): the hardware audio callback below keeps writing into
    // audioFifo regardless of `disabled`, entirely independent of whether
    // process() is being called. Skipping process() entirely while
    // disabled (this project's default "cut" behaviour) left audioFifo's
    // own 8192-frame ring buffer silently filling with real, unread audio
    // the whole time this node stayed disabled — capped at ~186ms of
    // backlog (juce::AbstractFifo never overwrites unread data), but
    // never self-draining either, so the very next process() call after
    // re-enabling would start reading audio from before this node was
    // disabled, at a de-synced ~186ms delay that never recovers on its
    // own. Fixed by keeping process() running unconditionally (still
    // draining audioFifo, so it never backlogs at all) while disabled,
    // clearing outputAudio instead of populating it from the fifo — see
    // process()'s own implementation for the actual logic.
    bool passesThroughWhenDisabled() const override { return true; }
    bool appliesOnOffRampItself() const override { return true; }   // v0.1.19 — before its click detector

    juce::String selectedDeviceName;

private:
    void audioDeviceIOCallbackWithContext (const float* const*,
                                           int,
                                           float* const* outputChannelData,
                                           int numOutputChannels,
                                           int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
    void audioDeviceStopped()                           override {}

    static constexpr int kFifoFrames    = 8192;
    static constexpr int kMaxFifoChans  = 256;

    struct AudioFifo
    {
        AudioFifo()
        {
            data.resize (kMaxFifoChans, std::vector<float> (kFifoFrames, 0.0f));
        }

        void reset (int numPhysical, int /*sampleRate*/)
        {
            numChannels = juce::jlimit (1, kMaxFifoChans, numPhysical);
            fifo.reset();
            primed = false;
            drift.reset();   // v0.1.20
            for (int i = 0; i < numChannels; ++i)
                std::fill (data[static_cast<size_t>(i)].begin(),
                           data[static_cast<size_t>(i)].end(), 0.0f);
        }

        // Shared-fifo fix, 2026-09-24 — see transferCallbackTo()'s own
        // comment. A fifo handed over from an old node (same device, same
        // audio config) must keep its content and state: resetting it here
        // was exactly what wiped the audio on every graph edit. Only a real
        // config change (sample rate or block size — the same criterion as
        // ProcessingGraph::hasSameAudioConfigAs()) still resets it, keeping
        // the 2026-09-18 "no stale content across a buffer/rate change"
        // behaviour. A fresh node's fifo starts unconfigured, so it always
        // resets on its first prepare, exactly as before.
        void prepareFor (int numPhysical, int sampleRate, int blockSize)
        {
            if (sampleRate == configuredRate && blockSize == configuredBlock)
                return;
            reset (numPhysical, sampleRate);
            configuredRate  = sampleRate;
            configuredBlock = blockSize;
        }
        int configuredRate  = 0;
        int configuredBlock = 0;

        // v0.1.19 — the fifo holds EVERY device input (slot = physical
        // channel); the node picks its channels at read time. Before, the
        // device callback wrote only the selected channels, so a tick
        // changed what was already queued and the switch landed mid-stream
        // as a jump (user, 2026-12-22: "checking / unchecking channels
        // produces a loud crackle"). Now read() crossfades the old choice to
        // the new one, and the device callback no longer copies the
        // selection (that copy allocated on the device thread).
        void write (const float* const* src, int numInputChannels, int numFrames)
        {
            numChannels = juce::jlimit (1, kMaxFifoChans, numInputChannels);
            int s1, n1, s2, n2;
            fifo.prepareToWrite (numFrames, s1, n1, s2, n2);
            for (int slot = 0; slot < numChannels; ++slot)
            {
                float* wr = data[static_cast<size_t>(slot)].data();
                if (slot < numInputChannels && src[slot] != nullptr)
                {
                    if (n1 > 0) std::memcpy (wr + s1, src[slot],      static_cast<size_t>(n1) * sizeof(float));
                    if (n2 > 0) std::memcpy (wr + s2, src[slot] + n1, static_cast<size_t>(n2) * sizeof(float));
                }
                else
                {
                    if (n1 > 0) std::memset (wr + s1, 0, static_cast<size_t>(n1) * sizeof(float));
                    if (n2 > 0) std::memset (wr + s2, 0, static_cast<size_t>(n2) * sizeof(float));
                }
            }
            fifo.finishedWrite (n1 + n2);
            lastWriteFrames.store (numFrames, std::memory_order_relaxed);
        }

        // Reads numFrames into dst channel k from physical channel sel[k]
        // (-1 / missing = silence). While fadePos < fadeLen, crossfades from
        // prev[k] to sel[k] (v0.1.19, channel change), advancing fadePos.
        //
        // v0.1.19 — one block of cushion (user, 2026-12-22: a faint crackle
        // with signal ~2 s after launch, matching a 2 ms "STARVED" in the
        // log): once starved, reading resumes only when one extra device
        // block is queued, so a single late device callback no longer
        // starves the node (+ one device block of latency).
        bool read (juce::AudioBuffer<float>& dst, int numFrames,
                   const int* sel, int nSel, const int* prev, int nPrev,
                   int& fadePos, int fadeLen)   // true = real audio delivered (FCA1616 fade-in fix, 2026-09-24)
        {
            dst.clear();
            const int writer = juce::jmax (1, lastWriteFrames.load (std::memory_order_relaxed));
            // v0.1.20 — drift absorbed by resampling (DriftReader), steered to
            // keep one block and a half of cushion
            int need = numFrames + writer;
            if (primed)
            {
                drift.steer (fifo.getNumReady(), (double) numFrames + 1.5 * (double) writer);
                need = drift.needFor (numFrames);
                if (fifo.getNumReady() < need && fifo.getNumReady() >= numFrames)
                {
                    drift.ratio = 1.0;   // one frame short of a faster read: ratio 1, no starve
                    need = drift.needFor (numFrames);
                }
            }
            if (fifo.getNumReady() < need)
            {
                if (primed) starvedCount.fetch_add (1, std::memory_order_relaxed);   // v0.0.962 — counters kept (cheap)
                primed = false;
                return false;
            }
            if (! primed) { drift.fillAvg = -1.0; need = drift.needFor (numFrames); }
            primed = true;

            // Real fix, 2026-09-23 — a standing surplus is trimmed back to a
            // target. v0.1.20: the resampler keeps the fill at its target,
            // so this only fires after a stall (limit: four blocks over).
            {
                const int target = numFrames + 2 * writer;
                const int limit  = target + 4 * juce::jmax (numFrames, writer);
                const int ready  = fifo.getNumReady();
                if (ready > limit)
                {
                    int t1, tn1, t2, tn2;
                    fifo.prepareToRead (ready - target, t1, tn1, t2, tn2);
                    fifo.finishedRead (tn1 + tn2);
                    trimCount.fetch_add (1, std::memory_order_relaxed);   // v0.0.962 — counters kept (cheap)
                    drift.fillAvg = -1.0;
                    need = drift.needFor (numFrames);
                }
            }

            int s1, n1, s2, n2;
            fifo.prepareToRead (need, s1, n1, s2, n2);
            need = n1 + n2;
            const int consumed = juce::jmin (need, drift.consumedBy (numFrames));

            // the physical channels this block uses (the pair, and the one it
            // crossfades from): resampled into their own buffers; every other
            // input only keeps its resampler history
            std::array<int, 4> used { -1, -1, -1, -1 };
            int nUsed = 0;
            auto addUsed = [&] (const int* m, int n)
            {
                for (int k = 0; k < n; ++k)
                {
                    const int ph = m[k];
                    if (ph < 0 || ph >= numChannels) continue;
                    bool seen = false;
                    for (int u = 0; u < nUsed; ++u) seen = seen || used[(size_t) u] == ph;
                    if (! seen && nUsed < 4) used[(size_t) nUsed++] = ph;
                }
            };
            addUsed (sel, nSel);
            if (fadePos < fadeLen) addUsed (prev, nPrev);
            for (int ch = 0; ch < numChannels; ++ch)
            {
                float* out = nullptr;
                for (int u = 0; u < nUsed; ++u)
                    if (used[(size_t) u] == ch) out = resampled[(size_t) u].data();
                drift.channel (data[static_cast<size_t>(ch)].data(), s1, n1, s2, n2, need,
                               numFrames, consumed, static_cast<size_t>(ch), out);
            }
            auto streamOf = [&] (const int* m, int n, int k) -> const float*
            {
                if (k >= n) return nullptr;
                for (int u = 0; u < nUsed; ++u)
                    if (used[(size_t) u] == m[k]) return resampled[(size_t) u].data();
                return nullptr;
            };

            const bool fading = fadePos < fadeLen;
            for (int k = 0; k < dst.getNumChannels(); ++k)
            {
                float* wr = dst.getWritePointer (k);
                const float* now = streamOf (sel, nSel, k);
                if (! fading)
                {
                    if (now != nullptr) std::memcpy (wr, now, static_cast<size_t>(numFrames) * sizeof(float));
                    continue;
                }
                const float* was = streamOf (prev, nPrev, k);
                for (int i = 0; i < numFrames; ++i)
                {
                    const float g = juce::jmin (1.0f, (float) (fadePos + i) / (float) fadeLen);
                    wr[i] = (now != nullptr ? now[i] * g : 0.0f) + (was != nullptr ? was[i] * (1.0f - g) : 0.0f);
                }
            }
            if (fading) fadePos = juce::jmin (fadeLen, fadePos + numFrames);
            drift.advance (numFrames, consumed);
            driftPpm.store ((float) ((drift.ratio - 1.0) * 1.0e6), std::memory_order_relaxed);   // v0.1.20 — for the log
            fifo.finishedRead (consumed);
            return true;
        }

        juce::AbstractFifo              fifo { kFifoFrames };
        std::vector<std::vector<float>> data;   // kMaxFifoChans × kFifoFrames, fixed after ctor
        int  numChannels = 2;
        bool primed      = false;
        // v0.1.20 — clock-drift resampler (reader thread) + one output block
        // per physical channel in use (pair + the one it crossfades from)
        DriftReader                         drift;
        std::atomic<float>                  driftPpm { 0.0f };
        std::array<std::vector<float>, 4>   resampled { std::vector<float> ((size_t) DriftReader::kMaxNeed, 0.0f),
                                                        std::vector<float> ((size_t) DriftReader::kMaxNeed, 0.0f),
                                                        std::vector<float> ((size_t) DriftReader::kMaxNeed, 0.0f),
                                                        std::vector<float> ((size_t) DriftReader::kMaxNeed, 0.0f) };
        // Real fix, 2026-09-23 — see read()'s own trim comment.
        // lastWriteFrames: writer's most recent block size (writer thread
        // stores, reader thread loads).
        std::atomic<int> lastWriteFrames { 0 };
        // v0.0.962 — counters kept (cheap), no longer logged; were the 2026-09-25 click diagnostic — random-click investigation.
        // Bumped on the reader thread when a read finds less than one block
        // (starved) or the trim fires; the owning node logs each change.
        std::atomic<int> starvedCount    { 0 };
        std::atomic<int> trimCount       { 0 };
    };
    // Shared-fifo fix, 2026-09-24: held by shared_ptr so an old and a new
    // node for the same device can share ONE fifo across a graph rebuild
    // (see transferCallbackTo()). Only ever reassigned in
    // transferCallbackTo(), on the message thread, before the new node's
    // callback is registered and before the new node is ever processed.
    std::shared_ptr<AudioFifo> audioFifo { std::make_shared<AudioFifo>() };
    // Shared-fifo fix, 2026-09-24 — set in transferCallbackTo() once the
    // new node's callback is registered; this node's own device callback
    // then leaves the shared fifo alone (see that function's comment).
    std::atomic<bool> callbackHandedOver { false };



    juce::AudioDeviceManager* devManager = nullptr;
    juce::String              registeredDeviceName;
    bool                      transferred = false;
    bool                      isDawDevice = false;
    // v0.0.915 (Side finding 1, 2026-09-27) — the rate/block last REQUESTED
    // for this device (not what it reports back: a device that can't honour
    // a block size exactly must not be re-requested, i.e. restarted, on
    // every rebuild). 0 = nothing requested yet.
    double                    requestedSampleRate = 0.0;
    int                       requestedBlockSize  = 0;
    // v0.0.915 — true while this node owns one SleepGuard hold (acquired on
    // a successful open, released in closeDevice(), moved on transfer).
    bool                      holdsSleepGuard     = false;

    // Fix, 2026-09-24 — open-time click. Some interfaces (confirmed: the
    // Behringer FCA1616) emit a sharp pop in their own input stream when it
    // starts — audible even on the interface's own headphone out, so it's
    // hardware-side. Patchy can't stop it at the source, but can keep it
    // out of its own audio path: after each FRESH open (never after a mere
    // transfer between graphs, which doesn't restart the stream), the first
    // real audio read is held silent for fadeInMuteMs, then ramped
    // up linearly over kFadeInRampSeconds. Counting starts at the first
    // successful read, not at open, so a slow-starting device can't
    // silently use up the window before its pop arrives. fadeInArmed is
    // set on the message thread (openDevice) and consumed on the audio
    // thread (process); fadeInPos is audio-thread-only (-1 = inactive).
    // Measured 2026-09-24 (pop-timing diagnostic): the FCA1616's pop lands
    // ~987 ms after the first audio (peak 0.914), a second spike at ~1045 ms
    // (0.878), then a decaying tail (0.053 -> 0.010 by ~1335 ms) — likely
    // the interface unmuting its inputs ~1 s after the stream starts. The
    // mute covers both spikes with margin; the ramp swallows the tail.
    //
    // Targeted, 2026-09-24: the fade is now only armed for devices listed
    // in StartupFadeRegistry (see that header), and the mute duration comes
    // from the registry per device (FCA1616's measured default: 1250 ms)
    // instead of a fixed constant. The ramp stays fixed — it only smooths
    // the return. fadeInMuteMs is set together with fadeInArmed in
    // openDevice() (message thread) and read when the fade starts in
    // process() (audio thread).
    static constexpr double kFadeInRampSeconds = 0.150;
    std::atomic<int>          fadeInMuteMs { 0 };
    std::atomic<bool>         fadeInArmed { false };
    int                       fadeInPos   = -1;

    // v0.0.923 (2026-10-04) — dropout fade. The FCA1616 was seen (user log,
    // 2026-10-04) stopping its stream for ~250–280 ms every few minutes
    // (~20–24 consecutive STARVED blocks, nothing reopened by Patchy) and
    // producing its usual stream-start pop (jump 0.807) ~1 s after the audio
    // came back. For a device on the startup-fade list, a gap of at least
    // kDropoutSeconds without audio re-runs the same mute-then-ramp when the
    // audio returns, so that pop is silenced too. fadeListed: is this
    // device on the list (set by armStartupFade(), refreshed from the
    // message thread by refreshStartupFadeListing() so the panel's tick box
    // applies at once). starvedSamples: audio thread only.
    static constexpr double   kDropoutSeconds = 0.100;
    std::atomic<bool>         fadeListed { false };
    juce::int64               starvedSamples = 0;
    // v0.1.8 — drain target while disabled (user: the disabled node's wire
    // flashed green at random). Draining into outputAudio then clearing it
    // left a short window where the UI's activity poll (message thread)
    // read real audio from it. Sized in prepare(), never on the audio thread.
    juce::AudioBuffer<float>  disabledDrain;

    // v0.1.14 — declick (user, 2026-12-14: FCA1616 clicks back — a loud one
    // on file open, random ones just BEFORE the fade). Patchy itself made
    // two kinds of step: (1) a dropout — the fifo runs dry and the output
    // fell straight to zero; the dropout fade only starts when the audio
    // comes back, so the cut itself was heard ("click, then the fade");
    // (2) the clock-drift trim (FCA in, FANTOM out: two clocks) drops
    // samples — a jump in the waveform. Now: a starved block continues
    // from the last output value down to zero over kDeclickSeconds (no
    // step), and the first block after a gap or a trim crossfades from the
    // held value into the new audio over the same time. Audio thread only;
    // sized in prepare().
    static constexpr double   kDeclickSeconds = 0.005;
    std::vector<float>        lastOut, heldOut, lastRaw;
    int                       tailPos = 0;     // samples into the dropout tail
    int                       xfPos   = -1;    // samples into the crossfade, -1 = none

    // v0.1.14 — diagnostics back (user): the audio thread queues events,
    // the message thread (refreshStartupFadeListing, 30 Hz) writes them to
    // the log (~/Library/Logs/Patchy/Patchy.log) with the node's stream
    // time. Kinds: see AudioInDiag in the .cpp. Lock-free, no allocation.
    // v0.1.18 — clicks carry every channel's jump in that block (user: "always
    // ch 1?" — the detector reported only the first channel over the line)
    static constexpr int kDiagCh = 16;
    struct DiagEvent { int kind = 0; juce::int64 pos = 0; float a = 0.0f; int b = 0; int nCh = 0; std::array<float, kDiagCh> jump {}; };
    std::array<float, kDiagCh> blockJump {};   // audio thread: this block's jump per channel
    static constexpr int      kDiagCap = 256;
    std::array<DiagEvent, kDiagCap> diagEvents {};
    juce::AbstractFifo        diagFifo { kDiagCap };
    juce::int64               streamPos = 0;            // samples processed (audio thread)
    juce::int64               lastRawClickPos = -1000000, lastOutClickPos = -1000000;
    void pushDiag (int kind, float a = 0.0f, int b = 0, int nCh = 0) noexcept;   // nCh > 0: copies blockJump
    // v0.1.14 — when each input device was last freshly opened (message
    // thread), so a node joining it right after shares the startup fade
    static std::map<juce::String, juce::uint32>& freshOpenMs() { static std::map<juce::String, juce::uint32> m; return m; }
    void drainDiag();
    // v0.1.19 — every input the device delivers (not just this node's pair)
    JumpScan                  jumpScan;
    DriftLog                  driftLog;   // v0.1.21
    // v0.1.19 — channel choice as used by process() (audio thread): the
    // current pair, the previous one, and the crossfade between them.
    static constexpr int      kSelMax = 2;   // an audio wire is a stereo pair
    std::array<int, kSelMax>  curSel { -1, -1 }, prevSel { -1, -1 };
    int                       nCurSel = 0, nPrevSel = 0;
    int                       selXfPos = 0, selXfLen = 1;
    bool                      selInit = false;
    // Arms (listed device) or clears (unlisted) the fade for deviceName.
    // Message thread. Used by openDevice() and, v0.0.915, syncDeviceConfig().
    void armStartupFade (const juce::String& deviceName);

public:
    /** v0.0.923 — message thread (WebBridge activity timer): re-reads whether
     *  this device is on the startup-fade list (and its mute length), for
     *  the dropout fade. See fadeListed. */
    void refreshStartupFadeListing();

private:

    // selectedChannels is written from the message thread and read from the
    // device callback thread — protect with a SpinLock.
    std::vector<int>  selectedChannels { 0, 1 };
    juce::SpinLock    channelLock;
    int               deviceChannelCount = 2;

public:
    void setSelectedChannels (std::vector<int> chans)
    {
        juce::SpinLock::ScopedLockType sl (channelLock);
        selectedChannels = std::move (chans);
    }
    std::vector<int> getSelectedChannels() const
    {
        juce::SpinLock::ScopedLockType sl (channelLock);
        return selectedChannels;
    }
    int getDeviceChannelCount() const { return deviceChannelCount; }
    /** v0.0.963 — see AudioOutDeviceNode::copySelectedChannels. */
    int copySelectedChannels (int* dst, int maxCount) const
    {
        juce::SpinLock::ScopedLockType sl (channelLock);
        const int n = juce::jmin (maxCount, (int) selectedChannels.size());
        for (int i = 0; i < n; ++i) dst[i] = selectedChannels[(size_t) i];
        return n;
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioInDeviceNode)
};

// ─────────────────────────────────────────────────────────────────────────────
/**
 * AudioDeviceManager
 *
 * Owns a juce::AudioDeviceManager shared between all audio device nodes.
 * Handles device open/close and persists selections.
 */
class AudioDeviceManager
{
public:
    AudioDeviceManager();

    void storeSelection (const juce::String& nodeId,
                         const juce::String& deviceName)
    {
        selections[nodeId] = deviceName;
    }

    juce::String getSelection (const juce::String& nodeId) const
    {
        auto it = selections.find (nodeId);
        return it != selections.end() ? it->second : juce::String{};
    }

    bool applyToGraph (const juce::String& nodeId,
                       const juce::String& deviceName,
                       ProcessingGraph& graph);

    /** v0.0.915 (Side finding 1, 2026-09-27) — the host's current rate/block,
     *  set by PatchyProcessor::rebuildProcessingGraph() before device
     *  selections are applied. Fresh opens use it, and transferred devices
     *  are reconfigured to it when it changes (host buffer/rate change). */
    void setTargetAudioConfig (double sampleRate, int blockSize)
    {
        targetSampleRate = sampleRate;
        targetBlockSize  = blockSize;
    }

    void applyDeviceSelections (ProcessingGraph& graph);

    void setDevice (const juce::String& nodeId,
                    const juce::String& deviceName,
                    ProcessingGraph& graph)
    {
        storeSelection (nodeId, deviceName);
        applyToGraph   (nodeId, deviceName, graph);
    }

    /** Store and apply a channel selection for an audio device node.
     *  Returns the new deviceChannelCount so the caller can validate. */
    void storeChannelSelection (const juce::String& nodeId, const std::vector<int>& channels)
    {
        channelSelections[nodeId] = channels;
    }

    void setAudioDeviceChannels (const juce::String& nodeId,
                                  const std::vector<int>& channels,
                                  ProcessingGraph& graph)
    {
        channelSelections[nodeId] = channels;
        applyChannelsToGraph (nodeId, channels, graph);
    }

    void applyChannelsToGraph (const juce::String& nodeId,
                                const std::vector<int>& channels,
                                ProcessingGraph& graph);

    void applyAllChannelSelections (ProcessingGraph& graph);

    const std::vector<int>* getChannelSelection (const juce::String& nodeId) const
    {
        auto it = channelSelections.find (nodeId);
        return it != channelSelections.end() ? &it->second : nullptr;
    }

    static juce::var getAvailableDevicesVar (bool isStandalone = true);

    /** Root-cause fix, 2026-09-11 — see this class's own outputManagers/
     *  inputManagers members below for the full story. Lazily creates and
     *  returns THIS specific node's own, independent juce::AudioDeviceManager
     *  — never a single, application-wide shared one. */
    // v0.0.961 — keyed by DEVICE NAME (was: node id): one shared connection
    // per device and direction, every node on it a callback of that manager
    juce::AudioDeviceManager& getOrCreateOutputManager (const juce::String& deviceName)
    {
        return getOrCreateManager (outputManagers, deviceName, 0, 2);
    }
    juce::AudioDeviceManager& getOrCreateInputManager (const juce::String& deviceName)
    {
        return getOrCreateManager (inputManagers, deviceName, 2, 0);
    }

    /** Closes and discards the per-node manager (and whatever real hardware
     *  device it may still hold open) for any nodeId whose own node no
     *  longer exists in the given (already fully rebuilt) graph — called
     *  once per rebuild, right after applyDeviceSelections(), so it only
     *  ever runs once the new graph's own node list is final and accurate.
     *  Without this, a genuinely deleted node's own device would otherwise
     *  stay open forever — unlike the lightweight, harmless string/int
     *  entries left behind in selections/channelSelections above (which
     *  this method deliberately leaves untouched, matching that existing,
     *  established, accepted-as-harmless pattern), an abandoned
     *  juce::AudioDeviceManager can hold a real, exclusive hardware
     *  connection, blocking every other node or application from using
     *  that same device even though the user has already deleted the node
     *  that opened it. */
    void pruneDeletedNodeManagers (ProcessingGraph& graph, ProcessingGraph* other = nullptr);   // v0.0.961 — per device; `other` = a graph still holding nodes (pending / current)

private:
    // v0.0.922 — handed to nodes set to "DAW" (their openDevice() returns
    // before using it). NEVER initialised, so it never opens a device.
    juce::AudioDeviceManager dawPlaceholderManager;

    juce::AudioDeviceManager& getOrCreateManager (
        std::unordered_map<juce::String, std::unique_ptr<juce::AudioDeviceManager>>& managers,
        const juce::String& nodeId, int numInputChannels, int numOutputChannels)
    {
        auto it = managers.find (nodeId);
        if (it != managers.end()) return *it->second;
        auto newManager = std::make_unique<juce::AudioDeviceManager>();
        // Fix, v0.0.940 (2026-10-17) — initialise with NO channels needed so
        // no device is opened here: (2, 0) / (0, 2) used to open and start the
        // system's DEFAULT input / output at JUCE's default config the moment
        // a new Audio node arrived, before openDevice() switched it to the
        // node's own device — disturbing that default device (often the very
        // one already playing, e.g. BlackHole). Same lesson as v0.0.922's
        // device listing. openDevice() sets explicit channels, which JUCE
        // takes as the channel need (setAudioDeviceSetup).
        juce::ignoreUnused (numInputChannels, numOutputChannels);
        newManager->initialiseWithDefaultDevices (0, 0);
        auto& ref = *newManager;
        managers[nodeId] = std::move (newManager);
        return ref;
    }

    // Root cause of the "last device wins" bug (found and fixed
    // 2026-09-11): every AudioInDeviceNode/AudioOutDeviceNode used to
    // share these same two, single, application-wide juce::AudioDeviceManager
    // instances — a real juce::AudioDeviceManager represents ONE active
    // device connection at a time, so each node's own openDevice() call
    // simply replaced whatever the previous node had already set, with
    // every node's own callback staying registered but all of them then
    // receiving audio from whichever device was opened last. Now one
    // independent manager per node, keyed by nodeId (not by C++ object
    // instance — see transferCallbackTo()'s own comment in this file for
    // why: the map entry must persist stably across a graph rebuild, the
    // same way the old, single, PatchyProcessor-owned managers used to,
    // for that existing transfer mechanism to keep working unchanged).
    std::unordered_map<juce::String, std::unique_ptr<juce::AudioDeviceManager>> outputManagers;
    std::unordered_map<juce::String, std::unique_ptr<juce::AudioDeviceManager>> inputManagers;
    std::unordered_map<juce::String, juce::String>       selections;
    std::unordered_map<juce::String, std::vector<int>>   channelSelections;
    double targetSampleRate = 44100.0;   // v0.0.915 — see setTargetAudioConfig()
    int    targetBlockSize  = 512;
};

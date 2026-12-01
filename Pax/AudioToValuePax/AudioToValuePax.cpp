/**
 * AudioToValuePax — Audio → Value converter (v0.1.0, the Value hub's Audio side)
 *
 * Measures the incoming audio and outputs it as a generic Value (user,
 * 2026-11-30 — modelled on Audio to DMX):
 *
 *   Mode (index 0, the header): 0 LEVEL — the measured level, 0–1
 *                               1 GATE  — 1 when the level reaches
 *                                         Threshold, 0 once it has been
 *                                         below it for Hold ms
 *   Measure (1): 0 RMS · 1 Peak
 *   Sensitivity (2): dB gain on the level (−20…+60) before it's clamped to 0–1
 *   Band (3): 0 whole signal · 1 only Band Low…High (4, 5 Hz) — a band-pass
 *             first (Audio to DMX's / Envelope's filter), e.g. "the kick only"
 *   Damping (6): ms, one-pole, symmetric (Audio to DMX's — not attack /
 *             release: user, 2026-07-27, one knob is easier to dial in)
 *   Threshold (7), Hold (8): GATE only
 *   Output Min / Max (9, 10), Invert (11): what 0 and 1 become
 *   Level (12): read-only, the level after Sensitivity / Damping (0–1)
 *
 * Sends a value only when it changes (LEVEL: by more than 1/1000; GATE: on
 * each open / close), at most once per block. Audio passes through unchanged
 * (the nodeType 2 "1 in / 1 out" workaround, as Audio to DMX).
 * Pitch detection: later, if missed (user).
 */

#include "../PaxAPI.h"
#include <cmath>
#include <cstring>
#include <algorithm>

static constexpr float kTwoPi = 6.283185307f;

struct BandpassFilter   // state-variable, as EnvelopePax / AudioToDmxPax
{
    float low = 0.f, band = 0.f;
    void reset() { low = band = 0.f; }
    float process (float x, float f0, float q, float sampleRate)
    {
        const float w  = 2.f * std::sin (kTwoPi * f0 / (2.f * sampleRate));
        const float hp = x - band / q - low;
        band += w * hp;
        low  += w * band;
        return band;
    }
};

struct AudioToValuePax
{
    float mode = 0.f, measure = 0.f, sensitivityDb = 0.f, band = 0.f, bandLow = 40.f, bandHigh = 150.f,
          dampingMs = 30.f, threshold = 0.3f, holdMs = 50.f, outMin = 0.f, outMax = 1.f, invert = 0.f, level = 0.f;

    double sampleRate = 48000.0;
    BandpassFilter fL, fR;
    float  damped = 0.f, lastSent = -1.f, holdLeft = 0.f;
    bool   gateOpen = false;
    int    lastMode = -1;
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { "Audio to Value", "Patchy Examples", "1.0.0", 2, PAX_API_VERSION, 1, 1, 0, 0 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new AudioToValuePax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<AudioToValuePax*> (i); }
void PAX_prepare (PAX_Instance* i, double sr, int)
{
    auto* a = static_cast<AudioToValuePax*> (i);
    if (sr > 0.0) a->sampleRate = sr;
    a->fL.reset(); a->fR.reset(); a->damped = 0.f;
}

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<AudioToValuePax*> (i);
    if (ctx->audioIn && ctx->audioOut)
        for (int ch = 0; ch < ctx->numChannels; ++ch)
            if (ctx->audioIn[ch] && ctx->audioOut[ch] && ctx->audioIn[ch] != ctx->audioOut[ch])
                std::memcpy (ctx->audioOut[ch], ctx->audioIn[ch], (size_t) ctx->numSamples * sizeof (float));
    if (ctx->midiOutCount)  *ctx->midiOutCount = 0;

    const bool  useBand = a->band >= 0.5f, peak = a->measure >= 0.5f;
    const float lo = std::clamp (a->bandLow, 20.f, 20000.f), hi = std::clamp (std::max (a->bandHigh, lo + 1.f), 21.f, 20000.f);
    const float f0 = std::sqrt (lo * hi), q = f0 / std::max (1.f, hi - lo), sr = (float) a->sampleRate;

    float sumSq = 0.f, pk = 0.f; int count = 0;
    if (ctx->audioIn)
        for (int ch = 0; ch < std::min (ctx->numChannels, 2); ++ch)
        {
            if (! ctx->audioIn[ch]) continue;
            auto& f = ch == 0 ? a->fL : a->fR;
            for (int s = 0; s < ctx->numSamples; ++s)
            {
                float v = ctx->audioIn[ch][s];
                if (useBand) v = f.process (v, f0, q, sr);
                sumSq += v * v; pk = std::max (pk, std::fabs (v)); ++count;
            }
        }
    const float raw   = peak ? pk : (count > 0 ? std::sqrt (sumSq / (float) count) : 0.f);
    const float level = std::clamp (raw * std::pow (10.f, a->sensitivityDb / 20.f), 0.f, 1.f);

    if (a->dampingMs > 0.1f)
        a->damped += (1.f - std::exp (-(float) ctx->numSamples / (a->dampingMs * 0.001f * sr))) * (level - a->damped);
    else
        a->damped = level;
    a->level = a->damped;

    const int mode = a->mode >= 0.5f ? 1 : 0;
    if (mode != a->lastMode) { a->lastMode = mode; a->lastSent = -1.f; a->gateOpen = false; }

    float n;
    if (mode == 1)
    {
        const float blockMs = 1000.f * (float) ctx->numSamples / sr;
        if (a->damped >= a->threshold) { a->gateOpen = true; a->holdLeft = a->holdMs; }
        else if (a->gateOpen) { a->holdLeft -= blockMs; if (a->holdLeft <= 0.f) a->gateOpen = false; }
        n = a->gateOpen ? 1.f : 0.f;
    }
    else n = a->damped;
    if (a->invert >= 0.5f) n = 1.f - n;
    const float out = a->outMin + n * (a->outMax - a->outMin);

    int written = 0;
    const bool changed = a->lastSent < -0.5f || (mode == 1 ? out != a->lastSent : std::fabs (out - a->lastSent) > 0.001f * std::max (1.f, std::fabs (a->outMax - a->outMin)));
    if (changed && ctx->valuesOut && ctx->valueMaxCount > 0)
    {
        PAX_Value& v = ctx->valuesOut[written++];
        v = {};
        v.type = PAX_TYPE_GENERIC; v.dataType = PAX_DATA_FLOAT; v.value = out; v.portIndex = 0;
        a->lastSent = out;
    }
    if (ctx->valueOutCount) *ctx->valueOutCount = written;
}

int PAX_getParameterCount (PAX_Instance*) { return 13; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    struct P { const char* n; float mn, mx, def, st; };
    static const P p[13] = {
        { "Mode", 0, 1, 0, 1 }, { "Measure", 0, 1, 0, 1 }, { "Sensitivity", -20, 60, 0, 0 },
        { "Band", 0, 1, 0, 1 }, { "Band Low", 20, 20000, 40, 1 }, { "Band High", 20, 20000, 150, 1 },
        { "Damping", 0, 500, 30, 0 }, { "Threshold", 0, 1, 0.3f, 0 }, { "Hold", 0, 2000, 50, 0 },
        { "Output Min", -1000, 1000, 0, 0 }, { "Output Max", -1000, 1000, 1, 0 }, { "Invert", 0, 1, 0, 1 },
        { "Level", 0, 1, 0, 0 } };
    if (index < 0 || index >= 13) return;
    info->name = p[index].n; info->minValue = p[index].mn; info->maxValue = p[index].mx;
    info->defaultValue = p[index].def; info->step = p[index].st;
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* a = static_cast<AudioToValuePax*> (i);
    const float* f[13] = { &a->mode, &a->measure, &a->sensitivityDb, &a->band, &a->bandLow, &a->bandHigh, &a->dampingMs,
                           &a->threshold, &a->holdMs, &a->outMin, &a->outMax, &a->invert, &a->level };
    return index >= 0 && index < 13 ? *f[index] : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<AudioToValuePax*> (i);
    switch (index)
    {
        case 0: a->mode = v >= 0.5f ? 1.f : 0.f; break;
        case 1: a->measure = v >= 0.5f ? 1.f : 0.f; break;
        case 2: a->sensitivityDb = std::clamp (v, -20.f, 60.f); break;
        case 3: a->band = v >= 0.5f ? 1.f : 0.f; break;
        case 4: a->bandLow = std::clamp (v, 20.f, 20000.f); break;
        case 5: a->bandHigh = std::clamp (v, 20.f, 20000.f); break;
        case 6: a->dampingMs = std::clamp (v, 0.f, 500.f); break;
        case 7: a->threshold = std::clamp (v, 0.f, 1.f); break;
        case 8: a->holdMs = std::clamp (v, 0.f, 2000.f); break;
        case 9: a->outMin = v; break;
        case 10: a->outMax = v; break;
        case 11: a->invert = v >= 0.5f ? 1.f : 0.f; break;
        case 12: a->level = v; break;   // read-only, restored on rebuild
        default: break;
    }
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 12 ? 1 : 0; }
int PAX_getValueOutputCount() { return 1; }   // generic Value

} // extern "C"

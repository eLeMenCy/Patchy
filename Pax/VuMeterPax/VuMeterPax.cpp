/**
 * VuMeterPax — a small, light level meter (v0.1.8)
 *
 * User (2026-12-09): "a stand-alone VU meter in its simplest form" — Audio in
 * straight to Audio out, two controls, a green → red bar graph; small enough
 * to sit anywhere, wraps included (the Audio Monitor is the big one).
 *
 *   0 Mode         the header: 0 STEREO (two bars) · 1 LEFT · 2 RIGHT (one
 *                  bar — a Stereo Splitter's outputs into two meters)
 *   1 Sensitivity  dB gain on the reading (−24…+24, default 0)
 *   2 Damping      ms, the RMS window (one-pole on the squared signal —
 *                  "VU-like" around 300 ms; default 300)
 *   3 / 4 Level L / R   read-only: the RMS level × Sensitivity (linear,
 *                  1 = full scale), what the UI draws; R is 0 in a mono mode
 *
 * RMS only (user). The peak-hold mark (a thin line that falls back after a
 * second) is drawn by the UI from these levels. Audio passes through
 * unchanged (the nodeType 2 "1 in / 1 out" convention, as Audio to Value).
 */

#include "../PaxAPI.h"
#include <algorithm>
#include <cmath>
#include <cstring>

struct VuMeterPax
{
    float mode = 0.f, sensitivityDb = 0.f, dampingMs = 300.f, levelL = 0.f, levelR = 0.f;
    double sampleRate = 48000.0;
    float msL = 0.f, msR = 0.f;   // mean squares, smoothed
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { "VU Meter", "Patchy Examples", "1.0.0", 2, PAX_API_VERSION, 1, 1, 0, 0 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new VuMeterPax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<VuMeterPax*> (i); }
void PAX_prepare (PAX_Instance* i, double sr, int) { if (sr > 0.0) static_cast<VuMeterPax*> (i)->sampleRate = sr; }

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<VuMeterPax*> (i);
    if (ctx->midiOutCount)  *ctx->midiOutCount = 0;
    if (ctx->valueOutCount) *ctx->valueOutCount = 0;
    const int n = ctx->numSamples, chs = ctx->numChannels;

    // pass the audio through
    if (ctx->audioOut)
        for (int ch = 0; ch < chs; ++ch)
            if (ctx->audioOut[ch])
            {
                const float* in = ctx->audioIn ? ctx->audioIn[ch] : nullptr;
                if (in && in != ctx->audioOut[ch]) std::memcpy (ctx->audioOut[ch], in, (size_t) n * sizeof (float));
                else if (! in) std::memset (ctx->audioOut[ch], 0, (size_t) n * sizeof (float));
            }

    const float* L = ctx->audioIn && chs > 0 ? ctx->audioIn[0] : nullptr;
    const float* R = ctx->audioIn && chs > 1 ? ctx->audioIn[1] : L;   // mono source: R = L
    const float coef = 1.f - std::exp (-1.f / (std::max (1.f, a->dampingMs) * 0.001f * (float) a->sampleRate));
    for (int s = 0; s < n; ++s)
    {
        const float l = L ? L[s] : 0.f, r = R ? R[s] : 0.f;
        a->msL += coef * (l * l - a->msL);
        a->msR += coef * (r * r - a->msR);
    }
    if (a->msL < 1.0e-12f) a->msL = 0.f;   // no denormals
    if (a->msR < 1.0e-12f) a->msR = 0.f;

    const float gain = std::pow (10.f, a->sensitivityDb / 20.f);
    const int   m    = (int) std::lround (a->mode);
    const float rmsL = std::sqrt (a->msL) * gain, rmsR = std::sqrt (a->msR) * gain;
    a->levelL = m == 2 ? rmsR : rmsL;          // one bar: the chosen side
    a->levelR = m == 0 ? rmsR : 0.f;
}

int PAX_getParameterCount (PAX_Instance*) { return 5; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    struct P { const char* n; float mn, mx, def, st; };
    static const P p[5] = {
        { "Mode", 0, 2, 0, 1 }, { "Sensitivity", -24, 24, 0, 0 }, { "Damping", 10, 2000, 300, 0 },
        { "Level L", 0, 4, 0, 0 }, { "Level R", 0, 4, 0, 0 } };
    if (index < 0 || index >= 5) return;
    info->name = p[index].n; info->minValue = p[index].mn; info->maxValue = p[index].mx;
    info->defaultValue = p[index].def; info->step = p[index].st;
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* a = static_cast<VuMeterPax*> (i);
    const float* f[5] = { &a->mode, &a->sensitivityDb, &a->dampingMs, &a->levelL, &a->levelR };
    return index >= 0 && index < 5 ? *f[index] : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<VuMeterPax*> (i);
    switch (index)
    {
        case 0: a->mode = std::clamp (std::round (v), 0.f, 2.f); break;
        case 1: a->sensitivityDb = std::clamp (v, -24.f, 24.f); break;
        case 2: a->dampingMs = std::clamp (v, 10.f, 2000.f); break;
        default: break;   // 3 / 4: read-only, recomputed every block
    }
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index >= 3 ? 1 : 0; }

} // extern "C"

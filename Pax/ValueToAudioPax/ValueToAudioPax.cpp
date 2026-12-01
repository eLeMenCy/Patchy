/**
 * ValueToAudioPax — Value → Audio converter (v0.1.0, the Value hub's Audio side)
 *
 * A VCA: the audio input, its volume set by a generic Value in.
 *
 *   Input Min / Max (0, 1), Invert (2): the incoming value mapped to 0–1
 *   Gain Min / Max (3, 4): what 0 and 1 become (0 = silent, 1 = unchanged,
 *     up to 2 = +6 dB)
 *   Slew (5): ms, one-pole smoothing towards a new gain, per sample — no
 *     zipper noise (default 10 ms)
 *   Out (6): read-only, the current gain
 *
 * Starts closed: the gain starts at 0 and, until the first value arrives,
 * heads for Gain Min (default 0 → silent).
 *
 * History: built with a CV mode too (the value as a steady signal); removed
 * the next day (user, 2026-12-01) — CV is a control voltage, not audio, and a
 * mode switch by mistake put a full-scale DC level on the speakers. A
 * separate Value to CV Pax may come later (roadmap); Audio Out's DC block
 * stays as the speaker safety for it.
 */

#include "../PaxAPI.h"
#include <cmath>
#include <cstring>
#include <algorithm>

struct ValueToAudioPax
{
    float inMin = 0.f, inMax = 1.f, invert = 0.f, gainMin = 0.f, gainMax = 1.f, slewMs = 10.f, out = 0.f;
    double sampleRate = 48000.0;
    float  target = 0.f, current = 0.f;
    bool   haveValue = false;
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { "Value to Audio", "Patchy Examples", "1.1.0", 2, PAX_API_VERSION, 1, 1, 0, 0 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new ValueToAudioPax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<ValueToAudioPax*> (i); }
void PAX_prepare (PAX_Instance* i, double sr, int) { if (sr > 0.0) static_cast<ValueToAudioPax*> (i)->sampleRate = sr; }

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<ValueToAudioPax*> (i);
    if (ctx->midiOutCount)  *ctx->midiOutCount = 0;
    if (ctx->valueOutCount) *ctx->valueOutCount = 0;

    if (ctx->valuesIn && ctx->valueInCount > 0)
    {
        const float v = ctx->valuesIn[ctx->valueInCount - 1].value;
        const float r = a->inMax - a->inMin;
        float n = r != 0.f ? std::clamp ((v - a->inMin) / r, 0.f, 1.f) : 0.f;
        if (a->invert >= 0.5f) n = 1.f - n;
        a->target = a->gainMin + n * (a->gainMax - a->gainMin);
        a->haveValue = true;
    }
    if (! a->haveValue) a->target = a->gainMin;

    const float tgt  = std::clamp (a->target, 0.f, 2.f);
    const float coef = a->slewMs > 0.05f ? 1.f - std::exp (-1.f / (a->slewMs * 0.001f * (float) a->sampleRate)) : 1.f;

    if (! ctx->audioOut) return;
    for (int s = 0; s < ctx->numSamples; ++s)
    {
        a->current += coef * (tgt - a->current);
        for (int ch = 0; ch < ctx->numChannels; ++ch)
        {
            if (! ctx->audioOut[ch]) continue;
            const float in = (ctx->audioIn && ctx->audioIn[ch]) ? ctx->audioIn[ch][s] : 0.f;
            ctx->audioOut[ch][s] = in * a->current;
        }
    }
    a->out = a->current;
}

int PAX_getParameterCount (PAX_Instance*) { return 7; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    struct P { const char* n; float mn, mx, def, st; };
    static const P p[7] = {
        { "Input Min", -1000, 1000, 0, 0 }, { "Input Max", -1000, 1000, 1, 0 }, { "Invert", 0, 1, 0, 1 },
        { "Gain Min", 0, 2, 0, 0 }, { "Gain Max", 0, 2, 1, 0 }, { "Slew", 0, 1000, 10, 0 }, { "Out", 0, 2, 0, 0 } };
    if (index < 0 || index >= 7) return;
    info->name = p[index].n; info->minValue = p[index].mn; info->maxValue = p[index].mx;
    info->defaultValue = p[index].def; info->step = p[index].st;
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* a = static_cast<ValueToAudioPax*> (i);
    const float* f[7] = { &a->inMin, &a->inMax, &a->invert, &a->gainMin, &a->gainMax, &a->slewMs, &a->out };
    return index >= 0 && index < 7 ? *f[index] : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<ValueToAudioPax*> (i);
    switch (index)
    {
        case 0: a->inMin = v; break;
        case 1: a->inMax = v; break;
        case 2: a->invert = v >= 0.5f ? 1.f : 0.f; break;
        case 3: a->gainMin = std::clamp (v, 0.f, 2.f); break;
        case 4: a->gainMax = std::clamp (v, 0.f, 2.f); break;
        case 5: a->slewMs = std::clamp (v, 0.f, 1000.f); break;
        case 6: a->out = v; break;   // read-only
        default: break;
    }
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 6 ? 1 : 0; }
int PAX_getValueInputCount() { return 1; }   // generic Value

} // extern "C"

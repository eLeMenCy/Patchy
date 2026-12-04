/**
 * DmxToValuePax — DMX → Value converter (v0.1.2, the Value hub's DMX side)
 *
 * One DMX channel of the incoming universe (the DMX frame path,
 * ctx->dmxFrameIn — all 512 channels) → one generic Value. Several channels
 * = several nodes (user, 2026-12-03), like one UDP to Value per prefix.
 *
 *   0 Last (ro)       the raw DMX reading (0–255, or 0–65535 in 16-bit)
 *   1 Resolution      the header: 0 8-bit · 1 16-bit (coarse = Channel,
 *                     fine = Channel + 1 — moving heads' pan / tilt)
 *   2 Channel         1–512 (16-bit: up to 511)
 *   3 / 4 Input Min / Max   raw steps (defaults 0–255; the hub rescales
 *                     them × / ÷ 257 when the resolution changes)
 *   5 / 6 Output Min / Max  (defaults 0–1: a normalised value, as MIDI to
 *                     Value's 0–127 → 0–1)
 *   7 Invert
 *   8 Learn           armed by the UI's Learn button; always reads 0, so
 *                     it's never saved (a project can't load armed)
 *
 * Sends on change only: frames arrive continuously (~86 / s), the same
 * reading isn't sent again (a parameter change sends the new mapping).
 *
 * Learn: armed, the first frame is the reference; the first channel that
 * then moves by ≥ 8 steps (the largest move wins) becomes Channel, and
 * Learn disarms. Channel is live-synced (PAX_isParameterLiveSynced): the
 * host saves the new channel and pushes it to the UI.
 *
 * The DMX In node's own Value mirror (channel 1 / 255, for the port glow)
 * arrives at the value input too; it's ignored — the frame is the payload.
 */

#include "../PaxAPI.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

// v0.1.3 — also built as Art-Net to Value (ArtNetToValuePax.cpp defines
// PAX_ARTNET and includes this file — user: one source, a fix fixes both).
// The Art-Net build declares an Art-Net input; the host hands it the
// Art-Net frame through ctx->dmxFrameIn. No universe filter here: the
// Art-Net In node already filters (user).
#ifndef PAX_ARTNET
 #define PAX_ARTNET 0
#endif

struct DmxToValuePax
{
    float last = 0.f, resolution = 0.f, channel = 1.f, inMin = 0.f, inMax = 255.f,
          outMin = 0.f, outMax = 1.f, invert = 0.f, learn = 0.f;

    bool  haveSent = false;
    float lastRaw = -1.f;
    // learn
    bool  haveRef = false;
    std::array<uint8_t, 512> ref {};
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { PAX_ARTNET ? "Art-Net to Value" : "DMX to Value", "Patchy Examples", "1.0.0", 4, PAX_API_VERSION, 0, 0, 0, 0 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new DmxToValuePax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<DmxToValuePax*> (i); }
void PAX_prepare (PAX_Instance*, double, int) {}

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<DmxToValuePax*> (i);
    if (ctx->midiOutCount)  *ctx->midiOutCount = 0;
    if (ctx->valueOutCount) *ctx->valueOutCount = 0;
    if (! ctx->dmxFrameIn || ! ctx->dmxFrameInValid) return;
    const uint8_t* f = ctx->dmxFrameIn;

    if (a->learn >= 0.5f)
    {
        if (! a->haveRef) { std::copy (f, f + 512, a->ref.begin()); a->haveRef = true; }
        else
        {
            int best = -1, bestMove = 7;
            for (int c = 0; c < 512; ++c)
            {
                const int mv = std::abs ((int) f[c] - (int) a->ref[(size_t) c]);
                if (mv > bestMove) { bestMove = mv; best = c; }
            }
            if (best >= 0)
            {
                const bool wide = a->resolution >= 0.5f;
                a->channel  = (float) std::min (best + 1, wide ? 511 : 512);
                a->learn    = 0.f;
                a->haveRef  = false;
                a->haveSent = false;
            }
        }
    }

    const bool wide = a->resolution >= 0.5f;
    const int  ch   = std::clamp ((int) std::lround (a->channel), 1, wide ? 511 : 512) - 1;
    const float raw = wide ? (float) (f[ch] * 256 + f[ch + 1]) : (float) f[ch];
    if (a->haveSent && raw == a->lastRaw) return;

    const float range = a->inMax - a->inMin;
    float n = range != 0.f ? (raw - a->inMin) / range : 0.f;
    if (a->invert >= 0.5f) n = 1.f - n;

    if (ctx->valuesOut && ctx->valueMaxCount > 0)
    {
        PAX_Value out {};
        out.type     = PAX_TYPE_GENERIC;
        out.dataType = PAX_DATA_FLOAT;
        out.value    = a->outMin + n * (a->outMax - a->outMin);
        ctx->valuesOut[0] = out;
        if (ctx->valueOutCount) *ctx->valueOutCount = 1;
        a->last = raw; a->lastRaw = raw; a->haveSent = true;
    }
}

int PAX_getParameterCount (PAX_Instance*) { return 9; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    struct P { const char* n; float mn, mx, def, st; };
    static const P p[9] = {
        { "Last", 0, 65535, 0, 1 }, { "Resolution", 0, 1, 0, 1 }, { "Channel", 1, 512, 1, 1 },
        { "Input Min", 0, 65535, 0, 0 }, { "Input Max", 0, 65535, 255, 0 },
        { "Output Min", -1e6f, 1e6f, 0, 0 }, { "Output Max", -1e6f, 1e6f, 1, 0 }, { "Invert", 0, 1, 0, 1 },
        { "Learn", 0, 1, 0, 1 } };
    if (index < 0 || index >= 9) return;
    info->name = p[index].n; info->minValue = p[index].mn; info->maxValue = p[index].mx;
    info->defaultValue = p[index].def; info->step = p[index].st;
}

static float* slot (DmxToValuePax* a, int index)
{
    float* f[9] = { &a->last, &a->resolution, &a->channel, &a->inMin, &a->inMax,
                    &a->outMin, &a->outMax, &a->invert, &a->learn };
    return index >= 0 && index < 9 ? f[index] : nullptr;
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    if (index == 8) return 0.f;   // Learn: never saved
    auto* f = slot (static_cast<DmxToValuePax*> (i), index);
    return f ? *f : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<DmxToValuePax*> (i);
    auto* f = slot (a, index);
    if (! f) return;
    switch (index)
    {
        case 1: case 7: case 8: v = v >= 0.5f ? 1.f : 0.f; break;
        case 2: v = std::clamp (std::round (v), 1.f, 512.f); break;
        default: break;   // 0 Last: restored on rebuild
    }
    *f = v;
    if (index == 8) a->haveRef = false;   // (re)armed: a fresh reference frame
    if (index >= 1 && index <= 7) a->haveSent = false;
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 0 ? 1 : 0; }
int PAX_isParameterLiveSynced (PAX_Instance*, int index) { return index == 2 ? 1 : 0; }   // Channel, after Learn

int PAX_getValueInputCount()  { return 1; }
int PAX_getValueOutputCount() { return 1; }
int PAX_getValueInputType (int portIndex) { return portIndex == 0 ? (PAX_ARTNET ? PAX_VALUETYPE_ARTNET : PAX_VALUETYPE_DMX) : PAX_VALUETYPE_GENERIC; }

} // extern "C"

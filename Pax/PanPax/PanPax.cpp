/**
 * PanPax — Audio Node Pax (v0.1.21, 2026-12-27)
 *
 * Mono → stereo, with a pan control. Picks a mono signal from its stereo
 * input and places it between left and right.
 *
 * Why (user, 2026-12-27): an Audio In node with a single ticked channel
 * (System 55 on FCA Ch 3) carries it on the LEFT side of the stereo pair
 * only — an Audio Monitor in stack mode showed it in the top half. The
 * input node stays a pure source (no processing there); this node turns
 * the mono signal into a centred / panned one, anywhere in the graph.
 *
 * Parameters:
 *   Input — 0 = L only (default: a single-channel Audio In puts it there),
 *           1 = R only, 2 = L+R summed (fold a stereo source to mono, -6 dB)
 *   Pan   — -1 (left) … 0 (centre, default) … +1 (right). Balance law,
 *           same as the Splitter: at centre the signal is at unity on BOTH
 *           sides (what you'd expect to see on a monitor); towards one side
 *           the other side fades out, the near side stays at unity.
 *   Gain changes are ramped over the block (no zipper noise).
 *
 * Bypass (node switched off): the stereo input passes through unchanged.
 *
 * Build:
 *   macOS:  clang++ -std=c++20 -shared -fPIC PanPax.cpp -o PanPax.dylib
 *   Linux:  g++     -std=c++20 -shared -fPIC PanPax.cpp -o PanPax.so
 *   Win:    cl /std:c++20 /LD PanPax.cpp /Fe:PanPax.dll
 */

#include "../PaxAPI.h"
#include <algorithm>
#include <cmath>

struct PanPax
{
    int   input = 0;        // 0 = L, 1 = R, 2 = L+R
    float pan   = 0.0f;     // -1 … +1
    float lastL = 1.0f, lastR = 1.0f;   // gains of the previous block (ramp start)

    void gains (float& l, float& r) const
    {
        l = std::min (1.0f, 1.0f - pan);
        r = std::min (1.0f, 1.0f + pan);
    }
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d {
        "Pan",             // name
        "Patchy Examples", // vendor
        "1.0.0",           // version
        2,                 // nodeType: Audio
        PAX_API_VERSION,   // apiVersion
        1,                 // audioInputs:  1 stereo in
        1,                 // audioOutputs: 1 stereo out
        0,                 // midiInputs
        0                  // midiOutputs
    };
    return &d;
}

PAX_Instance* PAX_create()           { return new PanPax(); }
void PAX_destroy (PAX_Instance* i)   { delete static_cast<PanPax*> (i); }
void PAX_prepare (PAX_Instance*, double, int) {}

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    if (! ctx->audioIn || ! ctx->audioOut || ctx->numChannels < 2) return;
    auto* p = static_cast<PanPax*> (i);

    const float* inL  = ctx->audioIn[0];
    const float* inR  = ctx->audioIn[1];
    float*       outL = ctx->audioOut[0];
    float*       outR = ctx->audioOut[1];
    if (! outL || ! outR) return;

    float gl, gr;
    p->gains (gl, gr);
    const int   n  = ctx->numSamples;
    const float dl = n > 0 ? (gl - p->lastL) / (float) n : 0.0f;
    const float dr = n > 0 ? (gr - p->lastR) / (float) n : 0.0f;

    for (int s = 0; s < n; ++s)
    {
        const float l = inL ? inL[s] : 0.0f;
        const float r = inR ? inR[s] : 0.0f;
        const float mono = p->input == 1 ? r : p->input == 2 ? 0.5f * (l + r) : l;
        outL[s] = mono * (p->lastL + dl * (float) (s + 1));
        outR[s] = mono * (p->lastR + dr * (float) (s + 1));
    }
    p->lastL = gl;
    p->lastR = gr;
}

int PAX_getParameterCount (PAX_Instance*) { return 2; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    if (index == 0)
    {
        info->name = "Input"; info->minValue = 0.0f; info->maxValue = 2.0f;
        info->defaultValue = 0.0f; info->step = 1.0f;          // L / R / L+R
    }
    else if (index == 1)
    {
        info->name = "Pan"; info->minValue = -1.0f; info->maxValue = 1.0f;
        info->defaultValue = 0.0f; info->step = 0.0f;          // continuous
    }
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* p = static_cast<PanPax*> (i);
    return index == 0 ? (float) p->input : index == 1 ? p->pan : 0.0f;
}

void PAX_setParameter (PAX_Instance* i, int index, float value)
{
    auto* p = static_cast<PanPax*> (i);
    if (index == 0)      p->input = std::clamp ((int) std::lround (value), 0, 2);
    else if (index == 1) p->pan   = std::clamp (value, -1.0f, 1.0f);
}

// Disabled = bypass: the stereo input passes through unchanged.
int PAX_getAudioPassthroughInput (PAX_Instance*, int outputIndex)
{
    return outputIndex == 0 ? 0 : -1;
}

} // extern "C"

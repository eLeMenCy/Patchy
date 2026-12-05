/**
 * DmxToArtNetPax — DMX → Art-Net bridge (v0.1.4)
 *
 * DMX and Art-Net ports can't be wired together (strict port types), yet both
 * carry the same 512-channel universe. The bridge passes the whole universe
 * as-is, channel n → channel n (user, 2026-12-05: "A" — a patch with
 * offset / count only if missed later).
 *
 * One source, two builds (as the Value hub's DMX / Art-Net pairs): this file
 * is DMX → Art-Net; ArtNetToDmxPax.cpp defines PAX_TO_DMX and includes it.
 * The host does the rest (v0.1.3, no API change): a Pax whose first value
 * input is Art-Net reads the Art-Net frame as ctx->dmxFrameIn; one whose
 * first value output is Art-Net has its ctx->dmxFrameOut sent as Art-Net,
 * universe = the key of its value mirror.
 *
 *   0 Active (ro)   channels above 0 in the universe passing through
 *                   ("x / 512" — user: a readout to see data flowing)
 *   1 Universe      DMX → Art-Net only: the frame's tag (default 0), so it
 *                   merges with other sources of that universe before an
 *                   Art-Net Out (which sends on its own universe). Art-Net →
 *                   DMX has no filter: the Art-Net In decides (user).
 *
 * The value mirror (port 0, every frame): type DMX, key = the universe,
 * value = the busiest channel / 255 — what the DMX / Art-Net port and wire
 * glow read.
 */

#include "../PaxAPI.h"
#include <algorithm>
#include <cmath>

#ifndef PAX_TO_DMX
 #define PAX_TO_DMX 0
#endif
static constexpr int kParams = PAX_TO_DMX ? 1 : 2;

struct BridgePax
{
    float active = 0.f, universe = 0.f;
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { PAX_TO_DMX ? "Art-Net to DMX" : "DMX to Art-Net", "Patchy Examples", "1.0.0", 4,
                              PAX_API_VERSION, 0, 0, 0, 0 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new BridgePax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<BridgePax*> (i); }
void PAX_prepare (PAX_Instance*, double, int) {}

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<BridgePax*> (i);
    if (ctx->midiOutCount)  *ctx->midiOutCount = 0;
    if (ctx->valueOutCount) *ctx->valueOutCount = 0;
    if (! ctx->dmxFrameIn || ! ctx->dmxFrameInValid || ! ctx->dmxFrameOut || ! ctx->dmxFrameOutValid)
    {
        a->active = 0.f;
        return;
    }

    int count = 0, peak = 0;
    for (int c = 0; c < 512; ++c)
    {
        const uint8_t b = ctx->dmxFrameIn[c];
        ctx->dmxFrameOut[c] = b;
        if (b) { ++count; peak = std::max (peak, (int) b); }
    }
    *ctx->dmxFrameOutValid = true;
    a->active = (float) count;

    if (ctx->valuesOut && ctx->valueMaxCount > 0)
    {
        PAX_Value m {};
        m.type      = PAX_TYPE_DMX;
        m.dataType  = PAX_DATA_FLOAT;
        m.portIndex = 0;
        m.key       = (uint32_t) a->universe;
        m.value     = (float) peak / 255.f;
        ctx->valuesOut[0] = m;
        if (ctx->valueOutCount) *ctx->valueOutCount = 1;
    }
}

int PAX_getParameterCount (PAX_Instance*) { return kParams; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    if (index == 0) { info->name = "Active";   info->minValue = 0; info->maxValue = 512;   info->defaultValue = 0; info->step = 1; }
    if (index == 1 && ! PAX_TO_DMX)
                    { info->name = "Universe"; info->minValue = 0; info->maxValue = 32767; info->defaultValue = 0; info->step = 1; }
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* a = static_cast<BridgePax*> (i);
    return index == 0 ? a->active : index == 1 ? a->universe : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<BridgePax*> (i);
    if (index == 1) a->universe = std::clamp (std::round (v), 0.f, 32767.f);
    // 0 Active: read-only (restored on rebuild — recomputed by the next frame)
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 0 ? 1 : 0; }

int PAX_getValueInputCount()  { return 1; }
int PAX_getValueOutputCount() { return 1; }
int PAX_getValueInputType  (int p) { return p == 0 ? (PAX_TO_DMX ? PAX_VALUETYPE_ARTNET : PAX_VALUETYPE_DMX) : PAX_VALUETYPE_GENERIC; }
int PAX_getValueOutputType (int p) { return p == 0 ? (PAX_TO_DMX ? PAX_VALUETYPE_DMX : PAX_VALUETYPE_ARTNET) : PAX_VALUETYPE_GENERIC; }

} // extern "C"

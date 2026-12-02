/**
 * ValueToUdpPax — Value → UDP converter (v0.1.1, the Value hub's UDP side)
 *
 * Any generic Value in → a UDP datagram, to a UDP Out node. The payload's
 * shape mirrors UDP to Value (user, 2026-12-02):
 *
 *   Format (0, the header): 0 Text · 1 Float · 2 Int
 *     Text  — "prefix value" + Terminator (10: none · \n · ; · ;\n — the
 *             last for Pd / Max's FUDI), Decimals (9, 0–6).
 *     Float — 32-bit IEEE, Byte Order (11) big / little endian.
 *     Int   — the mapped value rounded, 8 / 16 / 32 bits (Int Size, 12),
 *             two's complement when negative, Byte Order.
 *   Prefix (text parameter 0, Text only): e.g. "cc7" → "cc7 0.500". Empty =
 *     the number alone.
 *   Parameters, as Value to MQTT / OSC: 1 / 2 Input Min / Max · 3 / 4
 *     Output Min / Max · 5 Invert · 6 On change only · 7 Max rate (/s, 0 = no
 *     limit; the latest held-back value goes as soon as allowed) · 8 Last
 *     sent (ro).
 *
 * The datagram goes out as raw bytes (PAX_DATA_BLOB); the UDP Out node
 * decides where (host, port).
 */

#include "../PaxAPI.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

static const int kIntBytes[3] = { 1, 2, 4 };   // Int Size 0 / 1 / 2

struct ValueToUdpPax
{
    float format = 0.f, inMin = 0.f, inMax = 1.f, outMin = 0.f, outMax = 1.f, invert = 0.f,
          onChange = 1.f, maxRate = 50.f, lastSent = 0.f, decimals = 3.f, terminator = 0.f, order = 0.f, intSize = 0.f;
    char  prefix[32] = { 0 };

    double sampleRate = 48000.0, sinceSend = 1e9;
    bool   pending = false, haveSent = false;
    float  pendingIn = 0.f, lastOut = 0.f;
    int    lastFormat = -1;
};

// The payload for v; returns its length.
static int encode (const ValueToUdpPax& a, float v, uint8_t* d, int cap)
{
    const int fmt = std::clamp ((int) std::lround (a.format), 0, 2);
    if (fmt == 0)
    {
        static const char* terms[4] = { "", "\n", ";", ";\n" };
        const int dec = std::clamp ((int) std::lround (a.decimals), 0, 6);
        char buf[96];
        const int n = std::snprintf (buf, sizeof buf, "%s%s%.*f%s", a.prefix, a.prefix[0] ? " " : "", dec, (double) v,
                                     terms[std::clamp ((int) std::lround (a.terminator), 0, 3)]);
        const int len = std::clamp (n, 0, cap);
        std::memcpy (d, buf, (size_t) len);
        return len;
    }
    const int size = fmt == 1 ? 4 : kIntBytes[std::clamp ((int) std::lround (a.intSize), 0, 2)];
    uint32_t u;
    if (fmt == 1) std::memcpy (&u, &v, 4);
    else
    {
        const double lo = -std::ldexp (1.0, size * 8 - 1), hi = std::ldexp (1.0, size * 8) - 1.0;
        u = (uint32_t) (int64_t) std::clamp ((double) std::llround (v), lo, hi);
    }
    for (int b = 0; b < size; ++b)   // big-endian; little = reversed
        d[a.order >= 0.5f ? b : size - 1 - b] = (uint8_t) (u >> (8 * b));
    return size;
}

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { "Value to UDP", "Patchy Examples", "1.0.0", 4, PAX_API_VERSION, 0, 0, 0, 0 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new ValueToUdpPax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<ValueToUdpPax*> (i); }
void PAX_prepare (PAX_Instance* i, double sr, int) { if (sr > 0.0) static_cast<ValueToUdpPax*> (i)->sampleRate = sr; }

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<ValueToUdpPax*> (i);
    if (ctx->midiOutCount) *ctx->midiOutCount = 0;
    int written = 0;
    a->sinceSend += (ctx->numSamples > 0 ? ctx->numSamples : 512) / a->sampleRate;

    const int fmt = std::clamp ((int) std::lround (a->format), 0, 2);
    if (fmt != a->lastFormat) { a->lastFormat = fmt; a->haveSent = false; }

    if (ctx->valuesIn && ctx->valueInCount > 0)   // the newest value of this block
    {
        a->pendingIn = ctx->valuesIn[ctx->valueInCount - 1].value;
        a->pending   = true;
    }

    if (a->pending)
    {
        const float range = a->inMax - a->inMin;
        float n = range != 0.f ? (a->pendingIn - a->inMin) / range : 0.f;
        if (a->invert >= 0.5f) n = 1.f - n;
        float v = a->outMin + n * (a->outMax - a->outMin);
        if (fmt == 2) v = (float) std::lround (v);

        if (a->onChange >= 0.5f && a->haveSent && v == a->lastOut)
            a->pending = false;                                   // nothing new to say
        else if (a->maxRate > 0.f && a->sinceSend < 1.0 / a->maxRate)
            ;                                                     // too soon: keep it
        else if (ctx->valuesOut && written < ctx->valueMaxCount)
        {
            PAX_Value& o = ctx->valuesOut[written++];
            o = {};
            o.type     = PAX_TYPE_UDP;
            o.dataType = PAX_DATA_BLOB;
            o.value    = v;
            o.dataSize = (uint16_t) encode (*a, v, o.data, (int) sizeof (o.data));
            a->lastOut = v; a->lastSent = v; a->haveSent = true;
            a->sinceSend = 0.0; a->pending = false;
        }
    }

    if (ctx->valueOutCount) *ctx->valueOutCount = written;
}

int PAX_getParameterCount (PAX_Instance*) { return 13; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    struct P { const char* n; float mn, mx, def, st; };
    static const P p[13] = {
        { "Format", 0, 2, 0, 1 }, { "Input Min", -1e6f, 1e6f, 0, 0 }, { "Input Max", -1e6f, 1e6f, 1, 0 },
        { "Output Min", -1e6f, 1e6f, 0, 0 }, { "Output Max", -1e6f, 1e6f, 1, 0 }, { "Invert", 0, 1, 0, 1 },
        { "On change only", 0, 1, 1, 1 }, { "Max rate", 0, 100, 50, 1 }, { "Last sent", -1e9f, 1e9f, 0, 0 },
        { "Decimals", 0, 6, 3, 1 }, { "Terminator", 0, 3, 0, 1 }, { "Byte Order", 0, 1, 0, 1 }, { "Int Size", 0, 2, 0, 1 } };
    if (index < 0 || index >= 13) return;
    info->name = p[index].n; info->minValue = p[index].mn; info->maxValue = p[index].mx;
    info->defaultValue = p[index].def; info->step = p[index].st;
}

static float* slot (ValueToUdpPax* a, int index)
{
    float* f[13] = { &a->format, &a->inMin, &a->inMax, &a->outMin, &a->outMax, &a->invert, &a->onChange, &a->maxRate,
                     &a->lastSent, &a->decimals, &a->terminator, &a->order, &a->intSize };
    return index >= 0 && index < 13 ? f[index] : nullptr;
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* f = slot (static_cast<ValueToUdpPax*> (i), index);
    return f ? *f : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<ValueToUdpPax*> (i);
    auto* f = slot (a, index);
    if (! f) return;
    switch (index)
    {
        case 0: case 12: v = std::clamp (std::round (v), 0.f, 2.f); break;
        case 5: case 6: case 11: v = v >= 0.5f ? 1.f : 0.f; break;
        case 7:  v = std::clamp (v, 0.f, 100.f); break;
        case 9:  v = std::clamp (std::round (v), 0.f, 6.f); break;
        case 10: v = std::clamp (std::round (v), 0.f, 3.f); break;
        default: break;   // 8 Last sent: restored on rebuild
    }
    *f = v;
    if (index >= 9) a->haveSent = false;   // a new shape: the next value goes out
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 8 ? 1 : 0; }

// ── text parameter: the prefix (Text format) ─────────────────────────────────
int  PAX_getTextParameterCount (PAX_Instance*) { return 1; }
void PAX_getTextParameterInfo (PAX_Instance*, int index, PAX_TextParameterInfo* info)
{
    if (index == 0) { info->name = "Prefix"; info->defaultValue = ""; info->maxLength = 31; }
}
void PAX_setTextParameter (PAX_Instance* i, int index, const char* utf8)
{
    auto* a = static_cast<ValueToUdpPax*> (i);
    if (index != 0) return;
    std::strncpy (a->prefix, utf8 ? utf8 : "", 31);
    a->prefix[31] = 0;
    a->haveSent = false;
}

int PAX_getValueInputCount()  { return 1; }   // generic Value
int PAX_getValueOutputCount() { return 1; }
int PAX_getValueOutputType (int portIndex) { return portIndex == 0 ? PAX_VALUETYPE_UDP : PAX_VALUETYPE_GENERIC; }

} // extern "C"

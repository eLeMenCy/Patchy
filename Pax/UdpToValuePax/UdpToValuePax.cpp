/**
 * UdpToValuePax — UDP → Value converter (v0.1.1, the Value hub's UDP side)
 *
 * UDP has no message format of its own, so the payload's shape is chosen
 * here (user, 2026-12-02):
 *
 *   Format (1, the header): 0 Text · 1 Float · 2 Int
 *     Text  — ASCII numbers, e.g. "0.5", "127\n", "knob1 0.5;", "x=0.3 y=0.4"
 *             (Max / Pd [netsend], Arduino / ESP, Python…). The packet is
 *             cut into fields at spaces, commas, ; = : tabs and line ends;
 *             Field (2) picks the nth field that is a number (1 = the first).
 *     Float — 32-bit IEEE, Byte Order (4) big / little endian, from Byte
 *             Offset (3).
 *     Int   — 8 / 16 / 32 bits (Int Size, 5), Signed (6), Byte Order,
 *             Byte Offset.
 *   Prefix (text parameter 0, Text only): only packets starting with this
 *     word pass — followed by a separator or the end, so "cc7" doesn't take
 *     "cc70 0.5". Several UDP to Value on one port, one per prefix (the
 *     retired UDP Value to MIDI CC's per-packet CC number, done readably).
 *     Empty = every packet.
 *   Parameters: 0 Last (ro, the number read) · 7 / 8 Input Min / Max ·
 *     9 / 10 Output Min / Max · 11 Invert. Linear, not clamped; the defaults
 *     pass the number through.
 *
 * A packet without a matching number is skipped. UDP In passes datagrams of
 * up to 56 bytes (PAX_Value.data); a 4-byte one also arrives as a float, its
 * bytes kept in data[] since v0.1.1.
 */

#include "../PaxAPI.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

static const int kIntBytes[3] = { 1, 2, 4 };   // Int Size 0 / 1 / 2

struct UdpToValuePax
{
    float last = 0.f, format = 0.f, field = 1.f, offset = 0.f, order = 0.f, intSize = 0.f, isSigned = 0.f,
          inMin = 0.f, inMax = 1.f, outMin = 0.f, outMax = 1.f, invert = 0.f;
    char  prefix[64] = { 0 };
};

static bool isSep (char c) { return c == ' ' || c == ',' || c == ';' || c == '=' || c == ':' || c == '\t' || c == '\r' || c == '\n' || c == 0; }

// Text: the nth field (1-based) that is a whole number token, after the prefix.
static bool readText (const UdpToValuePax& a, const char* s, int len, float& out)
{
    int pos = 0;
    const int pl = (int) std::strlen (a.prefix);
    if (pl > 0)
    {
        if (len < pl || std::strncmp (s, a.prefix, (size_t) pl) != 0) return false;
        if (pl < len && ! isSep (s[pl])) return false;     // "cc7" must not take "cc70"
        pos = pl;
    }
    const int want = std::max (1, (int) std::lround (a.field));
    int n = 0;
    while (pos < len)
    {
        while (pos < len && isSep (s[pos])) ++pos;
        const int start = pos;
        while (pos < len && ! isSep (s[pos])) ++pos;
        if (pos == start) break;
        char tok[64] = { 0 };
        std::memcpy (tok, s + start, (size_t) std::min (pos - start, 63));
        char* end = nullptr;
        const float v = std::strtof (tok, &end);
        if (end != tok && *end == 0 && std::isfinite (v) && ++n == want) { out = v; return true; }
    }
    return false;
}

static bool readBinary (const UdpToValuePax& a, const uint8_t* d, int len, float& out)
{
    const int fmt  = (int) std::lround (a.format);
    const int size = fmt == 1 ? 4 : kIntBytes[std::clamp ((int) std::lround (a.intSize), 0, 2)];
    const int off  = std::max (0, (int) std::lround (a.offset));
    if (off + size > len) return false;
    uint32_t u = 0;
    for (int b = 0; b < size; ++b)   // assemble big-endian; little = bytes reversed
        u = (u << 8) | d[off + (a.order >= 0.5f ? size - 1 - b : b)];
    if (fmt == 1) { float f; std::memcpy (&f, &u, 4); if (! std::isfinite (f)) return false; out = f; return true; }
    if (a.isSigned >= 0.5f)
    {
        const int bits = size * 8;
        int64_t s = (int64_t) u;
        if (s & ((int64_t) 1 << (bits - 1))) s -= (int64_t) 1 << bits;
        out = (float) s;
    }
    else out = (float) u;
    return true;
}

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { "UDP to Value", "Patchy Examples", "1.0.0", 4, PAX_API_VERSION, 0, 0, 0, 0 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new UdpToValuePax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<UdpToValuePax*> (i); }
void PAX_prepare (PAX_Instance*, double, int) {}

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<UdpToValuePax*> (i);
    if (ctx->midiOutCount) *ctx->midiOutCount = 0;
    int written = 0;

    if (ctx->valuesIn && ctx->valuesOut)
        for (int k = 0; k < ctx->valueInCount && written < ctx->valueMaxCount; ++k)
        {
            const PAX_Value& in = ctx->valuesIn[k];
            const int len = std::min<int> (in.dataSize, (int) sizeof (in.data));
            float v = 0.f;
            bool ok;
            if ((int) std::lround (a->format) == 0)
                ok = len > 0 && readText (*a, reinterpret_cast<const char*> (in.data), len, v);
            else if (len > 0)
                ok = readBinary (*a, in.data, len, v);
            else
                ok = false;
            if (! ok) continue;

            const float range = a->inMax - a->inMin;
            float n = range != 0.f ? (v - a->inMin) / range : 0.f;
            if (a->invert >= 0.5f) n = 1.f - n;

            PAX_Value out {};
            out.type     = PAX_TYPE_GENERIC;
            out.dataType = PAX_DATA_FLOAT;
            out.value    = a->outMin + n * (a->outMax - a->outMin);
            ctx->valuesOut[written++] = out;
            a->last = v;
        }

    if (ctx->valueOutCount) *ctx->valueOutCount = written;
}

int PAX_getParameterCount (PAX_Instance*) { return 12; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    struct P { const char* n; float mn, mx, def, st; };
    static const P p[12] = {
        { "Last", -1e9f, 1e9f, 0, 0 }, { "Format", 0, 2, 0, 1 }, { "Field", 1, 16, 1, 1 }, { "Byte Offset", 0, 52, 0, 1 },
        { "Byte Order", 0, 1, 0, 1 }, { "Int Size", 0, 2, 0, 1 }, { "Signed", 0, 1, 0, 1 },
        { "Input Min", -1e6f, 1e6f, 0, 0 }, { "Input Max", -1e6f, 1e6f, 1, 0 },
        { "Output Min", -1e6f, 1e6f, 0, 0 }, { "Output Max", -1e6f, 1e6f, 1, 0 }, { "Invert", 0, 1, 0, 1 } };
    if (index < 0 || index >= 12) return;
    info->name = p[index].n; info->minValue = p[index].mn; info->maxValue = p[index].mx;
    info->defaultValue = p[index].def; info->step = p[index].st;
}

static float* slot (UdpToValuePax* a, int index)
{
    float* f[12] = { &a->last, &a->format, &a->field, &a->offset, &a->order, &a->intSize, &a->isSigned,
                     &a->inMin, &a->inMax, &a->outMin, &a->outMax, &a->invert };
    return index >= 0 && index < 12 ? f[index] : nullptr;
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* f = slot (static_cast<UdpToValuePax*> (i), index);
    return f ? *f : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* f = slot (static_cast<UdpToValuePax*> (i), index);
    if (! f) return;
    switch (index)
    {
        case 1: v = std::clamp (std::round (v), 0.f, 2.f);  break;
        case 2: v = std::clamp (std::round (v), 1.f, 16.f); break;
        case 3: v = std::clamp (std::round (v), 0.f, 52.f); break;
        case 5: v = std::clamp (std::round (v), 0.f, 2.f);  break;
        case 4: case 6: case 11: v = v >= 0.5f ? 1.f : 0.f; break;
        default: break;   // 0 Last: restored on rebuild
    }
    *f = v;
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 0 ? 1 : 0; }

// ── text parameter: the prefix filter (Text format) ──────────────────────────
int  PAX_getTextParameterCount (PAX_Instance*) { return 1; }
void PAX_getTextParameterInfo (PAX_Instance*, int index, PAX_TextParameterInfo* info)
{
    if (index == 0) { info->name = "Prefix"; info->defaultValue = ""; info->maxLength = 31; }
}
void PAX_setTextParameter (PAX_Instance* i, int index, const char* utf8)
{
    auto* a = static_cast<UdpToValuePax*> (i);
    if (index != 0) return;
    std::strncpy (a->prefix, utf8 ? utf8 : "", 31);
    a->prefix[31] = 0;
}

int PAX_getValueInputCount()  { return 1; }
int PAX_getValueOutputCount() { return 1; }
int PAX_getValueInputType (int portIndex) { return portIndex == 0 ? PAX_VALUETYPE_UDP : PAX_VALUETYPE_GENERIC; }

} // extern "C"

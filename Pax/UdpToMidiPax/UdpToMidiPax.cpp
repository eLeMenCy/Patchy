/**
 * UdpToMidiPax — UDP → MIDI bridge (v0.1.14; user, designed 2026-12-11)
 *
 * UDP In → this → MIDI: each packet's MIDI messages (several per packet,
 * running status accepted) go out as MIDI. A MIDI input passes through
 * (merge), as in Value to MIDI.
 *
 *   Format (0): 0 Raw · 1 Hex — raw MIDI bytes, or hex text ("90 3C 64",
 *     one or two hex digits per byte, "0x" allowed, anything else separates).
 *   Messages (1, ro): how many have come through.
 *
 * SysEx is skipped (Pax MIDI events are 3 bytes) — see MidiUdpBridge.h.
 */

#include "../MidiUdpBridgePax/MidiUdpBridge.h"
#include <algorithm>
#include <cmath>

struct UdpToMidiPax
{
    float format = 0.f, count = 0.f;
    MidiUdp::Parser parser;
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { "UDP to MIDI", "Patchy Examples", "1.0.0", 1, PAX_API_VERSION, 0, 0, 1, 1 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new UdpToMidiPax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<UdpToMidiPax*> (i); }
void PAX_prepare (PAX_Instance*, double, int) {}

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<UdpToMidiPax*> (i);
    int written = 0;
    if (ctx->valueOutCount) *ctx->valueOutCount = 0;

    if (ctx->midiIn && ctx->midiOut)   // merge: MIDI in passes through
        for (int e = 0; e < ctx->midiInCount && written < ctx->midiMaxCount; ++e)
            ctx->midiOut[written++] = ctx->midiIn[e];

    const bool hex = a->format >= 0.5f;
    if (ctx->valuesIn && ctx->midiOut)
        for (int v = 0; v < ctx->valueInCount; ++v)
        {
            const PAX_Value& p = ctx->valuesIn[v];
            if (p.dataSize == 0) continue;                       // not a datagram
            uint8_t bytes[56];
            int n = std::min ((int) p.dataSize, 56);
            if (hex) n = MidiUdp::hexToBytes (p.data, n, bytes, 56);
            else     std::copy (p.data, p.data + n, bytes);
            if (hex) a->parser = {};                             // text: each packet stands alone
            for (int k = 0; k < n && written < ctx->midiMaxCount; ++k)
            {
                PAX_MidiEvent ev;
                if (a->parser.feed (bytes[k], ev))
                {
                    ev.sampleOffset = 0;
                    ctx->midiOut[written++] = ev;
                    a->count += 1.f;
                }
            }
        }

    if (ctx->midiOutCount) *ctx->midiOutCount = written;
}

int PAX_getParameterCount (PAX_Instance*) { return 2; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    if (index == 0) { info->name = "Format";   info->minValue = 0; info->maxValue = 1;    info->defaultValue = 0; info->step = 1; }
    if (index == 1) { info->name = "Messages"; info->minValue = 0; info->maxValue = 1e9f; info->defaultValue = 0; info->step = 1; }
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* a = static_cast<UdpToMidiPax*> (i);
    return index == 0 ? a->format : index == 1 ? a->count : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<UdpToMidiPax*> (i);
    if (index == 0) { a->format = v >= 0.5f ? 1.f : 0.f; a->parser = {}; }
    if (index == 1) a->count = v;   // restored on rebuild
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 1 ? 1 : 0; }

int PAX_getValueInputCount()  { return 1; }
// Its MIDI input is only a merge: listed and coloured as a UDP node (source = UDP)
int PAX_getColourCategory() { return PAX_COLOURCAT_UDP; }
int PAX_getValueInputType (int portIndex) { return portIndex == 0 ? PAX_VALUETYPE_UDP : PAX_VALUETYPE_GENERIC; }

} // extern "C"

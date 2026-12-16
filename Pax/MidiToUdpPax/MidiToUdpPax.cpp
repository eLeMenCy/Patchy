/**
 * MidiToUdpPax — MIDI → UDP bridge (v0.1.14; user, designed 2026-12-11)
 *
 * MIDI → this → UDP Out: every MIDI message goes out in a UDP packet. The
 * MIDI input also passes through (thru), as in MIDI to Value.
 *
 *   Format (0): 0 Raw · 1 Hex — raw MIDI bytes, or hex text ("90 3C 64";
 *     several messages in one packet are separated by a new line).
 *   Packing (1): 0 One message per packet · 1 One packet per block (all the
 *     messages of an audio block together; a full packet — 56 bytes —
 *     continues in the next one).
 *   Sent (2, ro): how many messages have gone out.
 *
 * SysEx is skipped (Pax MIDI events are 3 bytes) — see MidiUdpBridge.h.
 */

#include "../MidiUdpBridgePax/MidiUdpBridge.h"
#include <algorithm>
#include <cmath>

struct MidiToUdpPax
{
    float format = 0.f, packing = 0.f, sent = 0.f;
};

extern "C" {

const PAX_Descriptor* PAX_getDescriptor()
{
    static PAX_Descriptor d { "MIDI to UDP", "Patchy Examples", "1.0.0", 1, PAX_API_VERSION, 0, 0, 1, 1 };
    return &d;
}

PAX_Instance* PAX_create()                 { return new MidiToUdpPax(); }
void PAX_destroy (PAX_Instance* i)         { delete static_cast<MidiToUdpPax*> (i); }
void PAX_prepare (PAX_Instance*, double, int) {}

void PAX_process (PAX_Instance* i, const PAX_ProcessContext* ctx)
{
    auto* a = static_cast<MidiToUdpPax*> (i);
    int midiWritten = 0, written = 0;

    if (ctx->midiIn && ctx->midiOut)   // thru
        for (int e = 0; e < ctx->midiInCount && midiWritten < ctx->midiMaxCount; ++e)
            ctx->midiOut[midiWritten++] = ctx->midiIn[e];

    const bool hex   = a->format  >= 0.5f;
    const bool block = a->packing >= 0.5f;
    PAX_Value* cur = nullptr;

    if (ctx->midiIn && ctx->valuesOut)
        for (int e = 0; e < ctx->midiInCount; ++e)
        {
            const PAX_MidiEvent& m = ctx->midiIn[e];
            if (m.byteCount < 1 || m.bytes[0] == 0xF0 || m.bytes[0] == 0xF7) continue;   // SysEx: skipped
            uint8_t one[12];
            const int len = MidiUdp::encode (m, hex, one, (int) sizeof one);
            if (len == 0) continue;

            const int sep = (block && cur && cur->dataSize > 0 && hex) ? 1 : 0;   // hex: a new line between messages
            if (! block || ! cur || (int) cur->dataSize + sep + len > (int) sizeof (cur->data))
            {
                if (written >= ctx->valueMaxCount) break;
                cur = &ctx->valuesOut[written++];
                *cur = {};
                cur->type     = PAX_TYPE_UDP;
                cur->dataType = PAX_DATA_BLOB;
            }
            else if (sep) cur->data[cur->dataSize++] = '\n';
            std::copy (one, one + len, cur->data + cur->dataSize);
            cur->dataSize = (uint16_t) (cur->dataSize + len);
            a->sent += 1.f;
        }

    if (ctx->midiOutCount)  *ctx->midiOutCount  = midiWritten;
    if (ctx->valueOutCount) *ctx->valueOutCount = written;
}

int PAX_getParameterCount (PAX_Instance*) { return 3; }

void PAX_getParameterInfo (PAX_Instance*, int index, PAX_ParameterInfo* info)
{
    if (index == 0) { info->name = "Format";  info->minValue = 0; info->maxValue = 1;    info->defaultValue = 0; info->step = 1; }
    if (index == 1) { info->name = "Packing"; info->minValue = 0; info->maxValue = 1;    info->defaultValue = 0; info->step = 1; }
    if (index == 2) { info->name = "Sent";    info->minValue = 0; info->maxValue = 1e9f; info->defaultValue = 0; info->step = 1; }
}

float PAX_getParameter (PAX_Instance* i, int index)
{
    auto* a = static_cast<MidiToUdpPax*> (i);
    return index == 0 ? a->format : index == 1 ? a->packing : index == 2 ? a->sent : 0.f;
}

void PAX_setParameter (PAX_Instance* i, int index, float v)
{
    auto* a = static_cast<MidiToUdpPax*> (i);
    if (index == 0) a->format  = v >= 0.5f ? 1.f : 0.f;
    if (index == 1) a->packing = v >= 0.5f ? 1.f : 0.f;
    if (index == 2) a->sent    = v;   // restored on rebuild
}

int PAX_isParameterReadOnly (PAX_Instance*, int index) { return index == 2 ? 1 : 0; }

int PAX_getValueOutputCount() { return 1; }
int PAX_getValueOutputType (int portIndex) { return portIndex == 0 ? PAX_VALUETYPE_UDP : PAX_VALUETYPE_GENERIC; }

} // extern "C"

/**
 * MidiUdpBridge.h — shared by UdpToMidiPax and MidiToUdpPax (v0.1.14, the
 * UDP ↔ MIDI bridge; user, designed 2026-12-11).
 *
 * MIDI travels raw inside UDP packets — one packet may hold several
 * messages — either as bytes (Raw: 90 3C 64 = Note On C4 vel 100) or as hex
 * text (Hex: "90 3C 64", handy from Pure Data / Max / scripts).
 *
 * Limits (Pax format): a MIDI event is 3 bytes at most and a UDP value
 * 56 bytes, so SysEx (F0 … F7) is skipped — \"SysEx over UDP\" is a roadmap
 * item (it needs a Pax API change). Everything else passes: notes, CC,
 * pitch bend, program change, aftertouch, clock / start / stop / continue,
 * song position / select, tune request, active sensing, reset.
 */
#pragma once
#include "../PaxAPI.h"
#include <cstdint>
#include <cstdio>

namespace MidiUdp
{
    // Data bytes after a status byte (-1 = SysEx start, skipped)
    inline int dataBytesFor (uint8_t status)
    {
        if (status < 0xF0)
        {
            const uint8_t hi = status & 0xF0;
            return (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
        }
        switch (status)
        {
            case 0xF0: return -1;            // SysEx: skipped up to F7
            case 0xF1: case 0xF3: return 1;  // MTC quarter frame, song select
            case 0xF2: return 2;             // song position
            default:   return 0;             // F6 tune request, F7, realtime F8–FF
        }
    }

    // A byte-stream parser with running status: feed bytes, get messages.
    struct Parser
    {
        uint8_t running = 0;          // channel-message running status (0 = none)
        uint8_t msg[3] {};
        int     have = 0, need = 0;
        bool    inSysEx = false;

        // Returns true when b completes a message, left in out (count = bytes)
        bool feed (uint8_t b, PAX_MidiEvent& out)
        {
            if (b >= 0xF8)                                   // realtime: anywhere, alone
            {
                out = {}; out.byteCount = 1; out.bytes[0] = b;
                return true;
            }
            if (inSysEx)
            {
                if (b < 0x80) return false;                   // SysEx data: skipped
                inSysEx = false;                              // F7, or any status, ends it
                if (b == 0xF7) return false;
            }
            if (b >= 0x80)
            {
                const int d = dataBytesFor (b);
                if (d < 0) { inSysEx = true; running = 0; have = need = 0; return false; }
                if (b < 0xF0) running = b; else running = 0;   // system common cancels running status
                msg[0] = b; have = 1; need = d;
                if (need == 0) { have = 0; if (b == 0xF7) return false; out = {}; out.byteCount = 1; out.bytes[0] = b; return true; }
                return false;
            }
            // data byte
            if (have == 0)
            {
                if (running == 0) return false;               // stray data: dropped
                msg[0] = running; have = 1; need = dataBytesFor (running);
            }
            msg[have++] = b;
            if (have - 1 >= need)
            {
                out = {}; out.byteCount = (uint8_t) have;
                for (int k = 0; k < have; ++k) out.bytes[k] = msg[k];
                have = 0;
                return true;
            }
            return false;
        }
    };

    inline int hexVal (char c)
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    // Hex text → bytes: tokens of 1–2 hex digits ("0x" allowed), anything
    // else separates. Returns the byte count.
    inline int hexToBytes (const uint8_t* s, int len, uint8_t* out, int cap)
    {
        int n = 0, i = 0;
        while (i < len && n < cap)
        {
            if (i + 1 < len && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) { i += 2; continue; }
            const int h = hexVal ((char) s[i]);
            if (h < 0) { ++i; continue; }
            int v = h; ++i;
            if (i < len && hexVal ((char) s[i]) >= 0) { v = v * 16 + hexVal ((char) s[i]); ++i; }
            out[n++] = (uint8_t) v;
        }
        return n;
    }

    // One message → payload bytes (Raw) or text (Hex, "90 3C 64").
    inline int encode (const PAX_MidiEvent& e, bool hex, uint8_t* d, int cap)
    {
        const int n = e.byteCount > 3 ? 3 : e.byteCount;
        if (! hex)
        {
            if (n > cap) return 0;
            for (int k = 0; k < n; ++k) d[k] = e.bytes[k];
            return n;
        }
        const int len = n * 3 - 1;   // "XX XX XX"
        if (len > cap || n == 0) return 0;
        char buf[12];
        std::snprintf (buf, sizeof buf, n == 1 ? "%02X" : n == 2 ? "%02X %02X" : "%02X %02X %02X", e.bytes[0], e.bytes[1], e.bytes[2]);
        for (int k = 0; k < len; ++k) d[k] = (uint8_t) buf[k];
        return len;
    }
}

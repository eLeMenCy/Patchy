#pragma once
#include <juce_core/juce_core.h>
#include <atomic>

/**
 * DiagLog.h — timestamped log lines: "[HH:MM:SS.mmm] message", so a moment
 * the user noticed can be matched to the log. Born as the 2026-09-25 click
 * diagnostic (removed v0.0.962 — the STARVED / TRIM / CLICK / XRUN lines and
 * the callback-gap timer); kept for the lifecycle lines that use it (host
 * idle driver, panic, Pax folder, virtual ports, track name…).
 */
inline void diagLog (const juce::String& message)
{
    const auto now = juce::Time::getCurrentTime();
    juce::Logger::writeToLog ("[" + now.formatted ("%H:%M:%S") + "."
                              + juce::String (now.getMilliseconds()).paddedLeft ('0', 3)
                              + "] " + message);
}

/** v0.1.19 — Preferences → "Diagnostics (click log)" (user, 2026-12-22: keep
 *  the verbose audio diagnostics — Audio In / Out STARVED, TRIM, fades,
 *  CLICK, DEVICE — behind a switch, like the performance overlay; off by
 *  default). Set at launch from AppSettings and by the Preference. The
 *  events are still drained when off, just not written. */
inline std::atomic<bool>& audioDiagnosticsOn()
{
    static std::atomic<bool> on { false };
    return on;
}
inline void audioDiagLog (const juce::String& message)
{
    if (audioDiagnosticsOn().load (std::memory_order_relaxed))
        diagLog (message);
}

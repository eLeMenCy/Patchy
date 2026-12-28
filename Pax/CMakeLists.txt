cmake_minimum_required(VERSION 3.22)
project(PatchyPax)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ── Output directory ──────────────────────────────────────────────────────────
# Built Pax land in build/pax/ for easy testing.
# Copy them to your Patchy Pax folder to load them.
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pax")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pax")  # Windows .dll

# ── Helper macro ─────────────────────────────────────────────────────────────
macro(add_pax TARGET_NAME SOURCE_FILE)
    add_library(${TARGET_NAME} SHARED ${SOURCE_FILE})

    target_include_directories(${TARGET_NAME} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}")

    # No JUCE, no external dependencies — just the C++ standard library.
    # Remove the default "lib" prefix on Linux/macOS so the file is
    # "LevelPax.dylib" not "libLevelPax.dylib".
    set_target_properties(${TARGET_NAME} PROPERTIES PREFIX "")
    # v0.0.969 — Windows: export the PAX_* functions (no __declspec in PaxAPI.h)
    set_target_properties(${TARGET_NAME} PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
    # v0.0.974 — MSVC: M_PI & co. only with _USE_MATH_DEFINES (for third-party Pax too)
    if (MSVC)
        target_compile_definitions(${TARGET_NAME} PRIVATE _USE_MATH_DEFINES)
    endif()

    # On macOS, produce .dylib (not .so)
    if(APPLE)
        set_target_properties(${TARGET_NAME} PROPERTIES SUFFIX ".dylib")
    endif()
endmacro()

# ── Bundled Pax ───────────────────────────────────────────────────────────────
add_pax(LevelPax         LevelPax/LevelPax.cpp)
add_pax(TransposePax     TransposePax/TransposePax.cpp)
add_pax(ChannelFilterPax ChannelFilterPax/ChannelFilterPax.cpp)
add_pax(AmpPax           AmpPax/AmpPax.cpp)
add_pax(PanPax           PanPax/PanPax.cpp)   # v0.1.21 — mono → stereo + pan
add_pax(EnvelopePax      EnvelopePax/EnvelopePax.cpp)
add_pax(StereoSplitterPax StereoSplitterPax/StereoSplitterPax.cpp)
add_pax(SpectrumyserPax  SpectrumyserPax/SpectrumyserPax.cpp)
add_pax(MqttToValuePax   MqttToValuePax/MqttToValuePax.cpp)
add_pax(OscToValuePax    OscToValuePax/OscToValuePax.cpp)
add_pax(ValueToDMXPax    ValueToDMXPax/ValueToDMXPax.cpp)
add_pax(MidiToDmxPax     MidiToDmxPax/MidiToDmxPax.cpp)
add_pax(MidiToValuePax   MidiToValuePax/MidiToValuePax.cpp)    # v0.0.992 — the Value hub, MIDI side
add_pax(ValueToMidiPax   ValueToMidiPax/ValueToMidiPax.cpp)
add_pax(ValueConsolePax  ValueConsolePax/ValueConsolePax.cpp)  # v0.0.992 — test tools for the Value hub
add_pax(ValueMonitorPax  ValueMonitorPax/ValueMonitorPax.cpp)
add_pax(ValueToOscPax    ValueToOscPax/ValueToOscPax.cpp)       # v0.0.995 — the Value hub, OSC side
add_pax(ValueToMqttPax   ValueToMqttPax/ValueToMqttPax.cpp)     # v0.0.996 — the Value hub, MQTT side
add_pax(AudioToValuePax  AudioToValuePax/AudioToValuePax.cpp)   # v0.1.0 — the Value hub, Audio side
add_pax(ValueToAudioPax  ValueToAudioPax/ValueToAudioPax.cpp)
add_pax(UdpToValuePax UdpToValuePax/UdpToValuePax.cpp)       # v0.1.1 — the Value hub's UDP side
add_pax(ValueToUdpPax ValueToUdpPax/ValueToUdpPax.cpp)
add_pax(UdpToMidiPax UdpToMidiPax/UdpToMidiPax.cpp)         # v0.1.14 — the UDP ↔ MIDI bridge
add_pax(MidiToUdpPax MidiToUdpPax/MidiToUdpPax.cpp)
add_pax(DmxToValuePax DmxToValuePax/DmxToValuePax.cpp)       # v0.1.2 — the Value hub's DMX side
add_pax(ArtNetToValuePax ArtNetToValuePax/ArtNetToValuePax.cpp)   # v0.1.3 — the Art-Net side: the DMX Pax' sources, PAX_ARTNET
add_pax(ValueToArtNetPax ValueToArtNetPax/ValueToArtNetPax.cpp)
add_pax(DmxToArtNetPax DmxToArtNetPax/DmxToArtNetPax.cpp)       # v0.1.4 — the bridges: one source, PAX_TO_DMX
add_pax(ArtNetToDmxPax ArtNetToDmxPax/ArtNetToDmxPax.cpp)
add_pax(VuMeterPax VuMeterPax/VuMeterPax.cpp)                 # v0.1.8 — a small VU meter, audio straight through

# ── Install target (optional) ─────────────────────────────────────────────────
# cmake --install build --prefix ~ will copy Pax to the right folder.
if(APPLE)
    set(PAX_INSTALL_DIR "$ENV{HOME}/Library/Patchy/Pax")
elseif(WIN32)
    set(PAX_INSTALL_DIR "$ENV{APPDATA}/Patchy/Pax")
else()
    set(PAX_INSTALL_DIR "$ENV{HOME}/.patchy/pax")
endif()

set(PAX_TARGETS LevelPax TransposePax ChannelFilterPax AmpPax PanPax EnvelopePax StereoSplitterPax SpectrumyserPax MqttToValuePax OscToValuePax ValueToDMXPax MidiToDmxPax MidiToValuePax ValueToMidiPax ValueConsolePax ValueMonitorPax ValueToOscPax ValueToMqttPax AudioToValuePax ValueToAudioPax UdpToValuePax ValueToUdpPax DmxToValuePax ArtNetToValuePax ValueToArtNetPax DmxToArtNetPax ArtNetToDmxPax VuMeterPax UdpToMidiPax MidiToUdpPax)

# v0.1.8 — retired Pax: removed from the Pax folder too, or the old binary
# would keep loading (and showing in the sidebar) after the source is gone
set(PAX_RETIRED UdpValueToMidiCCPax AudioPeakToOscPax AudioToDmxPax)   # v0.1.13 — + Audio to DMX
set(_pax_retired_files "")
foreach(_r IN LISTS PAX_RETIRED)
    foreach(_ext .dylib .so .dll)
        list(APPEND _pax_retired_files "${PAX_INSTALL_DIR}/${_r}${_ext}")
    endforeach()
endforeach()
install(TARGETS ${PAX_TARGETS}
        LIBRARY DESTINATION "${PAX_INSTALL_DIR}"
        RUNTIME DESTINATION "${PAX_INSTALL_DIR}")
# v0.1.8 — `cmake --install` removes the retired Pax as well (user: Audio Peak
# to OSC stayed in ~/Library/Patchy/Pax — that install path never ran Pax_Install's clean-up)
install(CODE "file(REMOVE ${_pax_retired_files})")

# ── Pax_Install — v0.0.922 (2026-10-03) ──────────────────────────────────────
# Builds every Pax and copies them to the Pax folder Patchy scans, in one go
# (part of the main project's Patchy_Everything). Needed since the universal
# build: Patchy running as Intel code (Logic under Rosetta) can only load
# Intel dylibs, so the installed Pax must be rebuilt with the same
# architectures as Patchy — this keeps them in step automatically.
set(_pax_files "")
foreach(_t IN LISTS PAX_TARGETS)
    list(APPEND _pax_files "$<TARGET_FILE:${_t}>")
endforeach()
add_custom_target(Pax_Install
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PAX_INSTALL_DIR}"
    COMMAND ${CMAKE_COMMAND} -E rm -f ${_pax_retired_files}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_pax_files} "${PAX_INSTALL_DIR}"
    COMMENT "Installing Pax to ${PAX_INSTALL_DIR}"
    VERBATIM)
add_dependencies(Pax_Install ${PAX_TARGETS})

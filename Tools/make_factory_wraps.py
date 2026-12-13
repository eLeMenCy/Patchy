#!/usr/bin/env python3
"""
make_factory_wraps.py — v0.1.5: writes Source/FactoryWraps.h, the ready-made
converter wraps built into Patchy (the wrap library's "Factory" group).

Each wrap is "X to Value → Value to Y" (the Value hub), as a wrap-library
fragment: two Pax nodes, the wire between them, one folded wrap exposing the
source's protocol In and the destination's protocol Out, and pins for the
essentials only (user, 2026-12-05): the source's identity, the destination's
identity, the Output range — the rest by opening the wrap.

Run from the repo root after changing the list or a Pax's parameters:
    python3 Tools/make_factory_wraps.py
The Pax facts below (node type, ports, parameter count, defaults) mirror the
Pax sources; a parameter added to one of them means updating PAX here too.
"""

import json, os, uuid

# PAX_VALUETYPE_* → the tags saved in a .patchy
TAG = {0: "generic", 1: "mqtt", 2: "osc", 3: "dmx", 4: "udp", 5: "artnet", 6: "midi"}

# name: descriptor nodeType, audio / MIDI in / out, value in / out types, defaults, texts
PAX = {
    "MIDI to Value":  dict(nt=1, ai=0, ao=0, mi=1, mo=1, vin=[],  vout=[0], d=[0, -1, 0, 0, 1, 0, 0, 0], t=[]),
    "Value to MIDI":  dict(nt=1, ai=0, ao=0, mi=1, mo=1, vin=[0], vout=[],  d=[0, 1, 1, 0, 1, 0.5, 100, 1, 50, 0, 0, 0], t=[]),
    "OSC to Value":   dict(nt=4, ai=0, ao=0, mi=0, mo=0, vin=[2], vout=[0], d=[0, 0, 1, 0, 1, 0], t=[""]),
    "Value to OSC":   dict(nt=4, ai=0, ao=0, mi=0, mo=0, vin=[0], vout=[2], d=[0, 0, 1, 0, 1, 0, 1, 50, 0], t=["/patchy/value"]),
    "MQTT to Value":  dict(nt=4, ai=0, ao=0, mi=0, mo=0, vin=[1], vout=[0], d=[0, 0, 1, 0, 1, 0], t=["", ""]),
    "Value to MQTT":  dict(nt=4, ai=0, ao=0, mi=0, mo=0, vin=[0], vout=[1], d=[0, 0, 1, 0, 1, 0, 1, 50, 0, 0.5], t=["patchy/value"]),
    "DMX to Value":   dict(nt=4, ai=0, ao=0, mi=0, mo=0, vin=[3], vout=[0], d=[0, 0, 1, 0, 255, 0, 1, 0, 0], t=[]),
    "Value to DMX":   dict(nt=4, ai=0, ao=0, mi=0, mo=0, vin=[0], vout=[3], d=[1, 0, 1, 0, 0, 0, 255, 0], t=[]),
    "VU Meter":       dict(nt=2, ai=1, ao=1, mi=0, mo=0, vin=[],  vout=[],  d=[0, 0, 300, 0, 0], t=[]),   # v0.1.8
    "Audio to Value": dict(nt=2, ai=1, ao=1, mi=0, mo=0, vin=[],  vout=[0], d=[0, 0, 0, 0, 40, 150, 30, 0.3, 50, 0, 1, 0, 0], t=[]),
}

# per protocol: the source Pax (X to Value) and the destination Pax (Value to X),
# the port the wrap exposes, the identity pins (index, label) and the Output range's
# low index (the pin shows the pair). Text parameters' pin index = parameter count + k.
SRC = {
    "MIDI":  dict(pax="MIDI to Value",  port="MIDI In",  pins=[(0, "In type"), (1, "In number"), (7, "In channel")], out=3),
    "OSC":   dict(pax="OSC to Value",   port="OSC In",   pins=[(6, "In address")], out=3),
    "MQTT":  dict(pax="MQTT to Value",  port="MQTT In",  pins=[(6, "In topic")], out=3),
    "DMX":   dict(pax="DMX to Value",   port="DMX In",   pins=[(2, "In channel")], out=5),
    # v0.1.8 — Audio wraps start with a VU Meter (user: "VU Meter → Audio to Value → Value to OSC"),
    # its level pinned as the meter on the wrap box
    "Audio": dict(pax="Audio to Value", port="Audio In", pins=[(0, "Mode"), (2, "Sensitivity")], out=9, pre="VU Meter"),
}
DST = {
    "MIDI":  dict(pax="Value to MIDI", port="MIDI Out", pins=[(0, "Out type"), (1, "Out number"), (11, "Out channel")], out=None),
    "OSC":   dict(pax="Value to OSC",  port="OSC Out",  pins=[(9, "Out address")], out=3),
    "MQTT":  dict(pax="Value to MQTT", port="MQTT Out", pins=[(0, "Out format"), (10, "Out topic")], out=3),
    "DMX":   dict(pax="Value to DMX",  port="DMX Out",  pins=[(0, "Out channel")], out=5),
}

# the curated set (user, 2026-12-05)
SET = [("MIDI", "OSC"), ("OSC", "MIDI"), ("MIDI", "DMX"), ("DMX", "MIDI"), ("OSC", "DMX"), ("DMX", "OSC"),
       ("MIDI", "MQTT"), ("MQTT", "MIDI"), ("OSC", "MQTT"), ("MQTT", "OSC"),
       ("Audio", "DMX"), ("Audio", "MIDI"), ("Audio", "MQTT"), ("Audio", "OSC")]   # v0.1.8 — Audio → OSC replaces Audio Peak to OSC


def node(name, x, y):
    p, nid = PAX[name], uuid.uuid4().hex
    settings = list(p["d"]) + ([{"text": p["t"]}] if p["t"] else [])
    return nid, {
        "id": nid, "label": name, "nodeType": 100 + p["nt"], "paxName": name, "selectedDeviceId": "",
        "settingsJson": json.dumps(settings), "customName": "", "disabled": False, "x": x, "y": y,
        "audioInputs": p["ai"], "audioOutputs": p["ao"], "midiInputs": p["mi"], "midiOutputs": p["mo"],
        "valueInputs": len(p["vin"]), "valueOutputs": len(p["vout"]),
        "valueInputTypes": [TAG[t] for t in p["vin"]], "valueOutputTypes": [TAG[t] for t in p["vout"]],
    }


# v0.1.13 — node step 280 → 440 px (user: unfolded, the nodes overlapped by
# about a third — they grew with 0.1.9–0.1.13's headers / text / graphics)
STEP = 440


def wrap(a, b):
    s, d = SRC[a], DST[b]
    pre = s.get("pre")
    x0 = 20 + STEP if pre else 20
    sid, sn = node(s["pax"], x0, 50)
    did, dn = node(d["pax"], x0 + STEP, 50)
    conns = [{"id": uuid.uuid4().hex, "sourceNodeId": sid, "sourcePortId": f"{sid}_Value Out_out",
              "targetNodeId": did, "targetPortId": f"{did}_Value In_in"}]
    nodes, pins, inPort = [sn, dn], [], f"{sid}_{s['port']}_in"
    if pre:   # a node before the source, audio through (the VU Meter)
        pid, pn = node(pre, 20, 50)
        conns.insert(0, {"id": uuid.uuid4().hex, "sourceNodeId": pid, "sourcePortId": f"{pid}_Audio Out_out",
                         "targetNodeId": sid, "targetPortId": f"{sid}_Audio In_in"})
        nodes.insert(0, pn)
        pins.append({"nodeId": pid, "index": 3, "label": "Level"})
        inPort = f"{pid}_Audio In_in"
    pins += [{"nodeId": sid, "index": i, "label": l} for i, l in s["pins"]] + \
            [{"nodeId": did, "index": i, "label": l} for i, l in d["pins"]]
    # the Output range: the destination's, else (Value to MIDI has none) the source's
    pins.append({"nodeId": did, "index": d["out"], "label": "Output"} if d["out"] is not None
                else {"nodeId": sid, "index": s["out"], "label": "Output"})
    name = f"{a} → {b}"
    w = {"id": uuid.uuid4().hex, "name": name, "nodeIds": [n["id"] for n in nodes],
         "ports": [inPort, f"{did}_{d['port']}_out"], "x": 0, "y": 0, "open": False, "pins": pins}
    return name, {"nodes": nodes, "connections": conns, "wraps": [w], "width": (3 if pre else 2) * STEP + 40, "height": 160}


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = ["// Generated by Tools/make_factory_wraps.py - do not edit; change the script and run it again.",
           "// v0.1.5 - the ready-made converter wraps (the wrap library's Factory group), built into Patchy.",
           "#pragma once", "", "struct FactoryWrap { const char* name; const char* json; };", "",
           "inline const FactoryWrap kFactoryWraps[] =", "{"]
    for a, b in SET:
        name, frag = wrap(a, b)
        # ASCII only (the arrow escaped), so no compiler's source-encoding setting matters;
        # the name is read with juce::String::fromUTF8.
        js = json.dumps(frag, separators=(",", ":"), ensure_ascii=True)
        cname = name.encode("utf-8").decode("latin-1").encode("unicode_escape").decode("ascii").replace("\\x", "\\x")
        out.append(f'    {{ "{cname}",\n      R"PATCHY({js})PATCHY" }},')
    out += ["};", ""]
    path = os.path.join(root, "Source", "FactoryWraps.h")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(out))
    print(f"{path}: {len(SET)} wraps")


if __name__ == "__main__":
    main()

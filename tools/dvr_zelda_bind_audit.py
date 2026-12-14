#!/usr/bin/env python3
"""Read-only Zelda resource and authored skeleton audit; no live pose inference."""
import hashlib
import math
import struct

import dvr_tree_authored_audit as geo
from dvr_stage_factory_audit import factory_map
from event_catalog import byaml


ASSETS = (
    ("IndoorLight12", 0xd2fd5186, "Zelda"),
    ("IndoorLight12", 0x036546c7, "ZeldaDemo"),
    ("Demo5", 0x036546c7, "ZeldaDemo"),
    ("Demo8", 0x036546c7, "ZeldaDemo"),
    ("Demo9", 0x036546c7, "ZeldaDemo"),
)
SHA = {
    "Zelda": "cc557d4bc9849dd42aed4f91224e2bb9f8c714042214b3d179ff11dfc52b2db2",
    "ZeldaDemo": "1bf334cec6cecd8af7fa95b22db654a7898ab8d248c45916101f656faff1520c",
}


def tilt(up):
    return math.degrees(math.atan2(math.hypot(up[0], up[2]), up[1]))


def audit(raw, area, key, name):
    assert hashlib.sha256(raw).hexdigest() == SHA[name]
    b, c, ver = geo.relocated(raw)
    assert ver == 0x21
    tab, n = struct.unpack_from("<II", b, c)
    m, = (geo.u32(b, tab+4*i) for i in range(n)
          if geo.cstr(b, geo.u32(b, geo.u32(b, tab+4*i)+0x84)) == name)
    bo, nb = struct.unpack_from("<II", b, m+0x70)
    assert nb == 28 and geo.u32(b, m) == 0x102
    geo.span(b, bo, nb*0x64)
    world = geo.bones(b, m)
    rm = geo.fp(b, m+4, 12)
    assert rm[1::4] == (0.0, 1.0, 0.0)
    print(area, hex(key), name, hashlib.sha256(raw).hexdigest(),
          "flags", hex(geo.u32(b, m)), "bones", nb,
          "resource_up", rm[1::4], "resource_tilt_deg", tilt(rm[1::4]))
    roots = []
    for i in range(nb):
        o = bo+i*0x64
        parent = struct.unpack_from("<h", b, o+4)[0]
        assert parent == -1 or 0 <= parent < i, (area, name, i, parent)
        bn = geo.cstr(b, geo.u32(b, o+0x5c))
        srt = geo.fp(b, o+8, 9)
        assert all(map(math.isfinite, srt))
        if parent == -1:
            roots.append(i)
        if i in (0, 1):
            up = tuple(row[1] for row in world[i])
            assert bn == ("skl_root", "Spine")[i]
            assert up == (0.0, 1.0, 0.0)
            print("  bone", i, bn, "parent", parent, "SRT", srt,
                  "bind_up", up, "bind_tilt_deg", tilt(up))
    assert roots == [0]
    return name, hashlib.sha256(raw).hexdigest(), nb, roots


def main():
    files = dict(geo.romfs_files(geo.ROM))
    results = []
    for area, key, name in ASSETS:
        raw = geo.sarc_asset(files[f"Archive/{area}.szs"](), key)
        results.append(audit(raw, area, key, name))
    assert len(set((x[0], x[1]) for x in results)) == 2
    mapping, _ = factory_map((geo.ROOT / "albw-native/build/rom/eu_code.bin").read_bytes())
    stage = byaml(files["World/Byaml/IndoorLight12_stage.byaml"]())
    expected = {23: (139, "NpcZelda", [0, 4, 0, 251]),
                100: (548, "NpcZeldaDemo", [0, 4, 0, 224]),
                111: (139, "NpcZelda", [4, 0, 730, 50])}
    seen = set()
    for row in stage["Objs"]:
        name = mapping.get(row["ID"], {}).get("name")
        if name not in ("NpcZelda", "NpcZeldaDemo"):
            continue
        unq = row["UNQ"]
        assert (row["ID"], name, row["FLG"]) == expected[unq]
        assert row["SRT"][:4] == [1., 1., 1., 0.] and row["SRT"][5] == 0.
        assert unq not in seen
        seen.add(unq)
        print("IndoorLight12 placement", unq, name, "SRT", row["SRT"], "flags", row["FLG"])
    assert seen == expected.keys()
    print("PASS: exact resource roots and authored stage placements")
    print("Source bind matrices only; animated bone/world basis and cutscene projection remain unobserved.")


if __name__ == "__main__":
    main()

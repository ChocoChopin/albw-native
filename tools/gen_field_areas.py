#!/usr/bin/env python3
"""native/runtime/field_areas.h: where every overworld area is and which model is its terrain.
Read from YOUR ROM (default $ALBW_ROM, else ~/.config/albw-port/rom_path).

  tools/gen_field_areas.py [rom.3ds]

Used by native/runtime/neighbour_terrain.c (zoom-out: drawing the terrain of the areas next to
the current one, see native/NEIGHBOUR_TERRAIN.md).

The two overworlds (course 0 FieldLight = Hyrule, course 1 FieldDark = Lorule) are each one
seamless world split into areas. For every area of World/Byaml/<course>_course.byaml SET[]
({NME "FieldLight25", POS [x, y, z]}: the area's centre in world units) the table gives:
  - course, scene (the game's scene number, from 0: FieldLight25 = scene 24),
  - the centre x / z: where the game places the area's terrain model (actor MapField: course
    POS + the model's offset in World/Byaml/<area>_stage.byaml; its model matrix is a plain
    translation), also the centre of the area's square,
  - the square's half sizes (16 or 32 per axis): areas tile the world on a 32-unit grid; a terrain
    model reaches a few units past its square (the strip the game shows while scrolling to the
    neighbour), which neighbour_terrain.c cuts off,
  - the terrain model name, e.g. "fld_o_2A": Archive/FieldLight25.szs holds it as
    World/MapActor/fld_o_2A.bch (SARC names are hashed, so the name is found by its string inside
    the BCH; the "_low" models some archives carry are low-detail copies of OTHER areas).
The name does not follow from the area number (FieldLight17 -> fld_o_1A), hence the table.
"""
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from event_catalog import romfs_files, byaml  # noqa: E402

COURSES = (("FieldLight", 0, "o"), ("FieldDark", 1, "u"))


def yaz0(b):
    assert b[:4] == b"Yaz0"
    n = struct.unpack_from(">I", b, 4)[0]
    out = bytearray()
    i = 16
    while len(out) < n:
        code = b[i]
        i += 1
        for bit in range(8):
            if len(out) >= n:
                break
            if code & (0x80 >> bit):
                out.append(b[i])
                i += 1
            else:
                b1, b2 = b[i], b[i + 1]
                i += 2
                dist = ((b1 & 0xF) << 8 | b2) + 1
                cnt = b1 >> 4
                if cnt == 0:
                    cnt = b[i] + 0x12
                    i += 1
                else:
                    cnt += 2
                for _ in range(cnt):
                    out.append(out[-dist])
    return bytes(out)


def sarc_files(d):
    """{name hash: bytes} of a little-endian SARC"""
    hdr = struct.unpack_from("<H", d, 4)[0]   # SARC header size (0x14): SFAT follows
    data = struct.unpack_from("<I", d, 0xC)[0]
    sfat = hdr
    cnt = struct.unpack_from("<H", d, sfat + 6)[0]
    out = {}
    for i in range(cnt):
        h, _, s, e = struct.unpack_from("<IIII", d, sfat + 12 + 16 * i)
        out[h] = d[data + s:data + e]
    return out, struct.unpack_from("<I", d, sfat + 8)[0]


def sarc_hash(name, key):
    h = 0
    for c in name.encode():
        h = (h * key + c) & 0xFFFFFFFF
    return h


def main():
    rom = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("ALBW_ROM")
    if not rom:
        cfg = os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"), "albw-port/rom_path")
        rom = open(cfg).read().strip()
    files = dict(romfs_files(rom))
    rows = []
    for course_name, course, letter in COURSES:
        sets = byaml(files["World/Byaml/%s_course.byaml" % course_name]())["SET"]
        for e in sets:
            m = re.fullmatch(course_name + r"(\d+)", e["NME"])
            n = int(m.group(1))
            arc, key = sarc_files(yaz0(files["Archive/%s.szs" % e["NME"]]()))
            names = set()
            for b in arc.values():
                for mm in re.finditer(rb"fld_%s_[0-9A-F]{2}(_low)?\x00" % letter.encode(), b):
                    names.add(mm.group()[:-1].decode())
            # the area's own terrain: the model stored as World/MapActor/<name>.bch
            own = [x for x in sorted(names) if sarc_hash("World/MapActor/%s.bch" % x, key) in arc]
            own = [x for x in own if not x.endswith("_low")]
            if len(own) != 1:
                print("%s: no single terrain model (%s), left out" % (e["NME"], own))
                continue
            # the stage file places the model (actor MapField) relative to the area: usually at 0,
            # FieldLight4 / FieldDark4 at +128, +32 (their terrain lies east of their course entry)
            srt = None
            for o in byaml(files["World/Byaml/%s_stage.byaml" % e["NME"]]()).get("Objs", []):
                if o.get("NME") == own[0]:
                    srt = o["SRT"]
            if not srt or [round(v, 3) for v in srt[:6]] != [1, 1, 1, 0, 0, 0]:
                print("%s: %s placed with scale / rotation %s, left out" % (e["NME"], own[0], srt))
                continue
            x, z = e["POS"][0] + srt[6], e["POS"][2] + srt[8]
            # the area's square: areas tile the 256 x 256 world on a 32-unit grid, a centre on a
            # multiple of 32 spans two cells (64) on that axis, one on an odd multiple of 16 (32)
            half = lambda c: 32 if round(c) % 32 == 0 else 16
            rows.append((course, n - 1, x, z, half(x), half(z), own[0], e["NME"]))
    # a model listed by two areas of one course (FieldDark39 reuses FieldDark23's fld_u_28 at
    # another centre: an alternate version of that area) is ambiguous: left out
    seen = {}
    for r in rows:
        seen.setdefault((r[0], r[6]), []).append(r)
    for (c, mdl), rs in seen.items():
        if len(rs) > 1:
            print("%s: used by %s, left out" % (mdl, " ".join(r[7] for r in rs)))
            rows = [r for r in rows if r not in rs]
    rows.sort()
    out = os.path.join(ROOT, "native/runtime/field_areas.h")
    with open(out, "w") as f:
        f.write("/* generated by tools/gen_field_areas.py from the ROM: do not edit.\n"
                " * Overworld areas: course (0 FieldLight, 1 FieldDark), scene (from 0), the terrain model's world\n"
                " * position x / z (course SET[].POS + its stage offset) = the centre of the area's square, the\n"
                " * square's half sizes, and the model (World/MapActor/<model>.bch in Archive/<archive>.szs).\n"
                " * See native/NEIGHBOUR_TERRAIN.md. */\n")
        f.write("typedef struct { int course, scene; float x, z, half_x, half_z; const char *model, *archive; } FieldArea;\n")
        f.write("static const FieldArea field_areas[] = {\n")
        for c, s, x, z, hx, hz, mdl, nme in rows:
            f.write('    {%d, %d, %.1ff, %.1ff, %d, %d, "%s", "%s"},\n' % (c, s, x, z, hx, hz, mdl, nme))
        f.write("};\n")
        f.write("\n/* Immutable model-code lookup; entries are original row index + 1. */\n"
                "static const unsigned short field_area_by_code[2][256] = {\n")
        for course in (0, 1):
            f.write("    [%d] = {\n" % course)
            for i, (c, s, x, z, hx, hz, mdl, nme) in enumerate(rows):
                if c == course:
                    f.write("        [0x%s] = %d,\n" % (mdl[-2:], i + 1))
            f.write("    },\n")
        f.write("};\n")
    print("%s: %d areas" % (os.path.relpath(out, ROOT), len(rows)))


if __name__ == "__main__":
    main()

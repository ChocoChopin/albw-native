#!/usr/bin/env python3
"""Recheck the source classification and authored raster-state gate for foliage.

Read only the local ROM and prior native topology table. This verifies the
original material commands and the visible-list mesh route; not actual GL output.
"""
import argparse
from collections import Counter, defaultdict
from pathlib import Path
import struct

import dvr_tree_authored_audit as geo

def registers(b, addr, words):
    regs = {}
    for reg, value, mask in geo.commands(b, addr, words):
        if not mask:
            continue
        bits = sum(255 << (8*i) for i in range(4) if mask & (1 << i))
        regs[reg] = (regs.get(reg, 0) & ~bits) | (value & bits)
    return regs

STANDALONE = {
    "TreeLight":"mtTreeLight",
    "TreeLight_Yellow":"mtTreeLight",
    "TreeDark":"mtTreeDark",
    "TreeDark_Red":"mtTreeDark_Red",
    "TreeDark_Yellow":"mtTreeDark_Yellow",
    "TreeApple":"mtTreeApple",
}

def tagged(version, name, material, nsub):
    if version != 0x21:
        return False
    if nsub == 1:
        return name in STANDALONE and STANDALONE[name] == material
    return nsub == 0 and len(name) == 8 and (
        (name.startswith("fld_o_") and material == "m_o_TreeLight") or
        (name.startswith("fld_u_") and material == "m_u_TreeDark"))

def opaque_backface(regs):
    mode,blend,depth,cull = (regs[k] for k in (0x100,0x101,0x107,0x40))
    logic = regs.get(0x102) # blend mode does not require a logic-op command
    enabled = (mode >> 8) & 1
    # Same PICA fields decoded by native/sdk/h3d.c.
    copy = not enabled and logic is not None and (logic & 15) == 3
    overwrite = enabled and (blend & 7) == 0 and ((blend >> 8) & 7) == 0 and (
        (blend >> 16) & 0xffff) == 0x0101
    return ((cull & 3) == 2 and bool(depth & 1) and bool(depth & 0x1000)
            and ((depth >> 8) & 15) == 15 and (copy or overwrite))

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom", type=Path, default=geo.ROM)
    args = ap.parse_args()
    rows = [line.split("\t") for line in geo.TABLE.read_text().splitlines()
            if line.startswith("mesh\t")]
    assets = defaultdict(list)
    for row in rows:
        assets[(row[1], row[2])].append(row)
    files = dict(geo.romfs_files(str(args.rom)))
    counts = Counter()
    standalone_seen = set()
    for (archive, asset), group in assets.items():
        raw = geo.sarc_asset(files[archive](), int(asset, 16))
        b,c,ver = geo.relocated(raw)
        tab,n = struct.unpack_from("<2I", b, c)
        models = {geo.cstr(b,geo.u32(b,o+0x84)):o for o in
                  (geo.u32(b,tab+4*i) for i in range(n))}
        for row in group:
            model,material = row[3],row[5]
            m = models[model]
            assert int(row[4]) < geo.u32(b,m+0x44)
            me = geo.u32(b,m+0x40)+int(row[4])*0x38
            mi = geo.u16(b,me)
            assert mi < geo.u32(b,m+0x38)
            ma = geo.u32(b,m+0x34)+mi*(0x2c if ver==0x21 else 0x58)
            assert geo.cstr(b,geo.u32(b,ma+(0x28 if ver==0x21 else 0x54))) == material
            nsub = geo.u32(b,me+0x14)
            selected = tagged(ver,model,material,nsub)
            canonical = row[6]=="1"
            if not selected:
                assert not canonical, ("missing canonical tag",archive,model,material)
                counts["excluded"] += 1
                continue
            enable = registers(b,*struct.unpack_from("<2I",b,me+8))
            assert 0x201 in enable or 0x202 in enable, ("no layout op",archive,model)
            pp = geo.u32(b,ma)
            frag = registers(b,*struct.unpack_from("<2I",b,pp+0xc8))
            assert opaque_backface(frag), ("unsupported authored state",archive,model)
            if model in STANDALONE:
                assert nsub == 1 and not canonical
                sm = geo.u32(b,me+0x10)
                assert b[sm] == (2 if model == "TreeApple" else 0)
                assert geo.u16(b,sm+2) == (1 if model == "TreeApple" else 0)
                sub = registers(b,*struct.unpack_from("<2I",b,sm+0x2c))
                # The selected mesh layout remains current for this draw.
                assert 0x201 not in sub and 0x202 not in sub
                assert sub[0x228] > 0 and sub[0x228] % 3 == 0
                assert sub.get(0x25e,0) & 0x300 == 0
                assert sub[0x22f] == 1
                standalone_seen.add(model)
                counts["standalone "+model] += 1
            else:
                counts[material if canonical else "noncanonical matching material"] += 1
    assert counts["m_o_TreeLight"] == 21 and counts["m_u_TreeDark"] == 20
    assert standalone_seen == set(STANDALONE)
    assert sum(counts["standalone "+m] for m in STANDALONE) == 26
    assert counts["excluded"] == 100
    for model,material in STANDALONE.items():
        assert tagged(0x21,model,material,1)
        assert not tagged(0x21,model,material,0)
        assert not tagged(0x21,model,material,2)
        assert not tagged(0x20,model,material,1)
    assert not tagged(0x21,"TreeStumpLight","mtTreeStumpLight",1)
    assert not tagged(0x21,"TreeStumpDark","mtTreeStumpDark",1)
    assert not tagged(0x21,"TreeLight","m_o_TreeLight",0)
    assert not tagged(0x21,"TreeDark","mtTreeDark_Red",1)
    assert not tagged(0x21,"fld_o_18_low","m_o_TreeLight",0)
    assert not tagged(0x21,"fld_o_18","m_o_TreeStumpLight",0)
    assert not tagged(0x21,"fld_u_14","m_o_TreeLight",0)
    assert not tagged(0x20,"fld_o_18","m_o_TreeLight",0)
    assert not tagged(0x21,"fld_o_18","m_o_TreeLight",1)
    print("PASS:",dict(counts),"; field and standalone layouts, submesh routes and opaque fragment commands agree")
if __name__=="__main__":
    main()

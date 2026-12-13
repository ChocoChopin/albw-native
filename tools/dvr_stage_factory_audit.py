#!/usr/bin/env python3
"""Resolve original Objs factory IDs without inferring spawn or visibility.

The native System loop is a separate loader, not this factory resolver.
Read actual EU literals and the existing decompiled initialization table.
Do not infer missing assignments or negative IDs.
"""
import hashlib
import re
import struct
from pathlib import Path

from extract_code import EU_SHA1

REPO = Path(__file__).resolve().parents[1]


def factory_map(code):
    if hashlib.sha1(code).hexdigest() != EU_SHA1:
        raise ValueError('Unexpected original executable revision')

    def word(addr):
        if not 0 <= addr - 0x100000 <= len(code) - 4:
            raise ValueError('Original literal outside executable')
        return struct.unpack_from('<I', code, addr - 0x100000)[0]

    def string(addr):
        start = addr - 0x100000
        if not 0 <= start < len(code):
            raise ValueError('Original string outside executable')
        return code[start:code.index(b'\0', start)].decode('ascii')

    # EU 0027AEC0: System -> 0027BB24; Objs -> ID lookup -> factory
    # initializer -> spawn-data preparation -> native profile registry.
    branches = {0x27af54: 0x27bb24, 0x27b048: 0x3c799c,
                0x27b054: 0x3c55e0, 0x27b074: 0x279c3c,
                0x279d68: 0x19b04c}
    for addr, expected in branches.items():
        insn = word(addr)
        if insn & 0x0e000000 != 0x0a000000:
            raise ValueError('Expected original direct branch')
        target = addr + 8 + ((insn & 0xffffff) - ((insn & 0x800000) << 1)) * 4
        if target != expected:
            raise ValueError('Original loader branch changed')
    for addr, expected in {0x27b090: 'System', 0x27b094: 'ID', 0x27b09c: 'Objs'}.items():
        if string(word(addr)) != expected:
            raise ValueError('Original stage section literal changed')

    keys = struct.unpack_from('<569H', code, 0x69e248 - 0x100000)
    if len(set(keys)) != len(keys):
        raise ValueError('Nonunique original stage factory key')
    source = (REPO / 'decomp/src/ghidra_fallback/ghidra_analyzed5_v4/003/func_003C5604.c').read_text()
    literals = {int(i, 0): int(p, 16) for i, p in re.findall(
        r'puVar1\[(0x[0-9a-f]+|\d+)\] = \*DAT_([0-9a-f]+);', source)}
    first, = re.findall(r'^\s*\*puVar1 = \*DAT_([0-9a-f]+);', source, re.M)
    literals[0] = int(first, 16)
    if set(range(len(keys))) - literals.keys() != {337, 421}:
        raise ValueError('Unexpected unassigned factory index set')
    names_source = (REPO / 'native/game/func_005D0FF8.c').read_text()
    names = re.findall(r'"([^"\n]*)"', re.search(
        r'names_00729028\[\d+\] = \{(.*?)\};', names_source, re.S)[1])
    mapping = {}
    for index, addr in literals.items():
        value_addr = word(addr)
        profile = word(value_addr)
        if profile >= len(names):
            raise ValueError('Native factory profile outside name registry')
        mapping[keys[index]] = dict(native_index=index, literal=hex(addr),
                                    profile_address=hex(value_addr), profile=profile,
                                    name=names[profile])
    missing = {keys[i]: i for i in (337, 421)}
    return mapping, dict(executable_sha1=EU_SHA1, direct_branches={hex(k): hex(v) for k, v in branches.items()},
                         table_keys=len(keys), assigned=len(mapping), missing_assignments=missing,
                         scope='Objs factory candidate only; native eligibility, actual resource, animation/state, runtime and visual unresolved')

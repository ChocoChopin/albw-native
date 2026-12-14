#!/usr/bin/env python3
"""Resolve original Objs factory IDs without inferring spawn or visibility.

The native System loop is a separate loader, not this factory resolver.
Read actual EU literals and the existing decompiled initialization table.
Do not infer missing assignments; negative IDs have a distinct verified skip.
"""
import hashlib
import re
import struct
from pathlib import Path
from collections import Counter, defaultdict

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
    # The full signed ID is tested before UXTH and the factory lookup.
    # BLT at 0027b040 skips to the next Objs iteration at 0027b078.
    negative_guard = {0x27b038: 0xe59d0030, 0x27b03c: 0xe3500000,
                      0x27b040: 0xba00000c, 0x27b044: 0xe6ff0070,
                      0x27b078: 0xe2844001, 0x27b07c: 0xe1540005,
                      0x27b080: 0xbaffffde}
    if any(word(addr) != value for addr, value in negative_guard.items()):
        raise ValueError('Original signed Objs ID skip changed')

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
                         negative_id_guard={hex(k): hex(v) for k, v in negative_guard.items()},
                         negative_id_skip_target='0x27b078',
                         scope='Objs factory candidate only; native eligibility, actual resource, animation/state, runtime and visual unresolved')


def annotate_system(code, stages):
    if hashlib.sha1(code).hexdigest() != EU_SHA1:
        raise ValueError('Unexpected original executable revision')

    def word(addr):
        return struct.unpack_from('<I', code, addr - 0x100000)[0]

    # EU 0027BB24 branches on System ID (not TYP) to three native stores.
    # ID 7 copies a sample (00276950 USA); ID 27 constructs room bounds
    # (002767E8 USA); default appends a 0x38 record (00276EAC USA).
    compares = {0x27bbb8: 0xe3550007, 0x27bbcc: 0xe355001b}
    if any(word(addr) != value for addr, value in compares.items()):
        raise ValueError('Original System ID comparisons changed')
    branches = {0x27be40: 0x276978, 0x27bbe4: 0x27beac, 0x27bcd0: 0x276ed4}
    for addr, target in branches.items():
        insn = word(addr)
        actual = addr + 8 + ((insn & 0xffffff) - ((insn & 0x800000) << 1)) * 4
        if insn & 0x0e000000 != 0x0a000000 or actual != target:
            raise ValueError('Original System branch changed')
    counts = Counter()
    for stage in stages.values():
        families = defaultdict(list)
        unqs = defaultdict(list)
        for row in stage['records']['Objs']:
            obj = row['original']
            families[obj['TYP'], obj['ID']].append(row)
            unqs[obj['UNQ']].append(row)
        for row in stage['records']['System']:
            obj = row['original']
            pair = obj['TYP'], obj['ID']
            if pair == (5, 7):
                kind = 'sample_record'
            elif pair == (6, 27):
                kind = 'room_bounds_record'
            elif pair[0] == 9 and pair[1] not in (7, 27):
                kind = 'placement_record'
            else:
                raise ValueError(f'Unreviewed System family {pair}')
            counts[kind] += 1
            evidence = dict(loader_branch=kind, source='original EU 0027BB24',
                            actual_lifetime='unresolved')
            if kind == 'placement_record':
                candidates = families[pair]
                matches = [r for link in obj.get('LNK', []) for r in unqs[link[0]]
                           if (r['original']['TYP'], r['original']['ID']) == pair]
                if not candidates:
                    raise ValueError(f'Placement without same-stage Objs family {row["key"]}')
                if len(matches) > 1:
                    raise ValueError(f'Ambiguous exact controller link {row["key"]}')
                evidence.update(same_stage_family_candidates=[r['key'] for r in candidates],
                                explicit_same_family_link=[r['key'] for r in matches])
                counts['placement_with_explicit_family_link' if matches else 'placement_without_explicit_family_link'] += 1
                counts['placement_single_family_candidate' if len(candidates) == 1 else 'placement_multiple_family_candidates'] += 1
            row['system_loader']=evidence
            if row['source_audit'] == 'inventory_only':
                row.update(source_audit='native_system_storage_route_resolved',
                           source_evidence='dvr_stage_factory_audit.annotate_system')
    return dict(compares={hex(a): hex(v) for a, v in compares.items()},
                direct_branches={hex(a): hex(v) for a, v in branches.items()}, counts=dict(counts),
                scope='Native store route and original structural associations; candidate is not observed runtime ownership')

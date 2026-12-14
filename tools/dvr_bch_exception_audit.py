#!/usr/bin/env python3
"""Identify all seven original legacy BCHs rejected by the host material audit.

Validate the original header spans and content pointer tables, not the legacy
model or light payload layouts. Keep parser, native reachability and visual
status separate. No extraction, patching or runtime launch.
"""
import hashlib
import json
import struct
from collections import Counter

from dvr_tree_authored_audit import ROM, romfs_files
from dvr_tree_resource_audit import sarc
from event_catalog import byaml


ARCHIVE = 'Archive/DungeonWind4.szs'
HASHES = {0x58a15269, 0xbbc2eb43, 0xe3ca9a21, 0xe9fe7012}
LIGHTSETS = tuple('World/Environment/LightSet/' + name + '.bch' for name in
                  ('bg_dgn_Cave', 'ch_dgn_Cave', 'ch_dgn_Hera'))
SECTIONS = ('models', 'materials', 'shaders', 'textures', 'luts', 'lights',
            'cameras', 'fogs', 'skeletal_animations', 'material_animations',
            'visibility_animations', 'light_animations', 'camera_animations',
            'fog_animations', 'scenes')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def inspect(raw):
    require(len(raw) >= 0x38 and raw[:4] == b'BCH\0', 'not a legacy BCH')
    ver = raw[4]
    require(ver in (6, 8), 'unexpected backward compatibility byte')
    forward = raw[5]
    require(forward == ver, 'unexpected forward compatibility byte')
    offsets = struct.unpack_from('<5I', raw, 8)
    sizes = struct.unpack_from('<5I', raw, 28)
    contents, strings, commands, data, relocations = offsets
    csize = sizes[0]
    require(contents == (0x38 if ver == 6 else 0x3c), 'unexpected header size')
    require(csize >= 12 * len(SECTIONS) and contents + csize == strings,
            'unexpected content table span')
    spans = []
    for name, start, size in zip(('contents', 'strings', 'commands', 'raw', 'relocations'),
                                 offsets, sizes):
        require(start + size <= len(raw), f'{name} outside file')
        require(start >= contents or size == 0, f'{name} overlaps header')
        if size:
            spans.append((start, start + size, name))
    spans.sort()
    # Some legacy files' nominal raw size extends into the relocation table
    # (all three lightsets even share its start). Do not interpret that word
    # as a trustworthy raw-data extent or reuse the modern payload decoder.
    overlaps = [[a[2], b[2], min(a[1], b[1]) - b[0]]
                for a, b in zip(spans, spans[1:]) if a[1] > b[0]]
    require(all(a == 'raw' and b == 'relocations' for a, b, _ in overlaps),
            'unexpected metadata span overlap')
    require(relocations + sizes[-1] == len(raw) and sizes[-1] % 4 == 0,
            'unexpected relocation span')
    counts = {}
    for i, name in enumerate(SECTIONS):
        table, count, dictionary = struct.unpack_from('<3I', raw, contents + i * 12)
        require(0xb4 <= dictionary <= csize and 0xb4 <= table <= csize and
                table + 4 * count <= csize, f'{name} table outside contents')
        pointers = struct.unpack_from('<' + str(count) + 'I', raw, contents + table)
        require(all(0xb4 <= p < csize and p % 4 == 0 for p in pointers),
                f'{name} item pointer outside contents')
        if count:
            counts[name] = count
    return dict(version=ver, forward_compatibility=forward,
                bytes=len(raw), sha256=hashlib.sha256(raw).hexdigest(),
                sections=counts, nominal_header_spans={name: [start, end] for start, end, name in spans},
                nominal_span_overlaps=overlaps,
                source_audit='legacy_header_content_tables_verified',
                payload_parse='unsupported',
                native_resfile_setup='rejected_if_called: forward byte < 0x21 (003FCCF8, 0x80000004)',
                native_load='unresolved', visual='unresolved')


def audit(files):
    course = byaml(files['World/Byaml/DungeonWind_course.byaml']())
    stage_names = sorted(p.removesuffix('_stage.byaml').rsplit('/', 1)[-1]
                         for p in files if p.startswith('World/Byaml/DungeonWind') and p.endswith('_stage.byaml'))
    listed = [s['NME'] for s in course['SET']]
    require(stage_names == listed == ['DungeonWind1', 'DungeonWind2', 'DungeonWind3'],
            'unexpected Wind course stage inventory')
    rows = {}
    for h, name, raw in sarc(files[ARCHIVE]())[1]:
        if raw[:4] != b'BCH\0':
            continue
        require(h in HASHES, 'unexpected BCH archive member')
        row = inspect(raw)
        require(row['sections'].get('models') == 1 and row['sections'].get('materials', 0) > 0,
                'unexpected legacy drawable inventory')
        row.update(archive=ARCHIVE, member_hash=f'{h:08x}', member=name,
                   classification='model_material_texture_payload',
                   stage_reference='archive absent from original Wind course SET and stage paths; native load unresolved')
        rows[ARCHIVE, f'{h:08x}'] = row
    require(len(rows) == len(HASHES), 'missing legacy BCH member')
    for path in LIGHTSETS:
        row = inspect(files[path]())
        require(row['sections'] == {'lights': 1}, 'unexpected legacy lightset contents')
        row.update(archive=path, member_hash=None, member=None,
                   classification='light_only_no_model_material_or_texture_table')
        rows[path, ''] = row
    # A second resource with the same SARC hash is not interchangeable.
    # Confirm the actual Wind3 DoorBoss uses different bytes and version.
    alternatives = [raw for h, _, raw in sarc(files['Archive/DungeonWind3.szs']())[1]
                    if h == 0x58a15269]
    require(len(alternatives) == 1 and alternatives[0][:5] == b'BCH\0\x21',
            'unexpected Wind3 DoorBoss member')
    alt = alternatives[0]
    digest = hashlib.sha256(alt).hexdigest()
    require(digest != rows[ARCHIVE, '58a15269']['sha256'], 'unexpected identical legacy and current DoorBoss')
    rows[ARCHIVE, '58a15269']['same_hash_different_archive'] = dict(
        archive='Archive/DungeonWind3.szs', version=alt[4], bytes=len(alt), sha256=digest)
    return list(rows.values())


if __name__ == '__main__':
    rows = audit(dict(romfs_files(str(ROM))))
    print(json.dumps(dict(count=len(rows), classification=dict(Counter(r['classification'] for r in rows)),
                          resources=rows), indent=2))

#!/usr/bin/env python3
"""Audit the original archive identities used by course-shared scenery keys.

Read-only; reproduces archive selection, not native texture binding or rendering.
"""
import argparse
from collections import defaultdict
import hashlib
import re

import dvr_tree_resource_audit as archive


def describe(raw, name):
    return (len(raw), hashlib.sha256(raw).hexdigest(),
            tuple(archive.external_textures(raw, name)))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom', type=archive.geo.Path, default=archive.geo.ROM)
    args = ap.parse_args()
    repo = archive.boundary.REPO
    source = (repo / 'native/runtime/neighbour_scenery.h').read_text()
    body = re.search(r'static int sc_shared_field\(int kind\)\s*\{(.*?)\n\}', source, re.S)[1]
    names = re.findall(r'!strcmp\(n,"([^"]+)"\)', body)
    assert set(names) == {'LawnLight', 'LawnDark', 'TileTornado', 'TreeLight', 'TreeDark'}, names
    # Signs are separately keyed by their exact profile and guarded asset;
    # they are not covered by name-only selection.
    tiles = archive.boundary.load_tiles(repo / 'native/runtime/field_areas.h')
    files = dict(archive.geo.romfs_files(str(args.rom)))
    observed = defaultdict(dict)
    for area in ['ActorCommon', *sorted(tiles)]:
        mult, entries = archive.sarc(files['Archive/' + area + '.szs']())
        entries = [(h, n, raw, archive.models(raw)) for h, n, raw in entries
                   if raw[:4] == b'BCH\0']
        for name in names:
            raw = archive.select(mult, entries, name)
            if raw is not None:
                observed[name][area] = describe(raw, name)
        print(area, 'audited', flush=True)
    conflict = False
    for name in names:
        for course in sorted({tile['course'] for tile in tiles.values()}):
            areas = [area for area in sorted(tiles) if tiles[area]['course'] == course]
            variants = defaultdict(list)
            local = missing = fallback = 0
            for area in areas:
                value = observed[name].get(area)
                if value is not None:
                    local += 1
                else:
                    value = observed[name].get('ActorCommon')
                    if value is not None:
                        fallback += 1
                if value is None:
                    missing += 1
                else:
                    variants[value].append(area)
            print(name, 'course', course, 'local', local, 'common fallback', fallback,
                  'missing', missing, 'identities', len(variants))
            for (size, digest, refs), owners in variants.items():
                print(' ', size, digest, 'external', list(refs), 'owners', ','.join(owners))
            conflict |= len(variants) > 1
    print('FAIL: a course-shared name has distinct successful archive identities' if conflict else
          'PASS: all successful name-based selections agree byte-for-byte within their course key')
    print('Missing local resources and external texture binding are separate questions.')
    return int(conflict)


if __name__ == '__main__':
    raise SystemExit(main())

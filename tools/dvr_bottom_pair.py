#!/usr/bin/env python3
"""Check the actual bottom-panel source against its same-operation export.

The producer stores both PAMs in GL row order. The source is a portrait
LCD (rot=4: t=(1-v,1-u)), the panel already has top-first bytes. This
checks the export, not whether the native game drew the correct glyphs.
"""
import argparse
import json
import math
import pathlib
import re


ROW = re.compile(
    r'DVR_BOTTOM_PAIR: f=(\d+) mem=([0-9a-f]+) src=(\d+) dst=(\d+) '
    r'raw=(\d+)x(\d+) panel=(\d+)x(\d+) crop=(\d+),(\d+) '
    r'cursor=([-\d.]+),([-\d.]+) filter=([0-9a-f]+)/([0-9a-f]+) '
    r'wrap=([0-9a-f]+)/([0-9a-f]+) written=(\d+)/(\d+)')

# The shader evaluates interpolated UV, normalized cursor uniforms, and
# Manhattan distance in single precision. At an exact color threshold a
# fragment can round to either adjacent band. Allow only the two legitimate
# colors within this sub-pixel tolerance (including receipt rounding).
CURSOR_EDGE_EPS = 1e-4
CURSOR_COLORS = ((255, 250, 199), (255, 194, 56), (31, 18, 5))


def pam(path):
    data = pathlib.Path(path).read_bytes()
    header, body = data.split(b'ENDHDR\n', 1)
    lines = header.splitlines()
    if lines[0] != b'P7':
        raise ValueError('not PAM')
    fields = dict(line.split(maxsplit=1) for line in lines[1:])
    w, h = int(fields[b'WIDTH']), int(fields[b'HEIGHT'])
    if (not 0 < w <= 4096 or not 0 < h <= 4096 or
            fields.get(b'DEPTH') != b'4' or fields.get(b'MAXVAL') != b'255' or
            fields.get(b'TUPLTYPE') != b'RGB_ALPHA' or len(body) != w*h*4):
        raise ValueError('invalid RGBA PAM')
    return w, h, body


def axis(n, out):
    """GL normalized-coordinate, reversed, clamp-to-edge linear sampling."""
    result = []
    for i in range(out):
        p = (1-(i+.5)/out)*n-.5
        k = math.floor(p)
        result.append((min(n-1, max(0, k)), min(n-1, max(0, k+1)), p-k))
    return result


def compare(source, panel, crop, cursor, tolerance=2):
    sw, sh, a = source
    w, h, b = panel
    off, cw = crop
    if not (sw % 240 == 0 and sh % 320 == 0 and sw//240 == sh//320 and
            cw == min(w, h*4//3) and off == (w-cw)//2 and cw and h):
        raise ValueError('unexpected geometry')
    if len(a) != sw*sh*4 or len(b) != w*h*4:
        raise ValueError('invalid raster length')
    if not all(math.isfinite(v) for v in cursor) or not (0 <= cursor[0] <= 320 and 0 <= cursor[1] <= 240):
        raise ValueError('invalid cursor')
    # Verify alpha everywhere, and all four channels outside the crop.
    empty_l = bytes(off*4)
    empty_r = bytes((w-off-cw)*4)
    bad_alpha = bad_border = 0
    for y in range(h):
        row = b[y*w*4:(y+1)*w*4]
        bad_border += row[:off*4] != empty_l or row[(off+cw)*4:] != empty_r
        bad_alpha += cw-row[off*4+3:(off+cw)*4:4].count(255)
    xa, ya = axis(sh, cw), axis(sw, h)
    stats = {name: {'samples': 0, 'bad': 0, 'max_error': 0, 'sum_error': 0}
             for name in ('body', 'gear', 'items', 'cursor')}
    boundary_alternatives = 0
    # Every output pixel in both bottom button ROIs; sparse deterministic
    # coverage elsewhere. No interpolation across a letterbox boundary.
    stride = max(1, min(cw//320, h//240))
    for y in range(h):
        native_y = (y+.5)*240/h
        buttons = native_y >= 210
        cx0, cx1, fy = ya[y]
        for x in range(cw):
            native_x = (x+.5)*320/cw
            k = abs(native_x-cursor[0])+abs(native_y-cursor[1])
            if k < 7-CURSOR_EDGE_EPS:
                band = 0 if k < 1.6 else 1 if k < 5 else 2
                expected = CURSOR_COLORS[band]
                name = 'cursor'
                alternate = None
                if abs(k-1.6) <= CURSOR_EDGE_EPS:
                    alternate = CURSOR_COLORS[1-band]
                elif abs(k-5) <= CURSOR_EDGE_EPS:
                    alternate = CURSOR_COLORS[3-band]
            else:
                edge = abs(k-7) <= CURSOR_EDGE_EPS
                if not edge and not buttons and (x % stride or y % stride):
                    continue
                ry0, ry1, fx = xa[x]
                j00, j01 = (ry0*sw+cx0)*4, (ry0*sw+cx1)*4
                j10, j11 = (ry1*sw+cx0)*4, (ry1*sw+cx1)*4
                expected = tuple(round((a[j00+c]*(1-fy)+a[j01+c]*fy)*(1-fx)+
                                       (a[j10+c]*(1-fy)+a[j11+c]*fy)*fx) for c in range(3))
                alternate = None
                if edge:
                    name = 'cursor'
                    alternate = CURSOR_COLORS[2]
                    if k < 7:
                        expected, alternate = alternate, expected
                else:
                    name = ('gear' if native_x < 160 else 'items') if buttons else 'body'
            p = (y*w+off+x)*4
            error = max(abs(b[p+c]-expected[c]) for c in range(3))
            if alternate is not None:
                alt_error = max(abs(b[p+c]-alternate[c]) for c in range(3))
                if error > tolerance and alt_error <= tolerance:
                    boundary_alternatives += 1
                error = min(error, alt_error)
            s = stats[name]
            s['samples'] += 1
            s['bad'] += error > tolerance
            s['max_error'] = max(s['max_error'], error)
            s['sum_error'] += error
    for s in stats.values():
        s['mean_max_channel_error'] = s.pop('sum_error') / max(1, s['samples'])
    ok = not bad_alpha and not bad_border and all(s['samples'] and not s['bad'] for s in stats.values())
    return {'pass': ok, 'alpha_errors': bad_alpha, 'border_error_rows': bad_border,
            'cursor_boundary_alternatives': boundary_alternatives, 'regions': stats}


def check(log, directory):
    results = []
    seen = set()
    for line in log.splitlines():
        if not line.startswith('DVR_BOTTOM_PAIR:'):
            continue
        m = ROW.fullmatch(line)
        if not m:
            raise ValueError('rejected or malformed pair: '+line)
        f, mem, src, dst, sw, sh, w, h, off, cw, x, y, minf, magf, ws, wt, sok, pok = m.groups()
        if (f in seen or not int(mem, 16) or not int(src) or not int(dst) or src == dst or
                (minf, magf, ws, wt, sok, pok) != ('2601', '2601', '812f', '812f', '1', '1')):
            raise ValueError('invalid source or sampler lineage: '+line)
        seen.add(f)
        source = pam(directory / f'dvr-bottom-pair-{f}-source.pam')
        panel = pam(directory / f'dvr-bottom-pair-{f}-panel.pam')
        if source[:2] != (int(sw), int(sh)) or panel[:2] != (int(w), int(h)):
            raise ValueError('receipt extent mismatch')
        result = compare(source, panel, (int(off), int(cw)), (float(x), float(y)))
        results.append({'frame': int(f), 'source_mem': mem, 'source_texture': int(src), **result})
    if len(results) != 3 or sorted(seen, key=int) != [str(r['frame']) for r in results]:
        raise ValueError('expected three distinct ordered matched frames')
    return {'pass': all(r['pass'] for r in results), 'frames': results}


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('log', type=pathlib.Path)
    p.add_argument('directory', type=pathlib.Path)
    args = p.parse_args()
    result = check(args.log.read_text(errors='replace'), args.directory)
    print(json.dumps(result, indent=2))
    raise SystemExit(not result['pass'])

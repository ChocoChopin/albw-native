"""Independent raw GL portrait and upright panel fixture with fault controls."""
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from dvr_bottom_pair import compare, check


def fixture(cursor=(137.25, 109.125)):
    # Asymmetric, colored one-pixel marks model cropped glyph strokes.
    # Build an upright native LCD first, then independently rotate into
    # GL memory order. Native-sized export samples exact pixel centers.
    sw, sh = 240, 320
    cw, h, w, off = 320, 240, 400, 40
    upright = bytearray(cw*h*4)
    for y in range(h):
        for x in range(cw):
            rgb = ((x+3*y)%256, (7*x+y)%256, (x^y)%256)
            if y >= 210 and (x%17 in (1, 2) or y%13 == 4):
                rgb = (21, 33, 49)
            pos = (y*cw+x)*4
            upright[pos:pos+4] = bytes((*rgb, 127))
    raw = bytearray(sw*sh*4)
    for y in range(h):
        for x in range(cw):
            src = (y*cw+x)*4
            dst = ((cw-1-x)*sw+h-1-y)*4
            raw[dst:dst+4] = upright[src:src+4]
    panel = bytearray(w*h*4)
    for y in range(h):
        for x in range(cw):
            src = (y*cw+x)*4
            dst = (y*w+off+x)*4
            dist = abs(x+.5-cursor[0])+abs(y+.5-cursor[1])
            if dist < 1.6:
                rgb = (255, 250, 199)
            elif dist < 5:
                rgb = (255, 194, 56)
            elif dist < 7:
                rgb = (31, 18, 5)
            else:
                rgb = upright[src:src+3]
            panel[dst:dst+4] = bytes((*rgb, 255))
    return (sw, sh, raw), (w, h, panel), (off, cw), cursor


def write_pam(path, raster):
    w, h, data = raster
    path.write_bytes(f'P7\nWIDTH {w}\nHEIGHT {h}\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n'.encode()+data)


class BottomPanel(unittest.TestCase):
    def setUp(self):
        self.raw, self.panel, self.crop, self.cursor = fixture()

    def result(self):
        return compare(self.raw, self.panel, self.crop, self.cursor)

    def test_exact(self):
        r = self.result()
        self.assertTrue(r['pass'], r)
        self.assertEqual(r['regions']['gear']['samples'], 30*160)
        self.assertEqual(r['regions']['items']['samples'], 30*160)

    def test_glyph_damage_each_button(self):
        for x, name in ((80, 'gear'), (240, 'items')):
            p = (225*self.panel[0]+self.crop[0]+x)*4
            self.panel[2][p] ^= 255
            r = self.result()
            self.assertFalse(r['pass'])
            self.assertEqual(r['regions'][name]['bad'], 1)
            self.panel[2][p] ^= 255

    def test_wrong_orientation(self):
        w, h, buf = self.panel
        rev = b''.join(buf[y*w*4:(y+1)*w*4] for y in reversed(range(h)))
        self.assertFalse(compare(self.raw, (w,h,rev), self.crop, self.cursor)['pass'])

    def test_border_alpha(self):
        self.panel[2][0] = 1
        self.panel[2][self.crop[0]*4+3] = 0
        r = self.result()
        self.assertEqual(r['border_error_rows'], 1)
        self.assertEqual(r['alpha_errors'], 1)

    def test_wrong_crop(self):
        with self.assertRaises(ValueError):
            compare(self.raw, self.panel, (39,320), self.cursor)

    def test_integer_cursor_exact_threshold_rounding(self):
        raw, panel, crop, cursor = fixture((160,120))
        w,h,pixels = panel
        def replace(x,y,rgb):
            p=(y*w+crop[0]+x)*4
            pixels[p:p+3]=bytes(rgb)
        # Pixel centers at (164.5,120.5) and (166.5,120.5)
        # land exactly on k=5 and k=7. Simulate the GPU rounding
        # them to the other side of the strict shader comparison.
        replace(164,120,(255,194,56))
        replace(166,120,(31,18,5))
        result=compare(raw,panel,crop,cursor)
        self.assertTrue(result['pass'],result)
        self.assertEqual(result['cursor_boundary_alternatives'],2)
        # A third, unrelated color is still a hard failure on an edge.
        replace(164,120,(0,255,0))
        result=compare(raw,panel,crop,cursor)
        self.assertFalse(result['pass'],result)
        self.assertEqual(result['regions']['cursor']['bad'],1)
        replace(164,120,(255,194,56))
        # A color from the neighboring band away from the threshold fails.
        replace(163,120,(31,18,5))
        result=compare(raw,panel,crop,cursor)
        self.assertFalse(result['pass'],result)
        self.assertEqual(result['regions']['cursor']['bad'],1)

    def test_scaled_bilinear(self):
        # Independent integer four-tap 2x interpolation in upright space.
        # At even output coordinates the source is 1/4 before the pixel
        # center; at odd coordinates it is 1/4 after it. Edge taps clamp.
        cw,h,w,off = 640,480,800,80
        panel = bytearray(w*h*4)
        sw,sh,src = self.raw
        def sample(x,y,c):
            x,y = min(319,max(0,x)), min(239,max(0,y))
            return src[((319-x)*sw+239-y)*4+c]
        for y in range(h):
            j,sy = divmod(y,2)
            j2 = j+1 if sy else j-1
            for x in range(cw):
                i,sx = divmod(x,2)
                i2 = i+1 if sx else i-1
                k = abs((x+.5)/2-self.cursor[0])+abs((y+.5)/2-self.cursor[1])
                if k < 1.6:
                    rgb = (255,250,199)
                elif k < 5:
                    rgb = (255,194,56)
                elif k < 7:
                    rgb = (31,18,5)
                else:
                    rgb = tuple((9*sample(i,j,c)+3*sample(i2,j,c)+3*sample(i,j2,c)+sample(i2,j2,c)+8)//16 for c in range(3))
                p=(y*w+off+x)*4
                panel[p:p+4]=bytes((*rgb,255))
        result=compare(self.raw,(w,h,panel),(off,cw),self.cursor)
        self.assertTrue(result['pass'],result)
        self.assertLessEqual(result['regions']['gear']['max_error'],1)

    def test_matched_lineage(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            rows = []
            for f in (3360,3361,3362):
                for name,raster in (('source',self.raw),('panel',self.panel)):
                    write_pam(root/f'dvr-bottom-pair-{f}-{name}.pam', raster)
                rows.append(f'DVR_BOTTOM_PAIR: f={f} mem=1f100000 src=12 dst=17 raw=240x320 panel=400x240 crop=40,320 cursor=137.250000,109.125000 filter=2601/2601 wrap=812f/812f written=1/1')
            self.assertTrue(check('\n'.join(rows),root)['pass'])
            for invalid in (rows[:2], rows+[rows[0]], [rows[0].replace('src=12','src=17')]+rows[1:], [rows[0].replace('written=1/1','written=1/0')]+rows[1:]):
                with self.assertRaises(ValueError):
                    check('\n'.join(invalid),root)


if __name__ == '__main__':
    unittest.main()

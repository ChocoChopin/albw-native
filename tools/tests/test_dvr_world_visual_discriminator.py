import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from dvr_world_visual_discriminator import analyze, fields, region_clip, require_eye_light


REGION = ('DVR_VISUAL_REGION: f=11 ordinal=0 eye_order=0 kind=ext_bind routed=0 draws=99 '
          'color=1f000080/4/0/240x400/240x427 depth=1f100080/5/3/240x400/240x427 '
          'fbo=3 gl_fbo=3 vp=0,0,240,400 sc=1:0,0,240,400 '
          'gl_vp=0,0,240,427 gl_sc=1:0,0,240,427 depth_state=1/1/5 gl_depth=1 stencil=0 gl_stencil=0')
QUEUE = ('DVR_WORLD_VISUAL_QUEUE: f=11 name=fld_o_12 model=1000 pass=0 before=0 after=2 cap=4096 '
         'primary=2 secondary=2 primary_only=2 secondary_only=0 shared=0 unknown=0 duplicate=0 '
         'primary_missing=0 secondary_missing=2 saturated=0')
NATIVE = ('DVR_WORLD_VISUAL_MODEL: f=11 phase=native_submit name=fld_o_12 model=1000 added=2 alpha=1 env=15')
RESIDENT = ('DVR_WORLD_VISUAL_MODEL: f=11 phase=resident_submit name=FieldLight10 model=2000 added=2 alpha=1 env=15')
SOURCE = 'DVR_WORLD_LIGHT_SOURCE: f=11 area=FieldLight10 model=1000 centre=1 added=2'
DRAW = 'DVR_SWEEP_DRAW: f=11 model=fld_o_12 mesh=2 material=7 instance=0x1000 pos=-48,0,-48 up=0,1,0'
LIGHT = ('DVR_VISUAL_LIGHT_SELECT: f=11 table=00001000 set=15 valid=1 bank=1 eye=0 '
         'block=00002000 bytes=48 lights=03 raw_known=03 raw_match0=03 raw_match1=01 '
         'raw_pair_diff=02 hash=00000021 exact_requested=0 native_override=0')
LIGHT_RIGHT = (LIGHT.replace('eye=0', 'eye=1').replace('block=00002000', 'block=00003000')
               .replace('raw_match0=03 raw_match1=01', 'raw_match0=01 raw_match1=03')
               .replace('hash=00000021', 'hash=00000022'))


class DiscriminatorTests(unittest.TestCase):
    def test_physical_extent_not_logical(self):
        r = region_clip(fields(REGION))
        self.assertEqual(r['excluded_gl'], [0, 0, 0, 0])
        self.assertEqual(r['physical'], (240, 427))
        self.assertEqual(r['logical'], (240, 400))

    def test_lower_lcd_band_and_routed_exclusion(self):
        partial = REGION.replace('gl_sc=1:0,0,240,427', 'gl_sc=1:48,0,192,427')
        self.assertEqual(region_clip(fields(partial))['lcd_bottom_band'], 48)
        self.assertIsNone(region_clip(fields(partial.replace('routed=0', 'routed=1'))))
        self.assertIsNone(region_clip(fields(partial.replace('gl_fbo=3', 'gl_fbo=7'))))

    def test_queue_only_not_overlap(self):
        r = analyze('\n'.join((QUEUE, NATIVE, RESIDENT, SOURCE)))
        self.assertEqual(r['errors'], [])
        self.assertEqual(r['exact_queue_missing_secondary'], 1)
        self.assertEqual(len(r['co_submitted_same_area']), 1)
        self.assertEqual(r['coincident_producer_candidates'], 0)
        self.assertIn('not established', r['visual_cause'])

    def test_exact_producer_key_within_frame(self):
        q = QUEUE.replace('model=1000 pass=0 before=0 after=2', 'model=2000 pass=1 before=2 after=4')
        r = analyze('\n'.join((QUEUE, q, NATIVE, RESIDENT, SOURCE, DRAW,
                              DRAW.replace('instance=0x1000', 'instance=0x2000'))))
        self.assertEqual(r['errors'], [])
        self.assertTrue(r['co_submitted_same_area'][0]['exact_queue_receipts'])
        self.assertEqual(r['coincident_producer_candidates'], 1)
        different_frame = DRAW.replace('instance=0x1000', 'instance=0x2000').replace('f=11', 'f=12')
        self.assertEqual(analyze('\n'.join((NATIVE, RESIDENT, SOURCE, DRAW, different_frame)))['coincident_producer_candidates'], 0)

    def test_invalid_counts_and_overflow(self):
        self.assertTrue(analyze(QUEUE.replace('primary_only=2', 'primary_only=3'))['errors'])
        self.assertTrue(analyze(QUEUE+'\n'+QUEUE)['errors'])
        self.assertTrue(analyze(QUEUE+'\nDVR_VISUAL_REGION_OVERFLOW: f=11 limit=128')['overflow'])

    def test_truncated_receipts_report_error(self):
        for row in (NATIVE.replace('model=1000 ', ''), SOURCE.replace('area=FieldLight10 ', ''),
                    'DVR_WORLD_VISUAL_PLAYER_FRAME: f=11 actor_valid=1',
                    'DVR_WORLD_VISUAL_PLAYER_SLOT: f=11 slot=0',
                    'DVR_WORLD_VISUAL_PLAYER: f=11 model=1000'):
            self.assertTrue(analyze(row)['errors'], row)

    def test_player_absence_is_not_optical_rejection(self):
        pf = 'DVR_WORLD_VISUAL_PLAYER_FRAME: f=11 actor=aaaa actor_valid=1 handle=bbbb primary=1000 secondary=0000'
        s = 'DVR_WORLD_VISUAL_PLAYER_SLOT: f=11 slot=0 model=1000 model_valid=1 handle_match=1 registered=1'
        s2 = s.replace('slot=0 model=1000', 'slot=1 model=0000').replace('model_valid=1', 'model_valid=0')
        r = analyze('\n'.join((pf, s, s2)))
        self.assertEqual(r['errors'], [])
        self.assertEqual(r['player_slots'][0]['state'], 'registered node, submission unobserved')
        d = ('DVR_WORLD_VISUAL_PLAYER: f=11 actor=aaaa handle=bbbb pair0=cccc pair1=bbbb '
             'model=1000 optical_rejected=1 added=0')
        self.assertEqual(analyze('\n'.join((pf, s, s2, d)))['player_slots'][0]['state'], 'optical rejected')

    def test_eye_light_pair_and_modes(self):
        log = LIGHT + '\n' + LIGHT_RIGHT
        report = analyze(log)
        require_eye_light(report, 0, [11])
        self.assertEqual(report['errors'], [])
        self.assertEqual(report['eye_light_pairs'][0]['hashes'], [[33], [34]])
        self.assertEqual(report['eye_light_selections'][1]['selected_only'], 2)
        self.assertEqual(report['eye_light_selections'][1]['both_match'], 1)
        require_eye_light(report, 1)
        self.assertTrue(report['errors'])
        exact = analyze(log.replace('exact_requested=0 native_override=0',
                                    'exact_requested=1 native_override=1'))
        require_eye_light(exact, 1)
        self.assertEqual(exact['errors'], [])
        self.assertEqual(exact['eye_light_pairs'][0]['recorded_overrides'], [1, 1])
        self.assertIn('not raster execution', exact['eye_light_cause'])

    def test_light_requires_same_directory_set_bank_and_frame(self):
        for right in (LIGHT_RIGHT.replace('bank=1', 'bank=0'),
                      LIGHT_RIGHT.replace('f=11', 'f=12'),
                      LIGHT_RIGHT.replace('set=15', 'set=16'),
                      LIGHT_RIGHT.replace('table=00001000', 'table=00001100')):
            report = analyze(LIGHT + '\n' + right)
            require_eye_light(report, 0, [11])
            self.assertEqual(report['eye_light_pairs'], [])
            self.assertTrue(report['errors'])
        report = analyze(LIGHT + '\n' + LIGHT_RIGHT)
        require_eye_light(report, 0, [11, 12])
        self.assertTrue(report['errors'])

    def test_light_masks_and_failed_override(self):
        older = LIGHT.replace('raw_match0=03 raw_match1=01', 'raw_match0=01 raw_match1=01')
        report = analyze(older)
        self.assertFalse(report['errors'])
        self.assertEqual(report['eye_light_selections'][0]['mapped_neither'], 2)
        self.assertIn('scratch may be newer', report['eye_light_cause'])
        for bad in (LIGHT.replace('bytes=48', 'bytes=32'),
                    LIGHT.replace('raw_known=03', 'raw_known=01'),
                    LIGHT.replace('raw_pair_diff=02', 'raw_pair_diff=00'),
                    LIGHT.replace('native_override=0', 'native_override=1')):
            self.assertTrue(analyze(bad)['errors'])
        report = analyze((LIGHT+'\n'+LIGHT_RIGHT).replace('exact_requested=0', 'exact_requested=1'))
        require_eye_light(report, 1)
        self.assertTrue(report['errors'])
        self.assertTrue(analyze('DVR_VISUAL_LIGHT_OVERFLOW: f=11 limit=256')['overflow'])


if __name__ == '__main__':
    unittest.main()

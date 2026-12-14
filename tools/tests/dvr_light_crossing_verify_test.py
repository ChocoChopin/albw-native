#!/usr/bin/env python3
"""Synthetic decision-gate tests. No capture or runtime success is asserted."""
import copy
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from dvr_light_crossing_verify import CROSS, FRAMES, MATCH, PHASES, compare


def fixture(corrected):
    names = {f'FieldLight{i}' for i in range(1, 38)}
    result = {k: 'matched' for k in MATCH}
    frame = {f: {'pos': '1,2,3', 'pending': '-1'} for f in FRAMES}
    models = {}
    for f in FRAMES:
        for p in PHASES:
            for n in names:
                bad = f == CROSS and not corrected
                models[f, p, n] = dict(env='12' if bad else '15', materials='3',
                    light_first='13' if bad else '16', light_last='13' if bad else '16',
                    light_hash='bad' if bad else 'good', tracked='15')
    hashes = {(f, e): 'corrected' if corrected and f == CROSS else 'raw'
              for f in FRAMES for e in ('left', 'right')}
    trace = {'DVR_WORLD_VISUAL_MODEL': [dict(f=str(CROSS), phase='native_submit',
        name='fld_o_12', model='1234', enabled='1', added='13', rejected='0', env='15')],
        'DVR_WORLD_LIGHT_DECISION': [], 'DVR_WORLD_LIGHT_SOURCE': [], 'DVR_WORLD_LIGHT_LATE': []}
    if corrected:
        trace['DVR_WORLD_LIGHT_DECISION'].append(dict(f=str(CROSS), course='0', scene='9',
            pending='-1', source_course='0', source_scene='9', candidate='15', conflict='0', resolved='15'))
        trace['DVR_WORLD_LIGHT_SOURCE'].append(dict(f=str(CROSS), accepted='1',
            area='FieldLight10', model='1234', centre='1', enabled='1', env='15', added='13'))
        trace['DVR_WORLD_LIGHT_LATE'].append(dict(f=str(CROSS), rebound='37'))
    return result, frame, models, names, hashes, trace


class DecisionTests(unittest.TestCase):
    def setUp(self):
        self.baseline = fixture(False)
        self.candidate = fixture(True)

    def test_complete_corrected(self):
        r = compare(self.baseline, self.candidate)
        self.assertTrue(r['material_correction_pass'])
        self.assertEqual(r['candidate_corrected_count'], 37)
        self.assertEqual(r['equal_raw_eyes'], 158)
        self.assertIn('not established', r['visual_flash_acceptance'])

    def test_negative_identical(self):
        r = compare(self.baseline, copy.deepcopy(self.baseline))
        self.assertFalse(r['material_correction_pass'])
        self.assertEqual(r['candidate_corrected_count'], 0)
        self.assertEqual(r['equal_raw_eyes'], 160)

    def test_conflicted_authority(self):
        self.candidate[-1]['DVR_WORLD_LIGHT_DECISION'][0]['conflict'] = '1'
        self.assertFalse(compare(self.baseline, self.candidate)['material_correction_pass'])

    def test_partial_correction(self):
        k = CROSS, 'resident_submit', 'FieldLight1'
        self.candidate[2][k] = self.baseline[2][k]
        self.assertEqual(compare(self.baseline, self.candidate)['candidate_corrected_count'], 36)
        self.assertFalse(compare(self.baseline, self.candidate)['material_correction_pass'])

    def test_side_effect(self):
        self.candidate[2][CROSS + 2, 'resident_submit', 'FieldLight1']['light_hash'] = 'different'
        self.assertFalse(compare(self.baseline, self.candidate)['material_correction_pass'])

    def test_unmatched_route(self):
        self.candidate[1][CROSS]['pos'] = 'different'
        with self.assertRaises(ValueError):
            compare(self.baseline, self.candidate)


if __name__ == '__main__':
    unittest.main()

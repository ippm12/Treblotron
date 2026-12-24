"""Run with Python and NumPy. Simulate bad device outputs without a Jetson."""
import contextlib
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import numpy as np

ROOT = Path(__file__).resolve().parents[2] / 'models/temporal_v1'
spec = importlib.util.spec_from_file_location('temporal_engines', ROOT/'engines.py')
engines = importlib.util.module_from_spec(spec)
spec.loader.exec_module(engines)


class AccuracyChecks(unittest.TestCase):
    def setUp(self):
        with np.load(ROOT/'reference.npz', allow_pickle=False) as archive:
            self.data = {k: archive[k] for k in archive.files if k not in ('rgb','A','k')}
        self.events = self.data['decisions'].copy()
        self.points = self.data['fp_points'].copy()
        self.masks = self.data['fp_masks'].copy()

    def assess(self, smoke=True):
        with contextlib.redirect_stdout(io.StringIO()) as log:
            failures = engines.assess(self.data, (self.events, self.points, self.masks), smoke)
        self.log = log.getvalue()
        return '\n'.join(failures)

    def test_jetson_distances_are_diagnostic_when_region_and_accuracy_hold(self):
        # Both points consistent with the reported rounded drift distances.
        for point in ([410.683,66.880], [414.978,66.574]):
            self.points[2,3] = point
            self.assertAlmostEqual(np.linalg.norm(self.data['points'][2,3]-point), 5.50, places=2)
            self.assertAlmostEqual(np.linalg.norm(self.data['fp_points'][2,3]-point), 3.515, places=2)
            self.assertEqual(self.assess(), '')
            self.assertIn('Diagnostic: Visit 2, frame 4', self.log)
            self.assertIn('outside double', self.log)

    def test_both_quantized_paths_can_agree_and_be_wrong(self):
        self.data['points'][2,3] = self.points[2,3] = [413.,74.]
        for smoke in (True, False):
            self.assertIn('label outside double', self.assess(smoke))

    def test_failed_predictions_report_all_events_and_mask_regressions(self):
        self.events[0,0] = True
        self.events[3,5] = False
        self.masks[1,1] = False
        failures = self.assess()
        self.assertIn('false positive', failures)
        self.assertIn('missed dart', failures)
        self.assertIn('mask IoU', failures)

    def test_systematic_deterioration_within_regions(self):
        delta = self.points[self.events]-self.data['targets'][self.events]
        self.points[self.events] += delta/np.linalg.norm(delta,axis=1)[:,None]
        self.assertIn('mean tip error increased', self.assess())

    def test_blade_boundary(self):
        radius = 290*(.9765+5/170)
        self.assertEqual(engines.region([360,360-radius+.01]),'double 20')
        self.assertEqual(engines.region([360,360-radius-.01]),'outside double')

    def test_only_native_success_issues_current_receipts(self):
        with tempfile.TemporaryDirectory() as folder:
            with patch.object(engines,'PLANS',Path(folder)), patch.object(engines,'Native'), \
                 patch.object(engines,'Cpu'), patch.object(engines,'verify',return_value=[]), \
                 contextlib.redirect_stdout(io.StringIO()):
                plans = [engines.plan(n) for n in engines.NAMES]
                for plan in plans:
                    plan.write_bytes(b'plan')
                with patch('sys.argv',['engines.py','check-onnx']):
                    engines.main()
                self.assertFalse(list(Path(folder).glob('*.verified')))
                with patch('sys.argv',['engines.py','verify']):
                    engines.main()
                for plan in plans:
                    receipt = engines.helpers.receipt_path(plan).read_text()
                    self.assertEqual(receipt.splitlines()[0], 'TREBLOTRON_VERIFIED_ENGINE_V2')

    def test_failure_revokes_receipts_even_if_quick_check_passed(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            paths = [root/(n+'.int8.plan.verified') for n in engines.NAMES]
            for p in paths:
                p.write_text('stale')
            val = root/'validation.npz'
            val.write_bytes(b'fake')
            digest = engines.hashlib.sha256(val.read_bytes()).hexdigest()
            with patch.object(engines,'PLANS',root), patch.object(engines,'Native'), \
                 patch.object(engines,'verify',side_effect=[[],['accuracy']]) as verify, \
                 patch.object(engines,'check_files'), patch.object(engines.json,'loads',return_value={
                     **{k:{'inputs':{}} for k in engines.NAMES},'validation_sha256':digest}), \
                 patch('sys.argv',['engines.py','verify','--validation',str(val)]):
                with self.assertRaisesRegex(RuntimeError, 'Accuracy verification failed'):
                    engines.main()
                self.assertEqual(verify.call_count,2)
            self.assertFalse(any(p.exists() for p in paths))


if __name__ == '__main__':
    unittest.main()

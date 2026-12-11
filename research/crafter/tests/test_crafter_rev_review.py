"""Admission audit regressions; no firmware or vehicle I/O."""
import sys
import tempfile
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from crafter_rev_review import review_ocg2,model_identity
from crafter_collect_store import Journal
from test_crafter_collect_analytics import record

class RevReviewTests(unittest.TestCase):
    def test_existing_model(self):
        self.assertEqual(len(model_identity()),64)

    def test_ocg2_does_not_invent_features(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"journal.sqlite3"
            with Journal(p) as j:j.append(record([{}, {}, {}]))
            rows=list(review_ocg2(p))
            self.assertEqual(len(rows),1)
            r=rows[0]
            self.assertTrue(r["simulated"])
            self.assertEqual(r["accepted_group15_snapshots"],3)
            self.assertEqual(r["eligible_training_windows"],0)
            self.assertFalse(r["training_performed"])
            self.assertFalse(r["production_model_modified"])

if __name__=="__main__":
    unittest.main()

"""Chronological synthetic C1 research tests, not road-test evidence."""
import csv
import tempfile
import unittest
from pathlib import Path
from test_crafter_capture_review import metadata, row, window, PADDING
import crafter_capture_review as capture
import crafter_regen_fuel as fuel


def fuel_row(t, code=20, rpm=96, torque=91, status="framing_ok"):
    reply = "610F"+f"0169{rpm:02X}347A502314{code:02X}347A{torque:02X}"+PADDING*4
    return row(15,t,t+5,status=status,reply=reply)


def synthetic(clear=25, code=20, validation_code=None, after=30):
    records=[]
    for i in range(clear):
        if i:
            rate=validation_code if validation_code is not None and i>fuel.TRAIN else code
            records.append(fuel_row(i*100-50,rate))
        records.extend(window(i*100))
    records.extend([fuel_row(clear*100-50,after),*window(clear*100,low=1,pre=162,post=167,soot=100)])
    records.extend([fuel_row((clear+1)*100-50,after),*window((clear+1)*100,low=1,pre=180,post=190,soot=96)])
    records.extend([fuel_row((clear+2)*100-50,after),*window((clear+2)*100,low=1,pre=183,post=193,soot=92)])
    return records


class RegenFuelTest(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.path=Path(self.temp.name)/"s000001.raw"
        self.meta=metadata()
        self.meta["custom_pids"].append({"cmd":"210F","header":"7E0","reply_header":"7E8",
                                         "reply_bytes":26,"reply_capture":True})
    def tearDown(self):
        self.temp.cleanup()
    def read(self, rows, include_fuel=True):
        with self.path.open("w",newline="") as f:
            w=csv.writer(f);w.writerow(["uptime_ms","pid","hex"]);w.writerows(rows)
        return list(capture.read_capture(self.path,self.meta,include_fuel=include_fuel))
    def analyze(self, rows, **kwargs):
        rec=self.read(rows)
        t=capture.episode_review(rec,40,150,include_timeline=True)["timeline"]
        return fuel.analyze(rec,t,40,150,**kwargs)
    def test_prior_reference_and_signed_difference(self):
        r=self.analyze(synthetic())
        self.assertEqual(r["status"],"candidate_comparison")
        self.assertEqual(r["counts"]["training_samples"],16)
        self.assertEqual(r["counts"]["validation_samples"],8)
        self.assertEqual(r["validated_cells"],1)
        self.assertEqual(r["counts"]["matched_control_samples"],2)
        self.assertAlmostEqual(r["clear_holdout_mae_lph"],0)
        self.assertAlmostEqual(r["matched_control_mean_residual_lph"],10*100/510,delta=.01)
        self.assertIsNone(r["physical_extra_fuel_l"])
        self.assertIsNone(r["regeneration_active"])
        self.assertFalse(r["production_model_modified"])
        r=self.analyze(synthetic(after=10))
        self.assertAlmostEqual(r["matched_control_mean_residual_lph"],-10*100/510,delta=.01)
    def test_no_future_learning_or_failed_holdout(self):
        for rows in (synthetic(clear=16),synthetic(validation_code=45)):
            r=self.analyze(rows)
            self.assertEqual(r["status"],"insufficient_evidence")
            self.assertEqual(r["validated_cells"],0)
            self.assertIsNone(r["matched_control_mean_residual_lph"])
        rows=synthetic(clear=5)
        for i in range(8,40):
            rows.extend([fuel_row(i*100-50),*window(i*100)])
        r=self.analyze(rows)
        self.assertEqual(r["validated_cells"],1)
        self.assertEqual(r["counts"].get("matched_control_samples",0),0)
        self.assertIsNone(r["matched_control_mean_residual_lph"])
    def test_missing_multiple_stale_wrong_support_and_clipped(self):
        base=synthetic()
        for replacement in ([fuel_row(2550,status="read_failed")],
                            [fuel_row(2550),fuel_row(2560)],
                            [fuel_row(2550,code=255)],
                            [fuel_row(2550,torque=92)],
                            []):
            rows=[r for r in base if r[0]!=2555]+replacement
            rows.sort(key=lambda r:r[0])
            r=self.analyze(rows)
            self.assertEqual(r["counts"].get("matched_control_samples",0),1)
        r=self.analyze(base,capture_incomplete=True)
        self.assertEqual(r["status"],"capture_incomplete")
        self.assertIsNone(r["matched_control_mean_residual_lph"])
    def test_barriers_and_control_transition(self):
        rows=synthetic()
        # Insert a real capture barrier before the final candidate.
        rows.append(row(68,2670,2675,status="link_changed",reply=""))
        rows.sort(key=lambda r:r[0])
        r=self.analyze(rows)
        self.assertLess(r["counts"].get("matched_control_samples",0),2)
        a=dict(start_ms=0,end_ms=35,phase="control_mask_clear",pre=360,post=390,soot=100)
        b=dict(a,start_ms=100,end_ms=135)
        self.assertEqual(fuel.classify(a,b,150),"clear_candidate")
        for changed in (dict(b,phase="control_cleared"),dict(b,pre=372),
                        dict(b,soot=98),dict(b,reset_requested=True),
                        dict(b,counter_drop_fields=["fuel"]),dict(b,start_ms=34),
                        dict(b,end_ms=400)):
            self.assertIsNone(fuel.classify(a,changed,150))
    def test_fuel_group_is_opt_in_and_checked(self):
        rows=synthetic(clear=3)
        self.assertNotIn(15,{r["group"] for r in self.read(rows,False)})
        self.assertIn(15,{r["group"] for r in self.read(rows)})
        self.meta["custom_pids"].pop()
        with self.assertRaises(ValueError):self.read(rows)
        self.meta["custom_pids"].append({"cmd":"210F","header":"7E0","reply_header":"7E8",
                                         "reply_bytes":26,"reply_capture":True})
        bad=fuel_row(0)
        bad[2]="610F016960".encode().hex()
        self.assertEqual(self.read([bad])[0]["status"],"layout_rejected")

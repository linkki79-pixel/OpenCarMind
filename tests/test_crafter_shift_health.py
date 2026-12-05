"""Synthetic reference observations, never a real vehicle test."""
import csv
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
import crafter_shift_health as health


class ShiftHealthTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name)/"reference.csv"

    @staticmethod
    def sample(t, rpm=1800, input_rpm=1800, gear="3", target="3",
               clutch="closed", shift="steady", pump="off", pressure=50, **overrides):
        row = dict(zip(health.COLUMNS,(t,t,t,rpm,input_rpm,gear,target,clutch,shift,
                                      t,t,pump,pressure)))
        row.update(overrides)
        return row

    def write(self, rows):
        with self.path.open("w",newline="") as file:
            writer=csv.DictWriter(file,fieldnames=health.COLUMNS)
            writer.writeheader()
            writer.writerows(rows)

    def analyze(self, rows, **overrides):
        self.write(rows)
        args=dict(source="synthetic",common_clock=True,max_age=.25,max_window=.1,
                  max_gap=1.1,min_rpm=700,settle_s=1,threshold=100,min_episode=2)
        args.update(overrides)
        return health.analyze(self.path,**args)

    def test_normal_shift_and_settling_are_not_counted(self):
        rows=[self.sample(0),self.sample(1),self.sample(2,input_rpm=900,
             clutch="slipping",shift="shifting",target="4"),
              self.sample(3,input_rpm=1400,gear="4",target="4"),
              self.sample(4,gear="4",target="4"),self.sample(5,gear="4",target="4")]
        c=self.analyze(rows)["clutch"]
        self.assertEqual(c["qualifying_episodes"],0)
        self.assertEqual(c["episodes"],[])
        self.assertEqual(c["covered_steady_s"],1)
        self.assertEqual(c["peak_abs_delta_rpm"],0)
        self.assertEqual(c["above_threshold_observed_s"],0)
        self.assertIsNone(c["physical_clutch_fault"])

    def test_persistent_signed_speed_difference(self):
        for delta in (150,-150):
            with self.subTest(delta=delta):
                rows=[self.sample(t,input_rpm=1800-delta) for t in range(5)]
                r=self.analyze(rows)
                c=r["clutch"]
                self.assertEqual(c["covered_steady_s"],3)
                self.assertEqual(c["above_threshold_observed_s"],3)
                self.assertEqual(c["covered_fraction"],.75)
                self.assertEqual(c["endpoint_weighted_abs_delta_rpm"],150)
                self.assertEqual(c["qualifying_episodes"],1)
                e,=c["episodes"]
                self.assertEqual(e["observed_span_s"],3)
                self.assertEqual(e["signed_first_rpm"],delta)
                self.assertEqual(e["end_reason"],"capture_ended")
                self.assertFalse(r["vehicle_validated"])

    def test_missing_and_unsettled_values_break_continuity(self):
        start=[self.sample(t,input_rpm=1500) for t in range(3)]
        invalids=[dict(input_rpm=None),dict(engine_rpm=None),dict(gear="N",target="N"),
                  dict(gear="R",target="R"),dict(gear="4",target="3"),
                  dict(clutch="unknown"),dict(clutch="open"),dict(shift="unknown"),
                  dict(rpm=500),dict(drive_start_s=2.6,drive_end_s=2.7),
                  dict(drive_start_s=2.85,drive_end_s=3),
                  dict(drive_start_s=None,drive_end_s=None,engine_rpm=None,input_rpm=None,
                       actual_gear="",target_gear="",clutch="unknown",shift="unknown")]
        # Input row aliases: sample() handles gear/target/clutch/shift;
        # direct state field overrides deliberately test missing-window contract.
        for kw in invalids:
            with self.subTest(kw=kw):
                tail=[self.sample(4,input_rpm=1500),self.sample(5,input_rpm=1500)]
                c=self.analyze(start+[self.sample(3,**kw)]+tail)["clutch"]
                self.assertEqual(c["qualifying_episodes"],0)
                self.assertEqual(c["covered_steady_s"],1)
                self.assertEqual(c["above_threshold_observed_s"],1)
        c=self.analyze(start+[self.sample(6,input_rpm=1500),self.sample(7,input_rpm=1500)])["clutch"]
        self.assertEqual(c["qualifying_episodes"],0)
        self.assertEqual(c["covered_steady_s"],1)
        self.assertEqual(c["episodes"][0]["end_reason"],"gear_change_or_gap")

    def test_sign_change_not_continuous_excess(self):
        c=self.analyze([self.sample(t,input_rpm=1600 if t<3 else 2000)
                        for t in range(5)])["clutch"]
        self.assertEqual(c["above_threshold_observed_s"],2)
        self.assertEqual(c["qualifying_episodes"],0)
        self.assertEqual(c["episodes"][0]["end_reason"],"sign_change")

    def test_hydraulic_coverage_and_cycle_observations(self):
        rows=[self.sample(t,pump=p,pressure=v) for t,(p,v) in enumerate(
            [("off",44),("off",40),("on",39),("on",47),("on",55),
             ("off",54),("off",50),("off",46)])]
        h=self.analyze(rows)["hydraulic"]
        self.assertEqual(h["observed_off_to_on"],1)
        self.assertEqual(h["observed_on_to_off"],1)
        self.assertEqual(h["observed_on_s"],2)
        self.assertEqual(h["observed_off_s"],3)
        self.assertAlmostEqual(h["on_fraction_of_covered"],.4)
        self.assertAlmostEqual(h["covered_fraction"],5/7)
        self.assertEqual(h["endpoint_pressure_rate_bar_s"],{"on":8,"off":-4})
        self.assertEqual(h["runs"][1]["signed_pressure_change_bar"],16)
        self.assertEqual(h["minimum_pressure_bar"],39)
        self.assertEqual(h["maximum_pressure_bar"],55)
        self.assertIsNone(h["physical_hydraulic_fault"])

    def test_unknown_pump_missing_pressure_and_gap(self):
        rows=[self.sample(0,pump="on",pressure=40),self.sample(1,pump="on",pressure=None),
              self.sample(2,pump="on",pressure=50),self.sample(3,pump="unknown",pressure=51),
              self.sample(4,pump="off",pressure=50),self.sample(7,pump="off",pressure=40)]
        h=self.analyze(rows)["hydraulic"]
        self.assertEqual(h["observed_on_s"],2)
        self.assertEqual(h["observed_off_s"],0)
        self.assertEqual(h["observed_on_to_off"],0)
        self.assertEqual(h["pressure_covered_s"],{"on":0,"off":0})
        self.assertEqual(h["endpoint_pressure_rate_bar_s"],{"on":None,"off":None})
        self.assertEqual(h["counts"]["gap"],1)

    def test_empty_singleton_and_no_measurements(self):
        for rows in ([],[self.sample(0)]):
            r=self.analyze(rows)
            self.assertIsNone(r["clutch"]["above_threshold_observed_s"])
            self.assertIsNone(r["hydraulic"]["on_fraction_of_covered"])
            self.assertIsNone(r["hydraulic"]["observed_on_s"])
            self.assertEqual(r["hydraulic"]["observed_off_to_on"],0)
        r=self.analyze([self.sample(0,pressure=None,pump="unknown")])
        self.assertIsNone(r["hydraulic"]["minimum_pressure_bar"])

    def test_invalid_input_rejected_not_silently_sorted(self):
        for rows in (
            [self.sample(1),self.sample(0)],[self.sample(0),self.sample(0)],
            [self.sample(0),self.sample(1,drive_start_s=0,drive_end_s=0)],
            [self.sample(0,hyd_end_s=1)],[self.sample(0,rpm=float("nan"))],
            [self.sample(0,gear="7")],[self.sample(0,pump="maybe")],
            [self.sample(0,drive_start_s=None,drive_end_s=None)],
            [self.sample(0,pressure=-1)],
        ):
            with self.subTest(rows=rows),self.assertRaises(ValueError):
                self.analyze(rows)
        for settings in (dict(common_clock=False),dict(source="unverified"),
                         dict(max_age=float("inf")),dict(max_window=.5),dict(settle_s=0)):
            with self.subTest(settings=settings),self.assertRaises(ValueError):
                self.analyze([self.sample(0)],**settings)

    def test_cli_requires_explicit_opt_in(self):
        self.write([self.sample(t,input_rpm=1500) for t in range(5)])
        command=[sys.executable,str(ROOT/"tools/crafter_shift_health.py"),str(self.path),
                 "--source","synthetic","--max-age",".25","--max-window",".1",
                 "--max-gap","1.1","--min-rpm","700","--settle-s","1",
                 "--threshold","100","--min-episode","2"]
        p=subprocess.run(command,capture_output=True,text=True)
        self.assertEqual(p.returncode,2)
        p=subprocess.run(command+["--confirm-common-clock"],capture_output=True,text=True,check=True)
        self.assertEqual(json.loads(p.stdout)["clutch"]["qualifying_episodes"],1)


if __name__=="__main__":
    unittest.main()

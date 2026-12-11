"""Synthetic observation timing and fuel-integral guards; no real-car data."""
import unittest
import test_crafter_regen_fuel as fixture
from test_crafter_regen_fuel import synthetic, fuel_row
from test_crafter_capture_review import window,row
from crafter_dpf_intervals import observation_runs

# Avoid importing the previous unittest class into this module's discovery.
class DpfIntervalTest(unittest.TestCase):
    def setUp(self):
        self.fixture=fixture.RegenFuelTest()
        self.fixture.setUp()
        self.addCleanup(self.fixture.tearDown)

    def test_signed_litres_partial_coverage(self):
        for code in (30,10,20):
            with self.subTest(code=code):
                result=self.fixture.analyze(synthetic(after=code))
                r=result["integrated_control_fuel"]
                self.assertEqual(r["intervals"],1)
                self.assertEqual(r["covered_ms"],100)
                self.assertEqual(r["observed_span_ms"],200)
                self.assertAlmostEqual(r["covered_fraction"],.5)
                self.assertAlmostEqual(r["residual_l"],(code-20)*100/510*100/3600000,delta=1e-6)
                self.assertAlmostEqual(r["ecu_l"]-r["reference_l"],r["residual_l"])
                self.assertIsNone(result["physical_extra_fuel_l"])
                self.assertEqual(result["control_run_fuel"][0]["fuel_integral"],r)

    def test_long_synthetic_run_known_volume(self):
        # 120 adjacent 5-second intervals, exact constant rate difference.
        rows=synthetic()
        for i in range(28,147):
            rows.extend([fuel_row(i*100-50,30),*window(i*100,low=1,pre=185,post=195,soot=90)])
        # Scale the synthetic acquisition clock, including start timestamps.
        scaled=[]
        for end,tag,raw in rows:
            prefix,start=tag.rsplit(":",1)
            scaled.append([end*50,prefix+":"+str(int(start)*50),raw])
        rec=self.fixture.read(scaled)
        import crafter_capture_review as capture
        import crafter_regen_fuel as fuel
        timeline=capture.episode_review(rec,2000,7500,include_timeline=True)["timeline"]
        r=fuel.analyze(rec,timeline,2000,7500)["integrated_control_fuel"]
        self.assertEqual(r["intervals"],120)
        self.assertEqual(r["covered_ms"],600000)
        # Compare with the exact decoded interval centres (quantized label).
        expected=(fuel.bounded(rec[-5]["decoded"]["cells"][2])-
                  fuel.bounded(next(x for x in rec if x["group"]==15)["decoded"]["cells"][2]))/6
        self.assertAlmostEqual(r["residual_l"],expected,places=10)
        self.assertAlmostEqual(r["residual_l"],10*100/510/6,delta=.001)

    def test_missing_middle_sample_and_reset_split(self):
        rows=synthetic()+[fuel_row(2750,30),*window(2800,low=1,pre=185,post=195,soot=90),
                          fuel_row(2850,30),*window(2900,low=1,pre=186,post=196,soot=88)]
        self.assertEqual(self.fixture.analyze(rows)["integrated_control_fuel"]["intervals"],3)
        lost=[x for x in rows if x[0]!=2655]
        r=self.fixture.analyze(lost)["integrated_control_fuel"]
        self.assertEqual(r["intervals"],1)
        self.assertEqual(r["covered_ms"],100)
        reset=synthetic()+[fuel_row(2750,30),*window(2800,low=1,pre=185,post=195,soot=90,reset=1),
                           fuel_row(2850,30),*window(2900,low=1,pre=186,post=196,soot=88)]
        result=self.fixture.analyze(reset)
        self.assertEqual(result["integrated_control_fuel"]["intervals"],1)
        self.assertEqual(len(result["control_run_fuel"]),2)
        self.assertIsNone(result["control_run_fuel"][1]["fuel_integral"]["residual_l"])

    def test_incomplete_and_unvalidated_are_not_zero(self):
        for kwargs,rows in (({},synthetic(clear=10)),({"capture_incomplete":True},synthetic())):
            r=self.fixture.analyze(rows,**kwargs)["integrated_control_fuel"]
            self.assertEqual(r["intervals"],0)
            self.assertEqual(r["covered_ms"],0)
            self.assertIsNone(r["residual_l"])
        self.assertEqual(self.fixture.analyze(synthetic(),capture_incomplete=True)["control_run_fuel"],[])

    def test_gap_and_link_change(self):
        rows=synthetic()+[fuel_row(3050,30),*window(3100,low=1,pre=185,post=195,soot=90)]
        r=self.fixture.analyze(rows)
        self.assertEqual(r["integrated_control_fuel"]["intervals"],1)
        self.assertEqual(len(r["control_run_fuel"]),2)
        self.assertIsNone(r["control_run_fuel"][1]["previous_observed_start_separation_ms"])
        rows=synthetic()+[row(68,2750,2755,status="link_changed",reply="")]
        for i in range(28,32):
            rows.extend([fuel_row(i*100-20,30),*window(i*100,low=1,pre=185+i,post=195+i,soot=90-i)])
        r=self.fixture.analyze(rows)
        self.assertEqual(r["integrated_control_fuel"]["intervals"],1)
        self.assertEqual(r["validated_cells"],0)

    @staticmethod
    def trace(i,phase,dist=10,time=10,reset=False,drop=False):
        return dict(start_ms=i*100,end_ms=i*100+35,phase=phase,
                    reset_requested=reset,counter_drop_fields=["fuel"] if drop else [],
                    counter_codes=dict(distance=dist,time=time,fuel=10))

    def test_bracketed_runs_and_conditional_spacing(self):
        clear="control_mask_clear"; active="control_requested"
        hot="heating_and_soot_drop_with_control"
        t=[self.trace(0,clear),self.trace(1,active),self.trace(2,hot),
           self.trace(3,clear),self.trace(4,clear),self.trace(5,active,11,11),
           self.trace(6,hot,11,11),self.trace(7,clear,11,11)]
        runs,idx=observation_runs(t,150)
        a,b=runs
        self.assertEqual(a["observed_span_ms"],100)
        self.assertEqual(a["conditional_span_bounds_ms"],[65,335])
        self.assertEqual(b["previous_observed_start_separation_ms"],400)
        self.assertAlmostEqual(b["same_baseline_distance_delta_km"][0],.001)
        self.assertAlmostEqual(b["same_baseline_distance_delta_km"][1],19.999)
        self.assertEqual(idx[2]["run_id"],1)
        self.assertEqual(idx[6]["run_id"],2)
        self.assertEqual(observation_runs(t,150,True),([],{}))

    def test_spacing_never_bridges_ambiguous_or_counter_decrease(self):
        c="control_mask_clear"; a="control_requested"
        for middle in (self.trace(3,c,reset=True),self.trace(3,"mixed_masks"),
                       self.trace(3,c,dist=9),self.trace(3,c,drop=True)):
            t=[self.trace(0,c),self.trace(1,a),self.trace(2,a),middle,
               self.trace(4,c),self.trace(5,a),self.trace(6,a),self.trace(7,c)]
            runs,_=observation_runs(t,150)
            self.assertIsNone(runs[1]["previous_observed_start_separation_ms"])
        t=[self.trace(0,c,255),self.trace(1,a,255),self.trace(2,c,255),
           self.trace(3,a,255),self.trace(4,c,255)]
        runs,_=observation_runs(t,150)
        self.assertEqual(runs[1]["previous_observed_start_separation_ms"],200)
        self.assertIsNone(runs[1]["same_baseline_distance_delta_km"])
        self.assertIsNone(runs[0]["distance_since_ecu_baseline_km"])

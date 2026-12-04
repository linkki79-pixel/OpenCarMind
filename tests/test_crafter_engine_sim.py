"""Static/synthetic engine reply tests; no physical vehicle evidence."""
import json
import subprocess
import sys
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/"tools"))
import crafter_dpf_group as groups
import crafter_capture_review as capture
import crafter_engine_sim as sim


class EngineSimulationTest(unittest.TestCase):
    def test_exact_inverse_all_codes(self):
        for f in (groups.ENGINE_RPM,groups.INJECTION_REQUEST,groups.ECU_FUEL):
            for code in range(256):
                lo,hi=groups.raw_interval(f,code)
                self.assertEqual(sim.encode(f,lo),code)
                if lo>0:self.assertLess(sim.encode(f,lo-1),code)
                if hi is not None:
                    self.assertEqual(sim.encode(f,hi),code)
                    self.assertGreater(sim.encode(f,hi+1),code)

    def test_simulated_replies(self):
        for rpm,iq,fuel in ((800,500,72),(2000,1000,361),(3000,3500,2000),(1800,0,0)):
            for g,checks in ((1,((0,rpm),(1,iq/100))),(15,((0,rpm),(2,fuel/100)))):
                p=sim.simulate(g,rpm,iq,fuel)
                self.assertEqual(capture.adapter_payload(sim.elm_format(p)),p)
                result=groups.decode_response(bytes((0x21,g)),p)
                self.assertFalse(result["vehicle_validated"])
                for idx,value in checks:
                    c=result["cells"][idx]
                    self.assertLessEqual(c["minimum"],value)
                    self.assertGreaterEqual(c["maximum"],value)
        g1=groups.decode_response(bytes.fromhex("2101"),sim.simulate(1,2000,1000,361))
        self.assertEqual(g1["cells"][1]["name"],"injection_quantity_request")
        g15=groups.decode_response(bytes.fromhex("210F"),sim.simulate(15,2000,1000,361))
        self.assertEqual(g15["cells"][1]["name"],"modeled_internal_torque")
        self.assertEqual(g15["cells"][3]["name"],"driver_internal_torque_request")
        # These cells are synthetic zero codes, not torque measurements.
        self.assertTrue(g15["cells"][1]["lower_clipped"])
        self.assertIsNone(g15["cells"][1]["minimum"])
        self.assertEqual((g15["cells"][2]["minimum"],g15["cells"][2]["maximum"]),(3.53,3.72))

    def test_same_source_all_representable_fuel(self):
        for raw in range(32768):
            d=sim.encode(groups.ECU_FUEL,raw)
            c=min(65534,raw*694//217)
            result=sim.same_source_fuel_check(d,c)
            if d==255 or c>=65534:
                self.assertIsNone(result["same_raw_compatible"])
            else:
                self.assertTrue(result["same_raw_compatible"])
                self.assertEqual(result["can_raw"],raw)
        self.assertFalse(sim.same_source_fuel_check(0,361*694//217)["same_raw_compatible"])
        self.assertEqual(sim.same_source_fuel_check(1,1)["status"],"invalid_can_word")
        self.assertIsNone(sim.same_source_fuel_check(255,0)["same_raw_compatible"])

    def test_invalid_and_clipped(self):
        for values in ((1,-1,0,0),(1,0,32768,0),(15,0,0,-1),(68,0,0,0)):
            with self.assertRaises(ValueError):sim.simulate(*values)
        p=bytearray(sim.simulate(15,2000,1000,6000))
        c=groups.decode_response(bytes.fromhex("210F"),bytes(p))["cells"][2]
        self.assertTrue(c["upper_clipped"])
        self.assertIsNone(c["maximum"])
        p[9]=21
        with self.assertRaises(ValueError):groups.decode_response(bytes.fromhex("210F"),bytes(p))
        with self.assertRaises(ValueError):groups.decode_response(bytes.fromhex("2101"),sim.simulate(15,2000,1000,361))

    def test_cli(self):
        p=subprocess.run([sys.executable,str(ROOT/"tools/crafter_engine_sim.py"),
                          "--rpm","2000","--injection-cmg","1000","--fuel-clph","361"],
                          capture_output=True,text=True)
        self.assertEqual(p.returncode,0,p.stderr)
        result=json.loads(p.stdout)
        self.assertTrue(result["synthetic"])
        self.assertFalse(result["vehicle_validated"])
        self.assertTrue(result["fuel_encoding_consistency"]["same_raw_compatible"])


if __name__=="__main__":
    unittest.main()

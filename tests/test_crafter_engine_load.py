"""Static/synthetic checks of the verified engine-load group fields."""
import sys
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/"tools"))
import crafter_dpf_group as dpf


def encode(field, raw):
    q=abs(raw*field.multiplier)//10000
    if raw<0:q=-q
    return max(0,min(255,q+field.offset))


class EngineLoadTest(unittest.TestCase):
    def test_inverse_all_codes(self):
        names=("MAIN_INJ_ANGLE","MAIN_INJ_ET","RAIL_PEAK","RAIL_TARGET","DRIVER_TORQUE",
               "PROTECTION_TORQUE","SMOKE_TORQUE","INTERNAL_TORQUE","BOOST_TARGET",
               "BOOST_FILTERED","BOOST_CONTROL","AMBIENT_PRESSURE","INTAKE_PRESSURE")
        for name in names:
            f=getattr(dpf,name)
            for code in range(256):
                lo,hi=dpf.raw_interval(f,code)
                if lo is not None:
                    self.assertEqual(encode(f,lo),code,(name,code))
                    if f.signed or lo>0:self.assertLess(encode(f,lo-1),code)
                if hi is not None:
                    self.assertEqual(encode(f,hi),code,(name,code))
                    self.assertGreater(encode(f,hi+1),code)

    def test_known_group_cells(self):
        replies={
            4:("016960 1B1F7C 160A4B 644596 080A00 274625 250000 0509B4",
               {2:("main_injection_desired_angle",-1.4),3:("main_injection_energization_time",755),
                4:("rail_pressure_peak",1025)}),
            8:("016960 347A98 347A9C 347A9A "+"250000 "*4,
               {2:("driver_internal_torque_request",250),3:("engine_protection_torque_limit",260),
                4:("smoke_internal_torque_limit",255)}),
            11:("016960 12FFB4 12FFB0 17658C "+"250000 "*4,
                {2:("boost_pressure_target",1840),3:("filtered_boost_pressure",1800),
                 4:("boost_control_ratio",55)}),
            15:("016960 347A84 231412 347A98 "+"250000 "*4,
                {2:("modeled_internal_torque",201),4:("driver_internal_torque_request",250)}),
            22:("016960 644593 644596 17658C "+"250000 "*4,
                {2:("rail_pressure_target",1002),3:("rail_pressure_peak",1025)}),
            24:("016960 12FF62 12FF60 12FFB0 100200 101F00 250000 250000",
                {2:("ambient_pressure",1005),3:("filtered_intake_pressure",985),4:("filtered_boost_pressure",1800)}),
        }
        for g,(body,checks) in replies.items():
            r=dpf.decode_response(bytes((0x21,g)),bytes((0x61,g))+bytes.fromhex(body))
            for slot,(name,value) in checks.items():
                c=r["cells"][slot-1]
                self.assertEqual(c["name"],name)
                self.assertLessEqual(c["minimum"],value,(g,slot,c))
                self.assertGreaterEqual(c["maximum"],value,(g,slot,c))

    def test_gauge_boost_quantization_bounds(self):
        # Independent exact integer inverse of each pressure encoder.
        # The CSV subtracts the two same-response bin centres. Verify the
        # complete possible range of physical differences for every pair.
        from fractions import Fraction
        bounds=[dpf.raw_interval(dpf.AMBIENT_PRESSURE,c) for c in range(1,255)]
        max_error=Fraction(0)
        for a,(alo,ahi) in enumerate(bounds,1):
            for b,(blo,bhi) in enumerate(bounds,1):
                estimate=Fraction(b-a,98)
                lo=Fraction(blo-ahi,1000)
                hi=Fraction(bhi-alo,1000)
                self.assertLessEqual(lo,estimate)
                self.assertLessEqual(estimate,hi)
                max_error=max(max_error,estimate-lo,hi-estimate)
        self.assertLessEqual(max_error,Fraction(1,98))

    def test_signed_clipping_and_rail_units(self):
        r=dpf.decode_group(4,bytes.fromhex("016960 1B1F00 160A00 6445FF"))
        self.assertIsNone(r["cells"][1]["minimum"])
        self.assertTrue(r["cells"][1]["lower_clipped"])
        self.assertEqual(r["cells"][2]["minimum"],0)
        self.assertEqual(r["cells"][3]["unit"],"bar")
        self.assertIsNone(r["cells"][3]["maximum"])
        self.assertIsNone(r["regeneration_active"])

if __name__=="__main__":unittest.main()

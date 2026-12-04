"""Synthetic evidence tests, never a vehicle calibration or live status proof."""
import csv
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/"tools"))
import crafter_dpf_group as dpf
import crafter_regen_timeline as timeline


def ctrl(low=0,shifted=0,high=0):
    return (bytes.fromhex("6145")+b"".join(bytes((16,255,x)) for x in (high,0,shifted,low))+
            bytes.fromhex("250000")*4).hex()


def temp(pre=200,post=205,soot=64,turbo=216):
    return (bytes.fromhex("614B")+bytes((5,60,turbo,5,60,pre,23,101,soot,5,60,post))+
            bytes.fromhex("250000")*4).hex()


def row(t,low=0,shifted=0,pre=200,post=205,soot=64,skew=0):
    return dict(control_time_s=t,temperature_time_s=t+skew,
                reply69_hex=ctrl(low,shifted),reply75_hex=temp(pre,post,soot))


class RegenTimelineTest(unittest.TestCase):
    def test_all_temperature_codes(self):
        for code in range(256):
            result=dpf.decode_response(bytes.fromhex("214B"),bytes.fromhex(temp(code,code,64,code)))
            for j in (0,1,3):
                cell=result["cells"][j]
                self.assertEqual(cell["display_c"],6*(code-100) if 0<code<255 else None)
                self.assertEqual(cell["nominal_step_c"],6)
                self.assertFalse(cell["physical_raw_scale_verified"])
                for key in ("raw_lower","raw_upper"):
                    v=cell[key]
                    if v is not None:
                        product=v*167
                        q=abs(product)//10000
                        if product<0:q=-q
                        self.assertEqual(max(0,min(255,q+54)),code)
        r=dpf.decode_group(67,bytes.fromhex("053CC8053CCE71FF8071FF80"))
        self.assertEqual(r["cells"][0]["display_c"],600)
        self.assertEqual(r["cells"][1]["name"],"pre_dpf_model_temperature_candidate")

    def test_control_and_temperature_trends(self):
        rows=[row(0),row(1,low=1,pre=203,post=208),
              row(2,low=1,pre=206,post=211,soot=61),
              row(3,low=1,shifted=2,pre=209,post=214),
              row(4,shifted=2,pre=210,post=214),
              row(5,low=1,pre=210,post=214),
              row(6,pre=207,post=211,soot=59)]
        out=list(timeline.analyze(rows,0.5,2))
        self.assertEqual(out[0]["control_evidence"],"zero_status_word")
        self.assertEqual(out[1]["phase_evidence"],"warming_with_control_bits")
        self.assertEqual(out[2]["soot_trend"],"decreasing")
        self.assertEqual(out[3]["control_evidence"],"both_masks_set")
        self.assertEqual(out[3]["phase_evidence"],"both_masks_set")
        self.assertEqual(out[4]["phase_evidence"],"shifted_mask_set")
        self.assertEqual(out[6]["phase_evidence"],"cooling_after_control_bits_clear")
        self.assertTrue(all(x["regeneration_active"] is None for x in out))

    def test_invalid_pair_breaks_trends(self):
        a,b,c,d,e=row(0),row(1,skew=2),row(4,low=1,pre=210,post=215),row(10,pre=200,post=205),row(11)
        e["reply75_hex"]="7F2178"
        out=list(timeline.analyze([a,b,c,d,e,row(12)],0.5,2))
        self.assertEqual(out[1]["reason"],"pair_skew")
        self.assertEqual(out[2]["temperature_trend"],"unknown")
        self.assertEqual(out[3]["temperature_trend"],"unknown")
        self.assertEqual(out[4]["status"],"unavailable")
        self.assertEqual(out[5]["temperature_trend"],"unknown")

    def test_saturated_and_mixed(self):
        out=list(timeline.analyze([row(0,soot=255),row(1,low=1,pre=255,post=210,soot=254),
                                   row(2,low=1,pre=200,post=220,soot=253),
                                   row(3,low=1,pre=203,post=217,soot=252)],0.5,2))
        self.assertIsNone(out[1]["pre_dpf_c"])
        self.assertEqual(out[1]["temperature_trend"],"unknown")
        self.assertEqual(out[1]["soot_trend"],"unknown")
        self.assertEqual(out[3]["temperature_trend"],"stable_or_mixed")
        self.assertEqual(out[3]["soot_trend"],"stable_within_two_codes")

    def test_other_bits_and_input_validation(self):
        r=timeline.decode_pair(0,0,ctrl(high=128),temp(),0.5)
        self.assertEqual(r["control_evidence"],"other_status_bits_set")
        with self.assertRaises(ValueError):list(timeline.analyze([row(0),row(0)],0.5,2))
        with self.assertRaises(ValueError):list(timeline.analyze([row(0)],float("nan"),2))
        with self.assertRaises(ValueError):list(timeline.analyze([row(-1)],0.5,2))

    def test_cli(self):
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory)/"capture.csv"
            rows=[row(0),row(1,low=1,pre=203,post=208)]
            with p.open("w",newline="") as f:
                w=csv.DictWriter(f,fieldnames=rows[0]);w.writeheader();w.writerows(rows)
            result=subprocess.run([sys.executable,str(ROOT/"tools/crafter_regen_timeline.py"),str(p),
                                   "--max-pair-skew-s","0.5","--max-gap-s","2"],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertEqual(json.loads(result.stdout.splitlines()[1])["phase_evidence"],"warming_with_control_bits")


if __name__=="__main__":
    unittest.main()

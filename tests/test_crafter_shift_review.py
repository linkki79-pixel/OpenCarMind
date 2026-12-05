"""Simulated Shiftmatic frames through production offline C decoder and review."""
import csv
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/"tools"))
import crafter_shift_review as review


def request(word,gear=0x32,clutch=0x42,bad=False):
    p=((word.bit_count()&1)^bad)<<7
    return word.to_bytes(2,"big").hex()+bytes((gear,clutch,0,p,0,0)).hex()


class ShiftReviewTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory()
        cls.path=Path(cls.tmp.name)
        cls.exe=cls.path/"replay"
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",
                        "-I",str(ROOT/"main"),str(ROOT/"tools/crafter_can_replay.c"),
                        str(ROOT/"main/crafter_can.c"),"-o",str(cls.exe)],check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def replay(self,frames):
        log="".join(f"({t:.6f}) can0 {cid}#{data}\n" for t,cid,data in frames)
        p=subprocess.run([str(self.exe),"can0"],input=log,text=True,capture_output=True,check=True)
        return p.stdout,list(csv.DictReader(io.StringIO(p.stdout)))

    def test_wire_fields_and_parity(self):
        _,rows=self.replay([(0,"218",request(0x2af1)),(0.01,"212","07D02AF00C8067D0"),
                           (0.02,"418","0000822032000000"),
                           (0.03,"218",request(0x2af1,bad=True)),
                           (0.04,"308","0007D00000000000")])
        self.assertTrue(all(None not in row for row in rows))
        self.assertEqual(rows[0]["egs_request_state"],"max")
        self.assertEqual(rows[0]["egs_request_nm_candidate"],"200.25")
        self.assertEqual(rows[0]["egs_ecu_decoded_nm_candidate"],"200.20")
        self.assertEqual(rows[0]["target_gear_candidate"],"3")
        self.assertEqual(rows[0]["actual_gear_candidate"],"2")
        self.assertEqual(rows[0]["clutch_ecu_state_hex"],"01")
        self.assertEqual(rows[1]["egs_ack_bit"],"1")
        self.assertEqual(rows[1]["egs_enable_bit"],"1")
        self.assertEqual(rows[1]["driver_torque_nm_candidate"],"200.00")
        self.assertEqual(rows[2]["gearbox_temp_c_candidate"],"80.00")
        self.assertEqual(rows[3]["egs_request_state"],"bad_parity")
        self.assertEqual(rows[3]["egs_request_nm_candidate"],"")
        self.assertEqual(rows[3]["actual_gear_raw"],"2")
        self.assertEqual(rows[4]["actual_gear_candidate"],"")
        self.assertEqual(rows[4]["gearbox_temp_c_candidate"],"")

    def test_event_and_agreement_review(self):
        text,rows=self.replay([(0,"218",request(0x2af0)),
                              (0.01,"212","07D02AF00C8067D0"),
                              (0.02,"418","0000822032000000"),
                              (0.04,"218",request(0xaaf0,0x33,0x20)),
                              (0.05,"418","0000820033000000"),
                              (0.06,"218",request(0x2af0,0xff,bad=True)),
                              (0.07,"418","0000FF00FF000000"),
                              (0.08,"218",request(0x2af0,0x34)),
                              (0.3,"418","0000820034000000")])
        result=review.analyze([(float(x["time_s"]),x,"test") for x in rows],0.1,0.15)
        self.assertEqual(result["frame_counts"],{"218":4,"212":1,"418":4})
        self.assertEqual(result["request_states"],{"max":3,"bad_parity":1})
        self.assertEqual(result["response_bit_observations"],{"max_ack1_enable1":1})
        self.assertEqual(result["gear_pair_comparison"],{"both_agree":2,"unavailable_or_unmapped":1,"stale_pair":1})
        self.assertEqual(len(result["gear_code_changes"]),2)
        self.assertEqual(result["toggle_changes_within_gap"],2)
        self.assertFalse(result["vehicle_validated"])
        self.assertEqual(result["actual_gear_candidate_counts"],
                         {"218":{"2":1,"3":1,"unmapped":1,"4":1},"418":{"2":1,"3":1,"unmapped":1,"4":1}})
        self.assertEqual(result["gearbox_temperature_candidate"],
                         {"source":"418","samples":3,"unavailable":1,"minimum_c":80,"maximum_c":80})

        path=self.path/"shift.csv";path.write_text(text)
        p=subprocess.run([sys.executable,str(ROOT/"tools/crafter_shift_review.py"),str(path),
                          "--max-age-s","0.1","--max-gap-s","0.15"],capture_output=True,text=True,check=True)
        self.assertEqual(json.loads(p.stdout),result)

    @staticmethod
    def pairs(states):
        frames=[]
        for i,(target,actual) in enumerate(states):
            gear=target<<4|actual
            t=i*.04
            frames.extend([(t,"218",request(0x2af0,gear,0x42)),
                           (t+.01,"418",bytes((0,0,130,0x20,gear,0,0,0)).hex())])
        return frames

    def episodes(self,frames):
        _,rows=self.replay(frames)
        return review.analyze([(float(x["time_s"]),x,"test") for x in rows],
                              .025,.1)["paired_gear_episodes"]

    def test_corroborated_transition_requires_two_settled_pairs(self):
        frames=self.pairs([(2,2),(2,2),(3,2),(3,0),(3,3),(3,3)])
        r=self.episodes(frames)
        self.assertEqual(r["counts"]["agreed_pairs"],6)
        self.assertIsNone(r["physical_shift_count"])
        e,=r["episodes"]
        self.assertEqual((e["from_raw"],e["target_raw"]),(2,3))
        self.assertEqual(e["divergent_pairs"],2)
        self.assertEqual(e["matched_pairs"],4)
        self.assertEqual(e["end_reason"],"repeated_target_agreement")
        self.assertAlmostEqual(e["observed_divergence_to_agreement_s"],.08)
        self.assertAlmostEqual(e["observed_span_s"],.12)
        self.assertEqual(e["clutch_ecu_state_counts"],{"01":4})
        self.assertEqual(e["shift_bit_218_pairs"],4)
        self.assertIsNone(e["physical_shift_completed"])
        # One target match does not establish repeated agreement.
        e,=self.episodes(frames[:-2])["episodes"]
        self.assertEqual(e["end_reason"],"capture_ended")
        self.assertIsNone(e["confirmed_agreement_s"])
        self.assertEqual(self.episodes(self.pairs([(2,2),(3,2),(3,3),(3,3)]))["episodes"],[])
        self.assertEqual(self.episodes(self.pairs([(2,2),(2,2),(3,3),(3,3)]))["episodes"],[])

    def test_continuity_failures_never_complete_episode(self):
        prefix=self.pairs([(2,2),(2,2),(3,2)])
        endings={
            "source_disagreement":[(.12,"218",request(0x2af0,0x33)),
                (.13,"418","0000822032000000")],
            "duplicate_source_time":[(.09,"418","0000822032000000")],
            "unpaired_replaced":[(.12,"218",request(0x2af0,0x32)),
                (.125,"218",request(0x2af0,0x33))],
            "unmapped_gear":[(.12,"218",request(0x2af0,0xff))],
            "source_gap":[(.25,"218",request(0x2af0,0x33))],
            "stale_pair":[(.12,"218",request(0x2af0,0x33)),
                (.15,"418","0000822033000000")],
        }
        for reason,tail in endings.items():
            with self.subTest(reason=reason):
                e,=self.episodes(prefix+tail)["episodes"]
                self.assertEqual(e["end_reason"],reason)
                self.assertIsNone(e["confirmed_agreement_s"])
        for states,reason in (
            ([(2,2),(2,2),(3,2),(4,2)],"target_changed"),
            ([(2,2),(2,2),(3,2),(3,4)],"unexpected_actual"),
            ([(2,2),(2,2),(3,2),(3,3),(3,2)],"agreement_lost"),
        ):
            e,=self.episodes(self.pairs(states))["episodes"]
            self.assertEqual(e["end_reason"],reason)
            self.assertIsNone(e["confirmed_agreement_s"])

    def test_sequential_episodes_and_missing_source(self):
        states=[(2,2),(2,2),(3,2),(3,3),(3,3),(4,3),(4,4),(4,4)]
        frames=self.pairs(states)
        r=self.episodes(frames)
        self.assertEqual([(e["from_raw"],e["target_raw"]) for e in r["episodes"]],
                         [(2,3),(3,4)])
        self.assertEqual(r["counts"]["repeated_target_agreement"],2)
        self.assertEqual(self.episodes([x for x in frames if x[1]=="218"])["episodes"],[])

    def test_invalid_fields_and_limits(self):
        _,rows=self.replay([(0,"218",request(0x2af0)),(0.01,"418","0000822032000000")])
        with self.assertRaises(ValueError):
            review.analyze([(1,rows[0],"test"),(0,rows[1],"test")],0.1,0.2)
        for key,val in (("egs_request_state","min"),("egs_parity_ok","0"),
                        ("target_gear_raw","9"),("clutch_ecu_state_hex","80")):
            r=dict(rows[0]);r[key]=val
            with self.assertRaises(ValueError):review.analyze([(0,r,"test")],0.1,0.2)
        with self.assertRaises(ValueError):review.analyze([],float("nan"),1)

if __name__=="__main__":
    unittest.main()

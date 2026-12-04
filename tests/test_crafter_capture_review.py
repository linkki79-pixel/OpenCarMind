"""Synthetic C1 records; no real-car validation."""
import csv
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/"tools"))
import crafter_capture_review as capture

PADDING="250000"
PAYLOADS={
    68:"6144"+"176540080A50176520"+PADDING*5,
    69:"6145"+"10FF8010FF0010FF0010FF01"+PADDING*4,
    70:"6146"+"10FF013EC303300000300000"+PADDING*4,
    73:"6149"+"131B105C0A0C087805176540"+PADDING*4,
    75:"614B"+"053CD8053CC8176540053CCE"+PADDING*4,
}


def metadata():
    return {"session_id":1,"custom_capture_format":"C1","custom_pids":[
        {"cmd":f"21{g:02X}","header":"7E0","reply_header":"7E8","reply_capture":True,"reply_bytes":26}
        for g in capture.GROUPS]}


def row(group,start,end,status="framing_ok",reply=None,rx="7E8"):
    if reply is None:reply=PAYLOADS[group]
    return [end,f"C1:21{group:02X}:7E0:{rx}:{status}:{start}",reply.encode("ascii").hex()]


def window(t,low=0,shifted=0,pre=160,post=165,soot=100,
           reset=0,counters=(30,40,50),repeat_low=None):
    """One synthetic four-group C1 window; all values are raw codes."""
    r69="6145"+f"10FF0010FF0010FF{shifted:02X}10FF{low:02X}"+PADDING*4
    r70="6146"+f"10FF{low if repeat_low is None else repeat_low:02X}3EC3033000003000{reset:02X}"+PADDING*4
    fuel,dist,duration=counters
    r73="6149"+f"131B{fuel:02X}5C0A{dist:02X}0878{duration:02X}1765{soot:02X}"+PADDING*4
    r75="614B"+f"053CD8053C{pre:02X}1765{soot:02X}053C{post:02X}"+PADDING*4
    return [row(g,t+10*j,t+10*j+5,reply=payload)
            for j,(g,payload) in enumerate(((69,r69),(70,r70),(73,r73),(75,r75)))]



class CaptureReviewTest(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.root=Path(self.temp.name)
        self.raw=self.root/"s000001.raw"
        self.meta=self.root/"s000001.json"
        self.meta.write_text(json.dumps(metadata()))
    def tearDown(self):
        self.temp.cleanup()
    def write(self,rows):
        with self.raw.open("w",newline="") as f:
            w=csv.writer(f);w.writerow(["uptime_ms","pid","hex"]);w.writerows(rows)
    def read(self):
        return list(capture.read_capture(self.raw,json.loads(self.meta.read_text())))

    def test_adapter_format(self):
        raw=bytes.fromhex(PAYLOADS[75])
        parts=[raw[:6],raw[6:13],raw[13:20],raw[20:]]
        segmented="01A\n"+"\n".join(f"{j}: "+part.hex(" ") for j,part in enumerate(parts))
        self.assertEqual(capture.adapter_payload(segmented),raw)
        self.assertEqual(capture.adapter_payload(raw.hex()),raw)
        for bad in (segmented.replace("2:","1:"),segmented[:-2],segmented+"\n614B",
                    "6 1"+"".join(raw.hex()[2:]),"NO DATA"):
            with self.assertRaises(ValueError):capture.adapter_payload(bad)

    def test_complete_capture(self):
        self.write([[0,"010C","1234"],row(69,1,10),row(70,11,20),row(75,21,30),
                    row(68,31,40),row(73,41,50)])
        rec=self.read()
        result=capture.review(rec,40,100)
        self.assertEqual(len(rec),5)
        self.assertEqual(result["control_low_byte_comparison"],{"same":1})
        self.assertEqual(result["phase_evidence_counts"],{"thermal_control_mask_set":1})
        self.assertTrue(all(g["coverage"]==1 for g in result["groups"].values()))

    def test_failure_is_barrier_even_when_replaced(self):
        self.write([row(69,0,10),row(75,11,20),row(69,21,22,"read_failed","NO DATA"),
                    row(69,23,24),row(75,25,26)])
        result=capture.review(self.read(),40,100)
        self.assertEqual(result["groups"]["69"]["statuses"],{"decoded":2,"read_failed":1})
        self.assertEqual(result["phase_evidence_counts"],{"thermal_control_mask_set":2,"unavailable":1})

    def test_window_counts_and_mismatch(self):
        self.write([row(69,0,20),row(70,21,40,reply=PAYLOADS[70].replace("10FF01","10FF02")),
                    row(69,41,50),row(75,51,60),row(69,61,62),
                    row(75,63,64,reply=PAYLOADS[75].replace("053CD8","053DD8"))])
        rec=self.read()
        self.assertEqual(capture.review(rec,50,100)["control_low_byte_comparison"],{"different":1})
        result=capture.review(rec,10,100)
        self.assertEqual(result["control_low_byte_comparison"],{"unavailable":1})
        self.assertEqual(result["groups"]["75"]["statuses"],{"decoded":1,"layout_rejected":1})

    def test_reference_no_future_or_stale_reuse(self):
        self.write([row(75,0,10),row(68,11,12),row(69,13,14),row(73,15,16),
                    row(75,21,22,"read_failed","NO DATA"),row(75,31,32,reply=PAYLOADS[75].replace("053CC8","053CFF"))])
        ref=self.root/"reference.csv"
        ref.write_text("time_ms,pre_dpf_c,ash_g,regen_control_active,distance_km\n"
                       "5,600,,,\n18,600,80.45,1,124.9995\n23,600,,,\n33,600,,,\n100,600,,,\n")
        report=capture.compare_reference(self.read(),ref,0,20)
        counts=report["signals"]["pre_dpf_c"]["counts"]
        self.assertEqual(counts,{"reference":5,"no_preceding":1,"matched":1,"invalid":1,"unavailable_value":1,"stale":1})
        self.assertEqual(report["signals"]["pre_dpf_c"]["mae"],0)
        self.assertAlmostEqual(report["signals"]["ash_g"]["mae"],0)
        self.assertAlmostEqual(report["signals"]["distance_km"]["mae"],0)
        self.assertEqual(report["control_mask_reference_counts"],{"ref_1_mask_1":1})

    def test_identity_address_timestamp_guards(self):
        for rows in ([row(69,10,20),row(75,19,30)],[row(69,10,20,rx="7E9")]):
            self.write(rows)
            with self.assertRaises(ValueError):self.read()
        self.write([row(69,0,10)])
        meta=metadata();meta["session_id"]=2
        with self.assertRaises(ValueError):list(capture.read_capture(self.raw,meta))
        meta=metadata();meta["custom_pids"]=[]
        with self.assertRaises(ValueError):list(capture.read_capture(self.raw,meta))

    def episode_result(self,rows,window=40,gap=250):
        self.write(rows)
        return capture.review(self.read(),window,gap)["episode_evidence"]

    def test_optional_timeline_preserves_windows_and_barriers(self):
        rows=(window(0)+window(100,low=1,pre=180,post=190,soot=96)
              +[row(68,200,205,status="link_changed",reply="")]
              +window(300,low=1,pre=182,post=192,soot=92)
              +window(1000,low=1,pre=185,post=194,soot=88))
        self.write(rows)
        rec=self.read()
        default=capture.review(rec,40,250)["episode_evidence"]
        result=capture.review(rec,40,250,include_timeline=True)["episode_evidence"]
        trace=result.pop("timeline")
        self.assertEqual(default,result)
        self.assertEqual([(x["start_ms"],x["end_ms"],x["phase"],x["reason"]) for x in trace],[
            (0,35,"control_mask_clear",None),(100,135,"control_requested",None),
            (200,205,"unavailable","link_changed"),(300,335,"control_requested",None),
            (1000,1000,"unavailable","gap"),(1000,1035,"control_requested",None)])
        self.assertNotIn("pre",trace[2])
        self.assertNotIn("soot",trace[4])
        self.assertEqual(trace[1]["pre"],480)
        self.assertEqual(trace[1]["post"],540)
        self.assertEqual(trace[1]["soot"],96)
        self.assertEqual(len(result["control_episode_candidates"]),3)
        self.assertTrue(all(not e["sustained_control"] for e in result["control_episode_candidates"]))

    def test_other_group_transport_barrier_invalidates_reference(self):
        other=[15,"C1:210F:7E0:7E8:link_changed:11",""]
        self.write([row(75,0,10),other,row(75,30,35)])
        rec=self.read()
        self.assertIsNone(rec[1]["group"])
        ref=self.root/"reference.csv"
        ref.write_text("time_ms,pre_dpf_c\n10,600\n20,600\n35,600\n")
        counts=capture.compare_reference(rec,ref,0,100)["signals"]["pre_dpf_c"]["counts"]
        self.assertEqual(counts,{"reference":3,"matched":2,"invalid":1})

    def test_closed_capture_binding(self):
        self.write(window(100)+window(200))
        meta=metadata()
        meta.update(ended_uptime_ms=300,rows=3)
        self.meta.write_text(json.dumps(meta))
        _,rec,hashes=capture.load_capture(self.raw,self.meta,(90,250,3))
        self.assertEqual(len(rec),8)
        self.assertEqual(len(hashes["raw_sha256"]),64)
        for field,value in (("ended_uptime_ms",None),("ended_uptime_ms",220),
                            ("rows",2),("session_id",True),("session_id",2)):
            with self.subTest(field=field,value=value):
                bad=dict(meta);bad[field]=value
                self.meta.write_text(json.dumps(bad))
                with self.assertRaises(ValueError):
                    capture.load_capture(self.raw,self.meta,(90,210,3))
        self.meta.write_text(json.dumps(meta))
        with self.assertRaisesRegex(ValueError,"outside closed drive"):
            capture.load_capture(self.raw,self.meta,(101,250,3))

    def test_control_episode_corroboration_and_reset(self):
        rows=(window(0)+
              window(100,low=1,pre=163,post=168)+
              window(200,low=1,pre=180,post=190,soot=96)+
              window(300,low=1,pre=182,post=192,soot=92,reset=1)+
              window(400,pre=177,post=187,soot=90,counters=(0,0,0)))
        result=self.episode_result(rows)
        self.assertEqual(result["phase_counts"],{
            "control_mask_clear":1,"control_requested":1,
            "heating_and_soot_drop_with_control":2,"cooling_after_control_clear":1})
        self.assertEqual(result["counter_reset_counts"],{
            "request_bit_set":1,"counter_drop_windows":1,
            "reset_flag_with_two_counter_drops":1})
        e,=result["control_episode_candidates"]
        self.assertEqual((e["first_request_start_ms"],e["last_request_end_ms"],e["following_window_end_ms"]),
                         (100,335,435))
        self.assertEqual(e["baseline_end_ms"],35)
        self.assertEqual(e["request_windows"],3)
        self.assertEqual(e["corroborating_windows"],2)
        self.assertEqual(e["reset_corroborating_windows"],1)
        self.assertTrue(e["baseline_control_clear"] and e["sustained_control"] and
                        e["heating_and_soot_drop_evidence"] and e["cooling_at_clear"])
        self.assertEqual(e["end_reason"],"control_clear_observed")
        self.assertIsNone(e["regeneration_active"])
        self.assertIsNone(result["regeneration_active"])

    def test_hot_unrequested_and_shifted_not_active(self):
        rows=(window(0,pre=160,post=170)+
              window(100,pre=190,post=200,soot=93)+
              window(200,shifted=2,pre=200,post=210,soot=90)+
              window(300,low=1,shifted=2,pre=204,post=214,soot=80)+
              window(400,pre=210,post=220,soot=78))
        result=self.episode_result(rows)
        self.assertEqual(result["phase_counts"],{"control_mask_clear":1,
            "warming_without_control_mask":2,"shifted_request_only":1,"mixed_masks":1})
        self.assertEqual(result["control_episode_candidates"],[])
        self.assertIsNone(result["regeneration_active"])

    def test_sustained_control_without_soot_evidence(self):
        result=self.episode_result(window(0,low=1)+
            window(100,low=1,pre=190,post=190,soot=99)+
            window(200,shifted=2,pre=200,post=200,soot=80))
        e,=result["control_episode_candidates"]
        self.assertTrue(e["sustained_control"])
        self.assertFalse(e["heating_and_soot_drop_evidence"])
        self.assertEqual(e["end_reason"],"shifted_or_mixed_request")
        self.assertFalse(e["baseline_control_clear"])

    def test_clipping_reset_and_unflagged_counter_drop(self):
        result=self.episode_result(
            window(0,counters=(255,255,255),reset=1)+
            window(100,counters=(30,40,50))+
            window(200,counters=(0,0,0))+
            window(300,reset=2,counters=(0,0,0))+
            window(400,low=1,pre=255)+
            window(500,low=1,pre=180,post=200,soot=255))
        self.assertEqual(result["counter_reset_counts"],{
            "request_bit_set":1,"counter_drop_windows":1,
            "two_counter_drops_without_nearby_reset_flag":1})
        self.assertEqual(result["phase_counts"]["thermal_or_soot_unavailable"],2)
        self.assertEqual(result["control_episode_candidates"],[])

    def test_window_barriers_and_open_episode(self):
        base=window(0,low=1)
        cases=[
            ("control_low_byte_mismatch",window(100,low=1,repeat_low=0)),
            ("read_failed",window(100,low=1)[:2]+[row(75,120,125,"read_failed","NO DATA")]),
            ("link_changed",[row(68,100,105,"link_changed","")]),
            ("filter_reinit",[row(68,100,105,"filter_reinit","")]),
            ("repeated_group_before_window",[row(69,100,105),row(69,110,115)]),
            ("window_too_wide",window(100)[:3]+[row(75,155,160)]),
        ]
        for barrier,middle in cases:
            with self.subTest(barrier=barrier):
                result=self.episode_result(base+middle+window(200,low=1,pre=200,post=210,soot=70))
                self.assertGreaterEqual(result["continuity_barriers"].get(barrier,0),1)
                e,f=result["control_episode_candidates"]
                self.assertEqual(e["end_reason"],"continuity_lost")
                self.assertEqual(f["end_reason"],"capture_ended")
                self.assertFalse(f["sustained_control"])
                self.assertFalse(f["heating_and_soot_drop_evidence"])
        result=self.episode_result(base+window(400,low=1,pre=200,post=210,soot=70))
        self.assertEqual(result["continuity_barriers"],{"gap":1})
        self.assertEqual(len(result["control_episode_candidates"]),2)
        result=self.episode_result(base+window(100)[:2])
        self.assertEqual(result["continuity_barriers"],{"incomplete_tail_window":1})
        self.assertEqual(result["control_episode_candidates"][0]["end_reason"],"continuity_lost")

    def test_reset_raw_bit_all_codes(self):
        from crafter_dpf_group import decode_response
        for code in range(256):
            payload=bytes.fromhex(PAYLOADS[70])
            payload=payload[:13]+bytes((code,))+payload[14:]
            r=decode_response(bytes.fromhex("2146"),payload)["counter_reset_evidence"]
            self.assertEqual(r["raw"],code)
            self.assertEqual(r["request_bit"],bool(code&1))

    def test_cli_and_incomplete_flag(self):
        self.write([row(g,j*10,j*10+5) for j,g in enumerate(capture.GROUPS)])
        meta=metadata();meta["custom_capture_incomplete"]=True
        self.meta.write_text(json.dumps(meta))
        cmd=[sys.executable,str(ROOT/"tools/crafter_capture_review.py"),str(self.raw),str(self.meta),
             "--ecu-identity","074906032BA/5176","--max-pair-window-ms","50","--max-gap-ms","100"]
        proc=subprocess.run(cmd,capture_output=True,text=True)
        self.assertEqual(proc.returncode,0,proc.stderr)
        result=json.loads(proc.stdout)
        self.assertTrue(result["capture_incomplete"])
        self.assertFalse(result["vehicle_validated"])
        self.assertIsNone(result["regeneration_active"])
        traced=subprocess.run(cmd+["--timeline"],capture_output=True,text=True,check=True)
        trace=json.loads(traced.stdout)["episode_evidence"]["timeline"]
        self.assertEqual(len(trace),1)
        self.assertEqual(trace[0]["phase"],"control_requested")
        self.write([row(69,0,10)])
        self.assertEqual(subprocess.run(cmd,capture_output=True).returncode,1)
        self.assertEqual(subprocess.run(cmd+["--reference",str(self.raw)],capture_output=True).returncode,2)

if __name__=="__main__":
    unittest.main()

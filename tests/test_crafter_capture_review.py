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
        self.write([row(69,0,10)])
        self.assertEqual(subprocess.run(cmd,capture_output=True).returncode,1)
        self.assertEqual(subprocess.run(cmd+["--reference",str(self.raw)],capture_output=True).returncode,2)

if __name__=="__main__":
    unittest.main()

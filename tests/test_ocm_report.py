import csv
import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
import hashlib
import re
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT / "tools"))
spec = importlib.util.spec_from_file_location("ocm_report", ROOT / "tools" / "ocm_report.py")
ocm_report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ocm_report)

HEADER = ["seq", "uptime_ms", "epoch_ms", "rpm", "speed_kph", "coolant_c", "throttle_pct"]
ML_HEADER = ["window_seq", "start_ms", "end_ms", "model", "manoeuvre", "p_stopped", "p_braking", "p_accelerating",
             "p_cruising", "est_brake_pressure_bar", "est_flywheel_torque_nm", "est_fuel_rate_lph", "latency_us", "queue_ms"]


def write_session(folder, name, rows, ml_rows=None):
    with open(folder / f"{name}.csv", "w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(HEADER)
        writer.writerows(rows)
    if ml_rows:
        with open(folder / f"{name}.ml.csv", "w", newline="") as f:
            writer = csv.writer(f)
            writer.writerow(ML_HEADER)
            writer.writerows(ml_rows)


class ReportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.sessions = base / "obd" / "sessions"
        self.sessions.mkdir(parents=True)
        self.out = base / "site"
        rows = [[i, 1000 + i * 1000, 1_800_000_000_000 + i * 1000, 1500 + i, 36 if i > 10 else 0, 85, 12] for i in range(60)]
        ml = [[i, 0, 1000 + i * 2000, "abc", "cruising" if i % 2 else "stopped", .1, .1, .1, .7, 5, 20, 2, 9000, 1]
              for i in range(10, 30)]
        write_session(self.sessions, "s000001", rows, ml)
        write_session(self.sessions, "s000002", rows[:30])

    def tearDown(self):
        self.tmp.cleanup()

    def test_builds_every_page_and_the_summary(self):
        infos = ocm_report.build(Path(self.tmp.name) / "obd", self.out)
        self.assertEqual([i["id"] for i in infos], ["s000001", "s000002"])
        for name in ("index.html", "latest.html", "s000001.html", "s000002.html", "summary.json"):
            self.assertTrue((self.out / name).is_file(), name)
        summary = json.loads((self.out / "summary.json").read_text())
        self.assertEqual(summary["sessions"], 2)
        self.assertEqual(summary["latest"]["id"], "s000002")

    def test_session_numbers(self):
        info = ocm_report.build(self.sessions, self.out)[0]
        self.assertEqual(info["rows"], 60)
        self.assertEqual(info["minutes"], 1.0)
        self.assertEqual(info["max_speed_kph"], 36)
        self.assertEqual(info["cruising_pct"] + info["stopped_pct"], 100)

    def test_reports_make_no_external_requests(self):
        ocm_report.build(self.sessions, self.out)
        for page in self.out.glob("*.html"):
            text = page.read_text()
            self.assertNotIn("http://", text.replace("http://www.w3.org", ""), page.name)
            self.assertNotIn("https://", text, page.name)

    def test_optional_shiftmatic_report(self):
        # Actual production offline decoder; explicitly synthetic CAN fixture.
        exe=Path(self.tmp.name)/"replay"
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-I",str(ROOT/"main"),
                        str(ROOT/"tools/crafter_can_replay.c"),str(ROOT/"main/crafter_can.c"),
                        "-o",str(exe)],check=True)
        frames=[(100.0,"218","2AF0324200000000"),
                (100.01,"212","07D02AF00C8067D0"),
                (100.02,"418","0000822032000000"),
                (100.04,"218","2AF0334000000000"),
                (100.05,"418","0000830033000000"),
                (100.07,"418","0000FF00FF000000")]
        raw="".join(f"({t:.6f}) can0 {cid}#{data}\n" for t,cid,data in frames)
        replay=subprocess.run([str(exe),"can0"],input=raw,text=True,capture_output=True,check=True)
        path=self.sessions/"s000001.shift.csv"
        path.write_text(replay.stdout)
        # Existing reports must remain unchanged unless opted in.
        infos=ocm_report.build(self.sessions,self.out)
        self.assertNotIn("shiftmatic",infos[0])
        self.assertNotIn("Shiftmatic evidence",(self.out/"s000001.html").read_text())
        infos=ocm_report.build(self.sessions,self.out,(.1,.2))
        info=infos[0]["shiftmatic"]
        self.assertEqual(info["status"],"candidate_only")
        self.assertFalse(info["vehicle_validated"])
        self.assertEqual(info["frame_counts"],{"218":2,"212":1,"418":3})
        self.assertEqual(info["gear_code_change_count"],2)
        self.assertEqual(info["paired_gear_episode_count"],0)
        self.assertIsNone(info["physical_shift_count"])
        self.assertEqual(info["gearbox_temperature_candidate"],
                         {"source":"418","samples":2,"unavailable":1,"minimum_c":80,"maximum_c":81})
        self.assertEqual(infos[1]["shiftmatic"]["status"],"missing")
        page=(self.out/"s000001.html").read_text()
        self.assertIn("clock is not aligned",page)
        self.assertIn("Observed gear-code changes",page)
        self.assertIn("Paired gear observation episodes",page)
        self.assertIn("<td>0.040</td>",page)
        self.assertNotIn("100.040</td>",page)
        self.assertNotIn("https://",page)
        # A separate synthetic capture has a strictly paired observed
        # episode. Its start is relative, not the absolute capture clock.
        from test_crafter_shift_review import ShiftReviewTest
        paired=ShiftReviewTest.pairs([(2,2),(2,2),(3,2),(3,0),(3,3),(3,3)])
        paired.append((.22,"212","07D02AF00C8067D0"))
        capture="".join(f"({100+t:.6f}) can0 {cid}#{data}\n" for t,cid,data in paired)
        paired_replay=subprocess.run([str(exe),"can0"],input=capture,text=True,
                                     capture_output=True,check=True)
        path.write_text(paired_replay.stdout)
        info=ocm_report.build(self.sessions,self.out,(.025,.1))[0]["shiftmatic"]
        self.assertEqual(info["paired_gear_episode_count"],1)
        self.assertEqual(info["paired_gear_episode_counts"]["repeated_target_agreement"],1)
        self.assertIsNone(info["physical_shift_count"])
        page=(self.out/"s000001.html").read_text()
        self.assertIn("repeated_target_agreement",page)
        self.assertIn("<td>0.090</td><td>2</td><td>3</td>",page)
        self.assertNotIn("<td>100.090</td>",page)
        # A partial capture must not be presented as complete.
        lines=replay.stdout.splitlines()
        path.write_text("\n".join([lines[0],lines[1]])+"\n")
        infos=ocm_report.build(self.sessions,self.out,(.1,.2))
        self.assertEqual(infos[0]["shiftmatic"]["status"],"incomplete")
        self.assertIn("Incomplete frame coverage",(self.out/"s000001.html").read_text())
        # A malformed field must not preserve old/partial shift results.
        path.write_text(replay.stdout.replace("2AF0324200000000","INVALID",1))
        infos=ocm_report.build(self.sessions,self.out,(.1,.2))
        self.assertEqual(infos[0]["shiftmatic"],{"status":"invalid","vehicle_validated":False})
        page=(self.out/"s000001.html").read_text()
        self.assertIn("Invalid replay; no results shown.",page)
        self.assertNotIn("Observed gear-code changes",page)
        self.assertIn("Speed",page)
        with self.assertRaises(ValueError):
            ocm_report.build(self.sessions,self.out,(float("nan"),.2))

    def dpf_capture(self):
        # Synthetic C1 bytes, using the existing fixture writer and
        # exact logger-style sequence/timestamps. Never real-car data.
        from test_crafter_capture_review import metadata, row, window
        name="s000001"
        path=self.sessions/(name+".csv")
        rows=[[i+1,1000+i*100,1800000000000+i*100,1500,36,85,12] for i in range(60)]
        write_session(self.sessions,name,rows)
        raw=path.with_suffix(".raw")
        meta_path=path.with_suffix(".json")
        meta=metadata()
        meta.update(ended_uptime_ms=7100,rows=60)
        meta_path.write_text(json.dumps(meta))
        records=(window(2000)+[row(68,2050,2055)]
                 +window(3000,low=1,pre=163,post=168)
                 +window(4000,low=1,pre=180,post=190,soot=96)
                 +window(5000,low=1,pre=182,post=192,soot=92,reset=1)
                 +window(6000,pre=177,post=187,soot=90,counters=(0,0,0)))
        self.write_raw(raw,records)
        return path,raw,meta_path,meta,records

    @staticmethod
    def write_raw(path,records):
        with path.open("w",newline="") as f:
            w=csv.writer(f);w.writerow(["uptime_ms","pid","hex"]);w.writerows(records)

    def test_optional_dpf_report_and_provenance(self):
        path,raw,meta_path,meta,records=self.dpf_capture()
        ocm_report.build(self.sessions,self.out)
        before=(self.out/"s000002.html").read_bytes()
        self.assertNotIn("DPF control and reset evidence",(self.out/"s000001.html").read_text())
        infos=ocm_report.build(self.sessions,self.out,dpf_options=("s000001",40,1500))
        result=infos[0]["dpf"]
        self.assertEqual(result["status"],"candidate_only")
        self.assertEqual(result["ecu_identity_asserted"],"074906032BA/5176")
        self.assertFalse(result["vehicle_validated"])
        self.assertIsNone(result["regeneration_active"])
        self.assertEqual(result["control_episode_candidates"],1)
        self.assertEqual(result["sustained_control_candidates"],1)
        self.assertEqual(result["heating_and_soot_drop_candidates"],1)
        self.assertEqual(result["counter_reset_counts"]["reset_flag_with_two_counter_drops"],1)
        for key,p in (("csv_sha256",path),("raw_sha256",raw),("metadata_sha256",meta_path)):
            self.assertEqual(result[key],hashlib.sha256(p.read_bytes()).hexdigest())
        self.assertNotIn("dpf",infos[1])
        self.assertEqual((self.out/"s000002.html").read_bytes(),before)
        page=(self.out/"s000001.html").read_text()
        self.assertIn("DPF control and reset evidence (offline)",page)
        self.assertIn("not a verified physical regeneration",page)
        self.assertIn("counter-reset request bit",page)
        self.assertIn("reset evidence; counter drops: fuel, distance, time",page)
        self.assertIn("control_clear_observed",page)
        self.assertNotIn("https://",page)
        chart=re.search(r"<svg[^>]*aria-label='DPF candidate observation timeline'>.*?</svg>",page).group()
        root=ET.fromstring(chart)
        self.assertEqual(len(root.findall(".//circle")),22) # five windows, four markers each + two reset marks
        self.assertEqual(root.findall(".//polyline"),[])
        self.assertTrue(all(190<=float(c.get("cx"))<=880 for c in root.findall(".//circle")))
        self.assertTrue(all(0<=float(c.get("cy"))<390 for c in root.findall(".//circle")))
        # The latest session can be ordinary; don't attach evidence to another drive.
        summary=json.loads((self.out/"summary.json").read_text())
        self.assertNotIn("dpf",summary["latest"])
        self.assertEqual(summary["dpf_review"],dict(result,session_id="s000001"))
        self.assertEqual(result["observed_windows"],5)
        self.assertEqual(result["unobserved_prefix_ms"],1000)
        self.assertEqual(result["unobserved_suffix_ms"],865)
        self.assertNotIn("DPF control and reset evidence",(self.out/"latest.html").read_text())

    def test_dpf_fuel_review_in_existing_report(self):
        from test_crafter_regen_fuel import synthetic
        from test_crafter_capture_review import metadata, row
        path=self.sessions/"s000001.csv"
        raw=path.with_suffix(".raw")
        meta_path=path.with_suffix(".json")
        rows=[[i+1,1900+i*100,1800000000000+i*100,2000,36,85,12] for i in range(30)]
        write_session(self.sessions,path.stem,rows)
        meta=metadata()
        meta["custom_pids"].append({"cmd":"210F","header":"7E0","reply_header":"7E8",
                                     "reply_bytes":26,"reply_capture":True})
        meta.update(ended_uptime_ms=4900,rows=len(rows))
        meta_path.write_text(json.dumps(meta))
        records=[]
        for end,tag,data in synthetic():
            prefix,start=tag.rsplit(":",1)
            records.append([end+2000,prefix+":"+str(int(start)+2000),data])
        records.append(row(68,2040,2045))
        records.sort(key=lambda r:r[0])
        self.write_raw(raw,records)
        opts=("s000001",40,150)
        normal=ocm_report.build(self.sessions,self.out,dpf_options=opts)
        self.assertNotIn("fuel_comparison",normal[0]["dpf"])
        before=(self.out/"s000002.html").read_bytes()
        result=ocm_report.build(self.sessions,self.out,dpf_options=opts,dpf_fuel_review=True)[0]["dpf"]
        fuel=result["fuel_comparison"]
        self.assertEqual(fuel["status"],"candidate_comparison")
        self.assertEqual(fuel["counts"]["matched_control_samples"],2)
        integral=fuel["integrated_control_fuel"]
        self.assertEqual(integral["covered_ms"],100)
        self.assertEqual(integral["intervals"],1)
        self.assertAlmostEqual(integral["covered_fraction"],.5)
        self.assertAlmostEqual(integral["residual_l"],10*100/510*100/3600000,delta=1e-6)
        self.assertEqual(result["control_observation_runs"][0]["observed_span_ms"],200)
        page=(self.out/"s000001.html").read_text()
        self.assertIn("Observed control spans and spacing",page)
        self.assertIn("Integrated matched control fuel (partial coverage)",page)

        self.assertAlmostEqual(fuel["matched_control_mean_residual_lph"],10*100/510,delta=.01)
        self.assertEqual((self.out/"s000002.html").read_bytes(),before)
        self.assertEqual(json.loads((self.out/"summary.json").read_text())["dpf_review"]["fuel_comparison"],fuel)
        self.assertIn("DPF control candidate fuel comparison (offline)",(self.out/"s000001.html").read_text())
        self.assertNotIn("DPF control candidate fuel comparison",(self.out/"latest.html").read_text())
        with self.assertRaises(ValueError):
            ocm_report.build(self.sessions,self.out,dpf_fuel_review=True)
        cmd=[sys.executable,str(ROOT/"tools"/"ocm_report.py"),str(self.sessions),str(self.out)]
        self.assertEqual(subprocess.run(cmd+["--dpf-fuel-review"],capture_output=True).returncode,2)
        self.assertEqual(subprocess.run(cmd+["--dpf-fuel-review","--ba5176-dpf-session","s000001",
            "--dpf-max-window-ms","40","--dpf-max-gap-ms","150"],capture_output=True).returncode,0)
        meta["custom_capture_incomplete"]=True
        meta_path.write_text(json.dumps(meta))
        result=ocm_report.build(self.sessions,self.out,dpf_options=opts,dpf_fuel_review=True)[0]["dpf"]["fuel_comparison"]
        self.assertEqual(result["status"],"capture_incomplete")
        self.assertIsNone(result["matched_control_mean_residual_lph"])

    def test_dpf_gaps_clips_and_incomplete_capture(self):
        from test_crafter_capture_review import row, window
        _,raw,meta_path,meta,records=self.dpf_capture()
        # A failed group-68 transport acquisition breaks even a complete
        # four-group sequence. The later clipped window is not a valid phase.
        records=records[:9]+[row(68,3500,3505,status="link_changed",reply="")]+records[9:]
        records+=window(10000,low=1,pre=255)
        self.write_raw(raw,records)
        meta["custom_capture_incomplete"]=True
        meta["ended_uptime_ms"]=11000
        meta_path.write_text(json.dumps(meta))
        result=ocm_report.build(self.sessions,self.out,dpf_options=("s000001",40,1500))[0]["dpf"]
        self.assertEqual(result["status"],"incomplete")
        self.assertTrue(result["capture_incomplete"])
        self.assertEqual(result["continuity_barriers"]["link_changed"],1)
        self.assertEqual(result["continuity_barriers"]["gap"],1)
        self.assertEqual(result["phase_counts"]["thermal_or_soot_unavailable"],1)
        page=(self.out/"s000001.html").read_text()
        self.assertIn("Absence of an event cannot be established",page)
        self.assertIn("clipped_thermal_or_soot",page)
        self.assertNotIn("Pre-DPF 930 °C candidate",page)

    def test_dpf_rejects_wrong_session_open_bounds_and_changed_csv(self):
        path,raw,meta_path,meta,records=self.dpf_capture()
        for change in ({"session_id":2},{"rows":61},{"ended_uptime_ms":None},
                       {"ended_uptime_ms":6800}):
            with self.subTest(change=change):
                meta_path.write_text(json.dumps(dict(meta,**change)))
                result=ocm_report.build(self.sessions,self.out,dpf_options=("s000001",40,1500))[0]["dpf"]
                self.assertEqual(result["status"],"invalid")
                page=(self.out/"s000001.html").read_text()
                self.assertNotIn("DPF candidate observation timeline",page)
                self.assertIn("Speed",page)
        meta_path.write_text(json.dumps(meta))
        self.write_raw(raw,[[999,"C1:2145:7E0:7E8:read_failed:990",""]]+records)
        result=ocm_report.build(self.sessions,self.out,dpf_options=("s000001",40,1500))[0]["dpf"]
        self.assertEqual(result["status"],"invalid")
        self.write_raw(raw,records)
        rows=ocm_report.read_rows(path)
        result,_=ocm_report.dpf_appendix(path,rows,"wrong_hash",40,1500)
        self.assertEqual(result["status"],"invalid")
        raw.unlink()
        result=ocm_report.build(self.sessions,self.out,dpf_options=("s000001",40,1500))[0]["dpf"]
        self.assertEqual(result["status"],"missing")
        self.assertNotIn("DPF candidate observation timeline",(self.out/"s000001.html").read_text())

    def test_dpf_unobserved_drive_tail_is_incomplete(self):
        path,raw,meta_path,meta,records=self.dpf_capture()
        # Perfect per-group decoding is not continuous drive coverage.
        rows=ocm_report.read_rows(path)
        rows[-1]["uptime_ms"]="20000"
        meta["ended_uptime_ms"]=21000
        meta_path.write_text(json.dumps(meta))
        with path.open("w",newline="") as f:
            w=csv.DictWriter(f,fieldnames=HEADER);w.writeheader();w.writerows(rows)
        result=ocm_report.build(self.sessions,self.out,dpf_options=("s000001",40,1500))[0]["dpf"]
        self.assertEqual(result["status"],"incomplete")
        self.assertGreater(result["unobserved_suffix_ms"],1500)
        self.assertTrue(all(g["coverage"]==1 for g in result["groups"].values()))

    def test_dpf_cli_selection_and_limits(self):
        self.dpf_capture()
        cmd=[sys.executable,str(ROOT/"tools/ocm_report.py"),str(self.sessions),str(self.out)]
        for args in (["--ba5176-dpf-session","s000001"],["--dpf-max-window-ms","40"],
                     ["--ba5176-dpf-session","../bad","--dpf-max-window-ms","40","--dpf-max-gap-ms","1500"],
                     ["--ba5176-dpf-session","s999999","--dpf-max-window-ms","40","--dpf-max-gap-ms","1500"]):
            self.assertEqual(subprocess.run(cmd+args,capture_output=True).returncode,2)
        result=subprocess.run(cmd+["--ba5176-dpf-session","s000001","--dpf-max-window-ms","40",
                                  "--dpf-max-gap-ms","1500"],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn("DPF candidate observation timeline",(self.out/"s000001.html").read_text())

    def test_session_without_model_file_says_so(self):
        ocm_report.build(self.sessions, self.out)
        self.assertIn("No model results file", (self.out / "s000002.html").read_text())


if __name__ == "__main__":
    unittest.main()

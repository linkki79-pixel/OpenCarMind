"""R05/R06 integration tests. Every generated record is simulated."""
import hashlib
import json
import sqlite3
from contextlib import closing
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from crafter_collect_store import GROUP_IDS, LAYOUTS, HEADER, ROUND_HEADER, SAMPLE, Journal
from crafter_collect_analytics import (decode_payloads, fuel_rate, snapshot, integrate_fuel,
                                      analyze_record, read_journal, review_archive)

def payloads(fuel=7, rpm=40, soot=36, pressure=133, low=0, repeat_low=None,
             pre=113, post=112, reset=0, distance=32, duration=27, accumulator=135):
    p={}
    for g, layout in zip(GROUP_IDS, LAYOUTS):
        b=bytearray()
        for i in range(0,len(layout),2):
            f,a=layout[i:i+2]
            b.extend((f,a,rpm if (f,a)==(1,105) else 0))
        p[g]=b
    p[15][8]=fuel
    p[67][8]=pressure
    p[67][11]=128
    p[68][2]=p[73][11]=p[75][8]=soot
    p[68][5]=1
    p[69][11]=low
    p[70][2]=low if repeat_low is None else repeat_low
    p[70][11]=reset
    p[73][2],p[73][5],p[73][8]=accumulator,distance,duration
    p[75][2],p[75][5],p[75][11]=119,pre,post
    return {g:bytes(b) for g,b in p.items()}

def group15(**kw):
    return decode_payloads(payloads(**kw))[15]

def record(windows,run=123,batch=1,epoch=1,start=1000,spacing=4000):
    chunks=[]
    for i,kw in enumerate(windows):
        t=start+i*spacing
        chunks.append(ROUND_HEADER.pack(t,t+1300))
        p=payloads(**kw)
        for n,g in enumerate(GROUP_IDS):
            chunks.append(SAMPLE.pack(g,t+100*(n+1),p[g]))
    complete=start+(len(windows)-1)*spacing+1400
    raw=HEADER.pack(b"OCG2",1,len(windows),0,run,batch,epoch,complete)+b"".join(chunks)
    return raw+struct.pack("<I",zlib.crc32(raw))

class AnalyticsTest(unittest.TestCase):
    def test_exact_fuel_interval(self):
        self.assertEqual(fuel_rate({15:group15()}),[1.38,1.56])
        self.assertEqual(fuel_rate({15:group15(fuel=0)}),[0,0.19])
        self.assertIsNone(fuel_rate({15:group15(fuel=255)}))
        self.assertAlmostEqual(snapshot(decode_payloads(payloads()))["fuel_lph_midpoint_candidate"],1.47)

    def test_single_sample_no_volume(self):
        r=integrate_fuel([(1000,group15())])
        self.assertIsNone(r["observed_fuel_l_candidate"])
        self.assertIsNone(r["instant_l_per_100km_candidate"])
        self.assertIsNone(r["idle_fuel_l_candidate"])

    def test_interval_integration(self):
        r=integrate_fuel([(1000,group15()),(5000,group15())])
        self.assertEqual(r["covered_ms"],4000)
        self.assertAlmostEqual(r["observed_fuel_l_candidate"][0],1.38*4/3600)
        self.assertAlmostEqual(r["observed_fuel_l_candidate"][1],1.56*4/3600)
        self.assertEqual(r["covered_fraction"],1)
        self.assertIsNone(r["average_l_per_100km_candidate"])

    def test_gaps_and_clipped(self):
        s=[(1000,group15()),(5000,group15(fuel=255)),(9000,group15()),
           (20000,group15()),(24000,group15())]
        r=integrate_fuel(s)
        self.assertEqual((r["integrated_intervals"],r["excluded_intervals"]),(1,3))
        self.assertEqual(r["covered_ms"],4000)
        self.assertAlmostEqual(r["covered_fraction"],4000/23000)

    def test_clock_reversal_or_duplicate(self):
        for stamp in (999,1000):
            with self.assertRaises(ValueError):
                integrate_fuel([(1000,group15()),(stamp,group15())])

    def test_speed_instant_and_no_stale(self):
        s=[(1000,group15()),(5000,group15())]
        r=integrate_fuel(s,{1000:60,4999:60})
        self.assertIsNone(r["instant_l_per_100km_candidate"])
        self.assertIsNone(r["paired_distance_km_candidate"])
        r=integrate_fuel(s,{1000:60,5000:60})
        self.assertAlmostEqual(r["instant_l_per_100km_candidate"][0],2.3)
        self.assertAlmostEqual(r["paired_distance_km_candidate"],60*4/3600)
        self.assertIsNone(r["average_l_per_100km_candidate"])

    def test_trip_thresholds_and_shared_coverage(self):
        s=[(i*10000,group15()) for i in range(1,11)]
        speeds={t:60 for t,_ in s}
        r=integrate_fuel(s,speeds)
        self.assertAlmostEqual(r["paired_distance_km_candidate"],1.5)
        self.assertAlmostEqual(r["average_l_per_100km_candidate"][0],2.3)
        self.assertAlmostEqual(r["average_l_per_100km_candidate"][1],2.6)
        self.assertIsNone(r["idle_fuel_l_candidate"])

    def test_idle_only_full_independent_confirmation(self):
        s=[(1000,group15()),(5000,group15())]
        speeds={1000:0,5000:0}
        self.assertIsNone(integrate_fuel(s,speeds)["idle_fuel_l_candidate"])
        r=integrate_fuel(s,speeds,{(1000,5000)})
        self.assertEqual(r["independently_stationary_ms"],4000)
        self.assertAlmostEqual(r["idle_fuel_l_candidate"][0],1.38*4/3600)
        self.assertIsNone(r["instant_l_per_100km_candidate"])
        self.assertIsNone(integrate_fuel([(1000,group15(rpm=0)),(5000,group15(rpm=0))],speeds,{(1000,5000)})["idle_fuel_l_candidate"])

    def test_invalid_speed(self):
        for v in (float("nan"),-1,300,True,"60"):
            with self.assertRaises(ValueError):
                integrate_fuel([(1000,group15())],{1000:v})

    def test_dpf_snapshot_no_invented_regen(self):
        r=snapshot(decode_payloads(payloads()))["dpf"]
        self.assertEqual(r["soot_pct_candidate"],[14.12,14.5])
        self.assertEqual(r["differential_pressure_hpa_candidate"],[13,14])
        self.assertEqual(r["ecu_distance_baseline_km_candidate"],[320,329.999])
        self.assertEqual(r["control_evidence"],"zero_status_word")
        self.assertIsNone(r["regeneration_active"])
        self.assertIsNone(r["next_regeneration_km"])
        self.assertIsNone(r["dpf_health"])

    def test_disagreeing_soot_and_control(self):
        p=payloads(low=1,repeat_low=0)
        p[73]=p[73][:11]+bytes([37])+p[73][12:]
        r=snapshot(decode_payloads(p))["dpf"]
        self.assertIsNone(r["soot_pct_candidate"])
        self.assertEqual(r["control_evidence"],"control_byte_disagreement")

    def test_reuse_episode_evidence(self):
        windows=[{},dict(low=1,pre=118,post=118,soot=35),
                 dict(low=1,pre=122,post=123,soot=32),dict(pre=115,post=116,soot=32)]
        r=analyze_record(record(windows))
        episodes=r["dpf_episode_evidence"]["control_episode_candidates"]
        self.assertEqual(len(episodes),1)
        self.assertTrue(episodes[0]["heating_and_soot_drop_evidence"])
        self.assertIsNone(episodes[0]["regeneration_active"])
        self.assertIsNone(r["regeneration_prediction"])
        self.assertTrue(r["simulated"])

    def test_conflicting_soot_is_episode_barrier(self):
        raw=bytearray(record([{},dict(low=1,pre=118,post=118,soot=35),
                              dict(low=1,pre=122,post=123,soot=32)]))
        from crafter_collect_store import ROUND_SIZE
        start=HEADER.size+2*ROUND_SIZE+ROUND_HEADER.size
        soot73=start+GROUP_IDS.index(73)*SAMPLE.size+9+11
        raw[soot73]=36
        raw[-4:]=struct.pack("<I",zlib.crc32(raw[:-4]))
        r=analyze_record(bytes(raw))
        self.assertEqual(r["dpf_episode_evidence"]["continuity_barriers"],
                         {"soot_observation_disagreement":1})
        self.assertFalse(any(x["heating_and_soot_drop_evidence"] for x in
                             r["dpf_episode_evidence"]["control_episode_candidates"]))
        self.assertIsNone(r["latest_snapshot"]["dpf"]["soot_pct_candidate"])

    def test_dpf_counter_reset_not_completion(self):
        r=analyze_record(record([{},dict(reset=1,distance=1,duration=1,accumulator=1)]))
        self.assertEqual(r["dpf_episode_evidence"]["counter_reset_counts"]["reset_flag_with_two_counter_drops"],1)
        self.assertIsNone(r["dpf_episode_evidence"]["regeneration_active"])
        self.assertIsNone(r["dpf_fuel_comparison"]["physical_extra_fuel_l"])

    def test_database_separates_batches(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"db.sqlite3"
            with Journal(p) as j:
                j.append(record([{},{}]))
                j.append(record([{},{}],batch=2,epoch=2,start=20000))
            before=hashlib.sha256(p.read_bytes()).digest()
            reports=list(read_journal(p))
            self.assertEqual([x["epoch"] for x in reports],[1,2])
            self.assertTrue(all(x["fuel"]["covered_ms"]==4000 for x in reports))
            self.assertEqual(before,hashlib.sha256(p.read_bytes()).digest())
            with closing(sqlite3.connect(p)) as db, db:
                db.execute("UPDATE samples SET raw=zeroblob(24) WHERE batch=1 AND group_id=15")
            with self.assertRaises(ValueError):
                list(read_journal(p))

    def test_engine_feature_sources_and_clocks(self):
        data=payloads()
        a=bytearray(data[1])
        a[2]=41;a[11]=115;a[14]=94;a[23]=0
        data[1]=bytes(a)
        a=bytearray(data[67]);a[20]=0;a[23]=115;data[67]=bytes(a)
        d=decode_payloads(data)
        clocks={g:1000+100*n for n,g in enumerate(GROUP_IDS)}
        s=snapshot(d,clocks)["engine_features"]
        self.assertEqual(s["observations"]["coolant"]["interval"],[13.66,14.46])
        self.assertEqual(s["observations"]["speed"]["interval"],[0,0.99])
        self.assertEqual(s["observations"]["speed"]["accepted_ms"],clocks[67])
        self.assertEqual(s["derived_airflow_accepted_ms"],clocks[1])
        self.assertAlmostEqual(s["derived_airflow_gps_candidate"][0],470*855*5/120000)
        self.assertAlmostEqual(s["derived_airflow_gps_candidate"][1],474.9*874*5/120000)
        self.assertIsNone(s["calculated_engine_load_pct"])
        self.assertFalse(s["rev_training_ready"])
        self.assertFalse(s["independent_stationarity_established"])
        self.assertTrue(all(x["accepted_ms"] is None for x in
                            snapshot(d)["engine_features"]["observations"].values()))

    def test_extended_features_in_journal_without_schema_change(self):
        r=analyze_record(record([{},{}]))
        e=r["latest_snapshot"]["engine_features"]
        self.assertEqual(e["observations"]["speed"]["group"],67)
        self.assertIsNotNone(e["observations"]["speed"]["accepted_ms"])
        self.assertIsNone(e["calculated_engine_load_pct"])
        self.assertIsNone(r["fuel"]["average_l_per_100km_candidate"])
        self.assertFalse(e["rev_training_ready"])

    def test_snapshot_log_binding(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"capture.json"
            l=Path(d)/"capture.log"
            data=payloads()
            lines=["OCM_FOLLOW_END mode=all_idle status=0 groups_ok=13 failed_group=0 identity_ok=1 channel_closed=1 restored=1 fenced=0"]
            lines += [f"OCM_GROUP candidate=1 group={g} bytes={data[g].hex()} wire=0" for g in GROUP_IDS]
            lines += ["HOST_COMMAND STOP","OCM_STATUS running=0 drive=0","OCM_RAW_STATUS busy=0 fenced=0"]
            l.write_text("\n".join(lines)+"\n")
            j={"ecu":"074906032BA/5176","mode":"all_idle","source":"actual adapter response; physical units not calibrated",
               "log_sha256":hashlib.sha256(l.read_bytes()).hexdigest(),"physical_units_validated":False,"production_profile":False,
               "groups":[{"group":g,"request_hex":f"21{g:02x}","response_hex":f"61{g:02x}"+data[g].hex()} for g in GROUP_IDS]}
            p.write_text(json.dumps(j))
            r=review_archive(p,l)
            self.assertEqual(r["groups"],13)
            self.assertIsNone(r["fuel"]["observed_fuel_l_candidate"])
            j["groups"][0]["response_hex"]="610f"+"00"*24
            p.write_text(json.dumps(j))
            with self.assertRaises(ValueError):
                review_archive(p,l)
            l.write_text("changed")
            with self.assertRaises(ValueError):
                review_archive(p,l)

if __name__=="__main__":
    unittest.main()

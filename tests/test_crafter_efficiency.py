"""Synthetic apparent-efficiency tests; no physical engine calibration."""
import json
import math
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/"tools"))
import crafter_efficiency as eff


def row(t,canid,value="",layout="1"):
    values={"can_id":canid,"rpm":"","torque_static_nm":"","fuel_lph_candidate":"",
            "status_matches_ba_layout":""}
    key={"308":"rpm","312":"torque_static_nm","608":"fuel_lph_candidate"}[canid]
    values[key]=str(value)
    if canid=="608":values["status_matches_ba_layout"]=layout
    return t,values,"synthetic row"


class EfficiencyTest(unittest.TestCase):
    def run_rows(self,rows,age=0.1,power=1):
        return list(eff.analyze(rows,age,0.832,42.6,power))

    def test_power_and_fuel_math(self):
        r=self.run_rows([row(0,"308",2000),row(0,"312",200),row(0.05,"608",12)])[0]
        self.assertAlmostEqual(r["gearbox_input_power_kw_candidate"],2000*200*math.tau/60000)
        self.assertAlmostEqual(r["apparent_energy_ratio"],r["gearbox_input_power_kw_candidate"]/(12*0.832*42.6/3.6))
        self.assertAlmostEqual(r["apparent_fuel_g_per_kwh"],12*0.832*1000/r["gearbox_input_power_kw_candidate"])
        self.assertFalse(r["vehicle_validated"])
        self.assertEqual(r["status"],"apparent_candidate_only")

    def test_causal_freshness_and_invalid_barrier(self):
        r=self.run_rows([row(0,"608",12),row(0.01,"308",2000),row(0.02,"312",200),
                         row(0.03,"608",12),row(0.04,"312"),row(0.05,"608",12),
                         row(0.2,"312",200),row(0.21,"608",12)])
        self.assertIn("rpm_missing",r[0]["reasons"])
        self.assertEqual(r[1]["status"],"apparent_candidate_only")
        self.assertIn("torque_invalid",r[2]["reasons"])
        self.assertIn("rpm_stale",r[3]["reasons"])
        self.assertIsNone(r[2]["apparent_energy_ratio"])

    def test_layout_zero_and_inconsistent_energy(self):
        r=self.run_rows([row(0,"308",2000),row(0,"312",200),
                         row(0.01,"608",12,"0"),row(0.02,"608",0),
                         row(0.03,"608",0.1),row(0.04,"312",-10),
                         row(0.05,"608",12),row(0.06,"312",0.25),row(0.07,"608",12)])
        self.assertIn("fuel_layout_rejected",r[0]["reasons"])
        self.assertEqual(r[1]["status"],"no_positive_fuel_rate")
        self.assertEqual(r[2]["status"],"energy_balance_inconsistent")
        self.assertEqual(r[3]["status"],"insufficient_positive_power")
        self.assertLess(r[3]["gearbox_input_power_kw_candidate"],0)
        self.assertEqual(r[4]["status"],"insufficient_positive_power")
        self.assertTrue(all(x["apparent_energy_ratio"] is None for x in r))

    def test_bad_values_and_time(self):
        for rows in ([row(0,"308","nan")],[row(1,"308",2000),row(0,"312",200)],
                     [row(0,"608",205)],[row(0,"608",12,"?")]):
            with self.assertRaises(ValueError):self.run_rows(rows)
        with self.assertRaises(ValueError):self.run_rows([],age=0)

    def test_replay_to_efficiency_cli(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)
            exe=p/"replay"
            subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",
                            "-I",str(ROOT/"main"),str(ROOT/"tools/crafter_can_replay.c"),
                            str(ROOT/"main/crafter_can.c"),"-o",str(exe)],check=True)
            # rpm=2000, static torque=200 Nm, fuel x=1200 centi-L/h
            word=1200*694//217
            raw="(0.000) can0 308#0007D00000000000\n(0.010) can0 312#0AF0000000000000\n"
            raw+=f"(0.020) can0 608#0000000000{word:04X}00\n"
            replay=subprocess.run([str(exe),"can0"],input=raw,capture_output=True,text=True,check=True)
            csvpath=p/"decoded.csv";csvpath.write_text(replay.stdout)
            command=[sys.executable,str(ROOT/"tools/crafter_efficiency.py"),str(csvpath),
                     "--max-age-s","0.1","--density-kg-l","0.832","--lhv-mj-kg","42.6",
                     "--min-power-kw","1"]
            output=subprocess.run(command,capture_output=True,text=True,check=True)
            r=json.loads(output.stdout)
            self.assertEqual(r["status"],"apparent_candidate_only")
            self.assertAlmostEqual(r["static_torque_nm"],200)
            self.assertAlmostEqual(r["fuel_lph_candidate"],12)

if __name__=="__main__":unittest.main()

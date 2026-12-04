"""Synthetic logs; no vehicle I/O."""
import csv
import io
import os
import shlex
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class CrafterReplayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / "crafter_can_replay"
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
            "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "main"),
            str(ROOT / "tools/crafter_can_replay.c"), str(ROOT / "main/crafter_can.c"),
            "-o", str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def replay(self, data):
        p = subprocess.run([str(self.exe), "can0"], input=data, text=True, capture_output=True)
        return p, list(csv.DictReader(io.StringIO(p.stdout)))

    def test_selected_bus_and_no_stale_fields(self):
        p, r = self.replay(
            "(1.000000) can0 308#0007D00000000000\n"
            "(1.100000) can1 308#0003E80000000000\n"
            "(1.250000) can0 312#EC8007D01FFEFFFF\n"
            "(1.300000) can0 608#000000000004FF30\n"
            "(1.550000) can0 608#0000000000FFFF00\n"
            "(1.600000) can0 608#000000000004FF60\n"
            "(1.700000) can0 00000608#000000000004FF30\n"
            "(1.750000) can0 608#R8\n"
            "(1.800000) can0 123#0000000000000000\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(len(r), 5)
        self.assertTrue(all(None not in row for row in r))
        self.assertEqual((r[0]["rpm"], r[0]["torque_static_nm"], r[0]["fuel_lph_candidate"]), ("2000.00", "", ""))
        self.assertEqual((r[1]["torque_static_nm"], r[1]["torque_max_atl_nm"], r[1]["torque_max_nm"]), ("300.00", "0.00", ""))
        self.assertEqual((r[2]["fuel_lph_candidate"], r[2]["status_d7_hex"], r[2]["dpf_text_bit_candidate"], r[2]["heater_request_bit_candidate"]), ("4.00", "30", "1", "1"))
        self.assertEqual((r[3]["interval_s"], r[3]["fuel_lph_candidate"], r[3]["dpf_text_bit_candidate"]), ("0.250000", "", "0"))
        self.assertEqual((r[4]["status_matches_ba_layout"], r[4]["dpf_text_bit_candidate"], r[4]["heater_request_bit_candidate"]), ("0", "", ""))

    def test_malformed_and_backwards(self):
        p, r = self.replay(
            "(2.000000) can0 308#0007D00000000000\n"
            "(nan) can0 308#0007D00000000000\n"
            "(2.100000) can0 608#00\n"
            "(2.100000) can0 608#000000000004FG00\n"
            "(2.100000) can0 608#000000000004FF00 trailing\n"
            "(1.900000) can0 308#0007D00000000000\n")
        self.assertEqual(p.returncode, 1)
        self.assertEqual(len(r), 2)
        self.assertEqual(r[1]["interval_s"], "")
        self.assertIn("malformed=4 backwards=1", p.stderr)

    def test_unrelated_short_classic_frames(self):
        p, r = self.replay(
            "(1.000000) can0 230#12\n"
            "(1.100000) can0 238#00112233\n"
            "(1.200000) can0 100#\n"
            "(1.300000) can0 608#000000000004FF20\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(len(r), 1)
        self.assertEqual(r[0]["fuel_lph_candidate"], "4.00")
        self.assertIn("ignored=3 malformed=0", p.stderr)

    def test_empty_capture(self):
        p, r = self.replay("")
        self.assertEqual(p.returncode, 0)
        self.assertEqual(r, [])

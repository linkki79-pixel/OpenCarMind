"""Synthetic comparisons only; no vehicle I/O or claim of real-car validation."""
import csv
import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCRIPT = ROOT / "tools/crafter_can_validate.py"
spec = importlib.util.spec_from_file_location("crafter_can_validate", SCRIPT)
validator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(validator)


def ref(t, rpm, fuel):
    return t, {"rpm": rpm, "fuel_lph": fuel}


class CrafterValidationTest(unittest.TestCase):
    def compare(self, signals, reference, age=0.25, gap=1.0, offset=0, scale=1):
        return validator.compare(signals, reference, offset, age, gap, scale)

    def test_scale_and_offset(self):
        signals = {"rpm": [(10, 1000), (11, 2000)],
                   "fuel_lph": [(10, 2), (11, 4)]}
        report, rows = self.compare(signals, [ref(0, 1000, 1), ref(1, 2000, 2)], offset=10)
        fuel = report["signals"]["fuel_lph"]
        self.assertEqual(fuel["capture_frames"], 2)
        self.assertEqual(fuel["median_frame_interval_s"], 1)
        self.assertEqual(fuel["usable_frame_fraction"], 1)
        self.assertEqual(fuel["matched_samples"], 2)
        self.assertEqual(fuel["coverage"], 1)
        self.assertEqual(fuel["candidate_per_reference_scale"], 2)
        self.assertEqual(fuel["bias"], 1.5)
        self.assertEqual(fuel["mae"], 1.5)
        self.assertEqual(report["signals"]["rpm"]["rmse"], 0)
        self.assertEqual(rows[1]["can_time_s"], 11)
        self.assertEqual(fuel["matched_interval_s"], 0)  # gap too long for CAN freshness
        self.assertEqual(fuel["eligible_reference_interval_s"], 1)
        self.assertEqual(fuel["matched_interval_fraction"], 0)

    def test_missing_and_invalid_are_not_zero(self):
        signals = {"rpm": [(1, 1000)], "fuel_lph": [(1, 1), (1.1, None), (2, 0)]}
        report, rows = self.compare(signals, [ref(0.9, 900, 1), ref(1.05, 1000, 1),
                                             ref(1.15, 1000, 1), ref(1.5, None, 1), ref(2.0, 1000, 0)])
        self.assertEqual([r["fuel_lph_status"] for r in rows],
                         ["no_preceding_frame", "matched", "invalid_frame", "stale", "matched"])
        self.assertIsNone(rows[2]["fuel_lph_can"])
        self.assertEqual(rows[4]["fuel_lph_can"], 0)
        self.assertEqual(report["signals"]["fuel_lph"]["coverage"], 0.4)
        self.assertEqual(rows[3]["rpm_status"], "no_reference")

    def test_volume_zero_order_hold_and_clock_scale(self):
        signals = {"rpm": [(10, 1000), (10.5, 1000), (11, 1000)],
                   "fuel_lph": [(10, 2), (10.5, 4), (11, 6)]}
        report, _ = self.compare(signals, [ref(0, 1000, 3), ref(0.5, 1000, 3)],
                                 age=0.5, offset=10, scale=2)
        fuel = report["signals"]["fuel_lph"]
        self.assertEqual(fuel["matched_interval_s"], 0.5)
        self.assertEqual(fuel["matched_interval_fraction"], 1)
        self.assertAlmostEqual(fuel["candidate_l_matched_intervals"], 1.5 / 3600)
        self.assertAlmostEqual(fuel["relative_volume_error"], 0)

    def test_volume_rejects_internal_invalid_frame(self):
        signals = {"rpm": [(0, 1000), (1, 1000)],
                   "fuel_lph": [(0, 3), (0.25, None), (0.5, 3), (1, 3)]}
        report, _ = self.compare(signals, [ref(0, 1000, 3), ref(1, 1000, 3)], age=1)
        self.assertEqual(report["signals"]["fuel_lph"]["coverage"], 1)
        self.assertEqual(report["signals"]["fuel_lph"]["matched_interval_s"], 0)
        self.assertIsNone(report["signals"]["fuel_lph"]["relative_volume_error"])

    def test_no_reference_or_capture(self):
        report, rows = self.compare({"rpm": [], "fuel_lph": []}, [ref(0, None, 1)])
        self.assertIsNone(report["signals"]["rpm"]["coverage"])
        self.assertEqual(report["signals"]["fuel_lph"]["coverage"], 0)
        self.assertIsNone(rows[0]["fuel_lph_can"])

    def test_decoder_to_comparison(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            executable = path / "replay"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "main"), str(ROOT / "tools/crafter_can_replay.c"),
                            str(ROOT / "main/crafter_can.c"), "-o", str(executable)], check=True)
            data = ("(1.0) can0 308#0007D00000000000\n"
                    "(1.0) can0 608#000000000004FF00\n"
                    "(1.25) can0 308#0009C40000000000\n"
                    "(1.25) can0 608#000000000009FE20\n"
                    "(1.50) can0 608#0000000000FFFF00\n")
            result = subprocess.run([str(executable), "can0"], input=data, text=True, capture_output=True, check=True)
            replay = path / "decoded.csv"
            replay.write_text(result.stdout)
            signals = validator.read_replay(replay)
            reference = [ref(1, 2000, 4), ref(1.25, 2500, 8), ref(1.5, None, 6)]
            report, rows = self.compare(signals, reference, age=0.25)
            fuel = report["signals"]["fuel_lph"]
            self.assertEqual(fuel["matched_samples"], 2)
            self.assertEqual(fuel["mae"], 0)
            self.assertAlmostEqual(fuel["usable_frame_fraction"], 2/3)
            self.assertEqual(rows[2]["fuel_lph_status"], "invalid_frame")
            self.assertEqual(report["signals"]["rpm"]["rmse"], 0)

    def test_input_validation_and_cli(self):
        with tempfile.TemporaryDirectory() as temp:
            replay = Path(temp) / "replay.csv"
            reference = Path(temp) / "reference.csv"
            pairs = Path(temp) / "pairs.csv"
            replay.write_text("time_s,can_id,rpm,fuel_lph_candidate,status_matches_ba_layout\n"
                              "1,308,1000,,\n1,608,,2,1\n2,608,,2,0\n")
            reference.write_text("time_s,rpm,fuel_lph\n1,1000,2\n2,,2\n")
            cmd = [sys.executable, str(SCRIPT), str(replay), str(reference),
                   "--reference-source", "synthetic independent fixture", "--offset-s", "0",
                   "--max-age-s", "0.5", "--max-gap-s", "1", "--pairs", str(pairs)]
            proc = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            report = json.loads(proc.stdout)
            self.assertEqual(report["assessment"], "comparison_only_not_vehicle_certification")
            self.assertEqual(report["signals"]["fuel_lph"]["coverage"], 0.5)
            with pairs.open() as f:
                rows = list(csv.DictReader(f))
            self.assertEqual(rows[1]["fuel_lph_status"], "invalid_frame")
            self.assertEqual(rows[1]["fuel_lph_can"], "")
            reference.write_text("time_s,rpm,fuel_lph\n2,1000,2\n1,1000,2\n")
            self.assertEqual(subprocess.run(cmd, capture_output=True).returncode, 2)
            reference.write_text("time_s,rpm,fuel_lph\n1,1000,nan\n")
            self.assertEqual(subprocess.run(cmd, capture_output=True).returncode, 2)
            reference.write_text("time_s,rpm,fuel_lph\n9,1000,2\n")
            self.assertEqual(subprocess.run(cmd, capture_output=True).returncode, 1)


if __name__ == "__main__":
    unittest.main()

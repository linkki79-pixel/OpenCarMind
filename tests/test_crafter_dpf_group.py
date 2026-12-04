"""Synthetic and exhaustive encoder/inverse checks; not vehicle validation."""
import importlib.util
import json
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCRIPT = ROOT / "tools/crafter_dpf_group.py"
SPEC = importlib.util.spec_from_file_location("crafter_dpf_group", SCRIPT)
dpf = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = dpf
SPEC.loader.exec_module(dpf)


def encode(field, raw):
    product = raw * field.multiplier
    q = abs(product) // 10000
    if product < 0:
        q = -q
    return max(0, min(255, q + field.offset))


class DpfGroupTest(unittest.TestCase):
    def test_inverse_every_wire_value(self):
        for f in (dpf.SOOT, dpf.ASH, dpf.DISTANCE, dpf.TIME, dpf.PRESSURE,
                  dpf.PRESSURE_OFFSET, dpf.ASH_LEARNED, dpf.FUEL_ACCUMULATOR, dpf.REGEN_TIMER):
            for code in range(256):
                lo, hi = dpf.raw_interval(f, code)
                if lo is not None:
                    self.assertEqual(encode(f, lo), code, (f.name, code, lo))
                    if lo > 0 or f.signed:
                        self.assertLess(encode(f, lo - 1), code)
                if hi is not None:
                    self.assertEqual(encode(f, hi), code, (f.name, code, hi))
                    self.assertGreater(encode(f, hi + 1), code)

    def test_group_68(self):
        result = dpf.decode_group(68, bytes.fromhex("17657F 080A50 176530 250000"))
        soot, ash, other, empty = result["cells"]
        self.assertAlmostEqual(soot["nominal_step"], 100/255)
        self.assertEqual((ash["minimum"], ash["maximum"]), (80, 80.9))
        self.assertEqual(other["name"], "learned_ash_load_ratio")
        self.assertEqual(other["status"], "static_candidate")
        self.assertEqual(empty["status"], "unmapped")
        self.assertIsNone(result["regeneration_active"])
        self.assertFalse(result["vehicle_validated"])

    def test_group_73(self):
        result = dpf.decode_group(73, bytes.fromhex("131B10 5C0A0C 087805 176500"))
        fuel, dist, time, soot = result["cells"]
        self.assertEqual(fuel["name"], "dpf_fuel_accumulator")
        self.assertEqual((fuel["minimum"], fuel["maximum"]), (4.33, 4.59))
        self.assertAlmostEqual(fuel["nominal_step"], 10/37)
        self.assertEqual((dist["minimum"], dist["maximum"]), (120, 129.999))
        self.assertEqual((time["minimum"], time["maximum"]), (3572, 4285))
        self.assertEqual(soot["minimum"], 0)

    def test_signed_pressure_and_clipping(self):
        for code, expected in [(128, (-2, 2)), (129, (3, 4)), (127, (-4, -3)),
                               (0, (None, -320)), (255, (318, None))]:
            self.assertEqual(dpf.raw_interval(dpf.PRESSURE, code), expected)
        result = dpf.decode_group(68, bytes.fromhex("1765FF 080AFF 250000 250000"))
        self.assertEqual(result["cells"][0]["minimum"], 100)
        self.assertIsNone(result["cells"][0]["maximum"])
        self.assertTrue(result["cells"][1]["upper_clipped"])

    def test_unavailable_and_extra_cells(self):
        data = bytes.fromhex("250000 250000 250000 250000") * 2
        result = dpf.decode_group(68, data)
        self.assertEqual(len(result["cells"]), 8)
        self.assertEqual(result["cells"][0]["status"], "unavailable")
        self.assertNotIn("minimum", result["cells"][0])
        self.assertEqual(result["cells"][4]["status"], "unmapped")

    def test_reject_wrong_format_group_length(self):
        with self.assertRaises(ValueError):
            dpf.decode_group(68, bytes.fromhex("17657F 080B50 250000 250000"))
        with self.assertRaises(ValueError):
            dpf.decode_group(69, bytes(12))
        with self.assertRaises(ValueError):
            dpf.decode_group(68, bytes(13))
        with self.assertRaises(ValueError):
            dpf.decode_group(68, bytes(14))

    def test_pressure_offset_and_group70_raw_status(self):
        result = dpf.decode_group(67, bytes.fromhex("250000 250000 71FF81 71FF7F"))
        self.assertEqual(result["cells"][2]["name"], "differential_pressure")
        self.assertEqual(result["cells"][3]["name"], "differential_pressure_offset")
        self.assertEqual((result["cells"][3]["minimum"], result["cells"][3]["maximum"]), (-4, -3))
        result = dpf.decode_group(70, bytes.fromhex("250000 3EC303 3000FF 300001"))
        timer, lock, reset = result["cells"][1:]
        self.assertEqual((timer["minimum"], timer["maximum"]), (150, 199.99))
        self.assertEqual(lock["code"], 255)
        self.assertEqual(reset["code"], 1)
        for field in (lock, reset):
            self.assertEqual(field["status"], "raw_status_candidate")
            self.assertNotIn("minimum", field)
        self.assertIsNone(result["regeneration_active"])

    def test_all_raw_status_bytes(self):
        for code in range(256):
            result = dpf.decode_group(70, bytes((0x25,0,0,0x25,0,0,0x30,0,code,0x30,0,code)))
            self.assertEqual(result["cells"][2]["code"], code)
            self.assertEqual(result["cells"][3]["code"], code)
            self.assertIsNone(result["regeneration_active"])
        with self.assertRaises(ValueError):
            dpf.raw_interval(dpf.REGEN_LOCK_COUNT, 0)

    def test_cli(self):
        p = subprocess.run([sys.executable, str(SCRIPT), "68", "17657F080A50250000250000"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(json.loads(p.stdout)["cells"][1]["minimum"], 80)
        p = subprocess.run([sys.executable, str(SCRIPT), "68", "zz"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 2)


if __name__ == "__main__":
    unittest.main()

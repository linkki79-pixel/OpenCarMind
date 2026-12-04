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
            dpf.decode_group(71, bytes(12))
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

    def test_full_response_all_groups(self):
        for group, layout in dpf.REPLY_LAYOUT.items():
            body = b"".join(bytes((0x25, 0, 0)) if cell is None else bytes((*cell, 42))
                            for cell in layout)
            request = dpf.group_request(group)
            self.assertEqual(request, bytes((0x21, group)))
            result = dpf.decode_response(request, bytes((0x61, group)) + body)
            self.assertTrue(result["local_identifier_statically_verified"])
            self.assertTrue(result["full_response_layout_matched"])
            self.assertFalse(result["vehicle_validated"])
            self.assertEqual(len(result["cells"]), 8)
            self.assertIsNone(result["regeneration_active"])
            for index, cell in enumerate(layout):
                if cell is None:
                    self.assertEqual(result["cells"][index]["status"], "unavailable")
        result = dpf.decode_response(bytes.fromhex("2143"),
                   bytes.fromhex("6143 053C00 053C00 71FF81 71FF7F 016900 274600 076400 050900"))
        self.assertEqual(result["cells"][4]["status"], "unmapped")
        self.assertEqual(result["cells"][4]["raw_hex"], "016900")

    def test_egt_word_byte_order_and_masks(self):
        for low in range(256):
            for shifted in (0,1,2,3,4,255):
                body = b"".join(bytes((0x10,0xFF,x)) for x in (0x80,0x34,shifted,low))
                result = dpf.decode_response(bytes.fromhex("2145"),
                         bytes.fromhex("6145")+body+bytes.fromhex("250000")*4)
                st = result["egt_status"]
                self.assertEqual(st["word_hex"],f"8034{shifted:02X}{low:02X}")
                self.assertEqual(st["thermal_control_bits"], low & 3)
                self.assertEqual(st["shifted_thermal_bits"], shifted & 3)
                self.assertEqual(st["other_low_bits"], low & 0xFC)
                self.assertIsNone(result["regeneration_active"])
                # Group 70 repeats only the low byte.
                group70 = dpf.decode_response(bytes.fromhex("2146"),
                          bytes.fromhex("614610FF")+bytes([low])+
                          bytes.fromhex("3EC303300000300000")+bytes.fromhex("250000")*4)
                self.assertEqual(group70["egt_status"]["thermal_control_bits"], low & 3)
                self.assertIsNone(group70["egt_status"]["shifted_thermal_bits"])
                self.assertIsNone(group70["egt_status"]["word_hex"])

    def test_egt_unavailable_and_wrong_format(self):
        r = dpf.decode_group(69,bytes.fromhex("10FF80 10FF00 250000 10FF04"))
        self.assertIsNone(r["egt_status"]["word_hex"])
        self.assertIsNone(r["egt_status"]["shifted_thermal_bits"])
        self.assertEqual(r["egt_status"]["thermal_control_bits"],0)
        self.assertEqual(r["egt_status"]["other_low_bits"],4)
        self.assertIsNone(r["regeneration_active"])
        r = dpf.decode_group(70,bytes.fromhex("250000 3EC300 300000 300000"))
        self.assertIsNone(r["egt_status"]["thermal_control_bits"])
        with self.assertRaises(ValueError):
            dpf.decode_response(bytes.fromhex("2145"),
                bytes.fromhex("6145 10FF00 10FF00 10FE00 10FF00 "+"250000 "*4))

    def test_full_response_rejects_mismatch_and_negative(self):
        request = bytes.fromhex("2144")
        response = bytes.fromhex("6144 17657F 080A50 176530 " + "250000 " * 5)
        for candidate in (response[:-1], response + b"\x00",
                          bytes((0x62, 0x44)) + response[2:],
                          bytes((0x61, 0x49)) + response[2:],
                          response[:2] + bytes.fromhex("17647F") + response[5:],
                          response[:-3] + bytes.fromhex("250001"),
                          bytes.fromhex("7F2111"), bytes.fromhex("7F2178")):
            with self.assertRaises(ValueError):
                dpf.decode_response(request, candidate)
        for candidate in (bytes.fromhex("2244"), bytes.fromhex("21"),
                          bytes.fromhex("214400"), bytes.fromhex("2145")):
            with self.assertRaises(ValueError):
                dpf.decode_response(candidate, response)

    def test_full_response_checks_unmapped_format(self):
        request = bytes.fromhex("2143")
        response = bytes.fromhex("6143 053C00 053C00 71FF81 71FF7F 016900 274600 076400 050900")
        self.assertTrue(dpf.decode_response(request, response)["full_response_layout_matched"])
        changed = bytearray(response)
        changed[14] = 0x25
        with self.assertRaises(ValueError):
            dpf.decode_response(request, changed)

    def test_cli(self):
        p = subprocess.run([sys.executable, str(SCRIPT), "68", "17657F080A50250000250000"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(json.loads(p.stdout)["cells"][1]["minimum"], 80)
        p = subprocess.run([sys.executable, str(SCRIPT), "68", "zz"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 2)
        p = subprocess.run([sys.executable, str(SCRIPT), "68",
                            "6144 17657F 080A50 176530 " + "250000 " * 5, "--response"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue(json.loads(p.stdout)["full_response_layout_matched"])


if __name__ == "__main__":
    unittest.main()

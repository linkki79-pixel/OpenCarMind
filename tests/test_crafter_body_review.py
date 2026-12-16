import json
import pathlib
import subprocess
import sys
import unittest
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/"tools"))
from crafter_body_review import decode
class Body(unittest.TestCase):
    def test_reverse(self):
        self.assertEqual(decode(3,bytes.fromhex("218F")),{"reverse_candidate":True,"brake_pressed_candidate":True})
    def test_doors_lights(self):
        self.assertEqual(decode(0x19,bytes.fromhex("0000004F")),{"driver_door_open_candidate":True})
        self.assertEqual(decode(6,bytes.fromhex("18")),{"left_indicator_candidate":True,"right_indicator_candidate":True})
    def test_fuel_and_odo(self):
        self.assertEqual(decode(0xC,bytes.fromhex("0000000000004B")),{"fuel_tank_l_candidate":75,"reference_sender_ceiling":True})
        self.assertEqual(decode(0xC,bytes.fromhex("000000000000FF")),{})
        self.assertEqual(decode(0x58,bytes.fromhex("000000000000FA")),{"odometer_km_candidate":25.0})
    def test_missing_and_no_private_data(self):
        self.assertEqual(decode(0x19,b"\x00"),{})
        self.assertEqual(decode(0xB2,b"VIN12345"),{})
    def test_cli_bus_gate(self):
        path=pathlib.Path(__file__).resolve().parents[1]/"tools"/"crafter_body_review.py"
        p=subprocess.run([sys.executable,"-B",str(path),"--body-interface","can1"],input="(1.0) can0 003#218F\n(1.1) can1 003#218F\n",text=True,capture_output=True)
        self.assertEqual(p.returncode,0)
        rows=[json.loads(i) for i in p.stdout.splitlines()]
        self.assertEqual(len(rows),1)
        self.assertFalse(rows[0]["vehicle_verified"])
if __name__=="__main__":unittest.main()

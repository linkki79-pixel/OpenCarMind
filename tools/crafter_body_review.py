#!/usr/bin/env python3
"""Offline 2014 Crafter body-bus reference, never a live vehicle source."""
import argparse
import json
import re
import sys
from decimal import Decimal

SOURCE = "Crafter_2E_2014_CAN_B_reference"
FRAME = re.compile(r"\(([0-9]+(?:\.[0-9]+)?)\) (\S+) ([0-9a-fA-F]{3})#([0-9a-fA-F]{2}(?:[0-9a-fA-F]{2}){0,7})\s*")

def decode(can_id, b):
    # All fields are candidates for the 2008 model. No stale carry-forward.
    def bit(i, mask):
        return bool(b[i] & mask)
    if can_id == 0x00C and len(b) >= 7 and b[6] <= 75:
        return {"fuel_tank_l_candidate": b[6], "reference_sender_ceiling": b[6] == 75}
    if can_id == 0x019 and len(b) >= 4:
        return {"driver_door_open_candidate": bit(3, 0x40)}
    if can_id == 0x003 and len(b) >= 2:
        return {"reverse_candidate": bit(1, 0x80), "brake_pressed_candidate": bit(0, 0x01)}
    if can_id == 0x006 and len(b) >= 1:
        return {"left_indicator_candidate": bit(0, 0x08), "right_indicator_candidate": bit(0, 0x10)}
    if can_id == 0x00A and len(b) >= 1:
        return {"high_beam_candidate": bit(0, 0x04)}
    if can_id in (0x058, 0x09E) and len(b) >= 7:
        return {"odometer_km_candidate": int.from_bytes(b[4:7], "big") / 10}
    return {}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--body-interface", required=True, help="Recorded CAN-B interface (not OBD diagnostic)")
    args = parser.parse_args()
    last = None
    invalid = 0
    for line in sys.stdin:
        match = FRAME.fullmatch(line)
        if not match:
            # Valid but unsupported FD, extended and RTR records are ignored.
            if re.fullmatch(r"\([0-9.]+\) \S+ (?:[0-9A-Fa-f]{8}#\S*|[0-9A-Fa-f]{3}#(?:#|R|r)\S*)\s*", line):
                continue
            invalid += 1
            continue
        stamp, iface, ident, raw = match.groups()
        if iface != args.body_interface:
            continue
        t = Decimal(stamp)
        if last is not None and t < last:
            invalid += 1
            continue
        last = t
        can_id = int(ident, 16)
        if can_id > 0x7ff:
            invalid += 1
            continue
        fields = decode(can_id, bytes.fromhex(raw))
        if fields:
            print(json.dumps({"time_s": stamp, "can_id": ident.upper(), "source": SOURCE,
                              "vehicle_verified": False, "values": fields}, separators=(",", ":")))
    return 2 if invalid else 0
if __name__ == "__main__":
    sys.exit(main())

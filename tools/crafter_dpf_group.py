#!/usr/bin/env python3
"""Offline BA/5176 DPF group-cell decoder. No CAN sockets or diagnostic requests."""
import argparse
import json
import sys
from dataclasses import dataclass
from fractions import Fraction


@dataclass(frozen=True)
class Field:
    name: str
    fmt: int
    param: int
    multiplier: int
    offset: int
    scale: Fraction
    unit: str
    signed: bool = False


SOOT = Field("max_soot_ratio", 0x17, 101, 255, 0, Fraction(1, 100), "%")
ASH = Field("ash_mass", 0x08, 10, 1000, 0, Fraction(1, 10), "g")
DISTANCE = Field("distance_since_regeneration", 0x5C, 10, 1, 0, Fraction(1, 1000), "km")
TIME = Field("time_since_regeneration", 0x08, 120, 14, 0, Fraction(1), "s")
PRESSURE = Field("differential_pressure", 0x71, 255, 4000, 128, Fraction(1), "hPa", True)
GROUPS = {67: {3: PRESSURE}, 68: {1: SOOT, 2: ASH},
          73: {2: DISTANCE, 3: TIME, 4: SOOT}, 75: {3: SOOT}}


def ceildiv(n, d):
    return -(-n // d)


def raw_interval(field, code):
    """Integer inverse of clamp(trunc(raw * multiplier / 10000) + offset, 0, 255).

    Applies within the normal, non-overflowing encoder range. None indicates
    an open bound, not an infinite physical measurement.
    """
    if not 0 <= code <= 255:
        raise ValueError("wire code out of range")
    y = code - field.offset
    m = field.multiplier
    if y > 0:
        lo = ceildiv(y * 10000, m)
        hi = ceildiv((y + 1) * 10000, m) - 1
    elif y < 0:
        lo = (y - 1) * 10000 // m + 1
        hi = y * 10000 // m
    else:
        lo = -10000 // m + 1
        hi = ceildiv(10000, m) - 1
    if code == 0:
        lo = None if field.signed else 0
    elif not field.signed:
        lo = max(lo, 0)
    if code == 255:
        hi = None
    return lo, hi


def decode_group(group, payload):
    if group not in GROUPS:
        raise ValueError("group has no BA/5176 candidate definition")
    if len(payload) not in (12, 24):
        raise ValueError("expected 4 or 8 normalized three-byte cells, without service header")
    cells = []
    for pos in range(len(payload) // 3):
        triple = payload[3 * pos:3 * pos + 3]
        f = GROUPS[group].get(pos + 1)
        cell = {"field": pos + 1, "raw_hex": triple.hex().upper()}
        if f is None:
            cell["status"] = "unmapped"
        elif triple == bytes((0x25, 0, 0)):
            cell.update(name=f.name, unit=f.unit, status="unavailable")
        else:
            if tuple(triple[:2]) != (f.fmt, f.param):
                raise ValueError(f"group {group} field {pos + 1}: unexpected format or parameter")
            code = triple[2]
            lo, hi = raw_interval(f, code)
            cell.update(name=f.name, unit=f.unit, status="static_candidate",
                        code=code, minimum=None if lo is None else float(lo * f.scale),
                        maximum=None if hi is None else float(hi * f.scale),
                        lower_clipped=code == 0, upper_clipped=code == 255,
                        nominal_step=float(Fraction(10000, f.multiplier) * f.scale))
        cells.append(cell)
    return {"group": group, "ecu": "074906032BA/5176", "vehicle_validated": False,
            "external_did_verified": False, "regeneration_active": None, "cells": cells}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("group", type=int, choices=sorted(GROUPS))
    parser.add_argument("payload", help="Normalized 12/24 data bytes in hex; no service or DID header")
    args = parser.parse_args()
    try:
        payload = bytes.fromhex(args.payload)
        result = decode_group(args.group, payload)
        print(json.dumps(result, indent=2, allow_nan=False))
        return 0
    except ValueError as exc:
        print(f"decode error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Offline BA/5176 engine and DPF group-cell decoder. No CAN sockets or diagnostic requests."""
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
    raw_only: bool = False  # keep status/counter bytes separate from engineering estimates
    temperature_display: bool = False  # conventional VAG 05 3C displayed value; raw physical scale unverified


SOOT = Field("max_soot_ratio", 0x17, 101, 255, 0, Fraction(1, 100), "%")
ASH = Field("ash_mass", 0x08, 10, 1000, 0, Fraction(1, 10), "g")
DISTANCE = Field("distance_since_regeneration", 0x5C, 10, 1, 0, Fraction(1, 1000), "km")
TIME = Field("time_since_regeneration", 0x08, 120, 14, 0, Fraction(1), "s")
PRESSURE = Field("differential_pressure", 0x71, 255, 4000, 128, Fraction(1), "hPa", True)
PRESSURE_OFFSET = Field("differential_pressure_offset", 0x71, 255, 4000, 128, Fraction(1), "hPa", True)
ASH_LEARNED = Field("learned_ash_load_ratio", 0x17, 101, 255, 0, Fraction(1, 100), "%")
FUEL_ACCUMULATOR = Field("dpf_fuel_accumulator", 0x13, 27, 370, 0, Fraction(1, 100), "L")
REGEN_TIMER = Field("regen_max_timer_sum", 0x3E, 195, 2, 0, Fraction(1, 100), "s")
REGEN_LOCK_COUNT = Field("regen_lock_counter", 0x30, 0, 0, 0, Fraction(1), "", raw_only=True)
COUNTER_RESET = Field("counter_reset_status", 0x30, 0, 10000, 0, Fraction(1), "", raw_only=True)

EGT_BYTES = tuple(Field(f"egt_status_byte_{shift}", 0x10, 255, 0, shift,
                        Fraction(1), "", raw_only=True) for shift in (24,16,8,0))

PRE_TURBO = Field("pre_turbo_temperature_candidate", 5,60,167,54,Fraction(1),"C",True,
                  temperature_display=True)
PRE_DPF_MODEL = Field("pre_dpf_model_temperature_candidate", 5,60,167,54,Fraction(1),"C",True,
                     temperature_display=True)
PRE_DPF = Field("pre_dpf_temperature_candidate", 5,60,167,54,Fraction(1),"C",True,
                temperature_display=True)
POST_DPF = Field("post_dpf_temperature_candidate", 5,60,167,54,Fraction(1),"C",True,
                 temperature_display=True)

ENGINE_RPM = Field("engine_average_rpm", 1,105,480,0,Fraction(1),"rpm")
INJECTION_REQUEST = Field("injection_quantity_request", 0x27,70,370,0,Fraction(1,100),"mg/cyc")
ECU_FUEL = Field("ecu_calculated_fuel_rate", 0x23,20,510,0,Fraction(1,100),"L/h")

MAIN_INJ_ANGLE = Field("main_injection_desired_angle", 27,31,769,128,Fraction(3,128),"deg_crank",True)
MAIN_INJ_ET = Field("main_injection_energization_time", 22,10,1000,0,Fraction(1),"us")
RAIL_PEAK = Field("rail_pressure_peak", 100,69,147,0,Fraction(1,10),"bar")
RAIL_TARGET = Field("rail_pressure_target", 100,69,147,0,Fraction(1,10),"bar")
DRIVER_TORQUE = Field("driver_internal_torque_request",52,122,410,50,Fraction(1,10),"Nm",True)
PROTECTION_TORQUE = Field("engine_protection_torque_limit",52,122,410,50,Fraction(1,10),"Nm",True)
SMOKE_TORQUE = Field("smoke_internal_torque_limit",52,122,410,50,Fraction(1,10),"Nm",True)
INTERNAL_TORQUE = Field("modeled_internal_torque",52,122,410,50,Fraction(1,10),"Nm",True)
BOOST_TARGET = Field("boost_pressure_target",18,255,980,0,Fraction(1),"hPa")
BOOST_FILTERED = Field("filtered_boost_pressure",18,255,980,0,Fraction(1),"hPa")
BOOST_CONTROL = Field("boost_control_ratio",23,101,255,0,Fraction(1,100),"%")
AMBIENT_PRESSURE = Field("ambient_pressure",18,255,980,0,Fraction(1),"hPa")
INTAKE_PRESSURE = Field("filtered_intake_pressure",18,255,980,0,Fraction(1),"hPa")

GROUPS = {1: {1: ENGINE_RPM, 2: INJECTION_REQUEST},
          4: {1: ENGINE_RPM,2: MAIN_INJ_ANGLE,3: MAIN_INJ_ET,4: RAIL_PEAK,6: INJECTION_REQUEST},
          8: {1: ENGINE_RPM,2: DRIVER_TORQUE,3: PROTECTION_TORQUE,4: SMOKE_TORQUE},
          11: {1: ENGINE_RPM,2: BOOST_TARGET,3: BOOST_FILTERED,4: BOOST_CONTROL},
          15: {1: ENGINE_RPM,2: INTERNAL_TORQUE,3: ECU_FUEL,4: DRIVER_TORQUE},
          22: {1: ENGINE_RPM,2: RAIL_TARGET,3: RAIL_PEAK},
          24: {1: ENGINE_RPM,2: AMBIENT_PRESSURE,3: INTAKE_PRESSURE,4: BOOST_FILTERED},
          67: {1: PRE_TURBO, 2: PRE_DPF_MODEL, 3: PRESSURE, 4: PRESSURE_OFFSET, 6: INJECTION_REQUEST},
          68: {1: SOOT, 2: ASH, 3: ASH_LEARNED},
          69: dict(enumerate(EGT_BYTES,1)),
          70: {1: EGT_BYTES[3], 2: REGEN_TIMER, 3: REGEN_LOCK_COUNT, 4: COUNTER_RESET},
          73: {1: FUEL_ACCUMULATOR, 2: DISTANCE, 3: TIME, 4: SOOT},
          75: {1: PRE_TURBO, 2: PRE_DPF, 3: SOOT, 4: POST_DPF}}


# Full BA/5176 response layouts traced on both calibration pages.
# None denotes the exact unavailable cell 25 00 00.
REPLY_LAYOUT = {
    1: ((1,105),(0x27,70),(0x64,69),(5,9),(0x31,200),(0x12,255),(0x12,255),(0x21,255)),
    4: ((1,105),(27,31),(22,10),(100,69),(8,10),(39,70),None,(5,9)),
    8: ((1,105),(52,122),(52,122),(52,122),None,None,None,None),
    11: ((1,105),(18,255),(18,255),(23,101),None,None,None,None),
    15: ((1,105),(52,122),(35,20),(52,122),None,None,None,None),
    22: ((1,105),(100,69),(100,69),(23,101),None,None,None,None),
    24: ((1,105),(18,255),(18,255),(18,255),(16,2),(16,31),None,None),
    67: ((0x05, 0x3C), (0x05, 0x3C), (0x71, 0xFF), (0x71, 0xFF),
         (0x01, 0x69), (0x27, 0x46), (0x07, 0x64), (0x05, 0x09)),
    68: ((0x17, 0x65), (0x08, 0x0A), (0x17, 0x65), None, None, None, None, None),
    69: ((0x10, 0xFF),)*4 + (None,)*4,
    70: ((0x10, 0xFF), (0x3E, 0xC3), (0x30, 0x00), (0x30, 0x00), None, None, None, None),
    73: ((0x13, 0x1B), (0x5C, 0x0A), (0x08, 0x78), (0x17, 0x65), None, None, None, None),
    75: ((0x05, 0x3C), (0x05, 0x3C), (0x17, 0x65), (0x05, 0x3C), None, None, None, None),
}


def group_request(group):
    """Describe the statically traced read-only application request. No I/O."""
    if group not in REPLY_LAYOUT:
        raise ValueError("group has no BA/5176 candidate definition")
    return bytes((0x21, group))


def decode_response(request, response):
    """Check a reassembled application-layer KWP request/response pair offline."""
    if len(request) != 2 or request[0] != 0x21:
        raise ValueError("expected a two-byte KWP read-by-local-identifier request")
    group = request[1]
    if request != group_request(group):
        raise ValueError("unexpected group request")
    if len(response) == 3 and response[:2] == bytes((0x7F, 0x21)):
        raise ValueError(f"negative response to read: 0x{response[2]:02X}")
    if len(response) != 26 or response[:2] != bytes((0x61, group)):
        raise ValueError("expected matching positive response 61 <group> plus eight three-byte cells")
    payload = response[2:]
    for pos, expected in enumerate(REPLY_LAYOUT[group]):
        triple = payload[3 * pos:3 * pos + 3]
        if expected is None:
            if triple != bytes((0x25, 0, 0)):
                raise ValueError(f"group {group} field {pos + 1}: expected unavailable placeholder")
        elif tuple(triple[:2]) != expected:
            raise ValueError(f"group {group} field {pos + 1}: unexpected full-response format")
    result = decode_group(group, payload)
    for pos, expected in enumerate(REPLY_LAYOUT[group]):
        if expected is None:
            result["cells"][pos]["status"] = "unavailable"
    result.update(request_hex=request.hex().upper(), response_hex=response.hex().upper(),
                  local_identifier_statically_verified=True, full_response_layout_matched=True)
    return result


def ceildiv(n, d):
    return -(-n // d)


def raw_interval(field, code):
    """Integer inverse of clamp(trunc(raw * multiplier / 10000) + offset, 0, 255).

    Applies within the normal, non-overflowing encoder range. None indicates
    an open bound, not an infinite physical measurement.
    """
    if not 0 <= code <= 255:
        raise ValueError("wire code out of range")
    if field.raw_only or field.multiplier <= 0:
        raise ValueError("raw status bytes have no physical interval")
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
            if f.raw_only:
                cell.update(name=f.name, status="raw_status_candidate", code=code)
            elif f.temperature_display:
                lo, hi = raw_interval(f, code)
                cell.update(name=f.name, unit="C", status="static_temperature_candidate",
                            code=code, display_c=6*(code-100) if 0 < code < 255 else None,
                            nominal_step_c=6, raw_lower=lo, raw_upper=hi,
                            lower_clipped=code==0, upper_clipped=code==255,
                            physical_raw_scale_verified=False)
            else:
                lo, hi = raw_interval(f, code)
                cell.update(name=f.name, unit=f.unit, status="static_candidate",
                            code=code, minimum=None if lo is None else float(lo * f.scale),
                            maximum=None if hi is None else float(hi * f.scale),
                            lower_clipped=code == 0, upper_clipped=code == 255,
                            nominal_step=float(Fraction(10000, f.multiplier) * f.scale))
        cells.append(cell)
    result = {"group": group, "ecu": "074906032BA/5176", "vehicle_validated": False,
              "external_did_verified": False,  # not a service-22 DID
              "local_identifier_statically_verified": True,
              "full_response_layout_matched": False,
              "regeneration_active": None, "cells": cells}
    if group in (69,70):
        # The 32-bit EGT_st word is sliced big-endian by the ECU. The
        # low two bits relate to thermal regeneration control, not
        # measured soot oxidation. Shifted bits are retained separately.
        low = cells[3 if group == 69 else 0].get("code")
        shifted = cells[2].get("code") if group == 69 else None
        word = None
        if group == 69 and all("code" in c for c in cells[:4]):
            word = int.from_bytes(bytes(c["code"] for c in cells[:4]),"big")
        result["egt_status"] = {
            "word_hex": f"{word:08X}" if word is not None else None,
            "low_byte": low,
            "shifted_byte": shifted,
            "thermal_control_bits": low & 3 if low is not None else None,
            "shifted_thermal_bits": shifted & 3 if shifted is not None else None,
            "other_low_bits": low & 0xFC if low is not None else None,
            "interpretation": "static_control_state_not_physical_regeneration",
        }
    if group == 70:
        reset=cells[3].get("code")
        result["counter_reset_evidence"]={
            "raw":reset,"request_bit":bool(reset & 1) if reset is not None else None,
            "interpretation":"static_counter_reset_request_not_regeneration_completion"}
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("group", type=int, choices=sorted(GROUPS))
    parser.add_argument("payload", help="Normalized 12/24 data bytes, or a full 26-byte reply with --response")
    parser.add_argument("--response", action="store_true", help="Require the statically traced full application response")
    args = parser.parse_args()
    try:
        payload = bytes.fromhex(args.payload)
        result = decode_response(group_request(args.group), payload) if args.response else decode_group(args.group, payload)
        print(json.dumps(result, indent=2, allow_nan=False))
        return 0
    except ValueError as exc:
        print(f"decode error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

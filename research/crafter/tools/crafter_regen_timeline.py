#!/usr/bin/env python3
"""Compare paired recorded Crafter control/temperature replies, offline only."""
import argparse
import csv
import json
import math
import sys
from pathlib import Path

from crafter_dpf_group import decode_response


def decode_pair(control_time, temperature_time, control, thermal, max_skew):
    if not all(math.isfinite(x) and x >= 0 for x in (control_time,temperature_time)):
        raise ValueError("invalid timestamps")
    row = {"time_s":max(control_time,temperature_time),
           "pair_skew_s":abs(control_time-temperature_time),
           "vehicle_validated":False,"regeneration_active":None}
    if row["pair_skew_s"] > max_skew:
        return dict(row,status="unavailable",reason="pair_skew")
    try:
        c = decode_response(bytes.fromhex("2145"),bytes.fromhex(control))
        t = decode_response(bytes.fromhex("214B"),bytes.fromhex(thermal))
    except ValueError as exc:
        return dict(row,status="unavailable",reason=str(exc))
    st=c["egt_status"]
    low,shifted=st["thermal_control_bits"],st["shifted_thermal_bits"]
    word=int(st["word_hex"],16)
    if low and shifted:
        evidence="both_masks_set"
    elif low:
        evidence="thermal_control_mask_set"
    elif shifted:
        evidence="shifted_mask_set"
    elif word:
        evidence="other_status_bits_set"
    else:
        evidence="zero_status_word"
    return dict(row,status="matched_candidate",control_evidence=evidence,egt_word=st["word_hex"],
                low_mask=low,shifted_mask=shifted,
                turbo_c=t["cells"][0]["display_c"],pre_dpf_c=t["cells"][1]["display_c"],
                post_dpf_c=t["cells"][3]["display_c"],soot_code=t["cells"][2]["code"])


def annotate(row,previous,max_gap):
    row.update(temperature_trend="unknown",soot_trend="unknown",phase_evidence="unknown")
    if row["status"]!="matched_candidate":
        return row
    row["phase_evidence"]=row["control_evidence"]
    if not previous or previous["status"]!="matched_candidate" or not 0 < row["time_s"]-previous["time_s"] <= max_gap:
        return row
    keys=("pre_dpf_c","post_dpf_c")
    if all(r[k] is not None for r in (row,previous) for k in keys):
        delta=[row[k]-previous[k] for k in keys]
        # Two nominal display steps: conservative evidence, not ECU thresholds.
        row["temperature_trend"]=("warming" if min(delta)>=12 else
                                  "cooling" if max(delta)<=-12 else "stable_or_mixed")
        if row["low_mask"] and not row["shifted_mask"] and row["temperature_trend"]=="warming":
            row["phase_evidence"]="warming_with_control_bits"
        elif not row["low_mask"] and not row["shifted_mask"] and previous["low_mask"] and row["temperature_trend"]=="cooling":
            row["phase_evidence"]="cooling_after_control_bits_clear"
    a,b=previous["soot_code"],row["soot_code"]
    # Clipped upper endpoint and a one-code change do not establish a trend.
    if max(a,b)<255:
        row["soot_trend"]="decreasing" if a-b>=2 else "increasing" if b-a>=2 else "stable_within_two_codes"
    return row


def analyze(rows,max_skew,max_gap):
    if not all(math.isfinite(x) and x>0 for x in (max_skew,max_gap)):
        raise ValueError("time limits must be finite and positive")
    prior=None
    last_times=None
    for raw in rows:
        try:
            times=(float(raw["control_time_s"]),float(raw["temperature_time_s"]))
            if last_times is not None and any(a<=b for a,b in zip(times,last_times)):
                raise ValueError("each reply timestamp must increase strictly")
            row=decode_pair(*times,raw["reply69_hex"],raw["reply75_hex"],max_skew)
        except (KeyError,TypeError,ValueError) as exc:
            raise ValueError(f"invalid capture row: {exc}") from exc
        yield annotate(row,prior,max_gap)
        prior=row
        last_times=times


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture",type=Path)
    parser.add_argument("--max-pair-skew-s",type=float,required=True)
    parser.add_argument("--max-gap-s",type=float,required=True)
    args=parser.parse_args()
    try:
        with args.capture.open(newline="",encoding="utf-8-sig") as f:
            reader=csv.DictReader(f)
            required={"control_time_s","temperature_time_s","reply69_hex","reply75_hex"}
            if not reader.fieldnames or not required<=set(reader.fieldnames) or len(set(reader.fieldnames))!=len(reader.fieldnames):
                raise ValueError("required columns: "+",".join(sorted(required)))
            for row in analyze(reader,args.max_pair_skew_s,args.max_gap_s):
                print(json.dumps(row,allow_nan=False))
        return 0
    except (OSError,ValueError) as exc:
        print(f"comparison error: {exc}",file=sys.stderr)
        return 2

if __name__=="__main__":
    sys.exit(main())

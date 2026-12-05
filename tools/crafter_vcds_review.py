#!/usr/bin/env python3
"""Check BA/5176 VCDS group 003/011/022 exports before reference use.

Display-grid compatibility is not proof of the actual ECU reply or physical
sensor accuracy. A changed layout quarantines the entire continuous segment.
The report never exports raw rows, VIN, VCID, or calibration data.
"""
import argparse
import csv
from decimal import Decimal, InvalidOperation, ROUND_HALF_EVEN
from datetime import datetime
import hashlib
import io
import json
import statistics
import sys
from pathlib import Path

from crafter_dpf_group import (ENGINE_RPM, BOOST_TARGET, BOOST_FILTERED,
                               BOOST_CONTROL, RAIL_TARGET, RAIL_PEAK, raw_interval)

D = Decimal
TOL = D("0.05")
TIME_COLS = (1, 6, 11)
# Conventional VCDS display scale. The traced BA internal encoder has
# a different inverse; infer only the possible wire code, not a sensor value.
FIELDS = (
    (2, "003.rpm", D(21), None),
    (3, "003.maf_spec", D(5), None),
    (4, "003.maf_actual", D(5), None),
    (5, "003.duty", D(101)/256, None),
    (7, "011.rpm", D(21), ENGINE_RPM),
    (8, "011.boost_target", D("10.2"), BOOST_TARGET),
    (9, "011.boost_actual", D("10.2"), BOOST_FILTERED),
    (10, "011.duty", D(101)/256, BOOST_CONTROL),
    (12, "022.rpm", D(21), ENGINE_RPM),
    (13, "022.rail_target", D("6.9"), RAIL_TARGET),
    (14, "022.rail_actual", D("6.9"), RAIL_PEAK),
    (15, "022.valve", D(101)/256, None),
)
# Diagnostic hints only. These cannot uniquely identify a different group.
ALTERNATES = {4:D("6.9"), 8:D("2.44"), 9:D("2.44"), 10:D("2.44"),
              13:D("10.2"), 14:D("10.2")}
LABELS = ["","","RPM","Mass Air / Rev.","Mass Air / Rev.","Duty Cycle",
          "","RPM","Absolute Pres.","Absolute Pres.","Duty Cycle",
          "","Engine Speed","High Fuel Pressure","High Fuel Pressure","Quantity Measuring"]
UNITS = ["Marker","STAMP","/min","mg/str","mg/str","%",
         "STAMP","/min","mbar","mbar","%","STAMP","/min","bar","bar","%"]


def parse_number(value):
    text = value.strip()
    if not text:
        return None
    try:
        n = D(text)
    except InvalidOperation as exc:
        raise ValueError("invalid numeric field") from exc
    if not n.is_finite() or n.copy_abs() > D("1e12"):
        raise ValueError("nonfinite or unbounded numeric field")
    return n


def inferred_code(value, step):
    if value is None:
        return None
    code = int((value/step).to_integral_value(rounding=ROUND_HALF_EVEN))
    return code if 0 <= code <= 255 and abs(value-step*code) <= TOL else None


def read_log(raw):
    try:
        text = raw.decode("utf-8-sig")
    except UnicodeDecodeError:
        text = raw.decode("cp1252")
    rows = list(csv.reader(io.StringIO(text, newline="")))
    if len(rows) < 8:
        raise ValueError("missing VCDS header or data")
    h = [[v.strip() for v in r] for r in rows[:7]]
    if ("VCDS Version:" not in ",".join(h[0]) or len(h[1]) < 3 or
            h[1][0].replace(" ","") != "074906032BA" or
            h[1][2].split()[-1:] != ["5176"]):
        raise ValueError("expected historical BA/5176 VCDS identity")
    if len(h[3]) < 13 or tuple(h[3][i].lstrip("'") for i in (2,7,12)) != ("003","011","022"):
        raise ValueError("expected groups 003, 011, 022 in this order")
    if h[4][:16] != LABELS or h[6][:16] != UNITS:
        raise ValueError("unexpected VCDS field names or units")
    if len(h[5]) < 15 or h[5][13:15] != ["(specified)","(actual)"]:
        raise ValueError("unexpected rail pressure column order")
    values = []
    previous = None
    for line, row in enumerate(rows[7:],8):
        if not any(x.strip() for x in row):
            continue
        if len(row) < 16 or any(x.strip() for x in row[16:]):
            raise ValueError(f"line {line}: unexpected column count")
        try:
            v = [None]+[parse_number(x) for x in row[1:16]]
        except ValueError as exc:
            raise ValueError(f"line {line}: {exc}") from exc
        times = tuple(v[i] for i in TIME_COLS)
        if any(t is None or t < 0 for t in times):
            raise ValueError(f"line {line}: missing/negative group timestamp")
        if previous is not None and any(t <= p for t,p in zip(times,previous)):
            raise ValueError(f"line {line}: group timestamp not strictly increasing")
        previous = times
        values.append(v)
    if not values:
        raise ValueError("empty VCDS data")
    return values


def split_segments(rows, max_gap):
    segments = [[]]
    for v in rows:
        if segments[-1] and any(v[j]-segments[-1][-1][j] > max_gap for j in TIME_COLS):
            segments.append([])
        segments[-1].append(v)
    return segments


def field_summary(rows, col, step, field, compatible_segment):
    vals = [r[col] for r in rows if r[col] is not None]
    codes = [inferred_code(v,step) for v in vals]
    good = sum(c is not None for c in codes)
    out = {"observed":len(vals),"missing":len(rows)-len(vals),
           "display_grid_matches":good,"display_grid_mismatches":len(vals)-good,
           "expected_step":float(step)}
    if col in ALTERNATES:
        alt = ALTERNATES[col]
        out.update(alternate_step=float(alt),
                   alternate_grid_matches=sum(inferred_code(v,alt) is not None for v in vals))
    if not compatible_segment:
        return out
    out.update(display_min=float(min(vals)),display_max=float(max(vals)),
               inferred_code_min=min(codes),inferred_code_max=max(codes),
               clipped_code_count=sum(c in (0,255) for c in codes))
    if field is not None:
        centers, deltas = [], []
        for v,c in zip(vals,codes):
            if c in (0,255):
                continue
            lo,hi = raw_interval(field,c)
            if lo is None or hi is None:
                continue
            center = float((lo+hi)*field.scale/2)
            centers.append(center)
            deltas.append(center-float(v))
        out["ba_inverse_comparison"] = {
            "bounded_codes":len(deltas),
            "candidate_center_min":min(centers,default=None),
            "candidate_center_max":max(centers,default=None),
            "mean_signed_center_minus_display":statistics.fmean(deltas) if deltas else None,
            "max_abs_center_minus_display":max(map(abs,deltas),default=None),
        }
    return out


def analyze(raw, max_gap=D(2)):
    if not isinstance(max_gap,Decimal) or not max_gap.is_finite() or max_gap <= 0:
        raise ValueError("max gap must be finite and positive")
    rows = read_log(raw)
    segments = []
    previous = None
    for segment in split_segments(rows,max_gap):
        good = all(inferred_code(v[col],step) is not None
                   for v in segment for col,_,step,_ in FIELDS)
        entry = {"rows":len(segment),
                 "start_s":float(min(segment[0][j] for j in TIME_COLS)),
                 "end_s":float(max(segment[-1][j] for j in TIME_COLS)),
                 "status":"display_grid_compatible" if good else "quarantined_layout_or_missing",
                 "fields":{name:field_summary(segment,col,step,field,good)
                           for col,name,step,field in FIELDS}}
        if previous is not None:
            entry["preceding_max_group_gap_s"] = float(max(segment[0][j]-previous[j] for j in TIME_COLS))
        previous=segment[-1]
        segments.append(entry)
    accepted=sum(s["rows"] for s in segments if s["status"]=="display_grid_compatible")
    return {"assessment":"historical_vcds_display_grid_review",
            "source_sha256":hashlib.sha256(raw).hexdigest(),
            "ecu_header":"074906032BA/5176","vehicle_live_validated":False,
            "wire_reply_verified":False,"physical_accuracy_verified":False,
            "calid_verified":False,"automatic_remapping":False,
            "max_gap_s":float(max_gap),"rows":len(rows),
            "compatible_rows":accepted,"quarantined_rows":len(rows)-accepted,
            "segments":segments}


SECONDARY_FIELDS = (
    ("rpm", D(21)), ("maf_spec", D(5)), ("maf_actual", D(5)),
    ("boost_spec_mbar", D("10.2")), ("boost_actual_mbar", D("10.2")),
    ("rail_spec_bar", D("6.9")), ("rail_actual_bar", D("6.9")),
)


def analyze_secondary(raw, max_gap=D(2)):
    """Review a normalized pull export separately; it has no ECU identity."""
    if not isinstance(max_gap,Decimal) or not max_gap.is_finite() or max_gap <= 0:
        raise ValueError("max gap must be finite and positive")
    reader=csv.reader(io.StringIO(raw.decode("utf-8-sig"),newline=""))
    if next(reader,None)!=["ts",*[name for name,_ in SECONDARY_FIELDS]]:
        raise ValueError("unexpected normalized pull schema")
    previous=None
    rows=[]
    segments=[[]]
    for line,row in enumerate(reader,2):
        if not any(x.strip() for x in row):
            continue
        if len(row)!=8:
            raise ValueError(f"normalized pull line {line}: wrong column count")
        t=datetime.strptime(row[0],"%H.%M.%S.%f")
        if previous is not None:
            dt=(t-previous).total_seconds()
            if dt<=0:
                raise ValueError(f"normalized pull line {line}: nonmonotonic clock")
            if D(str(dt))>max_gap:
                segments.append([])
        previous=t
        values=[None]+[parse_number(x) for x in row[1:]]
        rows.append(values)
        segments[-1].append(values)
    if not rows:
        raise ValueError("empty normalized pull")
    results=[]
    for segment in segments:
        good=all(inferred_code(v[j],step) is not None
                 for v in segment for j,(_,step) in enumerate(SECONDARY_FIELDS,1))
        fields={}
        for j,(name,step) in enumerate(SECONDARY_FIELDS,1):
            values=[v[j] for v in segment if v[j] is not None]
            codes=[inferred_code(v,step) for v in values]
            fields[name]={"observed":len(values),"missing":len(segment)-len(values),
                          "display_grid_matches":sum(c is not None for c in codes),
                          "unique_inferred_codes":len({c for c in codes if c is not None})}
            if good:
                fields[name].update(display_min=float(min(values)),display_max=float(max(values)))
        results.append({"rows":len(segment),"status":"display_grid_compatible" if good else
                        "quarantined_layout_or_missing","fields":fields})
    accepted=sum(s["rows"] for s in results if s["status"]=="display_grid_compatible")
    return {"assessment":"normalized_pull_display_grid_review",
            "source_sha256":hashlib.sha256(raw).hexdigest(),
            "ecu_header":None,"independent_drive_verified":False,
            "wire_reply_verified":False,"physical_accuracy_verified":False,
            "rows":len(rows),"compatible_rows":accepted,"quarantined_rows":len(rows)-accepted,
            "segments":results}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log",type=Path)
    parser.add_argument("--max-gap-s",type=Decimal,default=D(2))
    parser.add_argument("--secondary-log",type=Path,help="separate normalized pull, never merged into primary evidence")
    args=parser.parse_args()
    try:
        raw=args.log.read_bytes()
        report=analyze(raw,args.max_gap_s)
        if args.secondary_log is not None:
            if args.secondary_log.resolve()==args.log.resolve():
                raise ValueError("secondary log must be a different file")
            second=args.secondary_log.read_bytes()
            report["secondary"]=analyze_secondary(second,args.max_gap_s)
            if args.secondary_log.read_bytes()!=second:
                raise ValueError("secondary log changed during review")
        if args.log.read_bytes()!=raw:
            raise ValueError("log changed during review")
        print(json.dumps(report,indent=2,allow_nan=False))
        return 0 if report["compatible_rows"] else 1
    except (OSError,ValueError,InvalidOperation) as exc:
        print(f"VCDS review error: {exc}",file=sys.stderr)
        return 2

if __name__=="__main__":
    sys.exit(main())

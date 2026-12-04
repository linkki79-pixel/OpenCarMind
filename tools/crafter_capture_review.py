#!/usr/bin/env python3
"""Offline review of explicit C1 capture rows and independent reference measurements."""
import argparse
import bisect
import collections
import csv
import hashlib
import json
import math
import re
import statistics
import sys
from pathlib import Path

from crafter_dpf_group import decode_response
from crafter_regen_timeline import annotate, decode_pair

GROUPS = (68, 69, 70, 73, 75)
STATES = {"skipped", "filter_unsupported", "filter_reinit", "read_failed",
          "link_changed", "bad_reply", "framing_ok"}
SIGNALS = {"turbo_c": (75, 0), "pre_dpf_c": (75, 1), "post_dpf_c": (75, 3),
           "soot_pct": (68, 0), "ash_g": (68, 1), "distance_km": (73, 1),
           "regen_control_active": (69, None)}


def uint(value):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9]+", value):
        raise ValueError("expected nonnegative integer timestamp")
    n = int(value)
    if n > 2**63 - 1:
        raise ValueError("timestamp out of range")
    return n


def unhex(value, maximum):
    if not isinstance(value, str) or len(value) > 2*maximum or not re.fullmatch(r"(?:[0-9A-Fa-f]{2})*", value):
        raise ValueError("invalid or oversized hexadecimal field")
    return bytes.fromhex(value)


def hex_segment(text, maximum):
    if not re.fullmatch(r"[0-9A-Fa-f]{2}(?:[ \t]*[0-9A-Fa-f]{2})*", text.strip(" \t")):
        raise ValueError("invalid byte boundary")
    return unhex(re.sub(r"[ \t]+", "", text), maximum)


def adapter_payload(text):
    """Independently reassemble exactly one supported ATH0/CAF1 reply."""
    lines = [line.strip(" \t") for line in re.split(r"[\r\n]+", text) if line.strip(" \t")]
    if not lines:
        raise ValueError("empty adapter reply")
    if len(lines) == 1:
        return hex_segment(lines[0],26)
    if len(lines) != 5 or lines[0].upper() != "01A":
        raise ValueError("expected 26-byte segmented reply")
    payload = bytearray()
    for j, (line, size) in enumerate(zip(lines[1:], (6, 7, 7, 6))):
        if not line.startswith(f"{j}:"):
            raise ValueError("segment order mismatch")
        b = hex_segment(line[2:],size)
        if len(b) != size:
            raise ValueError("segment length mismatch")
        payload.extend(b)
    return bytes(payload)


def configured_groups(meta):
    if meta.get("custom_capture_format") != "C1":
        raise ValueError("metadata does not describe a C1 capture")
    rows = meta.get("custom_pids")
    if not isinstance(rows, list):
        raise ValueError("metadata missing custom PID definitions")
    groups = set()
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError("invalid custom PID metadata")
        cmd = str(row.get("cmd", "")).upper()
        if row.get("reply_capture") is True and row.get("reply_bytes") == 26 and (
            str(row.get("header", "")).upper(), str(row.get("reply_header", "")).upper()) == ("7E0", "7E8"):
            if re.fullmatch(r"21[0-9A-F]{2}", cmd):
                group = int(cmd[2:], 16)
                if group in GROUPS:
                    groups.add(group)
    return groups


def read_capture(path, meta):
    expected = configured_groups(meta)
    match = re.fullmatch(r"s(\d+)\.raw", path.name)
    if match and meta.get("session_id") != int(match.group(1)):
        raise ValueError("session identity mismatch")
    with path.open(newline="", encoding="utf-8-sig") as file:
        reader = csv.DictReader(file)
        if reader.fieldnames != ["uptime_ms", "pid", "hex"]:
            raise ValueError("unexpected raw log schema")
        previous_end = -1
        for line, row in enumerate(reader, 2):
            try:
                if None in row or any(v is None for v in row.values()):
                    raise ValueError("malformed CSV row")
                tag = row["pid"]
                if not tag.startswith("C1:"):
                    if re.fullmatch(r"01[0-9A-Fa-f]{2}", tag):
                        continue
                    raise ValueError("unrecognized raw row type")
                pieces = tag.split(":")
                if len(pieces) != 6:
                    raise ValueError("malformed capture tag")
                _, req, tx, rx, status, start = pieces
                request = unhex(req, 5)
                if status not in STATES or len(request) not in (2, 3):
                    raise ValueError("invalid capture status or request")
                start, end = uint(start), uint(row["uptime_ms"])
                if start < previous_end or end < start:
                    raise ValueError("overlapping or reversed capture intervals")
                previous_end = end
                raw = unhex(row["hex"], 255)
                if request[0] != 0x21 or len(request) != 2 or request[1] not in GROUPS:
                    continue
                group = request[1]
                if (tx.upper(), rx.upper()) != ("7E0", "7E8") or group not in expected:
                    raise ValueError("capture differs from configured BA/5176 group/address")
                item = dict(group=group, start_ms=start, end_ms=end, status=status,
                            payload=None, decoded=None)
                if status == "framing_ok":
                    try:
                        payload = adapter_payload(raw.decode("ascii"))
                        item["decoded"] = decode_response(request, payload)
                        item["payload"] = payload.hex().upper()
                        item["status"] = "decoded"
                    except (ValueError, UnicodeError):
                        item["status"] = "layout_rejected"
                yield item
            except ValueError as exc:
                raise ValueError(f"{path}:{line}: {exc}") from exc


def matched_pairs(records, a, b, max_window):
    pending = {}
    for item in records:
        g = item["group"]
        if g not in (a, b):
            continue
        if item["status"] != "decoded":
            # Never pair across a failed acquisition, even if the same group
            # is read again before its counterpart.
            pending.clear()
            yield item,item,False
            continue
        pending[g] = item
        if a not in pending or b not in pending:
            continue
        left, right = pending.pop(a), pending.pop(b)
        start = min(left["start_ms"], right["start_ms"])
        end = max(left["end_ms"], right["end_ms"])
        valid = end-start <= max_window and left["status"] == right["status"] == "decoded"
        yield left, right, valid


def review(records, max_window, max_gap):
    summary = {}
    for g in GROUPS:
        items = [x for x in records if x["group"] == g]
        counts = collections.Counter(x["status"] for x in items)
        summary[str(g)] = {"attempts": len(items), "decoded": counts["decoded"], "statuses": dict(counts),
                           "coverage": counts["decoded"]/len(items) if items else None}
    eq = collections.Counter()
    for a,b,valid in matched_pairs(records,69,70,max_window):
        if not valid:
            eq["unavailable"] += 1
        else:
            eq["same" if a["decoded"]["egt_status"]["low_byte"] == b["decoded"]["egt_status"]["low_byte"] else "different"] += 1
    evidence = collections.Counter()
    prev = None
    for a,b,valid in matched_pairs(records,69,75,max_window):
        if not valid:
            prev = None
            evidence["unavailable"] += 1
            continue
        # The complete acquisition interval was checked above, not just end timestamps.
        row = decode_pair(a["end_ms"]/1000,b["end_ms"]/1000,a["payload"],b["payload"],max_window/1000)
        if prev is not None and min(a["start_ms"], b["start_ms"]) - prev["time_s"]*1000 > max_gap:
            prev = None
        row = annotate(row,prev,max_gap/1000)
        evidence[row["phase_evidence"]] += 1
        prev = row
    return {"groups":summary,"control_low_byte_comparison":dict(eq),"phase_evidence_counts":dict(evidence)}


def reference_value(value, name):
    if value == "":
        return None
    try:
        v = float(value)
    except (ValueError, TypeError) as exc:
        raise ValueError(f"invalid reference {name}") from exc
    if not math.isfinite(v) or abs(v) > 1e9:
        raise ValueError(f"invalid reference {name}")
    if name == "regen_control_active" and v not in (0,1):
        raise ValueError("reference control state must be 0, 1 or blank")
    if name in ("soot_pct","ash_g","distance_km") and v < 0:
        raise ValueError(f"negative reference {name}")
    return v


def compare_reference(records, path, offset, max_age):
    streams = {g:[x for x in records if x["group"]==g] for g in GROUPS}
    ends = {g:[x["end_ms"] for x in rows] for g,rows in streams.items()}
    counters = {name:collections.Counter() for name in SIGNALS}
    errors = {name:[] for name in SIGNALS}
    state = collections.Counter()
    with path.open(newline="",encoding="utf-8-sig") as f:
        reader=csv.DictReader(f)
        columns=reader.fieldnames or []
        if "time_ms" not in columns or not set(columns)&set(SIGNALS) or len(set(columns))!=len(columns):
            raise ValueError("reference requires time_ms and at least one known signal")
        last=-1
        for row in reader:
            if None in row or any(v is None for v in row.values()):
                raise ValueError("malformed reference row")
            t=uint(row["time_ms"])
            if t<=last: raise ValueError("reference timestamps must increase strictly")
            last=t
            aligned=t+offset
            for name,(g,idx) in SIGNALS.items():
                ref=reference_value(row.get(name,""),name)
                if ref is None:continue
                c=counters[name]
                c["reference"]+=1
                j=bisect.bisect_right(ends[g],aligned)-1
                if j<0: c["no_preceding"]+=1;continue
                item=streams[g][j]
                if aligned-item["start_ms"]>max_age:c["stale"]+=1;continue
                if item["status"]!="decoded":c["invalid"]+=1;continue
                if idx is None:
                    candidate=int(bool(item["decoded"]["egt_status"]["thermal_control_bits"]))
                    state[f"ref_{int(ref)}_mask_{candidate}"]+=1
                    errors[name].append(float(candidate)-ref)
                else:
                    cell=item["decoded"]["cells"][idx]
                    if "display_c" in cell:
                        candidate=cell["display_c"]
                    elif cell.get("maximum") is not None and cell.get("minimum") is not None:
                        candidate=(cell["minimum"]+cell["maximum"])/2
                    else:candidate=None
                    if candidate is None:c["unavailable_value"]+=1;continue
                    errors[name].append(candidate-ref)
                c["matched"]+=1
    report={}
    for name,c in counters.items():
        err=errors[name]
        report[name]={"counts":dict(c),"coverage":c["matched"]/c["reference"] if c["reference"] else None,
                      "bias":statistics.fmean(err) if err else None,
                      "mae":statistics.fmean(map(abs,err)) if err else None,
                      "max_abs_error":max(map(abs,err)) if err else None}
    return {"signals":report,"control_mask_reference_counts":dict(state)}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw",type=Path)
    parser.add_argument("metadata",type=Path)
    parser.add_argument("--ecu-identity",required=True,choices=["074906032BA/5176"],
                        help="independently checked ECU identity; not discovered by this tool")
    parser.add_argument("--max-pair-window-ms",type=int,required=True)
    parser.add_argument("--max-gap-ms",type=int,required=True)
    parser.add_argument("--reference",type=Path)
    parser.add_argument("--reference-source")
    parser.add_argument("--reference-offset-ms",type=int)
    parser.add_argument("--max-reference-age-ms",type=int)
    args=parser.parse_args()
    try:
        if args.max_pair_window_ms<=0 or args.max_gap_ms<=0:
            raise ValueError("time limits must be positive")
        if args.reference and (not args.reference_source or not args.reference_source.strip() or
            args.reference_offset_ms is None or not args.max_reference_age_ms or args.max_reference_age_ms<0):
            raise ValueError("reference comparison requires source, clock offset and positive age limit")
        if args.reference and args.reference.resolve() in (args.raw.resolve(),args.metadata.resolve()):
            raise ValueError("reference must be independent of capture files")
        meta_bytes=args.metadata.read_bytes()
        meta=json.loads(meta_bytes.decode("utf-8-sig"))
        if not isinstance(meta,dict):raise ValueError("invalid metadata")
        raw_hash=hashlib.sha256(args.raw.read_bytes()).hexdigest()
        meta_hash=hashlib.sha256(meta_bytes).hexdigest()
        records=list(read_capture(args.raw,meta))
        if raw_hash!=hashlib.sha256(args.raw.read_bytes()).hexdigest() or meta_hash!=hashlib.sha256(args.metadata.read_bytes()).hexdigest():
            raise ValueError("capture changed during review; copy the closed session first")
        report=review(records,args.max_pair_window_ms,args.max_gap_ms)
        report.update(assessment="evidence_review_not_vehicle_certification",vehicle_validated=False,
                      regeneration_active=None,ecu_identity_asserted=args.ecu_identity,
                      configured_groups=sorted(configured_groups(meta)),
                      capture_incomplete=meta.get("custom_capture_incomplete") is True,
                      raw_sha256=raw_hash,metadata_sha256=meta_hash)
        if args.reference:
            reference_hash=hashlib.sha256(args.reference.read_bytes()).hexdigest()
            report["reference"]=compare_reference(records,args.reference,args.reference_offset_ms,args.max_reference_age_ms)
            if reference_hash!=hashlib.sha256(args.reference.read_bytes()).hexdigest():
                raise ValueError("reference changed during review")
            report["reference"].update(source=args.reference_source,offset_ms=args.reference_offset_ms,
                                       max_age_ms=args.max_reference_age_ms,sha256=reference_hash)
        print(json.dumps(report,indent=2,allow_nan=False))
        return 0 if all(report["groups"][str(g)]["decoded"] for g in GROUPS) else 1
    except (OSError,ValueError,TypeError) as exc:
        print(f"capture review error: {exc}",file=sys.stderr)
        return 2

if __name__=="__main__":
    sys.exit(main())

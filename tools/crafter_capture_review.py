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
        if g not in (a, b) and item["status"] not in ("link_changed","filter_reinit"):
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


# The four-group window is deliberately stricter than the older pair
# review. It joins complete, non-overlapping acquisitions without reusing
# a reply, and never borrows a counter or status from a future window.
EPISODE_GROUPS = {69, 70, 73, 75}
COUNTER_FIELDS = ("fuel", "distance", "time")


def episode_windows(records, max_window):
    pending = {}
    for item in records:
        g = item["group"]
        # A transport change is a barrier even on a different group.
        if item["status"] in ("link_changed", "filter_reinit"):
            pending.clear()
            yield None, item["status"]
            continue
        if g not in EPISODE_GROUPS:
            continue
        if item["status"] != "decoded":
            pending.clear()
            yield None, item["status"]
            continue
        if g in pending:
            # Do not silently drop a potentially contradictory observation.
            pending.clear()
            yield None, "repeated_group_before_window"
        pending[g] = item
        start = min(x["start_ms"] for x in pending.values())
        if item["end_ms"] - start > max_window:
            pending.clear()
            yield None, "window_too_wide"
            continue
        if set(pending) != EPISODE_GROUPS:
            continue
        c, check, counters, thermal = (pending[g]["decoded"] for g in (69,70,73,75))
        end = item["end_ms"]
        pending.clear()
        if c["egt_status"]["low_byte"] != check["egt_status"]["low_byte"]:
            yield None, "control_low_byte_mismatch"
            continue
        low = c["egt_status"]["thermal_control_bits"]
        shifted = c["egt_status"]["shifted_thermal_bits"]
        pre, post = (thermal["cells"][j]["display_c"] for j in (1,3))
        soot = thermal["cells"][2]["code"]
        yield dict(start_ms=start,end_ms=end,low=low,shifted=shifted,
                   pre=pre,post=post,soot=soot,
                   reset_requested=check["counter_reset_evidence"]["request_bit"],
                   counter_codes={name:counters["cells"][j]["code"]
                                  for j,name in enumerate(COUNTER_FIELDS)}), None
    if pending:
        yield None, "incomplete_tail_window"


def episode_review(records,max_window,max_gap):
    """Report observed control intervals, not a physical regeneration verdict.

    The reset bit is the statically traced request to reset the accumulator
    and save time/distance baselines. It is not a successful-burn flag.
    Thresholds here (two display codes and at least two request windows)
    are analysis choices, not factory thermal setpoints.
    """
    if not all(math.isfinite(x) and x>0 for x in (max_window,max_gap)):
        raise ValueError("time limits must be finite and positive")
    phases=collections.Counter()
    barriers=collections.Counter()
    reset_counts=collections.Counter()
    episodes=[]
    current=None
    baseline=None
    prev=None

    def close(reason, following=None):
        nonlocal current,baseline
        if current is None:return
        current["end_reason"]=reason
        current["following_window_end_ms"]=following["end_ms"] if following else None
        current["sustained_control"]=current["request_windows"]>=2
        current["heating_and_soot_drop_evidence"]=bool(current["corroborating_windows"])
        current["regeneration_active"]=None
        current["vehicle_validated"]=False
        episodes.append(current)
        current=baseline=None

    def thermal_valid(w):
        return w["pre"] is not None and w["post"] is not None and w["soot"]<255

    for w,reason in episode_windows(records,max_window):
        if reason is not None:
            barriers[reason]+=1
            phases["unavailable"]+=1
            close("continuity_lost")
            prev=None
            continue
        if prev is not None and w["end_ms"]-prev["end_ms"]>max_gap:
            barriers["gap"]+=1
            close("continuity_lost")
            prev=None
        if w["reset_requested"]:
            reset_counts["request_bit_set"]+=1
        # Both endpoints must be bounded. A clipped FF value is not a
        # valid previous high counter from which to infer a reset.
        drops=[]
        if prev is not None:
            for name in COUNTER_FIELDS:
                a,b=prev["counter_codes"][name],w["counter_codes"][name]
                if max(a,b)<255 and a-b>=2:drops.append(name)
        reset_supported=(len(drops)>=2 and
                         (w["reset_requested"] or (prev is not None and prev["reset_requested"])))
        if drops:
            reset_counts["counter_drop_windows"]+=1
            if reset_supported:reset_counts["reset_flag_with_two_counter_drops"]+=1
            elif len(drops)>=2:reset_counts["two_counter_drops_without_nearby_reset_flag"]+=1

        # Do not make a heating/soot trend out of clipped temperature/soot.
        if not thermal_valid(w):
            phases["thermal_or_soot_unavailable"]+=1
            close("continuity_lost")
            prev=None
            continue
        if w["low"] and not w["shifted"]:
            if current is None:
                # A preceding clear sample gives useful pre-request
                # evidence; otherwise the first request is the baseline.
                baseline=prev if prev is not None and not (prev["low"] or prev["shifted"]) else w
                current=dict(first_request_start_ms=w["start_ms"],first_request_end_ms=w["end_ms"],
                             baseline_end_ms=baseline["end_ms"],
                             baseline_control_clear=not (baseline["low"] or baseline["shifted"]),
                             last_request_end_ms=w["end_ms"],request_windows=0,
                             corroborating_windows=0,reset_corroborating_windows=0,
                             cooling_at_clear=False)
            current["request_windows"]+=1
            current["last_request_end_ms"]=w["end_ms"]
            if reset_supported:current["reset_corroborating_windows"]+=1
            # At least two request observations and simultaneous evidence
            # relative to the same baseline, never a one-code fluctuation.
            corroborated=(current["request_windows"]>=2 and
                          min(w[k]-baseline[k] for k in ("pre","post"))>=12 and
                          baseline["soot"]-w["soot"]>=2)
            if corroborated:current["corroborating_windows"]+=1
            phases["heating_and_soot_drop_with_control" if corroborated else "control_requested"]+=1
        elif w["shifted"]:
            phases["mixed_masks" if w["low"] else "shifted_request_only"]+=1
            close("shifted_or_mixed_request",w)
        else:
            if current is not None:
                current["cooling_at_clear"]=bool(prev and
                    max(w[k]-prev[k] for k in ("pre","post"))<=-12)
                if reset_supported:current["reset_corroborating_windows"]+=1
                phases["cooling_after_control_clear" if current["cooling_at_clear"] else "control_cleared"]+=1
                close("control_clear_observed",w)
            else:
                phases["warming_without_control_mask" if prev and
                       min(w[k]-prev[k] for k in ("pre","post"))>=12 else "control_mask_clear"]+=1
        prev=w
    close("capture_ended")
    return {"assessment":"control_and_reset_evidence_not_physical_regeneration",
            "vehicle_validated":False,"regeneration_active":None,
            "phase_counts":dict(phases),"continuity_barriers":dict(barriers),
            "counter_reset_counts":dict(reset_counts),
            "control_episode_candidates":episodes,
            "max_window_ms":max_window,"max_gap_ms":max_gap}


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
    return {"groups":summary,"control_low_byte_comparison":dict(eq),"phase_evidence_counts":dict(evidence),
            "episode_evidence":episode_review(records,max_window,max_gap)}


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

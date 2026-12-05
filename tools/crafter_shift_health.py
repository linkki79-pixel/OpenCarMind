#!/usr/bin/env python3
"""Offline Shiftmatic health evidence from explicitly synchronized reference samples.

No transport, decoder, inferred channel identifiers, vehicle diagnosis, or
factory fault thresholds. Input values and clock alignment are operator assertions.
"""
import argparse
import csv
import hashlib
import json
import math
import sys
from collections import Counter
from pathlib import Path

COLUMNS = ("time_s", "drive_start_s", "drive_end_s", "engine_rpm", "input_rpm",
           "actual_gear", "target_gear", "clutch_state", "shift_state",
           "hyd_start_s", "hyd_end_s", "pump_state", "pressure_bar")
FORWARD = set("123456")


def numeric(value, where, optional=True):
    if optional and value == "":
        return None
    try:
        n = float(value)
    except (ValueError, TypeError) as exc:
        raise ValueError(f"{where}: invalid number") from exc
    if not math.isfinite(n) or n < 0:
        raise ValueError(f"{where}: expected finite nonnegative value")
    return n


def choice(value, options, where):
    if value not in options:
        raise ValueError(f"{where}: invalid state {value!r}")
    return value


def read_samples(path, max_age, max_window):
    """Require one clock and ordered, non-overlapping acquisition windows.

    Blank measurement fields are unknown. Window timestamps are not inferred
    from another source. A stale or over-wide window is an explicit barrier.
    """
    last_row = None
    last_end = {}
    with path.open(newline="", encoding="utf-8-sig") as file:
        reader = csv.DictReader(file)
        if tuple(reader.fieldnames or ()) != COLUMNS:
            raise ValueError("expected exact normalized reference CSV header")
        for line, row in enumerate(reader, 2):
            where = f"{path}:{line}"
            if None in row or any(v is None for v in row.values()):
                raise ValueError(f"{where}: malformed CSV row")
            t = numeric(row["time_s"], where, False)
            if last_row is not None and t <= last_row:
                raise ValueError(f"{where}: row timestamps must strictly increase")
            last_row = t
            out = {"time_s": t}
            for prefix, fields in (
                ("drive", ("engine_rpm", "input_rpm", "actual_gear", "target_gear",
                           "clutch_state", "shift_state")),
                ("hyd", ("pump_state", "pressure_bar")),
            ):
                a = numeric(row[prefix+"_start_s"], where)
                b = numeric(row[prefix+"_end_s"], where)
                if a is None or b is None:
                    if a is not None or b is not None or any(row[k] not in ("", "unknown") for k in fields):
                        raise ValueError(f"{where}: measurements require both acquisition timestamps")
                    status = "missing_window"
                else:
                    if not a <= b <= t:
                        raise ValueError(f"{where}: invalid or future acquisition")
                    if prefix in last_end and (a < last_end[prefix] or b <= last_end[prefix]):
                        raise ValueError(f"{where}: repeated/reversed/overlapping acquisition")
                    last_end[prefix] = b
                    status = ("wide_window" if b-a > max_window else
                              "stale_window" if t-a > max_age else "fresh")
                out[prefix+"_end_s"] = b
                out[prefix+"_status"] = status
            for key in ("engine_rpm", "input_rpm", "pressure_bar"):
                out[key] = numeric(row[key], where)
            for key in ("actual_gear", "target_gear"):
                out[key] = choice(row[key], FORWARD | {"N", "R", "", "unknown"}, where)
            out["clutch_state"] = choice(row["clutch_state"],
                                          {"closed","open","slipping","","unknown"}, where)
            out["shift_state"] = choice(row["shift_state"], {"steady","shifting","","unknown"}, where)
            out["pump_state"] = choice(row["pump_state"], {"on","off","","unknown"}, where)
            yield out


def continuous(a, b, max_gap):
    return a is not None and 0 < b-a <= max_gap


def slip_evidence(rows, max_gap, min_rpm, settle_s, threshold, min_episode):
    counts = Counter()
    episodes = []
    active = None
    previous = None
    stable_since = None
    covered = excess = weighted_abs = 0.0
    peak = None
    usable_times = []
    interval_count = 0

    def close(reason):
        nonlocal active
        if active is not None:
            active["observed_span_s"] = active["last_s"]-active["first_s"]
            active["meets_minimum_observed_span"] = active["observed_span_s"] >= min_episode
            active["end_reason"] = reason
            episodes.append(active)
            active = None

    for r in rows:
        t = r["drive_end_s"]
        if t is not None:
            usable_times.append(t)
        reason = None
        if r["drive_status"] != "fresh":
            reason = r["drive_status"]
        elif r["engine_rpm"] is None or r["input_rpm"] is None:
            reason = "missing_rpm"
        elif r["engine_rpm"] < min_rpm:
            reason = "low_engine_speed"
        elif r["actual_gear"] not in FORWARD or r["actual_gear"] != r["target_gear"]:
            reason = "not_same_forward_gear"
        elif r["clutch_state"] != "closed":
            reason = "clutch_not_confirmed_closed"
        elif r["shift_state"] != "steady":
            reason = "shift_not_confirmed_steady"
        if reason:
            counts[reason] += 1
            close(reason)
            previous = stable_since = None
            continue
        gear = r["actual_gear"]
        delta = r["engine_rpm"]-r["input_rpm"]
        same = (previous is not None and gear == previous["gear"]
                and continuous(previous["time_s"],t,max_gap))
        if not same:
            if previous is not None:
                close("gear_change_or_gap")
                counts["gear_change_or_gap"] += 1
            stable_since = t
        settled = t-stable_since >= settle_s
        if not settled:
            counts["settling"] += 1
        else:
            counts["settled_samples"] += 1
            peak = abs(delta) if peak is None else max(peak, abs(delta))
        above = settled and abs(delta) >= threshold
        if same and previous["settled"] and settled:
            dt = t-previous["time_s"]
            covered += dt
            interval_count += 1
            weighted_abs += (abs(delta)+abs(previous["delta"]))*dt/2
            # Same-sign above-threshold endpoints only; a sign change is
            # not evidence that the threshold stayed exceeded in between.
            if above and previous["above"] and (delta > 0) == (previous["delta"] > 0):
                excess += dt
        if not above:
            close("below_threshold_or_unsettled")
        else:
            if active is not None and (delta > 0) != (active["signed_first_rpm"] > 0):
                close("sign_change")
            if active is None:
                active = {"gear": gear, "first_s": t, "last_s": t,
                          "signed_first_rpm": delta, "samples": 0,
                          "max_abs_delta_rpm": abs(delta)}
            active["last_s"] = t
            active["samples"] += 1
            active["max_abs_delta_rpm"] = max(active["max_abs_delta_rpm"],abs(delta))
        previous = {"time_s":t, "gear":gear, "delta":delta, "settled":settled, "above":above}
    close("capture_ended")
    span = usable_times[-1]-usable_times[0] if len(usable_times)>1 else 0
    return {"assessment":"speed_difference_evidence_not_clutch_fault",
            "counts":dict(counts), "acquisition_span_s":span,
            "covered_steady_s":covered, "covered_intervals":interval_count,
            "covered_fraction":covered/span if span else None,
            "above_threshold_observed_s":excess if interval_count else None,
            "above_threshold_fraction_of_covered":excess/covered if covered else None,
            "endpoint_weighted_abs_delta_rpm":weighted_abs/covered if covered else None,
            "peak_abs_delta_rpm":peak, "episodes":episodes,
            "qualifying_episodes":sum(e["meets_minimum_observed_span"] for e in episodes),
            "physical_clutch_fault":None}


def hydraulic_evidence(rows, max_gap):
    counts = Counter()
    runs = []
    prev = None
    run = None
    spans = {"on":0.0,"off":0.0}
    pressure_spans = {"on":0.0,"off":0.0}
    pressure_change = {"on":0.0,"off":0.0}
    times = []
    pressure_values = []

    def close(reason):
        nonlocal run
        if run is not None:
            run["observed_span_s"] = run["last_s"]-run["first_s"]
            run["end_reason"] = reason
            runs.append(run)
            run = None

    for r in rows:
        t = r["hyd_end_s"]
        if t is not None:
            times.append(t)
        reason = (r["hyd_status"] if r["hyd_status"] != "fresh" else
                  "unknown_pump_state" if r["pump_state"] not in spans else None)
        if r["hyd_status"] == "fresh" and r["pressure_bar"] is not None:
            pressure_values.append(r["pressure_bar"])
        if reason:
            counts[reason] += 1
            close(reason)
            prev = None
            continue
        state = r["pump_state"]
        pressure = r["pressure_bar"]
        counts[state+"_samples"] += 1
        if pressure is None:
            counts["missing_pressure"] += 1
        connected = prev is not None and continuous(prev[0],t,max_gap)
        if prev is not None and not connected:
            close("gap")
            counts["gap"] += 1
        if connected and prev[1] != state:
            counts[prev[1]+"_to_"+state] += 1
            close("state_changed")
        if run is None:
            run = {"pump_state":state,"first_s":t,"last_s":t,"samples":0,
                   "pressure_covered_s":0.0,"signed_pressure_change_bar":None}
        run["last_s"] = t
        run["samples"] += 1
        if connected and prev[1] == state:
            dt = t-prev[0]
            spans[state] += dt
            if prev[2] is not None and pressure is not None:
                dp = pressure-prev[2]
                pressure_spans[state] += dt
                pressure_change[state] += dp
                run["pressure_covered_s"] += dt
                run["signed_pressure_change_bar"] = (run["signed_pressure_change_bar"] or 0.0)+dp
        prev = (t,state,pressure)
    close("capture_ended")
    span = times[-1]-times[0] if len(times)>1 else 0
    covered = sum(spans.values())
    for r in runs:
        r["endpoint_pressure_rate_bar_s"] = (
            r["signed_pressure_change_bar"]/r["pressure_covered_s"]
            if r["pressure_covered_s"] else None)
    return {"assessment":"pump_and_pressure_observations_not_hydraulic_fault",
            "counts":dict(counts),"acquisition_span_s":span,
            "covered_same_state_s":covered,
            "covered_fraction":covered/span if span else None,
            "observed_on_s":spans["on"] if covered else None,
            "observed_off_s":spans["off"] if covered else None,
            "on_fraction_of_covered":spans["on"]/covered if covered else None,
            "observed_off_to_on":counts["off_to_on"],
            "observed_on_to_off":counts["on_to_off"],
            "pressure_samples":len(pressure_values),
            "minimum_pressure_bar":min(pressure_values,default=None),
            "maximum_pressure_bar":max(pressure_values,default=None),
            "pressure_covered_s":pressure_spans,
            "endpoint_pressure_rate_bar_s":{state:(pressure_change[state]/pressure_spans[state]
                if pressure_spans[state] else None) for state in spans},
            "runs":runs,"physical_hydraulic_fault":None}


def analyze(path, *, source, common_clock, max_age, max_window, max_gap,
            min_rpm, settle_s, threshold, min_episode):
    if not common_clock or source not in ("synthetic","operator_verified_reference"):
        raise ValueError("explicit common-clock and source assertion required")
    limits = (max_age,max_window,max_gap,min_rpm,settle_s,threshold,min_episode)
    if not all(math.isfinite(x) and x > 0 for x in limits) or max_window > max_age:
        raise ValueError("positive finite research settings required; max-window <= max-age")
    before = hashlib.sha256(path.read_bytes()).hexdigest()
    rows = list(read_samples(path,max_age,max_window))
    if before != hashlib.sha256(path.read_bytes()).hexdigest():
        raise ValueError("reference changed during review")
    return {"assessment":"offline_reference_evidence_only","vehicle_validated":False,
            "source_asserted":source,"common_clock_asserted":True,
            "csv_sha256":before,"rows":len(rows),
            "row_span_s":rows[-1]["time_s"]-rows[0]["time_s"] if len(rows)>1 else 0,
            "settings":{"max_age_s":max_age,"max_window_s":max_window,"max_gap_s":max_gap,
                        "min_engine_rpm":min_rpm,"settle_s":settle_s,
                        "delta_threshold_rpm":threshold,"minimum_episode_span_s":min_episode},
            "clutch":slip_evidence(rows,max_gap,min_rpm,settle_s,threshold,min_episode),
            "hydraulic":hydraulic_evidence(rows,max_gap)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference",type=Path)
    parser.add_argument("--source",choices=("synthetic","operator_verified_reference"),required=True)
    parser.add_argument("--confirm-common-clock",action="store_true",required=True)
    for name in ("max-age","max-window","max-gap","min-rpm","settle-s","threshold","min-episode"):
        parser.add_argument("--"+name,type=float,required=True)
    args = parser.parse_args()
    try:
        result=analyze(args.reference,source=args.source,common_clock=args.confirm_common_clock,
                       max_age=args.max_age,max_window=args.max_window,max_gap=args.max_gap,
                       min_rpm=args.min_rpm,settle_s=args.settle_s,threshold=args.threshold,
                       min_episode=args.min_episode)
        print(json.dumps(result,indent=2,allow_nan=False))
        return 0
    except (OSError,ValueError,TypeError) as exc:
        print(f"shift health review rejected: {exc}",file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

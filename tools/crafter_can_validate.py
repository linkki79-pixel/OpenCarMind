#!/usr/bin/env python3
"""Compare offline Crafter CAN candidates against independent, timestamped reference data."""
import argparse
import bisect
import csv
import json
import math
import statistics
import sys
from pathlib import Path


def number(value, where, optional=False):
    if optional and (value is None or value.strip() == ""):
        return None
    try:
        n = float(value)
    except (ValueError, TypeError) as exc:
        raise ValueError(f"{where}: expected a number") from exc
    if not math.isfinite(n) or n < 0:
        raise ValueError(f"{where}: expected a finite nonnegative number")
    return n


def read_rows(path, columns, strict_time=False):
    with open(path, newline="", encoding="utf-8-sig") as file:
        reader = csv.DictReader(file)
        if (not reader.fieldnames or len(set(reader.fieldnames)) != len(reader.fieldnames)
                or not set(columns) <= set(reader.fieldnames)):
            raise ValueError(f"{path}: required columns: {', '.join(columns)}")
        last = None
        for line, row in enumerate(reader, 2):
            where = f"{path}:{line}"
            if None in row or any(row[c] is None for c in columns):
                raise ValueError(f"{where}: malformed CSV row")
            t = number(row["time_s"], where)
            if last is not None and (t < last or (strict_time and t == last)):
                raise ValueError(f"{where}: timestamps must be ordered")
            last = t
            yield t, row, where


def read_replay(path):
    signals = {"rpm": [], "fuel_lph": []}
    cols = ("time_s", "can_id", "rpm", "fuel_lph_candidate", "status_matches_ba_layout")
    for t, row, where in read_rows(path, cols):
        if row["can_id"] == "308":
            value = number(row["rpm"], where, optional=True)
            if value is not None and value > 12000:
                raise ValueError(f"{where}: RPM outside decoder range")
            signals["rpm"].append((t, value))
        elif row["can_id"] == "608":
            value = number(row["fuel_lph_candidate"], where, optional=True)
            if row["status_matches_ba_layout"] not in ("0", "1"):
                raise ValueError(f"{where}: missing or invalid BA layout status")
            if value is not None and value > 204.91:
                raise ValueError(f"{where}: fuel candidate outside encoder range")
            # An invalid current frame is a barrier: never carry an earlier reading past it.
            signals["fuel_lph"].append((t, value if row["status_matches_ba_layout"] == "1" else None))
    return signals


def read_reference(path):
    return [(t, {k: number(row[k], where, optional=True) for k in ("rpm", "fuel_lph")})
            for t, row, where in read_rows(path, ("time_s", "rpm", "fuel_lph"), strict_time=True)]


def preceding(samples, timestamps, t, max_age):
    i = bisect.bisect_right(timestamps, t) - 1
    if i < 0:
        return None, None, "no_preceding_frame"
    sample_t, value = samples[i]
    age = t - sample_t
    if age > max_age:
        return None, age, "stale"
    if value is None:
        return None, age, "invalid_frame"
    return value, age, "matched"


def continuous_fuel_l(samples, timestamps, start, end, max_age, clock_scale):
    """Integrate a causal zero-order hold only over a fully covered CAN interval."""
    i = bisect.bisect_right(timestamps, start) - 1
    if i < 0:
        return None
    t = start
    litres = 0.0
    while t < end:
        sample_t, value = samples[i]
        boundary = min(end, samples[i + 1][0] if i + 1 < len(samples) else end)
        if value is None or boundary - sample_t > max_age:
            return None
        litres += value * (boundary - t) / (3600 * clock_scale)
        t = boundary
        if t < end:
            i += 1
    return litres


def metrics(rows, name, samples, timestamps, max_age, max_gap, clock_scale):
    valid = [r for r in rows if r[f"{name}_reference"] is not None]
    pairs = [r for r in valid if r[f"{name}_status"] == "matched"]
    intervals = [b - a for a, b in zip(timestamps, timestamps[1:])]
    usable = sum(value is not None for _, value in samples)
    result = {
        "capture_frames": len(samples),
        "usable_frames": usable,
        "usable_frame_fraction": usable / len(samples) if samples else None,
        "median_frame_interval_s": statistics.median(intervals) if intervals else None,
        "max_frame_interval_s": max(intervals) if intervals else None,
        "reference_samples": len(valid),
        "matched_samples": len(pairs),
        "coverage": len(pairs) / len(valid) if valid else None,
        "unmatched": {reason: sum(r[f"{name}_status"] == reason for r in valid)
                      for reason in ("no_preceding_frame", "stale", "invalid_frame")},
    }
    if not pairs:
        return result
    ref = [r[f"{name}_reference"] for r in pairs]
    can = [r[f"{name}_can"] for r in pairs]
    err = [c - v for c, v in zip(can, ref)]
    ages = [r[f"{name}_age_s"] for r in pairs]
    result.update({
        "reference_min": min(ref), "reference_max": max(ref),
        "bias": statistics.fmean(err), "mae": statistics.fmean(map(abs, err)),
        "rmse": math.sqrt(statistics.fmean(e * e for e in err)),
        "max_abs_error": max(map(abs, err)), "median_age_s": statistics.median(ages),
        "max_age_s": max(ages),
        # Diagnostic only, not a calibration applied to the data.
        "candidate_per_reference_scale": (
            math.fsum(c * v for c, v in zip(can, ref)) / math.fsum(v * v for v in ref)
            if len(set(ref)) >= 2 and math.fsum(v * v for v in ref) > 0 else None),
    })
    if name == "fuel_lph":
        covered_s = ref_l = can_l = eligible_s = 0.0
        # Never integrate over a missing reference row, invalid CAN frame or CAN timeout.
        for a, b in zip(rows, rows[1:]):
            dt = b["reference_time_s"] - a["reference_time_s"]
            if not (0 < dt <= max_gap and a["fuel_lph_reference"] is not None and b["fuel_lph_reference"] is not None):
                continue
            eligible_s += dt
            if a["fuel_lph_status"] != "matched" or b["fuel_lph_status"] != "matched":
                continue
            volume = continuous_fuel_l(samples, timestamps, a["can_time_s"], b["can_time_s"], max_age, clock_scale)
            if volume is None:
                continue
            covered_s += dt
            ref_l += (a["fuel_lph_reference"] + b["fuel_lph_reference"]) * dt / 7200
            can_l += volume
        result.update({"eligible_reference_interval_s": eligible_s, "matched_interval_s": covered_s,
                       "matched_interval_fraction": covered_s / eligible_s if eligible_s else None,
                       "reference_l_matched_intervals": ref_l,
                       "candidate_l_matched_intervals": can_l,
                       "relative_volume_error": (can_l / ref_l - 1) if ref_l > 0 else None})
    return result


def compare(signals, reference, offset_s, max_age, max_gap, clock_scale=1.0):
    if not math.isfinite(offset_s) or not math.isfinite(clock_scale) or clock_scale <= 0:
        raise ValueError("invalid clock alignment")
    if not all(math.isfinite(x) and x > 0 for x in (max_age, max_gap)):
        raise ValueError("age and gap limits must be finite and positive")
    timestamps = {name: [t for t, _ in samples] for name, samples in signals.items()}
    origin = reference[0][0] if reference else 0
    rows = []
    for t, ref in reference:
        aligned = origin + offset_s + (t - origin) * clock_scale
        if not math.isfinite(aligned):
            raise ValueError("aligned timestamp is not finite")
        row = {"reference_time_s": t, "can_time_s": aligned}
        for name, samples in signals.items():
            value, age, status = preceding(samples, timestamps[name], aligned, max_age)
            row.update({f"{name}_reference": ref[name], f"{name}_can": value,
                        f"{name}_age_s": age, f"{name}_status": status if ref[name] is not None else "no_reference"})
        rows.append(row)
    summary = {"assessment": "comparison_only_not_vehicle_certification",
               "clock_offset_s": offset_s, "clock_scale": clock_scale,
               "max_age_s": max_age, "max_reference_gap_s": max_gap,
               "signals": {name: metrics(rows, name, samples, timestamps[name], max_age, max_gap, clock_scale)
                           for name, samples in signals.items()}}
    return summary, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("replay", type=Path, help="CSV produced by crafter_can_replay")
    parser.add_argument("reference", type=Path, help="Independent CSV: time_s,rpm,fuel_lph")
    parser.add_argument("--reference-source", required=True, help="Name the independent reference measurement")
    parser.add_argument("--offset-s", required=True, type=float, help="Reference time plus offset equals CAN time")
    parser.add_argument("--clock-scale", default=1.0, type=float, help="Reference clock scale relative to CAN, about 1")
    parser.add_argument("--max-age-s", required=True, type=float, help="Maximum age of preceding CAN frame")
    parser.add_argument("--max-gap-s", required=True, type=float, help="Maximum gap for matched interval fuel integration")
    parser.add_argument("--pairs", type=Path, help="Optional aligned comparison CSV")
    args = parser.parse_args()
    try:
        if not args.reference_source.strip():
            raise ValueError("reference source cannot be empty")
        if args.replay.resolve() == args.reference.resolve():
            raise ValueError("replay and independent reference must be distinct files")
        if args.pairs and args.pairs.resolve() in (args.replay.resolve(), args.reference.resolve()):
            raise ValueError("pairs output must not overwrite an input")
        summary, rows = compare(read_replay(args.replay), read_reference(args.reference),
                                args.offset_s, args.max_age_s, args.max_gap_s, args.clock_scale)
        summary["reference_source"] = args.reference_source
        if args.pairs:
            fields = ["reference_time_s", "can_time_s"]
            for name in ("rpm", "fuel_lph"):
                fields.extend(f"{name}_{suffix}" for suffix in ("reference", "can", "age_s", "status"))
            with args.pairs.open("w", newline="", encoding="utf-8") as file:
                writer = csv.DictWriter(file, fieldnames=fields)
                writer.writeheader()
                writer.writerows(rows)
        print(json.dumps(summary, indent=2, allow_nan=False))
        return 0 if all(s["matched_samples"] > 0 for s in summary["signals"].values()) else 1
    except (OSError, ValueError, OverflowError) as exc:
        print(f"comparison error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

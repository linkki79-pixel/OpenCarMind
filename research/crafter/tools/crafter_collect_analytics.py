#!/usr/bin/env python3
"""Read-only BA/5176 fuel and DPF analytics for accepted OCG2 batches.

All engineering values are static-derived candidates, not independently
calibrated measurements. No vehicle I/O, no learner/control side effects.
Reuse the previously audited decoder and DPF episode/fuel research.
"""
import argparse
from contextlib import closing
import hashlib
import json
import math
import re
import sqlite3
from pathlib import Path

from crafter_collect_store import APPLICATION_ID, SCHEMA_VERSION, GROUP_IDS, PROFILE, parse_record
from crafter_dpf_group import decode_response, group_request
from crafter_capture_review import episode_review
from crafter_dpf_intervals import observation_runs
from crafter_regen_fuel import analyze as regen_fuel_analysis

# Same maximum integration gap and distance/volume minimums as econ.c.
# Unlike its point estimate, preserve the wire-code quantization interval.
MAX_GAP_MS = 10000
MIN_TRIP_KM = 0.5
MIN_TRIP_L = 0.02
MIN_INSTANT_KPH = 5.0


def decode_payloads(payloads):
    if set(payloads) != set(GROUP_IDS):
        raise ValueError("all 13 fixed groups required")
    return {
        g: decode_response(group_request(g), bytes((0x61, g)) + payloads[g])
        for g in GROUP_IDS
    }


def interval(cell):
    lo, hi = cell.get("minimum"), cell.get("maximum")
    if cell.get("upper_clipped") or lo is None or hi is None:
        return None
    if not all(math.isfinite(x) for x in (lo, hi)) or lo > hi:
        return None
    # Unsigned code zero is a bounded interval, NOT an exact zero.
    return [lo, hi]


def fuel_rate(decoded):
    c = decoded[15]["cells"][2]
    v = interval(c)
    if v is None or v[0] < 0:
        return None
    return v


def midpoint(value):
    return sum(value) / 2 if value is not None else None


def dpf_snapshot(decoded):
    g67, g68, g69, g70, g73, g75 = (decoded[g] for g in (67, 68, 69, 70, 73, 75))
    control = g69["egt_status"]
    low_agrees = control["low_byte"] == g70["egt_status"]["low_byte"]
    soot = [g68["cells"][0], g73["cells"][3], g75["cells"][2]]
    # These are sequential, not simultaneous samples. Never silently choose
    # an older duplicate if the latest values disagree.
    soot_codes = [c["code"] for c in soot]
    soot_range = interval(soot[0]) if len(set(soot_codes)) == 1 else None
    if not low_agrees:
        evidence = "control_byte_disagreement"
    elif control["thermal_control_bits"] or control["shifted_thermal_bits"]:
        evidence = "control_bits_observed"
    elif int(control["word_hex"], 16):
        evidence = "other_status_bits_observed"
    else:
        evidence = "zero_status_word"
    return {
        "soot_pct_candidate": soot_range,
        "soot_codes_by_group": dict(zip(("68", "73", "75"), soot_codes)),
        "ash_g_candidate": interval(g68["cells"][1]),
        "differential_pressure_hpa_candidate": interval(g67["cells"][2]),
        "pressure_offset_hpa_candidate": interval(g67["cells"][3]),
        "pre_turbo_c_candidate": g75["cells"][0]["display_c"],
        "pre_dpf_c_candidate": g75["cells"][1]["display_c"],
        "post_dpf_c_candidate": g75["cells"][3]["display_c"],
        "ecu_distance_baseline_km_candidate": interval(g73["cells"][1]),
        "ecu_time_baseline_s_candidate": interval(g73["cells"][2]),
        "ecu_fuel_accumulator_l_candidate": interval(g73["cells"][0]),
        "egt_status_word": control["word_hex"],
        "control_low_byte_agrees": low_agrees,
        "control_evidence": evidence,
        "counter_reset_request": g70["counter_reset_evidence"]["request_bit"],
        "regeneration_active": None,
        "dpf_health": None,
        "next_regeneration_km": None,
        "prediction_status": "insufficient_independently_verified_event_history",
    }


def engine_feature_snapshot(decoded, accepted_ms=None):
    """Keep distinct sequential observations, not a joined AI input row.

    The new fields are static-derived candidates. OCG2 times are host
    acceptance clocks; historical one-shot archive times stay unknown.
    No manufacturer value is substituted for Mode01 calculated load,
    throttle position or an independent safety/stationarity signal.
    """
    sources = {
        "rpm": (15, 1),
        "coolant": (1, 4),
        "coolant_repeat": (67, 8),
        "air_mass": (1, 5),
        "pedal": (1, 8),
        "speed": (67, 7),
    }
    optional = {"air_mass_requested": (3, 2), "egr_control": (3, 4),
                "fuel_temperature": (7, 1), "oil_temperature": (7, 2),
                "intake_air_temperature": (7, 3), "speed_alternate": (27, 3),
                "throttle_control": (41, 1), "throttle_control_repeat": (46, 1)}
    sources.update({k:v for k,v in optional.items() if v[0] in decoded})
    observations = {}
    for key, (group, slot) in sources.items():
        cell = decoded[group]["cells"][slot-1]
        observations[key] = {"group": group, "cell": slot, "signal": cell.get("name"),
                             "unit": cell.get("unit"), "raw_hex": cell["raw_hex"],
                             "interval": interval(cell),
                             "accepted_ms": None if accepted_ms is None else accepted_ms[group]}
    mass = interval(decoded[1]["cells"][4])
    rpm = interval(decoded[1]["cells"][0])
    # Four-stroke five-cylinder R5: intake strokes/s = rpm*5/120.
    # Same response only; no mixing with the RPM in group 15.
    air = None if mass is None or rpm is None else [mass[i]*rpm[i]*5/120000 for i in (0,1)]
    return {"observations": observations, "derived_airflow_gps_candidate": air,
            "derived_airflow_group": 1,
            "derived_airflow_accepted_ms": None if accepted_ms is None else accepted_ms[1],
            "calculated_engine_load_pct": None,
            "rev_training_ready": False,
            "independent_stationarity_established": False,
            "physical_units_validated": False}


def snapshot(decoded, accepted_ms=None):
    v = fuel_rate(decoded)
    return {
        "fuel_source": "group_15_ecu_calculated_rate_candidate",
        "fuel_lph_candidate": v,
        "fuel_lph_midpoint_candidate": midpoint(v),
        "rpm_candidate": interval(decoded[15]["cells"][0]),
        "rail_target_bar_candidate": interval(decoded[22]["cells"][1]),
        "rail_peak_bar_candidate": interval(decoded[22]["cells"][2]),
        "physical_units_validated": False,
        "production_profile": False,
        "engine_features": engine_feature_snapshot(decoded, accepted_ms),
        "dpf": dpf_snapshot(decoded),
    }


def speed_at(stamp, speed_by_ms):
    if speed_by_ms is None:
        return None
    value = speed_by_ms.get(stamp)
    # Caller-provided independently synchronized speed is optional.
    # An absent exact match is unknown; never carry forward a prior speed.
    if value is None:
        return None
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) or not 0 <= value <= 255:
        raise ValueError("invalid synchronized speed")
    return float(value)


def integrate_fuel(samples, speed_by_ms=None, stationary_intervals=frozenset()):
    """Integrate adjacent (accepted_ms, decoded group15) pairs within ONE batch.

    Optional speed keys must be exact same-clock/same-epoch matched acceptance
    timestamps, independently verified by the caller. stationary_intervals
    explicitly lists independently verified full stationary time spans; two
    zero-speed endpoints alone are not proof of continuous stationarity.
    OCG2 currently supplies neither, so the journal CLI never invents them.
    Quantization ranges use linear interpolation, not physical error bounds.
    No extrapolation across batch/epoch or >10s gaps.
    """
    previous = None
    first = last = None
    litres = [0.0, 0.0]
    paired_l = [0.0, 0.0]
    idle_l = [0.0, 0.0]
    km = 0.0
    intervals = excluded = covered_ms = paired_ms = idle_ms = 0
    latest_rate = latest_instant = None
    for stamp, decoded in samples:
        if type(stamp) is not int or stamp < 0 or (last is not None and stamp <= last):
            raise ValueError("fuel timestamps must strictly increase")
        if first is None:
            first = stamp
        last = stamp
        rate = fuel_rate({15: decoded})
        rpm = interval(decoded["cells"][0])
        speed = speed_at(stamp, speed_by_ms)
        latest_rate = rate
        latest_instant = [100 * x / speed for x in rate] if rate is not None and speed is not None and speed >= MIN_INSTANT_KPH else None
        if previous is not None:
            t, old_rate, old_speed, old_rpm = previous
            dt = stamp - t
            if dt > MAX_GAP_MS or rate is None or old_rate is None:
                excluded += 1
            else:
                amounts = [(a + b) * dt / 7200000 for a, b in zip(old_rate, rate)]
                for i, amount in enumerate(amounts):
                    litres[i] += amount
                intervals += 1
                covered_ms += dt
                if speed is not None and old_speed is not None:
                    km += (speed + old_speed) * dt / 7200000
                    paired_ms += dt
                    for i, amount in enumerate(amounts):
                        paired_l[i] += amount
                    if ((t, stamp) in stationary_intervals and old_speed == speed == 0
                            and rpm is not None and old_rpm is not None and rpm[0] >= 500 and old_rpm[0] >= 500):
                        idle_ms += dt
                        for i, amount in enumerate(amounts):
                            idle_l[i] += amount
        # Invalid samples break continuity and never become a valid predecessor.
        previous = stamp, rate, speed, rpm
    span = last - first if first is not None else 0
    return {
        "fuel_lph_candidate": latest_rate,
        "instant_l_per_100km_candidate": latest_instant,
        "observed_fuel_l_candidate": litres if covered_ms else None,
        "observed_fuel_midpoint_l_candidate": midpoint(litres) if covered_ms else None,
        "covered_ms": covered_ms,
        "observed_span_ms": span,
        "covered_fraction": covered_ms / span if span else None,
        "integrated_intervals": intervals,
        "excluded_intervals": excluded,
        "paired_distance_km_candidate": km if paired_ms else None,
        "paired_fuel_l_candidate": paired_l if paired_ms else None,
        "paired_ms": paired_ms,
        "average_l_per_100km_candidate": [100*x/km for x in paired_l]
            if paired_ms and km >= MIN_TRIP_KM and paired_l[0] >= MIN_TRIP_L else None,
        "idle_fuel_l_candidate": idle_l if idle_ms else None,
        "independently_stationary_ms": idle_ms,
        "method": "linear_interpolation_between_accepted_samples_quantization_only",
        "physical_units_validated": False,
    }


def analyze_record(record):
    r = parse_record(record)
    series = []
    timeline_records = []
    latest = None
    # Do not stitch different durable batches together: reinitialization
    # and lost measurements are not a continuously observed drive.
    for number, start, end, samples in r["rounds"]:
        payloads = {g: payload for g, _, payload in samples}
        decoded = decode_payloads(payloads)
        latest = snapshot(decoded, {g: stamp for g, stamp, _ in samples})
        soot_agrees = len(set(latest["dpf"]["soot_codes_by_group"].values())) == 1
        for group, stamp, payload in samples:
            if group == 15:
                series.append((stamp, decoded[group]))
            # OCG2 contains host acceptance times, not exact acquisition
            # starts. Represent point observations, not guessed intervals.
            timeline_records.append({
                "group": group, "start_ms": stamp, "end_ms": stamp,
                # A disagreement among sequential soot observations is
                # an ambiguity barrier, not a sensor diagnosis or a reset.
                "status": "soot_observation_disagreement" if group == 75 and not soot_agrees else "decoded",
                "decoded": decoded[group],
                "payload": (bytes((0x61, group)) + payload).hex(),
            })
    episode = episode_review(timeline_records, MAX_GAP_MS, MAX_GAP_MS, include_timeline=True)
    windows = episode["timeline"]
    runs, _ = observation_runs(windows, MAX_GAP_MS)
    # Existing chronological reference fit; no online learning or state
    # carryover. In current stationary batches this is normally insufficient.
    residual = regen_fuel_analysis(timeline_records, windows, MAX_GAP_MS, MAX_GAP_MS)
    return {
        "profile": PROFILE,
        "source": "accepted_OCG2_history",
        "simulated": r["simulated"], "run_id": r["run_id"],
        "batch": r["batch"], "epoch": r["epoch"], "record_sha256": r["sha256"],
        "round_count": len(r["rounds"]), "live_freshness_claimed": False,
        "physical_units_validated": False, "latest_snapshot": latest,
        "fuel": integrate_fuel(series),
        "dpf_episode_evidence": episode,
        "dpf_observation_runs": runs,
        "dpf_fuel_comparison": residual,
        "stationary_only_profile": True,
        "regeneration_prediction": None,
    }


def read_journal(path):
    """Use a read-only transaction; verify original record and redundant rows."""
    path = Path(path).resolve(strict=True)
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        db.execute("PRAGMA query_only=ON")
        if db.execute("PRAGMA application_id").fetchone()[0] != APPLICATION_ID or db.execute("PRAGMA user_version").fetchone()[0] != SCHEMA_VERSION:
            raise ValueError("not a supported OCG2 journal")
        db.execute("BEGIN")
        if db.execute("PRAGMA foreign_key_check").fetchone() is not None:
            raise ValueError("orphaned journal rows")
        last = {}
        for run, batch, epoch, sim, profile, completed, sha, raw, count in db.execute(
            "SELECT run_id,batch,epoch,simulated,profile,completed_ms,sha256,record,round_count FROM batches ORDER BY run_id,batch"
        ):
            r = parse_record(raw)
            if (run, batch, epoch, sim, profile, completed, sha, count) != (
                r["run_id"], r["batch"], r["epoch"], int(r["simulated"]), PROFILE,
                r["completed_ms"], r["sha256"], len(r["rounds"])
            ):
                raise ValueError("journal metadata/record mismatch")
            prior = last.get(run)
            if prior is None:
                if batch != 1:
                    raise ValueError("missing first batch")
            elif batch != prior[0]+1 or epoch < prior[1] or sim != prior[2] or r["rounds"][0][1] < prior[3]:
                raise ValueError("journal continuity mismatch")
            last[run] = batch, epoch, sim, completed
            expected_rounds = [(n, start, end) for n, start, end, _ in r["rounds"]]
            expected_samples = sorted((n, g, t, p) for n, _, _, samples in r["rounds"] for g, t, p in samples)
            if db.execute("SELECT round,started_ms,finished_ms FROM rounds WHERE run_id=? AND batch=? ORDER BY round", (run,batch)).fetchall() != expected_rounds:
                raise ValueError("journal round mismatch")
            if db.execute("SELECT round,group_id,accepted_ms,raw FROM samples WHERE run_id=? AND batch=? ORDER BY round,group_id", (run,batch)).fetchall() != expected_samples:
                raise ValueError("journal sample mismatch")
            yield analyze_record(raw)


def review_archive(archive, log):
    """Verify a V13/V14 accepted one-shot archive against its original log.

    One-shot archive has no group acceptance timestamps. No invented timing,
    trip distance, total fuel, or regeneration episode is reconstructed.
    """
    data = Path(archive).read_bytes()
    j = json.loads(data)
    original = Path(log).read_bytes()
    sha = hashlib.sha256(original).hexdigest()
    if (j.get("ecu") != PROFILE or j.get("mode") not in ("all_off", "all_idle")
            or j.get("source") != "actual adapter response; physical units not calibrated"
            or j.get("log_sha256") != sha or j.get("physical_units_validated") is not False
            or j.get("production_profile") is not False):
        raise ValueError("archive identity, provenance or hash mismatch")
    text = original.decode("utf-8", "strict")
    follow = [dict(re.findall(r"(\w+)=([^\s]+)", line)) for line in text.splitlines()
              if line.startswith("OCM_FOLLOW_END ")]
    if len(follow) != 1 or any(follow[0].get(k) != v for k,v in {
        "mode": j["mode"], "status": "0", "groups_ok": "13", "failed_group": "0",
        "identity_ok": "1", "channel_closed": "1", "restored": "1", "fenced": "0",
    }.items()):
        raise ValueError("archive lacks accepted close and restore")
    statuses = [line for line in text.splitlines() if line.startswith("OCM_STATUS ")]
    raw_states = [line for line in text.splitlines() if line.startswith("OCM_RAW_STATUS ")]
    if ("HOST_COMMAND STOP" not in text or not statuses or not raw_states
            or "running=0" not in statuses[-1] or "drive=0" not in statuses[-1]
            or "busy=0" not in raw_states[-1] or "fenced=0" not in raw_states[-1]):
        raise ValueError("archive lacks final STOP evidence")
    matches = re.findall(r"^OCM_GROUP candidate=1 group=(\d+) bytes=([0-9A-Fa-f]{48}) wire=0\r?$", text, re.M)
    if [int(g) for g,_ in matches] != list(GROUP_IDS):
        raise ValueError("wrong group count or order")
    payloads = {int(g): bytes.fromhex(raw) for g,raw in matches}
    if not isinstance(j.get("groups"), list) or [g.get("group") for g in j["groups"]] != list(GROUP_IDS):
        raise ValueError("archive group list mismatch")
    for item in j["groups"]:
        g = item["group"]
        if bytes.fromhex(item["response_hex"]) != bytes((0x61,g))+payloads[g] or bytes.fromhex(item["request_hex"]) != group_request(g):
            raise ValueError("archive response/log mismatch")
    decoded = decode_payloads(payloads)
    # Pre/post ordinary OBD rail is a useful plausibility comparison, not
    # a simultaneous calibration or speed source.
    rails = []
    for m in re.finditer(r"^OCM_ROW .*?fuel_rail_kpa=([0-9.]+)(?:\s|$)", text, re.M):
        value = float(m[1]) / 100
        if math.isfinite(value) and value >= 0:
            rails.append(value)
    latest = snapshot(decoded)
    return {
        "profile": PROFILE, "source": "archived_actual_adapter_response",
        "simulated": False, "mode": j["mode"], "groups": len(payloads),
        "archive_sha256": hashlib.sha256(data).hexdigest(), "log_sha256": sha,
        "physical_units_validated": False, "live_freshness_claimed": False,
        "latest_snapshot": latest,
        "ordinary_obd_rail_bar_pre_post": [min(rails),max(rails)] if rails else None,
        "fuel": {
            "fuel_lph_candidate": latest["fuel_lph_candidate"],
            "observed_fuel_l_candidate": None,
            "instant_l_per_100km_candidate": None,
            "average_l_per_100km_candidate": None,
            "idle_fuel_l_candidate": None,
            "reason": "one_shot_no_aligned_group_timestamps_or_speed",
        },
        "regeneration_prediction": None,
        "dpf_history_status": "single_observation_no_event_history",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="source", required=True)
    a = sub.add_parser("archive")
    a.add_argument("archive", type=Path)
    a.add_argument("log", type=Path)
    q = sub.add_parser("journal")
    q.add_argument("database", type=Path)
    args = parser.parse_args()
    if args.source == "archive":
        print(json.dumps(review_archive(args.archive,args.log), indent=2, allow_nan=False))
    else:
        # JSON Lines; real and simulated batches are never combined.
        for report in read_journal(args.database):
            print(json.dumps(report, allow_nan=False))


if __name__ == "__main__":
    main()

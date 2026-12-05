"""Offline, candidate-only fuel comparison on closed BA/5176 capture windows.

Uses raw group 15 rather than the dashboard's cached or predicted fuel. A
separate frozen reference is fitted only on clear-control windows and must
pass chronological holdout before being used. No live learner/state changes.
"""
from bisect import bisect_right
from collections import Counter
import math
import statistics
from crafter_dpf_intervals import adjacent, observation_runs

TRAIN = 16
VALIDATE = 8
RPM_BIN = 250
TORQUE_BIN = 25
REQUEST_PHASES = {"control_requested", "heating_and_soot_drop_with_control"}


def bounded(cell):
    lo, hi = cell.get("minimum"), cell.get("maximum")
    if (cell.get("lower_clipped") or cell.get("upper_clipped") or
            lo is None or hi is None or not all(math.isfinite(x) for x in (lo, hi))
            or lo > hi):
        return None
    return (lo + hi) / 2


def classify(a, b, max_gap):
    # The window review already emits explicit barriers on resets, failed
    # acquisition and gaps. Never treat a single clear sample as normal.
    if not adjacent(a,b,max_gap):
        return None
    if a["phase"] == b["phase"] == "control_mask_clear":
        if (max(abs(b[k] - a[k]) for k in ("pre", "post")) < 12
                and abs(b["soot"] - a["soot"]) < 2):
            return "clear_candidate"
    if (a["phase"] in REQUEST_PHASES and
            b["phase"] == "heating_and_soot_drop_with_control"):
        return "control_candidate"
    return None


def analyze(records, timeline, max_window, max_gap, capture_incomplete=False):
    if any(type(x) is not int or x <= 0 for x in (max_window, max_gap)):
        raise ValueError("positive integer window and gap limits required")
    counts = Counter()
    cells = {}
    residuals = []
    previous_control = None
    runs, by_index = observation_runs(timeline,max_gap,capture_incomplete)
    totals = {"intervals":0,"covered_ms":0,"ecu_l":0.0,"reference_l":0.0,"residual_l":0.0}
    for run in runs:
        run["fuel_integral"] = dict(totals)
    clear_errors = []
    later_clear_errors = []
    result = {
        "assessment": "offline_control_candidate_fuel_comparison",
        "vehicle_validated": False, "regeneration_active": None,
        "physical_extra_fuel_l": None, "production_model_modified": False,
        "fuel_source": "group_15_ecu_calculated_rate",
        "reference_features": ["engine_average_rpm", "driver_internal_torque_request"],
        "train_per_cell": TRAIN, "validation_per_cell": VALIDATE,
        "rpm_bin": RPM_BIN, "torque_bin_nm": TORQUE_BIN,
    }
    fuels = [r for r in records if r["group"] == 15]
    ends = [r["end_ms"] for r in fuels]
    counts["fuel_attempts"] = len(fuels)
    counts["fuel_decoded"] = sum(r["status"] == "decoded" for r in fuels)
    if capture_incomplete:
        return dict(result, status="capture_incomplete", counts=dict(counts),
                    validated_cells=0, clear_holdout_mae_lph=None, later_clear_mae_lph=None,
                    matched_control_mean_residual_lph=None,
                    integrated_control_fuel=dict(totals,ecu_l=None,reference_l=None,residual_l=None,
                                                 observed_span_ms=0,covered_fraction=None),
                    control_run_fuel=[])
    for index,(a,b) in enumerate(zip(timeline,timeline[1:]),1):
        if b.get("reason") in ("link_changed","filter_reinit"):
            # Never reuse a previous connection's research reference.
            cells.clear()
        if previous_control is not None and previous_control[0] != index-1:
            previous_control = None
        kind = classify(a, b, max_gap)
        if kind is None:
            counts["excluded_phase_or_gap"] += 1
            continue
        counts[kind+"_windows"] += 1
        # A fuel reply must lie entirely after the preceding completed
        # DPF window and no later than the current one. No reuse, no stale
        # value, and no association across an unavailable timeline entry.
        matches = fuels[bisect_right(ends, a["end_ms"]):bisect_right(ends, b["end_ms"])]
        if len(matches) != 1:
            counts["missing_or_multiple_fuel_windows"] += 1
            continue
        item = matches[0]
        if (item["status"] != "decoded" or item["start_ms"] < a["end_ms"]
                or not 0 <= item["end_ms"]-item["start_ms"] <= max_window):
            counts["invalid_fuel_window"] += 1
            continue
        c = item["decoded"]["cells"]
        rpm, fuel, torque = (bounded(c[j]) for j in (0, 2, 3))
        if (rpm is None or fuel is None or torque is None or
                not 500 <= rpm <= 5000 or not 0 <= fuel <= 50 or torque <= 0):
            counts["clipped_or_outside_operating_range"] += 1
            continue
        key = (int(rpm//RPM_BIN), int(torque//TORQUE_BIN))
        counts[kind+"_usable"] += 1
        cell = cells.get(key)
        if kind == "clear_candidate":
            if cell is None:
                cell = cells[key] = {"train": [], "validate": [], "accepted": False}
            if len(cell["train"]) < TRAIN:
                cell["train"].append((rpm, torque, fuel))
                counts["training_samples"] += 1
                if len(cell["train"]) == TRAIN:
                    cell["mean"] = statistics.fmean(v[2] for v in cell["train"])
                    cell["bounds"] = [(min(v[j] for v in cell["train"]),
                                       max(v[j] for v in cell["train"])) for j in (0,1)]
                continue
        # Check actual training support, not just the coarse bin. No future
        # clear observation can enable prediction for an earlier candidate.
        if (not cell or len(cell["train"]) < TRAIN or
                not all(lo <= x <= hi for x,(lo,hi) in zip((rpm, torque), cell["bounds"]))):
            counts["outside_prior_training_support"] += 1
            continue
        delta = fuel - cell["mean"]
        if kind == "clear_candidate" and len(cell["validate"]) < VALIDATE:
            cell["validate"].append(abs(delta))
            counts["validation_samples"] += 1
            clear_errors.append(abs(delta))
            if len(cell["validate"]) == VALIDATE:
                cell["accepted"] = statistics.fmean(cell["validate"]) <= .25+.10*cell["mean"]
            continue
        if not cell["accepted"]:
            counts["reference_not_validated"] += 1
            continue
        if kind == "control_candidate":
            residuals.append(delta)
            counts["matched_control_samples"] += 1
            run=by_index.get(index)
            if run is None:
                previous_control=None
                continue
            t=item["end_ms"]
            reference=cell["mean"]
            if previous_control is not None:
                pi,pr,pk,pt,pfuel,pref=previous_control
                dt=t-pt
                # Only adjacent accepted pairs within the same clean run
                # and the same frozen reference cell. No extrapolation.
                if pi==index-1 and pr==run["run_id"] and pk==key and 0<dt<=max_gap:
                    actual_l=(pfuel+fuel)*dt/7200000
                    reference_l=(pref+reference)*dt/7200000
                    for dest in (totals,run["fuel_integral"]):
                        dest["intervals"]+=1
                        dest["covered_ms"]+=dt
                        dest["ecu_l"]+=actual_l
                        dest["reference_l"]+=reference_l
                        dest["residual_l"]+=actual_l-reference_l
            previous_control=(index,run["run_id"],key,t,fuel,reference)
        else:
            counts["later_clear_samples"] += 1
            later_clear_errors.append(abs(delta))
    def finish(integral, span):
        if not integral["intervals"]:
            integral.update(ecu_l=None,reference_l=None,residual_l=None)
        integral["observed_span_ms"]=span
        integral["covered_fraction"]=integral["covered_ms"]/span if span else None
        return integral
    for run in runs:
        finish(run["fuel_integral"],run["observed_span_ms"])
    result["control_run_fuel"]=runs
    result["integrated_control_fuel"]=finish(totals,sum(r["observed_span_ms"] for r in runs))
    result.update(status="candidate_comparison" if residuals else "insufficient_evidence",
                  counts=dict(counts), validated_cells=sum(c["accepted"] for c in cells.values()),
                  clear_holdout_mae_lph=statistics.fmean(clear_errors) if clear_errors else None,
                  later_clear_mae_lph=statistics.fmean(later_clear_errors) if later_clear_errors else None,
                  matched_control_mean_residual_lph=statistics.fmean(residuals) if residuals else None)
    return result

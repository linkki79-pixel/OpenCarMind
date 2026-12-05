"""Conservative observation spans, not physical DPF event durations."""
from crafter_dpf_group import DISTANCE, TIME, raw_interval

REQUEST = {"control_requested", "heating_and_soot_drop_with_control"}
CLEAR = {"control_mask_clear", "control_cleared", "cooling_after_control_clear",
         "warming_without_control_mask"}


def clean(w):
    return (w["phase"] in REQUEST | CLEAR and not w.get("reset_requested")
            and not w.get("counter_drop_fields"))


def adjacent(a, b, max_gap):
    if not (clean(a) and clean(b) and a["end_ms"] <= b["start_ms"]
            and 0 < b["end_ms"]-a["end_ms"] <= max_gap):
        return False
    # Even a one-code decrease is an integration barrier, not proof of a reset.
    left, right = a.get("counter_codes", {}), b.get("counter_codes", {})
    return all(right[k] >= left[k] for k in left.keys() & right.keys())


def counter_interval(w, name, field):
    code = w.get("counter_codes", {}).get(name)
    if type(code) is not int or not 0 <= code < 255:
        return None
    lo, hi = raw_interval(field, code)
    if lo is None or hi is None:
        return None
    return [float(lo*field.scale), float(hi*field.scale)]


def observation_runs(timeline, max_gap, capture_incomplete=False):
    """Split even an existing control candidate at reset/gap boundaries.

    Only completed observation clocks are compared. No claim is made that
    the control state remained constant between acquisitions.
    """
    if type(max_gap) is not int or max_gap <= 0:
        raise ValueError("positive integer gap limit required")
    runs, by_index = [], {}
    if capture_incomplete:
        return runs, by_index
    i = 0
    while i < len(timeline):
        w = timeline[i]
        if w["phase"] not in REQUEST or not clean(w):
            i += 1
            continue
        j = i
        while (j+1 < len(timeline) and timeline[j+1]["phase"] in REQUEST
               and adjacent(timeline[j],timeline[j+1],max_gap)):
            j += 1
        a,b = timeline[i],timeline[j]
        run = dict(run_id=len(runs)+1, first_window_index=i,last_window_index=j,
                   first_request_end_ms=a["end_ms"],last_request_end_ms=b["end_ms"],
                   observed_span_ms=b["end_ms"]-a["end_ms"],request_windows=j-i+1,
                   corroborated_windows=sum(x["phase"]=="heating_and_soot_drop_with_control"
                                            for x in timeline[i:j+1]),
                   conditional_span_bounds_ms=None,
                   distance_since_ecu_baseline_km=counter_interval(a,"distance",DISTANCE),
                   time_since_ecu_baseline_s=counter_interval(a,"time",TIME),
                   previous_observed_start_separation_ms=None,
                   same_baseline_distance_delta_km=None)
        # Bounds are conditional on ONE continuous control request with no
        # unseen transitions. Acquisition intervals, not exact event times.
        if (i>0 and j+1<len(timeline) and timeline[i-1]["phase"] in CLEAR
                and timeline[j+1]["phase"] in CLEAR
                and adjacent(timeline[i-1],a,max_gap)
                and adjacent(b,timeline[j+1],max_gap)):
            run["conditional_span_bounds_ms"]=[
                max(0,b["start_ms"]-a["end_ms"]),
                timeline[j+1]["end_ms"]-timeline[i-1]["start_ms"]]
        if runs:
            prev=runs[-1]
            k=prev["last_window_index"]
            # Separate runs must have an observed clear interval and no
            # reset, ambiguous window or gap in the intervening evidence.
            if (k+1<i and all(x["phase"] in CLEAR for x in timeline[k+1:i])
                    and all(adjacent(x,y,max_gap) for x,y in
                            zip(timeline[k:i],timeline[k+1:i+1]))):
                run["previous_observed_start_separation_ms"]=a["end_ms"]-prev["first_request_end_ms"]
                # Distance only when the SAME ECU accumulator baseline is
                # observationally consistent from the earlier start onward.
                path=timeline[prev["first_window_index"]:i+1]
                before=prev["distance_since_ecu_baseline_km"]
                after=run["distance_since_ecu_baseline_km"]
                if (before is not None and after is not None
                        and all(counter_interval(x,"distance",DISTANCE) is not None
                                and counter_interval(x,"time",TIME) is not None for x in path)
                        and all(adjacent(x,y,max_gap) for x,y in zip(path,path[1:]))):
                    run["same_baseline_distance_delta_km"]=[
                        max(0,after[0]-before[1]),max(0,after[1]-before[0])]
        runs.append(run)
        for k in range(i,j+1):
            by_index[k]=run
        i=j+1
    return runs, by_index

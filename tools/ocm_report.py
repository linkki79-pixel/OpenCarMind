#!/usr/bin/env python3
"""Turn OpenCarMind session files from the SD card into a small local website and a summary for Dashy.

    python3 tools/ocm_report.py /Volumes/SDCARD/obd dashboard/site
    python3 tools/ocm_report.py /Volumes/SDCARD/obd dashboard/site --watch 30

The input is the card's `obd` folder, its `sessions` folder, or any folder that holds sNNNNNN.csv files. For each
session the tool writes sNNNNNN.html (charts as inline SVG, no external requests), plus index.html, latest.html and
summary.json. If a sNNNNNN.ml.csv file is next to the CSV, the model's manoeuvre classes are drawn under the charts.
Only the Python standard library is needed.
"""
import argparse
import csv
import hashlib
import html
import json
import math
import re
import sys
import statistics
import time
from pathlib import Path

CLASSES = ["stopped", "braking", "accelerating", "cruising"]
CLASS_COLORS = {"stopped": "#8a94a6", "braking": "#dc2626", "accelerating": "#f59e0b", "cruising": "#0f766e"}
CHARTS = [("Speed", "speed_kph", "km/h", "#0f766e"), ("Engine speed", "rpm", "rpm", "#b45309"),
          ("Coolant", "coolant_c", "°C", "#2563eb"), ("Throttle", "throttle_pct", "%", "#7c3aed")]
PAGE = ("<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>{title}</title><style>body{{font:16px system-ui,sans-serif;margin:24px auto;max-width:960px;padding:0 16px;"
        "color:#1f2933}}h1{{font-size:24px}}table{{border-collapse:collapse;width:100%}}td,th{{padding:6px 10px;"
        "border-bottom:1px solid #d9dee5;text-align:left}}svg{{width:100%;height:auto;margin:4px 0}}.k{{color:#5b6470}}"
        "a{{color:#0f766e}}</style>{body}")


def number(text):
    try:
        value = float(text)
    except (TypeError, ValueError):
        return None
    return value if value == value else None


def read_rows(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def column(rows, name):
    return [number(r.get(name)) for r in rows]


def summarise(session_id, rows, model_rows):
    uptime = column(rows, "uptime_ms")
    speed = column(rows, "speed_kph")
    gaps = [(b - a) / 1000 for a, b in zip(uptime, uptime[1:]) if a is not None and b is not None]
    km = sum((s or 0) * g / 3600 for s, g in zip(speed, gaps))
    epoch = number(rows[0].get("epoch_ms")) or 0
    shares = {c: 0.0 for c in CLASSES}
    for r in model_rows:
        if r.get("manoeuvre") in shares:
            shares[r["manoeuvre"]] += 1
    n = sum(shares.values())
    result = {
        "id": session_id,
        "date": time.strftime("%Y-%m-%d %H:%M", time.gmtime(epoch / 1000)) + " UTC" if epoch else "clock not set",
        "rows": len(rows),
        "minutes": round((uptime[-1] - uptime[0]) / 60000, 1),
        "row_interval_s": round(statistics.median(gaps), 2) if gaps else None,
        "max_speed_kph": max((s for s in speed if s is not None), default=None),
        "distance_km": round(km, 1),
    }
    if n:
        result.update({f"{c}_pct": round(100 * shares[c] / n) for c in CLASSES})
        for key in ("brake_pressure_bar", "flywheel_torque_nm", "fuel_rate_lph"):
            values = [v for v in column(model_rows, f"est_{key}") if v is not None]
            result[f"mean_{key}"] = round(statistics.fmean(values), 1) if values else None
    return result


def line_chart(title, unit, color, xs, ys, width=900, height=130):
    points = [(x, y) for x, y in zip(xs, ys) if x is not None and y is not None]
    if len(points) < 2:
        return ""
    x0, x1 = points[0][0], points[-1][0]
    y0, y1 = min(y for _, y in points), max(y for _, y in points)
    y1 = y1 if y1 > y0 else y0 + 1
    px = lambda x: 50 + (x - x0) / max(x1 - x0, 1e-9) * (width - 60)
    py = lambda y: height - 22 - (y - y0) / (y1 - y0) * (height - 58)
    path = " ".join(f"{px(x):.1f},{py(y):.1f}" for x, y in points)
    return (f"<svg viewBox='0 0 {width} {height}' role=img aria-label='{html.escape(title)}'>"
            f"<text x=4 y=14 font-size=13 font-weight=600>{html.escape(title)} ({html.escape(unit)})</text>"
            f"<text x=46 y={py(y1) + 4:.0f} font-size=11 text-anchor=end fill='#5b6470'>{y1:.0f}</text>"
            f"<text x=46 y={py(y0) + 4:.0f} font-size=11 text-anchor=end fill='#5b6470'>{y0:.0f}</text>"
            f"<line x1=50 y1={height - 22} x2={width - 10} y2={height - 22} stroke='#d9dee5'/>"
            f"<text x=50 y={height - 6} font-size=11 fill='#5b6470'>{x0:.0f} min</text>"
            f"<text x={width - 10} y={height - 6} font-size=11 text-anchor=end fill='#5b6470'>{x1:.0f} min</text>"
            f"<polyline points='{path}' fill=none stroke='{color}' stroke-width=1.8 stroke-linejoin=round /></svg>")


def class_band(minutes, model_rows, first_uptime, width=900):
    cells = []
    for r in model_rows:
        end, kind = number(r.get("end_ms")), r.get("manoeuvre")
        if end is not None and kind in CLASS_COLORS:
            cells.append(((end - first_uptime) / 60000, kind))
    if len(cells) < 2:
        return ""
    px = lambda x: 50 + x / max(minutes, 1e-9) * (width - 60)
    step = max(px(b[0]) - px(a[0]) for a, b in zip(cells, cells[1:]))
    rects = "".join(f"<rect x={px(x) - step / 2:.1f} y=22 width={step + 0.5:.1f} height=24 fill='{CLASS_COLORS[k]}' />"
                    for x, k in cells)
    legend = "".join(f"<rect x={50 + i * 130} y=58 width=10 height=10 fill='{CLASS_COLORS[c]}' />"
                     f"<text x={66 + i * 130} y=68 font-size=12>{c}</text>" for i, c in enumerate(CLASSES))
    return (f"<svg viewBox='0 0 {width} 76' role=img aria-label='Manoeuvre classes'><text x=4 y=14 font-size=13 "
            f"font-weight=600>What the model saw</text>{rects}{legend}</svg>")


def table(headers, rows):
    def cell(x, tag):
        return f"<{tag}>{html.escape(str(x))}</{tag}>"
    return ("<table><tr>"+"".join(cell(x, "th") for x in headers)+"</tr>"+
            "".join("<tr>"+"".join(cell(x, "td") for x in row)+"</tr>" for row in rows)+"</table>")


def shiftmatic_appendix(path, max_age, max_gap):
    """Explicitly associated, separately timed offline replay; no live I/O."""
    from crafter_shift_review import analyze, COLUMNS
    from crafter_can_validate import read_rows as read_can_rows
    if not path.is_file():
        return {"status": "missing", "vehicle_validated": False}, ""
    try:
        r = analyze(read_can_rows(path, COLUMNS), max_age, max_gap)
    except (OSError, ValueError, TypeError) as exc:
        # Keep the ordinary report useful, but publish no partial results.
        print(f"Shiftmatic appendix rejected: {exc}", file=sys.stderr)
        return {"status": "invalid", "vehicle_validated": False}, \
            "<h2>Shiftmatic evidence</h2><p>Invalid replay; no results shown.</p>"
    counts = r["frame_counts"]
    status = "candidate_only" if all(counts.get(c, 0) for c in ("212", "218", "418")) else "incomplete"
    result = {"status": status, "vehicle_validated": False,
              "max_age_s": max_age, "max_gap_s": max_gap,
              "frame_counts": counts, "gear_pair_comparison": r["gear_pair_comparison"],
              "gear_code_change_count": len(r["gear_code_changes"]),
              "gearbox_temperature_candidate": r["gearbox_temperature_candidate"],
              "paired_gear_episode_count": len(r["paired_gear_episodes"]["episodes"]),
              "paired_gear_episode_counts": r["paired_gear_episodes"]["counts"],
              "physical_shift_count": None}
    section = ("<h2>Shiftmatic evidence (offline)</h2>"
               "<p>Experimental static candidates, not a verified gear indication. "
               "The separate replay is associated by its filename only; its clock is not aligned "
               "with the OBD session. No physical shift completion is inferred.</p>"
               f"<p>Pairing limit: {max_age:g} s; gear-code continuity limit: {max_gap:g} s (analysis settings).</p>")
    if status == "incomplete":
        section += "<p>Incomplete frame coverage: one or more of 212, 218, 418 is missing.</p>"
    section += table(("CAN source", "Frames"), ((c, counts.get(c, 0)) for c in ("212","218","418")))
    section += "<h3>Gear candidates per source</h3>"
    rows = []
    for c in ("218","418"):
        for gear in ("N","1","2","3","4","5","6","R","unmapped"):
            actual=r["actual_gear_candidate_counts"][c].get(gear,0)
            target=r["target_gear_candidate_counts"][c].get(gear,0)
            if actual or target:rows.append((c,gear,actual,target))
    section += table(("CAN", "Code label", "Actual frames", "Target frames"),rows)
    section += "<h3>Paired gear observations</h3>"
    section += table(("Comparison","Pairs"), sorted(r["gear_pair_comparison"].items()))
    temp=r["gearbox_temperature_candidate"]
    section += "<h3>Gearbox temperature candidate (418)</h3>"
    section += table(("Samples","Unavailable","Min °C","Max °C"),
                     [(temp["samples"],temp["unavailable"],temp["minimum_c"] if temp["minimum_c"] is not None else "--",
                       temp["maximum_c"] if temp["maximum_c"] is not None else "--")])
    section += "<h3>Observed gear-code changes</h3>"
    # Bound report size; the full review tool retains the complete event list.
    changes=r["gear_code_changes"]
    section += f"<p>{len(changes)} observed changes; first 100 shown. Replay-relative time, not OBD time.</p>"
    section += table(("Replay s","CAN","From","To","Shift bit"),[
        (f"{e['time_s']-r['first_shift_frame_time_s']:.3f}",e["source"],
         e["from_candidate"],e["to_candidate"],int(e["shift_bit_candidate"]))
        for e in changes[:100]])
    section += "<h3>Paired gear observation episodes</h3>"
    section += ("<p>Two settled agreeing pairs establish the observed origin. "
                "A target change and repeated target agreement are code evidence, "
                "not proof of physical shift completion. Gaps, duplicates, skipped pairs, "
                "unmapped codes and source disagreement break continuity.</p>")
    episode=r["paired_gear_episodes"]
    section += table(("Observation","Count"),sorted(episode["counts"].items()))
    section += table(("Start replay s","From code","Target code","Divergent pairs",
                      "First target agreement s after start","Observed span s","End reason"),
                     ((f'{e["first_divergent_pair_s"]-r["first_shift_frame_time_s"]:.3f}',
                       e["from_raw"],e["target_raw"],e["divergent_pairs"],
                       "--" if e["observed_divergence_to_agreement_s"] is None else
                       f'{e["observed_divergence_to_agreement_s"]:.3f}',
                       f'{e["observed_span_s"]:.3f}',e["end_reason"])
                      for e in episode["episodes"][:100]))
    section += "<h3>Clutch and torque evidence</h3>"
    section += table(("Raw clutch ECU state","Frames"), sorted(r["clutch_ecu_state_counts"].items()))
    section += table(("Torque request state","Frames"), sorted(r["request_states"].items()))
    section += table(("Temporally paired response bits","Observations"), sorted(r["response_bit_observations"].items()))
    return result,section


# The DPF chart uses the actual acquisition-window end times on the
# session clock. Points are observations, not a held/continuous state.
DPF_PHASES = {
    "control_mask_clear": ("Mask clear", 0, "#64748b"),
    "warming_without_control_mask": ("Unrequested warming", 1, "#b45309"),
    "control_requested": ("Control request", 2, "#7c3aed"),
    "heating_and_soot_drop_with_control": ("Heating + soot drop", 3, "#be123c"),
    "shifted_request_only": ("Shifted / mixed masks", 4, "#a16207"),
    "mixed_masks": ("Shifted / mixed masks", 4, "#a16207"),
    "control_cleared": ("Clear / cooling", 5, "#0f766e"),
    "cooling_after_control_clear": ("Clear / cooling", 5, "#0f766e"),
    "thermal_or_soot_unavailable": ("Unavailable / gap", 6, "#475569"),
    "unavailable": ("Unavailable / gap", 6, "#475569"),
}


def dpf_timeline_svg(timeline,first,ended):
    if not timeline:
        return "<p>No complete or rejected acquisition windows were recorded.</p>"
    x0,x1=190,880
    px=lambda t:x0+(t-first)/max(ended-first,1)*(x1-x0)
    temperatures=[w[k] for w in timeline for k in ("pre","post") if w.get(k) is not None]
    lo=min(temperatures,default=0)
    hi=max(max(temperatures,default=1),lo+1)
    py=lambda v:100-(v-lo)/(hi-lo)*70
    sy=lambda v:179-v/254*54
    out=["<svg viewBox='0 0 900 390' role='img' aria-label='DPF candidate observation timeline'>"]
    def text(x,y,value,size=12,anchor="start"):
        out.append(f"<text x='{x}' y='{y}' font-size='{size}' text-anchor='{anchor}'>{html.escape(str(value))}</text>")
    def point(t,y,col,label):
        out.append(f"<circle cx='{px(t):.2f}' cy='{y:.2f}' r='2.5' fill='{col}'><title>"
                   f"{html.escape(label)}</title></circle>")
    for j in range(5):
        t=first+(ended-first)*j/4
        x=px(t)
        out.append(f"<line x1='{x:.2f}' x2='{x:.2f}' y1='22' y2='356' stroke='#d9dee5'/>")
        text(x,376,f"{(t-first)/60000:.2f}",11,"end" if j==4 else "middle")
    text(6,15,"Temperature candidates (°C)")
    text(6,40,f"Pre-DPF: blue / post: orange",11)
    text(6,55,f"Range {lo:g} to {hi:g}" if temperatures else "No bounded temperatures",11)
    text(6,125,"Modeled soot code (0–254)")
    text(6,143,"FF clipped; not soot mass",11)
    for label,lane,col in dict.fromkeys(DPF_PHASES.values()):
        y=206+lane*19
        text(6,y+4,label)
        out.append(f"<line x1='{x0}' x2='{x1}' y1='{y}' y2='{y}' stroke='#e5e7eb'/>")
    text(6,344,"Reset request bit")
    text(6,359,"Counter-reset evidence")
    for w in timeline:
        t=w["end_ms"]
        time_label=f"{(w['start_ms']-first)/1000:.3f}–{(t-first)/1000:.3f} s"
        phase=w["phase"]
        _,lane,col=DPF_PHASES[phase]
        detail=w.get("reason") or phase
        point(t,206+lane*19,col,f"{time_label}: {detail}")
        for key,label,color in (("pre","Pre-DPF","#2563eb"),("post","Post-DPF","#b45309")):
            if w.get(key) is not None:
                point(t,py(w[key]),color,f"{time_label}: {label} {w[key]} °C candidate")
        if w.get("soot") is not None and w["soot"]<255:
            point(t,sy(w["soot"]),"#0f766e",f"{time_label}: modeled soot code {w['soot']}")
        if w.get("reset_requested"):
            point(t,340,"#7c3aed",f"{time_label}: counter-reset request bit")
        if w.get("reset_supported"):
            fields=", ".join(w["counter_drop_fields"])
            point(t,355,"#b45309",f"{time_label}: reset evidence; counter drops: {fields}")
    text(6,376,"Minutes since first drive row",11)
    out.append("</svg>")
    return "".join(out)


def dpf_appendix(path,rows,csv_hash,max_window,max_gap,fuel_review=False):
    """Review only an explicitly selected, independently identified BA/5176 session."""
    from crafter_capture_review import GROUPS, load_capture, review, uint
    raw,meta_path=path.with_suffix(".raw"),path.with_suffix(".json")
    base={"vehicle_validated":False,"regeneration_active":None,
          "ecu_identity_asserted":"074906032BA/5176"}
    if not raw.is_file() or not meta_path.is_file():
        return dict(base,status="missing"),"<h2>DPF evidence</h2><p>Capture or metadata missing; no evidence shown.</p>"
    try:
        # The logger starts seq at 1 and C1 capture after the first row.
        # A filename match alone is not enough to align two records.
        if any(uint(r.get("seq"))!=i for i,r in enumerate(rows,1)):
            raise ValueError("noncontiguous drive row sequence")
        times=[uint(r.get("uptime_ms")) for r in rows]
        if any(a>b for a,b in zip(times,times[1:])):
            raise ValueError("reversed drive timestamps")
        first,last=times[0],times[-1]
        meta,records,hashes=load_capture(raw,meta_path,(first,last,len(rows)),include_fuel=fuel_review)
        ended=meta["ended_uptime_ms"]
        result=review(records,max_window,max_gap,include_timeline=True)
        if csv_hash!=hashlib.sha256(path.read_bytes()).hexdigest():
            raise ValueError("drive CSV changed during review")
    except (OSError,ValueError,TypeError) as exc:
        print(f"DPF appendix rejected: {exc}",file=sys.stderr)
        return dict(base,status="invalid"),"<h2>DPF evidence</h2><p>Invalid or unclosed capture; no evidence shown.</p>"
    e=result["episode_evidence"]
    timeline=e["timeline"]
    groups=result["groups"]
    coverage_ok=all(groups[str(g)]["decoded"]>0 and
                    groups[str(g)]["coverage"]==1 for g in GROUPS)
    usable=any(w["phase"] not in ("unavailable","thermal_or_soot_unavailable") for w in timeline)
    incomplete=(not coverage_ok or not usable or meta.get("custom_capture_incomplete") is True
                or bool(e["continuity_barriers"]) or bool(e["phase_counts"].get("thermal_or_soot_unavailable")))
    # Coverage counts concern observed attempts, not the full drive.
    # A missing prefix/suffix longer than the selected continuity limit
    # cannot be treated as an observed clear state.
    windows=[w for w in timeline if "low" in w]
    leading=max(0,windows[0]["start_ms"]-first) if windows else None
    trailing=max(0,last-windows[-1]["end_ms"]) if windows else None
    incomplete=incomplete or leading is None or leading>max_gap or trailing>max_gap
    episodes=e["control_episode_candidates"]
    info=dict(base,status="incomplete" if incomplete else "candidate_only",
              observed_windows=len(windows),unobserved_prefix_ms=leading,
              unobserved_suffix_ms=trailing,
              capture_incomplete=meta.get("custom_capture_incomplete") is True,
              max_window_ms=max_window,max_gap_ms=max_gap,
              groups=groups,phase_counts=e["phase_counts"],
              continuity_barriers=e["continuity_barriers"],
              counter_reset_counts=e["counter_reset_counts"],
              control_episode_candidates=len(episodes),
              sustained_control_candidates=sum(x["sustained_control"] for x in episodes),
              heating_and_soot_drop_candidates=sum(x["heating_and_soot_drop_evidence"] for x in episodes),
              csv_sha256=csv_hash,**hashes)
    section=("<h2>DPF control and reset evidence (offline)</h2>"
             "<p>BA/5176 identity asserted by the operator. All readings and intervals are "
             "static candidates, not a verified physical regeneration. Markers use completed "
             "acquisition windows on the closed session's uptime clock; gaps are not interpolated. "
             "Coverage counts refer to recorded attempts, not proof that the entire drive was observed. "
             "Absence of a physical regeneration cannot be established from this report.</p>"
             f"<p>Window limit: {max_window} ms; continuity limit: {max_gap} ms "
             "(analysis settings, not factory thresholds).</p>")
    if incomplete:
        section+="<p>Incomplete evidence: missing/invalid readings, gaps or incomplete capture. Absence of an event cannot be established.</p>"
    section+=dpf_timeline_svg(timeline,first,ended)
    section+="<h3>Measurement coverage</h3>"
    section+=table(("Group","Attempts","Decoded"),((g,groups[str(g)]["attempts"],groups[str(g)]["decoded"]) for g in GROUPS))
    section+="<h3>Observed control-episode candidates</h3>"
    section+=f"<p>{len(episodes)} intervals; first 100 shown. Bounds are observations, not exact event durations.</p>"
    section+=table(("First request s","Last request s","Request windows","Heating/soot evidence","Reset evidence","End reason"),
                   ((f"{(x['first_request_start_ms']-first)/1000:.3f}",
                     f"{(x['last_request_end_ms']-first)/1000:.3f}",x["request_windows"],
                     x["corroborating_windows"],x["reset_corroborating_windows"],x["end_reason"])
                    for x in episodes[:100]))
    for heading,counts in (("Phase observations",e["phase_counts"]),
                            ("Counter-reset observations",e["counter_reset_counts"]),
                            ("Continuity barriers",e["continuity_barriers"])):
        section+=f"<h3>{heading}</h3>"+table(("Observation","Count"),sorted(counts.items()))
    from crafter_dpf_intervals import observation_runs
    runs,_=observation_runs(timeline,max_gap,meta.get("custom_capture_incomplete") is True)
    info["control_observation_runs"]=runs
    section+="<h3>Observed control spans and spacing</h3>"
    section+=("<p>Observed spans are not physical regeneration durations. Bracketed bounds assume a single "
              "continuous request with no unseen transitions. Distance and time are ECU baseline counter "
              "candidates; an unknown interval is not zero.</p>")
    section+=table(("Run","Observed span ms","Conditional bounds ms","Previous observed start separation ms",
                    "Distance since ECU baseline km","Same-baseline distance delta km"),
                   ((r["run_id"],r["observed_span_ms"],r["conditional_span_bounds_ms"],
                     r["previous_observed_start_separation_ms"],r["distance_since_ecu_baseline_km"],
                     r["same_baseline_distance_delta_km"]) for r in runs[:100]))
    if fuel_review:
        from crafter_regen_fuel import analyze
        fuel=analyze(records,timeline,max_window,max_gap,meta.get("custom_capture_incomplete") is True)
        info["fuel_comparison"]=fuel
        section+="<h3>DPF control candidate fuel comparison (offline)</h3>"
        section+=("<p>Only bounded group 15 ECU-model fuel observations are used. "
                  "A frozen reference uses earlier clear-mask windows and held-out validation; "
                  "candidate control windows never train it. Clear masks are not proof of normal combustion. "
                  "The signed difference is not physically attributed additional fuel, and no live model is modified.</p>")
        section+=table(("Metric","Value"),[
            ("Status",fuel["status"]),("Validated reference cells",fuel["validated_cells"]),
            ("Clear-window holdout MAE (L/h)",fuel["clear_holdout_mae_lph"]),
            ("Later clear-window MAE (L/h)",fuel["later_clear_mae_lph"]),
            ("Matched control-window mean residual (L/h)",fuel["matched_control_mean_residual_lph"])])
        section+=table(("Evidence","Count"),sorted(fuel["counts"].items()))
        integral=fuel["integrated_control_fuel"]
        section+="<h3>Integrated matched control fuel (partial coverage)</h3>"
        section+=("<p>Trapezoids join only adjacent accepted samples in the same clean run and frozen cell. "
                  "No extrapolation to missing portions or attribution of physical extra fuel.</p>")
        section+=table(("Metric","Value"),[
            ("Covered ms",integral["covered_ms"]),
            ("Observed run span ms",integral.get("observed_span_ms")),
            ("Covered fraction",integral.get("covered_fraction")),
            ("ECU-model litres",integral["ecu_l"]),
            ("Clear-reference litres",integral["reference_l"]),
            ("Signed residual litres",integral["residual_l"])])
        section+=table(("Run","Covered ms","Coverage","Signed residual L"),[
            (r["run_id"],r["fuel_integral"]["covered_ms"],r["fuel_integral"]["covered_fraction"],
             r["fuel_integral"]["residual_l"]) for r in fuel["control_run_fuel"][:100]])

    return info,section


def session_page(info, rows, model_rows, appendix=""):
    uptime = column(rows, "uptime_ms")
    minutes = [(u - uptime[0]) / 60000 if u is not None else None for u in uptime]
    charts = "".join(line_chart(t, u, c, minutes, column(rows, name)) for t, name, u, c in CHARTS)
    band = class_band(info["minutes"], model_rows, uptime[0]) if model_rows else \
        "<p class=k>No model results file (.ml.csv) for this session.</p>"
    facts = "".join(f"<tr><td class=k>{html.escape(k.replace('_', ' '))}</td><td>{html.escape(str(v))}</td></tr>"
                    for k, v in info.items() if k not in ("id","shiftmatic","dpf"))
    body = (f"<h1>Session {info['id']}</h1><p><a href=index.html>All drives</a></p><table>{facts}</table>"
            f"{charts}{band}{appendix}")
    return PAGE.format(title=f"Session {info['id']}", body=body)


def index_page(infos):
    rows = "".join(f"<tr><td><a href='{i['id']}.html'>{i['id']}</a></td><td>{i['date']}</td><td>{i['minutes']}</td>"
                   f"<td>{i['distance_km']}</td><td>{i['max_speed_kph']}</td></tr>" for i in reversed(infos))
    body = (f"<h1>OpenCarMind drives</h1><table><tr><th>Session<th>Start<th>Minutes<th>km (estimated)<th>Max km/h</tr>"
            f"{rows}</table>")
    return PAGE.format(title="OpenCarMind drives", body=body)


def find_sessions(source):
    source = Path(source)
    folder = source / "sessions" if (source / "sessions").is_dir() else source
    return sorted(p for p in folder.glob("s[0-9]*.csv") if re.fullmatch(r"s\d+\.csv", p.name))


def build(source, out, shift_limits=None, dpf_options=None, dpf_fuel_review=False):
    if dpf_fuel_review and dpf_options is None:
        raise ValueError("fuel comparison requires the selected DPF session")
    if dpf_options is not None:
        if (len(dpf_options)!=3 or not isinstance(dpf_options[0],str)
                or not re.fullmatch(r"s[0-9]+",dpf_options[0])
                or any(type(x) is not int or x<=0 for x in dpf_options[1:])):
            raise ValueError("DPF requires one exact session and two positive integer limits")
    if shift_limits is not None and (len(shift_limits)!=2 or not all(math.isfinite(x) and x>0 for x in shift_limits)):
        raise ValueError("Shiftmatic time limits must be finite and positive")
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    infos = []
    paths=find_sessions(source)
    if dpf_options is not None and not any(p.stem==dpf_options[0] for p in paths):
        raise ValueError("selected BA/5176 session not found")
    for path in paths:
        dpf_selected=dpf_options is not None and path.stem==dpf_options[0]
        csv_hash=hashlib.sha256(path.read_bytes()).hexdigest() if dpf_selected else None
        rows = read_rows(path)
        if len(rows) < 2:
            if dpf_selected:raise ValueError("selected BA/5176 session has fewer than two rows")
            continue
        model_path = path.with_name(path.stem + ".ml.csv")
        model_rows = read_rows(model_path) if model_path.exists() else []
        info = summarise(path.stem, rows, model_rows)
        appendix=""
        if shift_limits is not None:
            info["shiftmatic"],appendix=shiftmatic_appendix(path.with_name(path.stem+".shift.csv"),*shift_limits)
        if dpf_selected:
            info["dpf"],dpf_section=dpf_appendix(path,rows,csv_hash,*dpf_options[1:],fuel_review=dpf_fuel_review)
            appendix+=dpf_section
        (out / f"{path.stem}.html").write_text(session_page(info, rows, model_rows, appendix))
        infos.append(info)
    if not infos:
        raise SystemExit(f"no sessions with data found under {source}")
    (out / "index.html").write_text(index_page(infos))
    (out / "latest.html").write_text((out / f"{infos[-1]['id']}.html").read_text())
    summary = {"generated": time.strftime("%Y-%m-%d %H:%M:%S"), "sessions": len(infos), "latest": infos[-1],
               "total_km": round(sum(i["distance_km"] for i in infos), 1),
               "total_minutes": round(sum(i["minutes"] for i in infos), 1)}
    if dpf_options is not None:
        selected=next(i for i in infos if i["id"]==dpf_options[0])
        summary["dpf_review"]={"session_id":selected["id"],**selected["dpf"]}
    (out / "summary.json").write_text(json.dumps(summary, indent=1))
    return infos


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("source", help="the card's obd folder, its sessions folder, or a folder of sNNNNNN.csv files")
    p.add_argument("out", help="output folder, for example dashboard/site")
    p.add_argument("--watch", type=int, metavar="SECONDS", help="rebuild every SECONDS while the source exists")
    p.add_argument("--shiftmatic-max-age-s", type=float, help="opt in to associated .shift.csv candidate evidence")
    p.add_argument("--shiftmatic-max-gap-s", type=float, help="maximum gear-code continuity gap; both limits required")
    p.add_argument("--ba5176-dpf-session",help="exact session stem independently verified as BA/5176")
    p.add_argument("--dpf-max-window-ms",type=int,help="maximum full C1 window; all DPF options required")
    p.add_argument("--dpf-max-gap-ms",type=int,help="maximum window continuity gap")
    p.add_argument("--dpf-fuel-review",action="store_true",help="opt in to raw group 15 fuel comparison in the selected DPF session")
    args = p.parse_args()
    dpf=(args.ba5176_dpf_session,args.dpf_max_window_ms,args.dpf_max_gap_ms)
    if any(x is not None for x in dpf):
        if (not dpf[0] or not re.fullmatch(r"s[0-9]+",dpf[0])
                or any(x is None or x<=0 for x in dpf[1:])):
            p.error("DPF requires one independently verified BA/5176 session and both positive limits")
    else:
        dpf=None
    age,gap=args.shiftmatic_max_age_s,args.shiftmatic_max_gap_s
    limits=None
    if age is not None or gap is not None:
        if age is None or gap is None or not all(math.isfinite(x) and x>0 for x in (age,gap)):
            p.error("both Shiftmatic limits must be finite and positive")
        limits=(age,gap)
    while True:
        if Path(args.source).exists():
            try:
                infos = build(args.source, args.out, limits,dpf,args.dpf_fuel_review)
            except ValueError as exc:
                p.error(str(exc))
            print(f"{time.strftime('%H:%M:%S')}  {len(infos)} sessions, latest {infos[-1]['id']}", flush=True)
        elif not args.watch:
            raise SystemExit(f"{args.source} does not exist")
        if not args.watch:
            break
        time.sleep(args.watch)


if __name__ == "__main__":
    main()

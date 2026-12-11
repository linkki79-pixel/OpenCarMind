#!/usr/bin/env python3
"""Read-only admission audit for the Crafter R.E.V shadow learner.

Current OCG2 contains accepted group clocks, but no independently aligned
ordinary-OBD feature stream. V13/V14 one-shot logs have pre/post ordinary
OBD rows, not concurrent measurements. Do not invent training windows.
"""
import argparse
import hashlib
import json
import math
import re
from pathlib import Path
from crafter_collect_analytics import review_archive, read_journal

REQUIRED = ("rpm", "speed_kph", "engine_load_pct", "coolant_c")
MODEL_DIR = Path(__file__).resolve().parents[3] / "ml/onboard/rev"


def model_identity():
    meta = json.loads((MODEL_DIR / "export.json").read_text())
    model = (MODEL_DIR / "onboard.espdl").read_bytes()
    digest = hashlib.sha256(model).hexdigest()
    if meta["files"]["onboard.espdl"]["sha256"] != digest or meta["z_dim"] != 64:
        raise ValueError("R.E.V model identity mismatch")
    return digest


def review_one_shot(archive, log):
    r = review_archive(archive, log)
    data = Path(log).read_bytes()
    if hashlib.sha256(data).hexdigest() != r["log_sha256"]:
        raise ValueError("archive log changed during review")
    rows = []
    for line in data.decode("utf-8").splitlines():
        if not line.startswith("OCM_ROW "):
            continue
        fields = dict(re.findall(r"(\w+)=([^\s]+)", line))
        if fields.get("link") != "1":
            continue
        try:
            t = int(fields["ms"])
            values = [float(fields[k]) for k in REQUIRED]
        except (ValueError, KeyError):
            continue
        if t < 0 or not all(math.isfinite(x) for x in values):
            continue
        rows.append(t)
    return {
        "source": "archived_actual_adapter_response",
        "model_sha256": model_identity(), "simulated": False,
        "mode": r["mode"], "log_sha256": r["log_sha256"],
        "accepted_group15_snapshots": 1,
        "fuel_lph_candidate": r["fuel"]["fuel_lph_candidate"],
        "ordinary_rows_with_required_fields": len(rows),
        "eligible_training_windows": 0, "eligible_evaluation_windows": 0,
        "reasons": ["single_group15_sample", "no_aligned_per_field_feature_timestamps"],
        "physical_units_validated": False, "training_performed": False,
        "production_model_modified": False,
    }


def review_ocg2(path):
    for r in read_journal(path):
        yield {
            "source": "accepted_OCG2_history", "model_sha256": model_identity(),
            "run_id": r["run_id"], "batch": r["batch"], "epoch": r["epoch"],
            "record_sha256": r["record_sha256"], "simulated": r["simulated"],
            "accepted_group15_snapshots": r["round_count"],
            "fuel_lph_candidate": r["fuel"]["fuel_lph_candidate"],
            "eligible_training_windows": 0, "eligible_evaluation_windows": 0,
            "reasons": ["no_aligned_per_field_feature_timestamps"] +
                       (["simulated_source"] if r["simulated"] else []),
            "physical_units_validated": False, "training_performed": False,
            "production_model_modified": False,
        }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="source", required=True)
    a = sub.add_parser("archive")
    a.add_argument("archive", type=Path)
    a.add_argument("log", type=Path)
    q = sub.add_parser("journal")
    q.add_argument("database", type=Path)
    args = p.parse_args()
    reports = [review_one_shot(args.archive,args.log)] if args.source == "archive" else list(review_ocg2(args.database))
    print(json.dumps(reports,indent=2,allow_nan=False))


if __name__ == "__main__":
    main()

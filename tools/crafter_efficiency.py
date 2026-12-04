#!/usr/bin/env python3
"""Offline apparent drivetrain-input efficiency from BA/5176 CAN replay candidates.

Neither the static torque nor ECU fuel flow is an independent physical measurement.
No hardware I/O; no learning labels or calibration changes.
"""
import argparse
import json
import math
import sys
from pathlib import Path

from crafter_can_validate import read_rows

COLUMNS=("time_s","can_id","rpm","torque_static_nm","fuel_lph_candidate","status_matches_ba_layout")


def optional_number(value, lo, hi, where):
    if value.strip()=="":
        return None
    try:
        v=float(value)
    except ValueError as exc:
        raise ValueError(f"{where}: invalid numeric value") from exc
    if not math.isfinite(v) or not lo<=v<=hi:
        raise ValueError(f"{where}: value outside decoder range")
    return v


def analyze(rows, max_age_s, density_kg_l, lhv_mj_kg, min_power_kw):
    limits=(max_age_s,density_kg_l,lhv_mj_kg,min_power_kw)
    if not all(math.isfinite(x) and x>0 for x in limits) or not 0.1<=density_kg_l<=2 or not 1<=lhv_mj_kg<=100:
        raise ValueError("invalid age, fuel-property or power limit")
    last={}
    previous=None
    for t,row,where in rows:
        if not math.isfinite(t) or t<0 or (previous is not None and t<previous):
            raise ValueError(f"{where}: invalid timestamp order")
        previous=t
        canid=row["can_id"]
        if canid=="308":
            last["rpm"]=(t,optional_number(row["rpm"],0,12000,where))
        elif canid=="312":
            last["torque"]=(t,optional_number(row["torque_static_nm"],-500,1547.25,where))
        elif canid=="608":
            f=optional_number(row["fuel_lph_candidate"],0,204.91,where)
            layout=row["status_matches_ba_layout"]
            if layout not in ("0","1"):
                raise ValueError(f"{where}: invalid BA layout flag")
            result={"time_s":t,"vehicle_validated":False,"status":"unavailable",
                    "rpm":None,"static_torque_nm":None,"fuel_lph_candidate":f if layout=="1" else None,
                    "gearbox_input_power_kw_candidate":None,"apparent_fuel_g_per_kwh":None,
                    "apparent_energy_ratio":None,"density_kg_l_assumed":density_kg_l,
                    "lhv_mj_kg_assumed":lhv_mj_kg}
            reasons=[]
            for key,output in (("rpm","rpm"),("torque","static_torque_nm")):
                if key not in last:
                    reasons.append(f"{key}_missing")
                    continue
                stamp,v=last[key]
                age=t-stamp
                result[f"{key}_age_s"]=age
                if age>max_age_s:
                    reasons.append(f"{key}_stale")
                elif v is None:
                    reasons.append(f"{key}_invalid")
                else:
                    result[output]=v
            if layout!="1":
                reasons.append("fuel_layout_rejected")
            elif f is None:
                reasons.append("fuel_unavailable")
            if result["rpm"] is not None and result["static_torque_nm"] is not None:
                power=result["rpm"]*result["static_torque_nm"]*math.tau/60000
                result["gearbox_input_power_kw_candidate"]=power
            else:
                power=None
            if reasons:
                result["reasons"]=reasons
            elif power<min_power_kw or power<=0:
                result["status"]="insufficient_positive_power"
            elif f<=0:
                result["status"]="no_positive_fuel_rate"
            else:
                input_kw=f*density_kg_l*lhv_mj_kg/3.6
                ratio=power/input_kw
                if not math.isfinite(ratio) or ratio>1:
                    result["status"]="energy_balance_inconsistent"
                else:
                    result["status"]="apparent_candidate_only"
                    result["apparent_fuel_g_per_kwh"]=f*density_kg_l*1000/power
                    result["apparent_energy_ratio"]=ratio
            yield result
        elif canid not in ("212","218","418"):
            raise ValueError(f"{where}: unsupported replay row {canid}")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("replay",type=Path)
    parser.add_argument("--max-age-s",type=float,required=True)
    parser.add_argument("--density-kg-l",type=float,required=True)
    parser.add_argument("--lhv-mj-kg",type=float,required=True)
    parser.add_argument("--min-power-kw",type=float,required=True)
    args=parser.parse_args()
    try:
        n=0
        for row in analyze(read_rows(args.replay,COLUMNS),args.max_age_s,args.density_kg_l,
                           args.lhv_mj_kg,args.min_power_kw):
            print(json.dumps(row,allow_nan=False))
            n+=1
        return 0 if n else 1
    except (OSError,ValueError,TypeError,OverflowError) as exc:
        print(f"efficiency review error: {exc}",file=sys.stderr)
        return 2

if __name__=="__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Offline Shiftmatic evidence review of the expanded C CAN replay CSV.

The frames are candidates from static BA/5176 research. This tool reports
observations, not accepted torque commands or physically completed shifts.
"""
import argparse
import collections
import json
import math
import re
import sys
from pathlib import Path

from crafter_can_validate import read_rows
from crafter_shift_episodes import ShiftEpisodes

COLUMNS=("time_s","can_id","data_hex","egs_request_state","egs_toggle",
         "egs_parity_ok","egs_ack_bit","egs_enable_bit","target_gear_raw",
         "actual_gear_raw","clutch_ecu_state_hex","shift_bit_candidate")
GEARS={0:"N",**{x:str(x) for x in range(1,7)},11:"R"}
STATES={"none","min","max","conflict","bad_parity","unavailable","ceiling"}


def parse_uint(value,maximum,where,base=10):
    regex=r"[0-9]+" if base==10 else r"[0-9A-Fa-f]+"
    if not re.fullmatch(regex,value):
        raise ValueError(f"{where}: invalid raw code")
    n=int(value,base)
    if n>maximum:raise ValueError(f"{where}: raw code out of range")
    return n


def analyze(rows,max_age,max_gap):
    if not all(math.isfinite(x) and x>0 for x in (max_age,max_gap)):
        raise ValueError("time limits must be finite and positive")
    episode_review=ShiftEpisodes(max_age,max_gap)
    counts=collections.Counter()
    req=collections.Counter()
    clutch=collections.Counter()
    agreement=collections.Counter()
    ack=collections.Counter()
    changes=[]
    gear_counts={"218":collections.Counter(),"418":collections.Counter()}
    target_counts={"218":collections.Counter(),"418":collections.Counter()}
    temp_count=temp_missing=0
    temp_min=temp_max=None
    first_time=None
    last_gear={}
    pending={}
    last_request=None
    last_toggle=None
    toggle_changes=toggle_gaps=0
    last_time=None
    for t,row,where in rows:
        if not math.isfinite(t) or t<0 or (last_time is not None and t<last_time):
            raise ValueError(f"{where}: reversed or invalid timestamps")
        last_time=t
        cid=row["can_id"]
        if cid not in ("212","218","418"):
            if cid not in ("308","312","608"):raise ValueError(f"{where}: unknown CAN ID")
            continue
        if not re.fullmatch(r"[0-9A-Fa-f]{16}",row["data_hex"]):
            raise ValueError(f"{where}: expected classic eight-byte data")
        b=bytes.fromhex(row["data_hex"])
        counts[cid]+=1
        if first_time is None:first_time=t
        if cid=="212":
            a=parse_uint(row["egs_ack_bit"],1,where)
            e=parse_uint(row["egs_enable_bit"],1,where)
            if (a,e)!=((b[6]>>6)&1,(b[6]>>5)&1):
                raise ValueError(f"{where}: inconsistent acknowledgement flags")
            if last_request is None or t-last_request[0]>max_age:
                ack["no_fresh_preceding_request"]+=1
            else:
                ack[f"{last_request[1]}_ack{a}_enable{e}"]+=1
                last_request=None  # pair each request at most once
            continue
        target=parse_uint(row["target_gear_raw"],15,where)
        actual=parse_uint(row["actual_gear_raw"],15,where)
        shift=parse_uint(row["shift_bit_candidate"],1,where)
        gear_byte=b[2] if cid=="218" else b[4]
        if (target,actual)!=(gear_byte>>4,gear_byte&15) or shift!=bool(b[3]&(2 if cid=="218" else 0x20)):
            raise ValueError(f"{where}: inconsistent gear/shift fields")
        gear_counts[cid][GEARS.get(actual,"unmapped")]+=1
        target_counts[cid][GEARS.get(target,"unmapped")]+=1
        if cid=="418":
            # Use the raw byte, not a possibly altered derived CSV field.
            # FF is unavailable; this is a comparative scale candidate.
            if b[2]==255:temp_missing+=1
            else:
                value=b[2]-50
                temp_count+=1
                temp_min=value if temp_min is None else min(temp_min,value)
                temp_max=value if temp_max is None else max(temp_max,value)
        if cid=="218":
            state=row["egs_request_state"]
            parity=parse_uint(row["egs_parity_ok"],1,where)
            toggle=parse_uint(row["egs_toggle"],1,where)
            if state not in STATES:raise ValueError(f"{where}: invalid request state")
            w=int.from_bytes(b[:2],"big")
            v=w&0x1fff
            mn,mx=bool(w&0x4000),bool(w&0x2000)
            ok=((w.bit_count()+((b[5]>>7)&1))%2)==0
            expected=("none" if not (mn or mx) else "bad_parity" if not ok else
                      "unavailable" if v==0x1fff else "conflict" if mn and mx else
                      "ceiling" if v==0x1ffe else "min" if mn else "max")
            if parity!=ok or toggle!=bool(w&0x8000) or state!=expected:
                raise ValueError(f"{where}: inconsistent request fields")
            req[state]+=1
            mask=parse_uint(row["clutch_ecu_state_hex"],255,where,16)
            mapping={0x20:0x10,0x40:1,0x80:4,0xa0:8,0xc0:2}
            if mask!=mapping.get(b[3]&0xe0,0x80):
                raise ValueError(f"{where}: inconsistent clutch state")
            clutch[f"{mask:02X}"]+=1
            # Only describe observed toggle changes; don't infer acceptance.
            if last_toggle is not None:
                if t-last_toggle[0]>max_gap:toggle_gaps+=1
                elif toggle!=last_toggle[1]:toggle_changes+=1
            last_toggle=(t,toggle)
            last_request=(t,state) if state in ("min","max") else None
        episode_review.feed(t,cid,target,actual,shift,mask if cid=="218" else None)
        # A noncandidate gear code or excessive gap breaks continuity.
        if actual not in GEARS:
            last_gear.pop(cid,None)
        else:
            prev=last_gear.get(cid)
            if prev is not None and 0<t-prev[0]<=max_gap and actual!=prev[1]:
                changes.append({"time_s":t,"source":cid,"from_raw":prev[1],"to_raw":actual,
                                "from_candidate":GEARS[prev[1]],"to_candidate":GEARS[actual],
                                "shift_bit_candidate":bool(shift),
                                "status":"observed_gear_code_change_not_shift_completion"})
            last_gear[cid]=(t,actual)
        # Compare nearest available successive observations once, no future borrowing.
        pending[cid]=(t,target,actual)
        other="418" if cid=="218" else "218"
        if other in pending:
            a=pending.pop(cid);brow=pending.pop(other)
            if abs(a[0]-brow[0])>max_age:
                agreement["stale_pair"]+=1
            elif any(x not in GEARS for x in (a[1],a[2],brow[1],brow[2])):
                agreement["unavailable_or_unmapped"]+=1
            else:
                agreement["both_agree" if a[1:]==brow[1:] else
                          "actual_agrees_target_differs" if a[2]==brow[2] else "actual_differs"]+=1
    return {"assessment":"static_candidate_evidence_not_vehicle_certification",
            "vehicle_validated":False,"frame_counts":dict(counts),
            "request_states":dict(req),"clutch_ecu_state_counts":dict(clutch),
            "gear_pair_comparison":dict(agreement),"response_bit_observations":dict(ack),
            "actual_gear_candidate_counts":{k:dict(v) for k,v in gear_counts.items()},
            "target_gear_candidate_counts":{k:dict(v) for k,v in target_counts.items()},
            "gearbox_temperature_candidate":{"source":"418","samples":temp_count,"unavailable":temp_missing,
                                             "minimum_c":temp_min,"maximum_c":temp_max},
            "first_shift_frame_time_s":first_time,
            "toggle_changes_within_gap":toggle_changes,"toggle_gap_count":toggle_gaps,
            "gear_code_changes":changes,"max_age_s":max_age,"max_gap_s":max_gap,
            "paired_gear_episodes":episode_review.finish()}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("replay",type=Path)
    parser.add_argument("--max-age-s",type=float,required=True)
    parser.add_argument("--max-gap-s",type=float,required=True)
    args=parser.parse_args()
    try:
        report=analyze(read_rows(args.replay,COLUMNS),args.max_age_s,args.max_gap_s)
        print(json.dumps(report,indent=2,allow_nan=False))
        return 0 if all(report["frame_counts"].get(c,0) for c in ("212","218","418")) else 1
    except (OSError,ValueError,TypeError) as exc:
        print(f"shift review error: {exc}",file=sys.stderr)
        return 2

if __name__=="__main__":
    sys.exit(main())

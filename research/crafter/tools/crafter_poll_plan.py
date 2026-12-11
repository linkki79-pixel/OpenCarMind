#!/usr/bin/env python3
"""Offline cadence planning using a successful V14 BA/5176 capture.

No transport access, vehicle commands, new channel timing or live scheduler
activation. Prompt times are observed host timings, not wire deadlines.
The envelope is the maximum OBSERVED time plus a chosen model margin;
it is not a guaranteed bound on future adapter/ECU behavior.
"""
import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
from statistics import fmean

from crafter_collect_store import GROUP_IDS
from crafter_collect_analytics import review_archive
from crafter_dpf_group import decode_response, group_request, STATIC_ONLY_GROUPS

# Preserve the existing V14/R01 timing policy; prioritize existing group
# 67 (RPM, speed, coolant) immediately before group 15 (fuel).
CORE = (67, 15)
AUX = (1, 69, 70, 73, 75, 68, 7, 3, 41, 22, 24, 4, 8, 11, 27, 46)
CHECK_INTERVAL_US = 400000
TARGET_FUEL_PERIOD_US = 1000000
# Explicitly separated diagnostic blocks. Never claim training continuity
# across these blocks, even when a particular observed gap happens to fit.
CORE_BLOCK_ROUNDS = 10
SLOW_BLOCKS = ((1,3,7,41), (69,70,73,75,68), (4,8,11,22,24),
               (27,46))
CMD = re.compile(r"^OCM_RAW_CMD cmd=(\S+) reply=(.*?) first_read_us=(-?\d+) "
                 r"last_line_us=(-?\d+) last_data_us=(-?\d+) prompt_us=(-?\d+) wire=0\r?$", re.M | re.S)
READ = re.compile(r"1([0-9A-F])000221([0-9A-F]{2})")
ACK = re.compile(r"B[0-9A-F]")


@dataclass(frozen=True)
class Timing:
    read_us: int
    ack_us: int


def frame(line):
    if not re.fullmatch(r"3CA[1-8][0-9A-F]+", line):
        raise ValueError("unexpected CAN reply layout")
    dlc = int(line[3], 16)
    data = bytes.fromhex(line[4:])
    if len(data) != dlc:
        raise ValueError("wrong DLC")
    return data


def parse_timings(text, payloads):
    """Match complete requests, response bytes, ACKs and A3 confirmations.

    Only the original accepted 13-group V14 sequence is admitted, not
    partially successful traces or timing values from a synthetic record.
    Payloads must already be bound to the accepted archive by the caller.
    """
    if set(payloads) != set(GROUP_IDS):
        raise ValueError("expected original 13-group capture")
    rows = [(m[1], m[2], *map(int, m.groups()[2:])) for m in CMD.finditer(text)]
    reads = [i for i, row in enumerate(rows) if READ.fullmatch(row[0])]
    if len(reads) != len(GROUP_IDS) or reads[0] == 0:
        raise ValueError("incomplete or duplicated timing capture")
    start = reads[0] - 1
    end = reads[-1] + 2
    if end > len(rows) or rows[start][0] != "A3":
        raise ValueError("missing initial check or terminal ACK")
    segment = rows[start:end]
    out = {}
    probes = []
    pos = 0
    expected_seq = None
    expected_rx = None
    for group in GROUP_IDS:
        if pos < len(segment) and segment[pos][0] == "A3":
            _, reply, first, last, data_last, prompt = segment[pos]
            if (reply != "3CA6A10F8AFF4AFF" or not 0 <= first <= last <= prompt <= 500000
                    or data_last != -1):
                raise ValueError("unqualified A3 timing")
            probes.append(prompt)
            pos += 1
        if pos + 1 >= len(segment):
            raise ValueError("missing request/ack timing")
        cmd, reply, first, last, data_last, prompt = segment[pos]
        m = READ.fullmatch(cmd)
        if not m or int(m[2], 16) != group or not 0 <= first <= data_last == last <= prompt <= 1500000:
            raise ValueError("wrong request or timestamps")
        if first > 100000 or prompt-data_last >= 120000:
            raise ValueError("outside existing host ACK guard")
        seq = int(m[1], 16)
        if expected_seq is not None and seq != expected_seq:
            raise ValueError("request sequence mismatch")
        expected_seq = (seq+1) & 15
        frames = [frame(x) for x in reply.splitlines()]
        if len(frames) != 5 or frames[0] != bytes((0xB0 | expected_seq,)):
            raise ValueError("missing request ACK or data frames")
        data = frames[1:]
        rx = data[0][0] & 15
        if expected_rx is not None and rx != expected_rx:
            raise ValueError("response sequence mismatch")
        for i, f in enumerate(data):
            if len(f) != 8 or f[0] != ((0x10 if i == 3 else 0x20) | ((rx+i)&15)):
                raise ValueError("response frame layout mismatch")
        if data[0][1:3] != b"\x00\x1a":
            raise ValueError("response length mismatch")
        app = data[0][3:] + b"".join(f[1:] for f in data[1:])
        if app != bytes((0x61,group))+payloads[group]:
            raise ValueError("timing/raw payload mismatch")
        decode_response(group_request(group), app)
        expected_rx = (rx+4)&15
        ack, ack_reply, af, al, ad, ap = segment[pos+1]
        if (not ACK.fullmatch(ack) or int(ack[1],16)!=expected_rx or ack_reply != "NO DATA"
                or not 0 <= af <= al <= ap <= 1500000 or ad != -1):
            raise ValueError("missing or incorrect terminal ACK timing")
        out[group] = Timing(prompt,ap)
        pos += 2
    if pos != len(segment) or not probes:
        raise ValueError("extra timing commands or no channel checks")
    return out,probes


def load_timing(archive, log):
    r = review_archive(archive,log)
    if r["mode"] != "all_idle" or r["simulated"]:
        raise ValueError("successful actual idle capture required")
    text = Path(log).read_bytes()
    archived = Path(archive).read_bytes()
    if (hashlib.sha256(text).hexdigest()!=r["log_sha256"] or
            hashlib.sha256(archived).hexdigest()!=r["archive_sha256"]):
        raise ValueError("capture changed during review")
    payloads = {g["group"]:bytes.fromhex(g["response_hex"])[2:]
                for g in json.loads(archived)["groups"]}
    costs, probes = parse_timings(text.decode("utf-8"),payloads)
    return costs,probes,r["log_sha256"]


@dataclass
class Clock:
    now: int = 0
    last_check: int | None = None
    probes: int = 0

    def copy(self):
        return Clock(self.now,self.last_check,self.probes)


def advance(clock, group, costs, probe_us, margin_us, envelope):
    """Project the existing 400ms proactive-check decision at each boundary."""
    if group not in GROUP_IDS and group not in STATIC_ONLY_GROUPS:
        raise ValueError("group has no candidate layout")
    if clock.last_check is None or clock.now-clock.last_check>=CHECK_INTERVAL_US:
        clock.last_check = clock.now
        clock.now += probe_us+margin_us
        clock.probes += 1
    duration = envelope if group not in costs else costs[group]
    clock.now += duration.read_us+duration.ack_us+2*margin_us
    return clock.now


def summarize(events, clock, skips, margin, timing_mode, barriers=()):
    stamps = {}
    ages = []
    latest67 = None
    for group,t in events:
        stamps.setdefault(group,[]).append(t)
        if group==67:latest67=t
        if group==15 and latest67 is not None:ages.append(t-latest67)
    periods = [b-a for a,b in zip(stamps[15],stamps[15][1:])]
    return {
        "timing_mode":timing_mode, "simulated_only":True,
        "duration_us":clock.now, "group_reads":len(events),
        "fuel_reads":len(stamps[15]),
        "fuel_period_mean_ms":fmean(periods)/1000 if periods else None,
        "fuel_period_max_ms":max(periods)/1000 if periods else None,
        "fuel_periods_within_1s":sum(x<=TARGET_FUEL_PERIOD_US for x in periods),
        "fuel_periods":len(periods),
        "speed_coolant_age_at_fuel_max_ms":max(ages)/1000 if ages else None,
        "proactive_checks":clock.probes, "auxiliary_skips":skips,
        "group_counts":{str(g):len(v) for g,v in stamps.items()},
        "max_group_gap_ms":{str(g):max(b-a for a,b in zip(v,v[1:]))/1000 if len(v)>1 else None
                            for g,v in stamps.items()},
        "static_only_reads":sum(g in STATIC_ONLY_GROUPS for g,_ in events),
        "planned_groups_missing":sorted((set(GROUP_IDS)|STATIC_ONLY_GROUPS)-set(stamps)),
        "explicit_slow_block_barriers":len(barriers),
        "slow_blocks":list(barriers),
        "extra_margin_per_command_us":margin,
        "rev_training_ready":False,
    }


def plan(costs, probes, *, cycles=60, margin_us=10000, timing_mode="per_group"):
    """Compare fixed plans and an optional budgeted auxiliary scheduler.

    Model time costs only. Reusing the fastest observed timings is not
    evidence that a continuous session will succeed. Every auxiliary read
    requires separate physical acceptance, even if it fits this budget.
    """
    if (set(costs)!=set(GROUP_IDS) or not probes or type(cycles)is not int or
            not 2<=cycles<=1000 or type(margin_us)is not int or not 0<=margin_us<=50000
            or timing_mode not in ("per_group","observed_envelope")
            or any(type(x)is not int or not 0<x<=500000 for x in probes)
            or any(not isinstance(v,Timing) or not 0<v.read_us<=1500000 or
                   not 0<v.ack_us<=1500000 for v in costs.values())):
        raise ValueError("invalid bounded planning inputs")
    envelope=Timing(max(v.read_us for v in costs.values()),max(v.ack_us for v in costs.values()))
    use=costs if timing_mode=="per_group" else {g:envelope for g in costs}
    probe=max(probes)
    result={}
    for name,sequence in (("original_13",GROUP_IDS),("core_pair",CORE),("core_triple",(67,1,15)),
                          ("budgeted_auxiliary",CORE),("separated_slow_blocks",CORE)):
        clock=Clock();events=[];aux_index=skips=0;barriers=[]
        def read(g):
            events.append((g,advance(clock,g,use,probe,margin_us,envelope)))
        for k in range(cycles):
            for g in sequence:read(g)
            if name=="budgeted_auxiliary" and k+1<cycles:
                # Model lookahead only; no real commands. Keep fuel priority
                # by inserting at most one auxiliary if next core pair fits.
                candidate=AUX[aux_index%len(AUX)]
                projected=clock.copy()
                advance(projected,candidate,use,probe,margin_us,envelope)
                for g in CORE:advance(projected,g,use,probe,margin_us,envelope)
                if projected.now-clock.now<=TARGET_FUEL_PERIOD_US:
                    read(candidate);aux_index+=1
                else:
                    skips+=1
            if (name=="separated_slow_blocks" and (k+1)%CORE_BLOCK_ROUNDS==0
                    and k+1<cycles):
                # If auxiliary reads cannot fit the 1s budget, acquire
                # them in explicit separate diagnostic phases. The next
                # core block begins a new feature window; no stale bridge.
                groups=SLOW_BLOCKS[aux_index%len(SLOW_BLOCKS)]
                start=clock.now
                for g in groups:read(g)
                barriers.append({"start_us":start,"end_us":clock.now,
                                 "groups":list(groups),"reset_learning_window":True})
                aux_index+=1
        result[name]=summarize(events,clock,skips,margin_us,timing_mode,barriers)
        if name=="budgeted_auxiliary":
            result[name]["auxiliary_complete"]=not result[name]["planned_groups_missing"]
            result[name]["auxiliary_budget_blocked"]=skips>0
        if name=="separated_slow_blocks":
            # Even within core blocks the original learner's semantic
            # input contract is not met; only timing feasibility is reported.
            result[name]["training_continuity_across_slow_blocks"]=False
    return result


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive",type=Path)
    p.add_argument("log",type=Path)
    p.add_argument("--cycles",type=int,default=60)
    p.add_argument("--margin-us",type=int,default=10000)
    args=p.parse_args()
    costs,probes,sha=load_timing(args.archive,args.log)
    result={
        "profile":"074906032BA/5176","source_log_sha256":sha,
        "observed_group_timings_us":{str(g):{"read":v.read_us,"ack":v.ack_us} for g,v in costs.items()},
        "observed_proactive_timings_us":probes,
        "observed_prompt_sum_ms":(sum(v.read_us+v.ack_us for v in costs.values())+sum(probes))/1000,
        "plans":plan(costs,probes,cycles=args.cycles,margin_us=args.margin_us),
        "observed_envelope_plans":plan(costs,probes,cycles=args.cycles,margin_us=args.margin_us,
                                       timing_mode="observed_envelope"),
        "physical_timing_validated":False,"live_scheduler_enabled":False,
        "remaining_rev_blockers":["no_exact_calculated_load_group","no_qualified_synchronized_ordinary_feature_stream",
                                 "physical_units_unvalidated","no_continuous_vehicle_acceptance"],
    }
    print(json.dumps(result,indent=2,allow_nan=False))


if __name__=="__main__":
    main()

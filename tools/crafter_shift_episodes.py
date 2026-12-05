"""Conservative, offline cross-source gear observation episodes.

Two matched CAN sources are corroboration of code observations only, not
independent measurements of shaft/clutch movement or a completed shift.
"""
from collections import Counter

GEARS = {0, 1, 2, 3, 4, 5, 6, 11}


class ShiftEpisodes:
    def __init__(self, max_age, max_gap):
        self.max_age = max_age
        self.max_gap = max_gap
        self.pending = {}
        self.last_source = {}
        self.counts = Counter()
        self.stable = None
        self.stable_count = 0
        self.active = None
        self.events = []

    def close(self, reason):
        if self.active is not None:
            self.active["end_reason"] = reason
            self.active["physical_shift_completed"] = None
            self.active["observed_span_s"] = (
                self.active["last_pair_s"] - self.active["first_divergent_pair_s"])
            self.events.append(self.active)
            self.counts[reason] += 1
        self.active = None
        self.stable = None
        self.stable_count = 0

    def barrier(self, reason):
        self.counts["barrier_" + reason] += 1
        self.close(reason)
        self.pending.clear()

    def feed(self, t, cid, target, actual, shift, clutch=None):
        # No reuse, even if a duplicate row has identical data. A skipped
        # unpaired frame might hide a contradiction in the episode.
        previous = self.last_source.get(cid)
        self.last_source[cid] = t
        if previous is not None:
            if t <= previous:
                self.barrier("duplicate_source_time")
                return
            if t - previous > self.max_gap:
                self.barrier("source_gap")
        if cid in self.pending:
            self.barrier("unpaired_replaced")
        if target not in GEARS or actual not in GEARS:
            self.barrier("unmapped_gear")
            return
        self.pending[cid] = (t, target, actual, shift, clutch)
        if len(self.pending) < 2:
            return
        a, b = self.pending["218"], self.pending["418"]
        self.pending.clear()
        if abs(a[0] - b[0]) > self.max_age:
            self.barrier("stale_pair")
            return
        if a[1:3] != b[1:3]:
            self.barrier("source_disagreement")
            return
        self.counts["agreed_pairs"] += 1
        pair = dict(time_s=max(a[0], b[0]), skew_s=abs(a[0]-b[0]),
                    target=a[1], actual=a[2], shift_218=bool(a[3]),
                    shift_418=bool(b[3]), clutch_218=a[4])
        self.observe(pair)

    def settle(self, gear):
        if self.stable == gear:
            self.stable_count += 1
        else:
            self.stable = gear
            self.stable_count = 1

    def observe(self, p):
        t, target, actual = p["time_s"], p["target"], p["actual"]
        if self.active is None:
            if target == actual:
                self.settle(actual)
                return
            # A first divergent observation needs a corroborated, settled
            # origin. Neutral may be a transient code, not shaft movement.
            if self.stable_count < 2 or actual not in (self.stable, 0) or target == self.stable:
                self.counts["divergence_without_origin"] += 1
                self.stable = None
                self.stable_count = 0
                return
            self.active = dict(from_raw=self.stable, target_raw=target,
                               first_divergent_pair_s=t, last_pair_s=t,
                               first_target_agreement_s=None, confirmed_agreement_s=None,
                               observed_divergence_to_agreement_s=None,
                               matched_pairs=0, divergent_pairs=0,
                               shift_bit_218_pairs=0, shift_bit_418_pairs=0,
                               clutch_ecu_state_counts={}, max_pair_skew_s=0.0)
            self.stable = None
            self.stable_count = 0
        e = self.active
        # Retargeting, unrelated actual code, or renewed divergence after
        # first settlement are not continuous evidence of the original run.
        if target != e["target_raw"]:
            self.close("target_changed")
        elif actual not in (e["from_raw"], 0, target):
            self.close("unexpected_actual")
        elif actual != target and e["first_target_agreement_s"] is not None:
            self.close("agreement_lost")
        if self.active is None:
            if target == actual:
                self.settle(actual)
            return
        e["last_pair_s"] = t
        e["matched_pairs"] += 1
        e["max_pair_skew_s"] = max(e["max_pair_skew_s"], p["skew_s"])
        e["shift_bit_218_pairs"] += int(p["shift_218"])
        e["shift_bit_418_pairs"] += int(p["shift_418"])
        k = f'{p["clutch_218"]:02X}'
        e["clutch_ecu_state_counts"][k] = e["clutch_ecu_state_counts"].get(k, 0) + 1
        if actual != target:
            e["divergent_pairs"] += 1
        elif e["first_target_agreement_s"] is None:
            e["first_target_agreement_s"] = t
            e["observed_divergence_to_agreement_s"] = t-e["first_divergent_pair_s"]
        else:
            e["confirmed_agreement_s"] = t
            self.close("repeated_target_agreement")
            # The two settled observations establish a possible next origin.
            self.stable, self.stable_count = target, 2

    def finish(self):
        if self.active is not None:
            self.close("capture_ended")
        if self.pending:
            self.counts["unpaired_capture_tail"] += len(self.pending)
        return {"assessment": "paired_gear_code_evidence_not_physical_shifts",
                "vehicle_validated": False, "physical_shift_count": None,
                "counts": dict(self.counts), "episodes": self.events}

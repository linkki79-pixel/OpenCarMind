"""Offline scheduler tests; synthetic timing rows, no vehicle I/O."""
import sys
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from crafter_collect_store import GROUP_IDS
from crafter_dpf_group import REPLY_LAYOUT, decode_response, group_request, STATIC_ONLY_GROUPS
from crafter_poll_plan import Timing,parse_timings,plan,advance,Clock,CORE

def fixture():
    # Model 13 known layouts using synthetic data and command timing.
    payloads={g:b"".join(bytes((0x25,0,0)) if x is None else bytes((*x,42))
                          for x in REPLY_LAYOUT[g]) for g in GROUP_IDS}
    def line(cmd,reply,f,l,d,p):
        return f"OCM_RAW_CMD cmd={cmd} reply={reply} first_read_us={f} last_line_us={l} last_data_us={d} prompt_us={p} wire=0\n"
    text=""
    tx=2
    rx=10
    for k,g in enumerate(GROUP_IDS):
        if k%2==0:
            text+=line("A3","3CA6A10F8AFF4AFF",43000,43000,-1,103600)
        app=bytes((0x61,g))+payloads[g]
        chunks=[b"\x00\x1a"+app[:5],app[5:12],app[12:19],app[19:26]]
        frames=[bytes((0xB0|((tx+1)&15),))]+[bytes(((0x10 if i==3 else 0x20)|((rx+i)&15),))+b for i,b in enumerate(chunks)]
        reply="\n".join(f"3CA{len(b)}{b.hex().upper()}" for b in frames)
        text+=line(f"1{tx:X}000221{g:02X}",reply,43000,104000,104000,163600)
        rx=(rx+4)&15
        text+=line(f"B{rx:X}","NO DATA",87700,87700,-1,87700)
        tx=(tx+1)&15
    return text,payloads


class PollPlanTests(unittest.TestCase):
    def test_strict_timing_replay(self):
        text,payloads=fixture()
        timing,probes=parse_timings(text,payloads)
        self.assertEqual(len(timing),13)
        self.assertEqual(len(probes),7)
        self.assertEqual(timing[15],Timing(163600,87700))

    def test_failures_do_not_become_costs(self):
        text,payloads=fixture()
        for bad in (text.replace("120002210F","1200022107",1),
                    text.replace("3CA1B3","3CA1B4",1),
                    text.replace("3CA82A","3CA82B",1),
                    text.replace("cmd=BE reply=NO DATA","cmd=BF reply=NO DATA",1),
                    text.replace("prompt_us=163600","prompt_us=300000",1),
                    text.replace("3CA6A10F8AFF4AFF","3CA6A10F8AFF32FF",1),
                    text[:-100]):
            with self.subTest(bad=bad[:100]),self.assertRaises(ValueError):
                parse_timings(bad,payloads)
        p=dict(payloads);p[15]=bytes(24)
        with self.assertRaises(ValueError):parse_timings(text,p)

    def test_core_and_auxiliary_fuel_priority(self):
        timing,probes=parse_timings(*fixture())
        result=plan(timing,probes,cycles=60)
        old,pair,three,aux=(result[k] for k in ("original_13","core_pair","core_triple","budgeted_auxiliary"))
        self.assertGreater(old["fuel_period_mean_ms"],pair["fuel_period_mean_ms"])
        self.assertLess(pair["fuel_period_max_ms"],1000)
        self.assertLessEqual(aux["fuel_period_max_ms"],1000)
        # No margin: auxiliary reads can fit. Conservative margin:
        # skips are allowed and must be visible, not hidden as success.
        optimistic=plan(timing,probes,cycles=60,margin_us=0)["budgeted_auxiliary"]
        self.assertGreater(optimistic["group_reads"],pair["group_reads"])
        self.assertLessEqual(optimistic["fuel_period_max_ms"],1000)
        self.assertGreater(three["group_reads"],pair["group_reads"])
        self.assertEqual(aux["group_reads"],2*60+59-aux["auxiliary_skips"])
        self.assertEqual(aux["auxiliary_budget_blocked"],aux["auxiliary_skips"]>0)
        self.assertEqual(aux["auxiliary_complete"],not aux["planned_groups_missing"])
        phased=result["separated_slow_blocks"]
        self.assertEqual(phased["explicit_slow_block_barriers"],5)
        self.assertFalse(phased["training_continuity_across_slow_blocks"])
        self.assertTrue(all(x["reset_learning_window"] for x in phased["slow_blocks"]))
        self.assertEqual(phased["planned_groups_missing"],[])
        self.assertGreater(phased["fuel_period_max_ms"],1000)
        self.assertTrue(all(x["simulated_only"] and not x["rev_training_ready"] for x in result.values()))
        self.assertEqual(set(pair["group_counts"]),{"67","15"})

    def test_a3_policy_and_unknown_group_cost(self):
        timing,probes=parse_timings(*fixture());c=Clock()
        cost=Timing(180000,100000)
        t=advance(c,7,timing,max(probes),10000,cost)
        self.assertEqual(t,113600+300000)
        self.assertEqual(c.probes,1)
        advance(c,15,timing,max(probes),10000,cost)
        self.assertEqual(c.probes,2)
        with self.assertRaises(ValueError):
            advance(c,127,timing,max(probes),0,cost)

    def test_stress_envelope_skips_aux_when_budget_unavailable(self):
        timing={g:Timing(200000,120000) for g in GROUP_IDS}
        r=plan(timing,[110000],cycles=40,margin_us=10000,timing_mode="observed_envelope")
        self.assertGreater(r["budgeted_auxiliary"]["auxiliary_skips"],0)
        self.assertEqual(r["budgeted_auxiliary"]["fuel_reads"],40)
        self.assertLessEqual(r["budgeted_auxiliary"]["fuel_period_max_ms"],1000)
        for kwargs in ({"cycles":1},{"cycles":1001},{"margin_us":-1},{"timing_mode":"invented"}):
            with self.assertRaises(ValueError):plan(timing,[110000],**kwargs)


if __name__=="__main__":
    unittest.main()

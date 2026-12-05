"""Synthetic VCDS export tests. No private vehicle data are fixtures."""
import csv
import io
import sys
import unittest
from decimal import Decimal as D
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
import crafter_vcds_review as v


def encode(rows):
    s=io.StringIO(newline="")
    csv.writer(s).writerows(rows)
    return s.getvalue().encode()


def export(rows):
    return encode([
        ["VCDS Version: synthetic"],
        ["074 906 032 BA","","R5 synthetic 5176"],
        [],
        ["","Group A:","'003","","","","Group B:","'011","","","","Group C:","'022"],
        v.LABELS,
        ["","TIME","","","","","TIME","","","","","TIME","(G28)","(specified)","(actual)","Control Valve"],
        v.UNITS,
        *rows,
    ])


def sample(t=1):
    return ["",str(t),"2100","500","510","74.6",str(t-.2),"2100","1224.0","1326.0","45.0",
            str(t-.1),"2100","690.0","759.0","54.1"]


class VcdsReviewTest(unittest.TestCase):
    def test_known_scales_and_ba_inverse(self):
        report=v.analyze(export([sample(),sample(1.5)]))
        self.assertEqual(report["compatible_rows"],2)
        self.assertFalse(report["physical_accuracy_verified"])
        self.assertFalse(report["wire_reply_verified"])
        self.assertFalse(report["calid_verified"])
        f=report["segments"][0]["fields"]
        self.assertEqual(f["011.boost_target"]["inferred_code_min"],120)
        self.assertEqual(f["022.rail_actual"]["inferred_code_min"],110)
        self.assertEqual(f["022.rail_actual"]["ba_inverse_comparison"]["bounded_codes"],2)
        self.assertNotIn("ba_inverse_comparison",f["003.rpm"])
        self.assertGreater(f["011.boost_target"]["ba_inverse_comparison"]["mean_signed_center_minus_display"],0)
        self.assertLess(f["022.rail_actual"]["ba_inverse_comparison"]["mean_signed_center_minus_display"],0)

    def test_segment_quarantine_without_remapping(self):
        wrong=sample(10)
        wrong[9]="244.0"    # alternate 2.44 grid, not 10.2
        wrong[14]="1224.0"  # alternate 10.2 grid, not 6.9
        report=v.analyze(export([sample(),sample(1.5),wrong,sample(10.5)]))
        self.assertEqual((report["compatible_rows"],report["quarantined_rows"]),(2,2))
        seg=report["segments"][1]
        self.assertEqual(seg["status"],"quarantined_layout_or_missing")
        self.assertEqual(seg["fields"]["011.boost_actual"]["alternate_grid_matches"],1)
        self.assertNotIn("ba_inverse_comparison",seg["fields"]["022.rail_actual"])
        self.assertFalse(report["automatic_remapping"])

    def test_missing_and_clipping(self):
        missing=sample(1.5)
        missing[4]=" "
        r=v.analyze(export([sample(),missing]))
        self.assertEqual(r["compatible_rows"],0)
        self.assertEqual(r["segments"][0]["fields"]["003.maf_actual"]["missing"],1)
        clipped=sample()
        clipped[9]="2601.0"
        r=v.analyze(export([clipped]))
        f=r["segments"][0]["fields"]["011.boost_actual"]
        self.assertEqual(f["clipped_code_count"],1)
        self.assertEqual(f["ba_inverse_comparison"]["bounded_codes"],0)
        self.assertIsNone(f["ba_inverse_comparison"]["max_abs_center_minus_display"])

    def test_schema_identity_clock_and_finite_values(self):
        for raw in (export([sample()]).replace(b"032 BA",b"032 BB"),
                    export([sample()]).replace(b"synthetic 5176",b"synthetic 5194"),
                    export([sample()]).replace(b"mbar",b"bar"),
                    export([sample(2),sample(1)]),
                    export([sample()]).replace(b"2100",b"NaN"),
                    export([sample()]).replace(b"2100",b"Infinity"),
                    export([sample()]).replace(b"2100",b"1e100")):
            with self.subTest(raw=raw[-80:]),self.assertRaises(ValueError):
                v.analyze(raw)
        with self.assertRaises(ValueError):
            v.analyze(export([sample()]),D("NaN"))

    def test_normalized_pull_stays_separate(self):
        h=["ts",*[name for name,_ in v.SECONDARY_FIELDS]]
        a=["21.32.18.138","2100","500","510","1224.0","1326.0","690.0","759.0"]
        b=list(a);b[0]="21.32.18.395"
        r=v.analyze_secondary(encode([h,a,b]))
        self.assertEqual(r["compatible_rows"],2)
        self.assertEqual(r["segments"][0]["fields"]["rpm"]["unique_inferred_codes"],1)
        self.assertIsNone(r["ecu_header"])
        self.assertFalse(r["independent_drive_verified"])
        with self.assertRaises(ValueError):
            v.analyze_secondary(encode([h,b,a]))
        b[0]="21.32.22.395";b[5]="244.0"
        r=v.analyze_secondary(encode([h,a,b]))
        self.assertEqual((r["compatible_rows"],r["quarantined_rows"]),(1,1))

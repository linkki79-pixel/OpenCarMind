"""Host replay and SQLite durability tests. No vehicle I/O."""
import ctypes
import os
import sqlite3
from contextlib import closing
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from crafter_collect_store import Journal, RecordError, parse_record, HEADER, ROUND_SIZE

LIB = os.environ.get("OCM_COLLECT_REPLAY_LIB")
SINK = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)


def replay(scenario, run, callback):
    if not LIB:
        raise RuntimeError("set OCM_COLLECT_REPLAY_LIB to host replay library")
    fn = ctypes.CDLL(LIB).ocm_collect_replay_host
    fn.argtypes = [ctypes.c_uint, ctypes.c_uint64, SINK, ctypes.c_void_p]
    fn.restype = ctypes.c_int
    errors = []

    @SINK
    def sink(_, data, size):
        try:
            return callback(ctypes.string_at(data, size))
        except BaseException as e:
            errors.append(e)
            return False

    rc = fn(scenario, run, sink, None)
    if errors:
        raise errors[0]
    if rc:
        raise AssertionError(f"replay {scenario}: C supervisor assertion {rc}")


def rewrite(record, offset, data):
    b = bytearray(record)
    b[offset:offset + len(data)] = data
    b[-4:] = struct.pack("<I", zlib.crc32(b[:-4]))
    return bytes(b)


class JournalTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="collect-r02-")
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "measurements.sqlite3"

    def record_pair(self, run=1):
        records = []
        replay(0, run, lambda b: records.append(b) or True)
        self.assertEqual(len(records), 2)
        return records

    def test_reconnect_and_durable_storage(self):
        with Journal(self.path) as j:
            def sink(b):
                j.append(b)
                return True
            replay(0, 100, sink)
            self.assertEqual(j.summary(), [{"simulated": True, "batches": 2, "rounds": 6, "groups": 78}])
        with Journal(self.path) as j:
            self.assertEqual(j.db.execute("PRAGMA integrity_check").fetchone(), ("ok",))
            self.assertEqual(j.db.execute("SELECT batch,epoch FROM batches ORDER BY batch").fetchall(), [(1, 1), (2, 2)])
            self.assertEqual(j.db.execute("SELECT count(*) FROM samples").fetchone()[0], 78)
            self.assertEqual(j.db.execute("SELECT DISTINCT profile FROM batches").fetchall(), [("074906032BA/5176",)])
            raw = j.db.execute("SELECT raw FROM samples WHERE batch=1 AND round=1 AND group_id=15").fetchone()[0]
            self.assertEqual(raw.hex(), "016930347a2a231409347a2a250000250000250000250000")

    def test_supervisor_fault_matrix(self):
        expected = {1: 0, 2: 0, 3: 1, 4: 1, 5: 0, 6: 1, 7: 0, 8: 0, 9: 2,
                    10: 0, 11: 2, 12: 0, 13: 0, 14: 1, 15: 2, 16: 0, 17: 0, 18: 0}
        with Journal(self.path) as j:
            for scenario, batches in expected.items():
                with self.subTest(scenario=scenario):
                    def sink(b):
                        if scenario == 5:
                            return False
                        j.append(b)
                        return True
                    run = 1000 + scenario
                    replay(scenario, run, sink)
                    self.assertEqual(j.db.execute("SELECT count(*) FROM batches WHERE run_id=?", (f"{run:016x}",)).fetchone()[0], batches)
            self.assertEqual(j.db.execute("SELECT count(*) FROM samples").fetchone()[0], sum(expected.values()) * 39)
            self.assertEqual(j.db.execute("PRAGMA integrity_check").fetchone(), ("ok",))

    def test_duplicate_and_conflict(self):
        a, b = self.record_pair()
        with Journal(self.path) as j:
            self.assertTrue(j.append(a))
            self.assertFalse(j.append(a))
            conflict = rewrite(a, 24, struct.pack("<Q", parse_record(a)["completed_ms"] + 1))
            with self.assertRaises(RecordError):
                j.append(conflict)
            self.assertTrue(j.append(b))
            self.assertFalse(j.append(b))
            self.assertEqual(j.db.execute("SELECT count(*) FROM samples").fetchone()[0], 78)

    def test_truncation_and_crc(self):
        a, _ = self.record_pair()
        for data in (a[:-1], a + b"\0", a[:100], b"", a[:100] + bytes([a[100] ^ 1]) + a[101:]):
            with self.subTest(length=len(data)):
                with self.assertRaises(RecordError):
                    parse_record(data)

    def test_wrong_layout_group_timestamp_and_provenance(self):
        a, _ = self.record_pair()
        sample = HEADER.size + 16
        for offset, value in ((sample, b"\x16"), (sample + 9, b"\xff"),
                              (sample + 11, b"\x00"), (sample + 1, b"\0" * 8),
                              (4, b"\x02"), (5, b"\x00"), (6, b"\x01")):
            with self.subTest(offset=offset):
                with self.assertRaises(RecordError):
                    parse_record(rewrite(a, offset, value))
        live = rewrite(a, 4, b"\x00")
        self.assertFalse(parse_record(live)["simulated"])
        with Journal(self.path) as j:
            with self.assertRaises(RecordError):
                j.append(live)
            self.assertEqual(j.summary(), [])

    def test_order_epoch_clock_and_simulation_isolation(self):
        a, b = self.record_pair()
        with Journal(self.path, allow_live=True) as j:
            with self.assertRaises(RecordError):
                j.append(b)
            j.append(a)
            for record in (rewrite(b, 20, b"\0" * 4),
                           rewrite(b, 16, struct.pack("<I", 3)),
                           rewrite(b, 4, b"\x00")):
                with self.assertRaises(RecordError):
                    j.append(record)
            self.assertEqual(j.db.execute("SELECT count(*) FROM batches").fetchone()[0], 1)
            j.append(b)

    def test_disk_transaction_rollback_and_recovery(self):
        a, b = self.record_pair()
        with Journal(self.path) as j:
            j.append(a)
            j.db.execute("""CREATE TRIGGER simulate_disk_failure BEFORE INSERT ON samples
                WHEN NEW.batch=2 AND NEW.group_id=22 BEGIN SELECT RAISE(ABORT,'injected failure'); END""")
            with self.assertRaises(sqlite3.DatabaseError):
                j.append(b)
            self.assertEqual(j.db.execute("SELECT count(*) FROM batches").fetchone()[0], 1)
            self.assertEqual(j.db.execute("SELECT count(*) FROM samples").fetchone()[0], 39)
        with Journal(self.path) as j:
            j.db.execute("DROP TRIGGER simulate_disk_failure")
            self.assertTrue(j.append(b))
            self.assertEqual(j.db.execute("SELECT count(*) FROM samples").fetchone()[0], 78)

    def test_process_crash_during_transaction(self):
        a, b = self.record_pair(200)
        with Journal(self.path) as j:
            j.append(a)
        record_path = Path(self.tmp.name) / "second.ocg2"
        record_path.write_bytes(b)
        script = r'''
import os, sys
from pathlib import Path
sys.path.insert(0,sys.argv[1])
from crafter_collect_store import Journal
with Journal(sys.argv[2]) as j:
    j.db.create_function("crash_now",0,lambda:os._exit(77))
    j.db.execute("CREATE TRIGGER crash_test BEFORE INSERT ON samples WHEN NEW.batch=2 AND NEW.group_id=22 BEGIN SELECT crash_now(); END")
    j.append(Path(sys.argv[3]).read_bytes())
raise SystemExit(99)
'''
        child = subprocess.run(
            [sys.executable, "-B", "-c", script, str(Path(__file__).resolve().parents[1] / "tools"),
             str(self.path), str(record_path)], timeout=15, check=False,
        )
        self.assertEqual(child.returncode, 77)
        with Journal(self.path) as j:
            self.assertEqual(j.db.execute("PRAGMA integrity_check").fetchone(), ("ok",))
            self.assertEqual(j.db.execute("SELECT count(*) FROM batches").fetchone()[0], 1)
            self.assertEqual(j.db.execute("SELECT count(*) FROM samples").fetchone()[0], 39)
            j.db.execute("DROP TRIGGER crash_test")
            j.append(b)
            self.assertEqual(j.db.execute("SELECT count(*) FROM samples").fetchone()[0], 78)

    def test_real_storage_failure_stops_supervisor(self):
        with Journal(self.path) as j:
            j.db.execute("CREATE TRIGGER disk_fail BEFORE INSERT ON samples WHEN NEW.group_id=22 BEGIN SELECT RAISE(ABORT,'disk error'); END")
            failures = []
            def sink(record):
                try:
                    j.append(record)
                except sqlite3.DatabaseError as exc:
                    failures.append(str(exc))
                    return False
                return True
            replay(5, 333, sink)
            self.assertEqual(len(failures), 1)
            self.assertEqual(j.summary(), [])

    def test_unrelated_database_not_modified(self):
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("PRAGMA journal_mode=WAL")
            db.execute("CREATE TABLE unrelated (x INTEGER)")
        with self.assertRaises(RecordError):
            Journal(self.path)
        with closing(sqlite3.connect(self.path)) as db, db:
            self.assertEqual(db.execute("SELECT name FROM sqlite_master WHERE type='table'").fetchall(), [("unrelated",)])
            self.assertEqual(db.execute("PRAGMA journal_mode").fetchone(), ("wal",))

    def test_record_boundaries_and_all_groups(self):
        a, b = self.record_pair()
        r = parse_record(a)
        self.assertEqual(len(a), HEADER.size + 3 * ROUND_SIZE + 4)
        self.assertEqual(len(r["rounds"]), 3)
        self.assertEqual(parse_record(b)["epoch"], 2)
        self.assertEqual(len({s[0] for s in r["rounds"][0][3]}), 13)
        self.assertLess(r["rounds"][0][2], r["rounds"][2][2])


if __name__ == "__main__":
    unittest.main()

"""C framing + real SQLite + ACK pipe integration. No serial or vehicle I/O."""
import os
import sqlite3
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from crafter_collect_usb import Receiver
from crafter_collect_store import Journal, RecordError

EXE = os.environ.get("OCM_COLLECT_PIPE")


class USBTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="collect-r03-")
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "usb.sqlite3"

    def pipe(self, scenario, run, receive):
        if not EXE:
            raise RuntimeError("set OCM_COLLECT_PIPE")
        with subprocess.Popen([EXE, str(scenario), str(run)], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              text=True, bufsize=1) as p:
            try:
                for line in p.stdout:
                    reply = receive(line.strip())
                    if reply:
                        for cmd in reply.splitlines():
                            p.stdin.write(cmd + "\n")
                        p.stdin.flush()
                rc = p.wait(timeout=10)
                self.assertEqual(rc, 0, p.stderr.read())
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()

    def test_roundtrip(self):
        with Journal(self.path) as j:
            r = Receiver(j)
            self.pipe(0, 123, r.feed)
            r.finish()
            self.assertEqual(r.new_commits, 2)
            self.assertEqual(j.summary(), [{"simulated": True, "batches": 2, "rounds": 6, "groups": 78}])
        with Journal(self.path) as j:
            self.assertEqual(j.db.execute("PRAGMA integrity_check").fetchone(), ("ok",))

    def test_replay_duplicate(self):
        with Journal(self.path) as j:
            for expected in (2, 0):
                r = Receiver(j)
                self.pipe(0, 123, r.feed)
                r.finish()
                self.assertEqual(r.new_commits, expected)
            self.assertEqual(j.summary()[0]["groups"], 78)

    def test_stale_ack_ignored(self):
        with Journal(self.path) as j:
            r = Receiver(j)
            def receive(line):
                ack = r.feed(line)
                if ack:
                    return "CACK 0000000000000001 00000000\n" + ack
            self.pipe(0, 124, receive)
            r.finish()
            self.assertEqual(j.summary()[0]["groups"], 78)

    def test_disk_failure_nack(self):
        with Journal(self.path) as j:
            j.db.execute("CREATE TRIGGER fail_write BEFORE INSERT ON samples BEGIN SELECT RAISE(ABORT,'disk error'); END")
            r = Receiver(j)
            errors = []
            def receive(line):
                if line.startswith("OCM_COLLECT_SINK"):
                    self.assertTrue(line.endswith("committed=0"))
                    return None
                try:
                    return r.feed(line)
                except sqlite3.DatabaseError as e:
                    errors.append(str(e))
                    return r.abort()
            self.pipe(5, 125, receive)
            self.assertEqual(len(errors), 1)
            self.assertEqual(j.summary(), [])

    def test_corruption_nack(self):
        with Journal(self.path) as j:
            r = Receiver(j)
            corrupted = False
            def receive(line):
                nonlocal corrupted
                if line.startswith("OCM_COLLECT_SINK"):
                    self.assertTrue(line.endswith("committed=0"))
                    return None
                if not corrupted and line.startswith("OCM_COLLECT_CHUNK"):
                    line = line[:-1] + ("0" if line[-1] != "0" else "1")
                    corrupted = True
                try:
                    return r.feed(line)
                except RecordError:
                    return r.abort()
            self.pipe(5, 126, receive)
            self.assertTrue(corrupted)
            self.assertEqual(j.summary(), [])

    def test_missing_ack_does_not_duplicate(self):
        with Journal(self.path) as j:
            r = Receiver(j)
            def receive(line):
                if line.startswith("OCM_COLLECT_SINK"):
                    self.assertTrue(line.endswith("committed=0"))
                    return None
                ack = r.feed(line)
                return "STOP" if ack else None
            self.pipe(5, 127, receive)
            self.assertEqual(j.summary()[0]["groups"], 39)
            with self.assertRaises(RecordError):
                r.finish()

    def test_truncated_and_bad_offsets(self):
        with Journal(self.path) as j:
            r = Receiver(j)
            t = "0000000000000123"
            r.feed(f"OCM_COLLECT_BEGIN {t} 481 12345678")
            with self.assertRaises(RecordError):
                r.feed(f"OCM_COLLECT_CHUNK {t} 1 " + "00"*96)
            with self.assertRaises(RecordError):
                r.feed(f"OCM_COLLECT_END {t}")
            self.assertEqual(r.abort(), f"CNACK {t} 12345678")
            self.assertEqual(j.summary(), [])

    def test_invalid_framing(self):
        with Journal(self.path) as j:
            r = Receiver(j)
            for line in ("OCM_COLLECT_BEGIN garbage", "OCM_COLLECT_BEGIN 0000000000000000 481 12345678",
                         "OCM_COLLECT_BEGIN 0000000000000123 99999 12345678", "OCM_COLLECT_CHUNK broken",
                         "OCM_COLLECT_END 0000000000000123", "OCM_COLLECT_SINK token=0000000000000123 committed=1"):
                with self.subTest(line=line), self.assertRaises(RecordError):
                    r.feed(line)
            self.assertIsNone(r.feed("OCM_STATUS running=0"))
            self.assertEqual(j.summary(), [])


if __name__ == "__main__":
    unittest.main()

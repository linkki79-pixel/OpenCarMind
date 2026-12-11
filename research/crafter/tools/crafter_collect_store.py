#!/usr/bin/env python3
"""Durable local OpenCarMind BA/5176 collection journal (OCG2).

Offline/bench only. No serial, network, pairing or ECU commands. The
caller supplies a complete batch accepted after channel closure and
ordinary-OBD restoration. Simulated records are marked and cannot be
promoted to live measurements. Physical units remain uncalibrated.
"""
import argparse
import hashlib
import json
import sqlite3
import struct
import zlib
from datetime import datetime, timezone
from pathlib import Path

GROUP_IDS = (15, 1, 4, 8, 11, 22, 24, 67, 68, 69, 70, 73, 75)
# Independent layout check at the persistence boundary. Each pair is the
# format/parameter, not a physical conversion. 25/00 placeholders must
# contain zero. Only the exact profile and stationary-idle route apply.
LAYOUTS = tuple(
    bytes.fromhex(x) for x in (
        "0169 347a 2314 347a 2500 2500 2500 2500",
        "0169 2746 6445 0509 31c8 12ff 12ff 21ff",
        "0169 1b1f 160a 6445 080a 2746 2500 0509",
        "0169 347a 347a 347a 2500 2500 2500 2500",
        "0169 12ff 12ff 1765 2500 2500 2500 2500",
        "0169 6445 6445 1765 2500 2500 2500 2500",
        "0169 12ff 12ff 12ff 1002 101f 2500 2500",
        "053c 053c 71ff 71ff 0169 2746 0764 0509",
        "1765 080a 1765 2500 2500 2500 2500 2500",
        "10ff 10ff 10ff 10ff 2500 2500 2500 2500",
        "10ff 3ec3 3000 3000 2500 2500 2500 2500",
        "131b 5c0a 0878 1765 2500 2500 2500 2500",
        "053c 053c 1765 053c 2500 2500 2500 2500",
    )
)
HEADER = struct.Struct("<4sBBHQIIQ")
ROUND_HEADER = struct.Struct("<QQ")
SAMPLE = struct.Struct("<BQ24s")
ROUND_SIZE = ROUND_HEADER.size + len(GROUP_IDS) * SAMPLE.size
MAX_SIZE = HEADER.size + 10 * ROUND_SIZE + 4
SQLITE_MAX_INT = 2**63 - 1
PROFILE = "074906032BA/5176"
SCHEMA_VERSION = 2
APPLICATION_ID = 0x4F434732  # OCG2


class RecordError(ValueError):
    """Invalid, stale, conflicting or unapproved provenance."""


def parse_record(data):
    """Strictly parse one whole record, including CRC and exact layout."""
    if not isinstance(data, bytes) or not HEADER.size + ROUND_SIZE + 4 <= len(data) <= MAX_SIZE:
        raise RecordError("invalid record length")
    magic, flags, count, reserved, run, batch, epoch, completed = HEADER.unpack_from(data)
    if (magic != b"OCG2" or flags not in (0, 1) or reserved or not 1 <= count <= 10
            or not run or not 1 <= batch <= 32 or not epoch or completed > SQLITE_MAX_INT
            or len(data) != HEADER.size + count * ROUND_SIZE + 4):
        raise RecordError("invalid header")
    if zlib.crc32(data[:-4]) != struct.unpack_from("<I", data, len(data) - 4)[0]:
        raise RecordError("CRC mismatch")
    rounds = []
    pos = HEADER.size
    last_end = None
    for number in range(1, count + 1):
        start, end = ROUND_HEADER.unpack_from(data, pos)
        pos += ROUND_HEADER.size
        if not start <= end <= completed or end - start >= 10000 or (last_end is not None and start < last_end):
            raise RecordError("round timestamps")
        samples = []
        last_sample = None
        for expected, layout in zip(GROUP_IDS, LAYOUTS):
            group, timestamp, payload = SAMPLE.unpack_from(data, pos)
            pos += SAMPLE.size
            if (group != expected or not start <= timestamp <= end
                    or (last_sample is not None and timestamp <= last_sample)):
                raise RecordError("group order/timestamps")
            for i in range(8):
                fmt, param, value = payload[i * 3:i * 3 + 3]
                if (bytes((fmt, param)) != layout[2 * i:2 * i + 2]
                        or (fmt == 0x25 and value)
                        or (fmt == 1 and param == 105 and not 0 < value < 255)
                        or (expected == 15 and i == 2 and value == 255)):
                    raise RecordError("invalid measurement layout")
            samples.append((group, timestamp, payload))
            last_sample = timestamp
        rounds.append((number, start, end, samples))
        last_end = end
    return {
        "run_id": f"{run:016x}", "batch": batch, "epoch": epoch,
        "simulated": bool(flags), "completed_ms": completed, "rounds": rounds,
        "sha256": hashlib.sha256(data).hexdigest(),
    }


class Journal:
    """One local SQLite database. FULL sync, atomic batches, no auto purge.

    No remote DB, no dependencies. Set allow_live only after the hardware
    integration has separately been accepted; the replay CLI never does.
    A CRC is for corruption detection, not authentication.
    """
    def __init__(self, path, *, allow_live=False):
        self.allow_live = allow_live
        self.db = sqlite3.connect(path, timeout=5, isolation_level=None)
        try:
            version = self.db.execute("PRAGMA user_version").fetchone()[0]
            app_id = self.db.execute("PRAGMA application_id").fetchone()[0]
            if version == 0 and app_id == 0:
                existing = self.db.execute(
                    "SELECT name FROM sqlite_master WHERE name NOT LIKE 'sqlite_%'"
                ).fetchall()
                if existing:
                    raise RecordError("not a collector database")
            elif version != SCHEMA_VERSION or app_id != APPLICATION_ID:
                raise RecordError("not a supported collector database")
            # Validate identity before changing connection/storage settings.
            self.db.execute("PRAGMA foreign_keys=ON")
            if self.db.execute("PRAGMA journal_mode=DELETE").fetchone()[0].lower() != "delete":
                raise RecordError("local rollback journal required")
            self.db.execute("PRAGMA synchronous=FULL")
            if version == 0:
                self.db.executescript("""
                    BEGIN IMMEDIATE;
                    CREATE TABLE batches(
                        run_id TEXT NOT NULL, batch INTEGER NOT NULL,
                        epoch INTEGER NOT NULL, simulated INTEGER NOT NULL CHECK(simulated IN(0,1)),
                        profile TEXT NOT NULL, completed_ms INTEGER NOT NULL,
                        sha256 TEXT NOT NULL, record BLOB NOT NULL,
                        received_utc TEXT NOT NULL, round_count INTEGER NOT NULL,
                        PRIMARY KEY(run_id,batch)
                    );
                    CREATE TABLE rounds(
                        run_id TEXT NOT NULL,batch INTEGER NOT NULL,round INTEGER NOT NULL,
                        started_ms INTEGER NOT NULL,finished_ms INTEGER NOT NULL,
                        PRIMARY KEY(run_id,batch,round),
                        FOREIGN KEY(run_id,batch) REFERENCES batches(run_id,batch)
                    );
                    CREATE TABLE samples(
                        run_id TEXT NOT NULL,batch INTEGER NOT NULL,round INTEGER NOT NULL,
                        group_id INTEGER NOT NULL,accepted_ms INTEGER NOT NULL,
                        raw BLOB NOT NULL CHECK(length(raw)=24),
                        PRIMARY KEY(run_id,batch,round,group_id),
                        FOREIGN KEY(run_id,batch,round) REFERENCES rounds(run_id,batch,round)
                    );
                    PRAGMA application_id=1329809202;
                    PRAGMA user_version=2;
                    COMMIT;
                """)
            # Refuse to use a mismatched/incomplete existing schema.
            self.db.execute("SELECT run_id,batch,epoch,simulated,record FROM batches LIMIT 0")
            self.db.execute("SELECT run_id,batch,round,started_ms,finished_ms FROM rounds LIMIT 0")
            self.db.execute("SELECT run_id,batch,round,group_id,accepted_ms,raw FROM samples LIMIT 0")
        except BaseException:
            self.db.close()
            raise

    def close(self):
        self.db.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def append(self, data):
        """Return True only after COMMIT; False only for identical duplicate.

        An interrupted transaction never makes a partial batch visible.
        Duplicate conflicting records and out-of-order batches are refused.
        Caller may acknowledge either committed or identical duplicate.
        """
        r = parse_record(data)
        if not r["simulated"] and not self.allow_live:
            raise RecordError("live storage not qualified")
        run, batch = r["run_id"], r["batch"]
        self.db.execute("BEGIN IMMEDIATE")
        try:
            old = self.db.execute(
                "SELECT sha256,record FROM batches WHERE run_id=? AND batch=?", (run, batch)
            ).fetchone()
            if old:
                if old != (r["sha256"], data):
                    raise RecordError("conflicting duplicate batch")
                self.db.execute("COMMIT")
                return False
            last = self.db.execute(
                "SELECT batch,epoch,simulated,completed_ms FROM batches WHERE run_id=? ORDER BY batch DESC LIMIT 1",
                (run,),
            ).fetchone()
            if last:
                if (batch != last[0] + 1 or r["epoch"] < last[1]
                        or int(r["simulated"]) != last[2]
                        or r["rounds"][0][1] < last[3]):
                    raise RecordError("batch order, epoch, provenance or clock")
            elif batch != 1:
                raise RecordError("run must begin with batch one")
            self.db.execute(
                "INSERT INTO batches VALUES(?,?,?,?,?,?,?,?,?,?)",
                (run, batch, r["epoch"], int(r["simulated"]), PROFILE, r["completed_ms"],
                 r["sha256"], data, datetime.now(timezone.utc).isoformat(), len(r["rounds"])),
            )
            for number, start, end, samples in r["rounds"]:
                self.db.execute("INSERT INTO rounds VALUES(?,?,?,?,?)", (run, batch, number, start, end))
                self.db.executemany(
                    "INSERT INTO samples VALUES(?,?,?,?,?,?)",
                    ((run, batch, number, group, timestamp, payload) for group, timestamp, payload in samples),
                )
            self.db.execute("COMMIT")
            return True
        except BaseException:
            if self.db.in_transaction:
                self.db.execute("ROLLBACK")
            raise

    def summary(self):
        """Separate real and simulated history, not a live freshness view."""
        return [
            {"simulated": bool(sim), "batches": batches, "rounds": rounds, "groups": groups}
            for sim, batches, rounds, groups in self.db.execute("""
                SELECT b.simulated, COUNT(*), SUM(b.round_count), SUM(
                    (SELECT COUNT(*) FROM samples s WHERE s.run_id=b.run_id AND s.batch=b.batch)
                ) FROM batches b GROUP BY b.simulated ORDER BY b.simulated
            """)
        ]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("database", type=Path)
    p.add_argument("records", type=Path, nargs="*")
    args = p.parse_args()
    with Journal(args.database) as j:
        for record in args.records:
            with record.open("rb") as f:
                data = f.read(MAX_SIZE + 1)
            print(record, "committed" if j.append(data) else "identical duplicate")
        print(json.dumps(j.summary(), indent=2))


if __name__ == "__main__":
    main()

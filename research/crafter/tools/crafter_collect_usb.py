#!/usr/bin/env python3
"""Receive a bounded OpenCarMind OCG2 USB transfer into the R02 journal.

CLI intentionally permits only the firmware's offline COLLECTSIM command.
Import/commit, then acknowledge the exact transfer token and record CRC.
No vehicle commands, automatic resends, pairing or network services.
"""
import argparse
import re
import struct
import time
from pathlib import Path

from crafter_collect_store import Journal, RecordError, HEADER, ROUND_SIZE, MAX_SIZE, parse_record

BEGIN = re.compile(r"OCM_COLLECT_BEGIN ([0-9a-f]{16}) ([0-9]{1,5}) ([0-9a-f]{8})")
CHUNK = re.compile(r"OCM_COLLECT_CHUNK ([0-9a-f]{16}) ([0-9]{1,5}) ([0-9a-f]{2,192})")
END = re.compile(r"OCM_COLLECT_END ([0-9a-f]{16})")
SINK = re.compile(r"OCM_COLLECT_SINK token=([0-9a-f]{16}) committed=([01])")


class Receiver:
    def __init__(self, journal, *, expected_simulated=True):
        if not expected_simulated and not journal.allow_live:
            raise RecordError("live journal not qualified")
        self.journal = journal
        self.expected_simulated = expected_simulated
        self.token = None
        self.crc = None
        self.size = 0
        self.buf = bytearray()
        self.pending_ack = None
        self.acknowledged = set()
        self.completed = 0
        self.new_commits = 0

    def _clear(self):
        self.token = self.crc = None
        self.size = 0
        self.buf.clear()

    def abort(self):
        ack = f"CNACK {self.token} {self.crc}" if self.token and self.crc else None
        self._clear()
        return ack

    def feed(self, line):
        """Return a positive ACK only after an entire durable commit.

        Raises on malformed, conflicting or truncated transfers. Caller
        sends abort()/STOP and does not request another acquisition.
        Non-framing console log lines are ignored.
        """
        if not isinstance(line, str):
            raise RecordError("invalid console line")
        line = line.rstrip("\r\n")
        m = BEGIN.fullmatch(line)
        if m:
            token, size, crc = m.groups()
            size = int(size)
            if (self.token is not None or self.pending_ack is not None or int(token, 16) == 0
                    or token in self.acknowledged or len(self.acknowledged) >= 32
                    or not HEADER.size + ROUND_SIZE + 4 <= size <= MAX_SIZE
                    or (size - HEADER.size - 4) % ROUND_SIZE):
                raise RecordError("invalid or duplicate transfer start")
            self.token, self.crc, self.size = token, crc, size
            return None
        m = CHUNK.fullmatch(line)
        if m:
            token, offset, hexdata = m.groups()
            if token != self.token or int(offset) != len(self.buf) or len(hexdata) % 2:
                raise RecordError("unexpected chunk")
            data = bytes.fromhex(hexdata)
            if len(data) != min(96, self.size - len(self.buf)) or not data:
                raise RecordError("incorrect chunk size")
            self.buf.extend(data)
            return None
        m = END.fullmatch(line)
        if m:
            if m[1] != self.token or len(self.buf) != self.size:
                raise RecordError("incomplete or unexpected transfer end")
            data = bytes(self.buf)
            if struct.unpack_from("<I", data, len(data) - 4)[0] != int(self.crc, 16):
                raise RecordError("header/record CRC mismatch")
            parsed = parse_record(data)
            if parsed["simulated"] != self.expected_simulated:
                raise RecordError("unexpected record provenance")
            # This call returns only after COMMIT (or exact duplicate check).
            new = self.journal.append(data)
            token, crc = self.token, self.crc
            self.pending_ack = token
            self.new_commits += int(new)
            self.completed += 1
            self._clear()
            return f"CACK {token} {crc}"
        m = SINK.fullmatch(line)
        if m:
            if m[1] != self.pending_ack or m[2] != "1":
                raise RecordError("device did not confirm durable ACK")
            self.acknowledged.add(self.pending_ack)
            self.pending_ack = None
            return None
        if line.startswith(("OCM_COLLECT_BEGIN", "OCM_COLLECT_CHUNK", "OCM_COLLECT_END", "OCM_COLLECT_SINK")):
            raise RecordError("malformed framing")
        return None

    def finish(self):
        if self.token is not None or self.pending_ack is not None:
            raise RecordError("incomplete transfer or unconfirmed ACK")
        if self.completed != 2 or len(self.acknowledged) != 2:
            raise RecordError("expected two acknowledged replay batches")


def run_serial(port, database):
    # pyserial is imported only for the explicit physical offline test.
    import serial

    with Journal(database) as journal:
        rx = Receiver(journal)
        ser = serial.Serial(port=None, baudrate=115200, timeout=0.1, write_timeout=1)
        ser.dtr = False
        ser.rts = False
        ser.port = port
        with ser:
            def send(command):
                ser.write((command + "\r").encode("ascii"))
                ser.flush()

            try:
                # Readiness is established on the specific R03 bench, with
                # no auto start or discovery. Require freshly observed idle status.
                send("HELP")
                send("STATUS")
                deadline = time.monotonic() + 10
                version = idle = raw_idle = False
                pending = bytearray()
                while time.monotonic() < deadline and not (version and idle and raw_idle):
                    data = ser.read(256)
                    for b in data:
                        if b in (10, 13):
                            line = pending.decode("utf-8", "replace")
                            pending.clear()
                            if "OCM_COLLECT_R03" in line:
                                version = True
                            if line.startswith("OCM_STATUS "):
                                idle = "started=0 running=0 ble=0 link=0 drive=0" in line
                            if line.startswith("OCM_RAW_STATUS "):
                                raw_idle = "busy=0 fenced=0" in line
                        elif len(pending) < 1024:
                            pending.append(b)
                        else:
                            pending.clear()
                if not (version and idle and raw_idle):
                    raise RecordError("offline R03 board not confirmed")
                send("COLLECTSIM")
                deadline = time.monotonic() + 45
                pending.clear()
                while time.monotonic() < deadline:
                    data = ser.read(256)
                    for b in data:
                        if b in (10, 13):
                            line = pending.decode("utf-8", "replace")
                            pending.clear()
                            if not line:
                                continue
                            if line.startswith("OCM_COLLECT_REFUSED"):
                                raise RecordError(line)
                            if line.startswith("OCM_COLLECT_SIM_END"):
                                if not line.startswith("OCM_COLLECT_SIM_END rc=0 "):
                                    raise RecordError(line)
                                rx.finish()
                                # No BLE started and no transfer remains in flight.
                                send("STOP")
                                send("STATUS")
                                status_deadline = time.monotonic() + 8
                                post = bytearray()
                                idle = raw_idle = collect_idle = False
                                while time.monotonic() < status_deadline:
                                    for ch in ser.read(256):
                                        if ch in (10, 13):
                                            item = post.decode("utf-8", "replace")
                                            post.clear()
                                            if item.startswith("OCM_STATUS "):
                                                idle = "started=0 running=0 ble=0 link=0 drive=0" in item
                                            if item.startswith("OCM_RAW_STATUS "):
                                                raw_idle = "busy=0 fenced=0" in item
                                            if item.startswith("OCM_COLLECT_STATUS "):
                                                collect_idle = "live_active=0 sim_busy=0" in item
                                        elif len(post) < 1024:
                                            post.append(ch)
                                        else:
                                            raise RecordError("oversized postflight line")
                                    if idle and raw_idle and collect_idle:
                                        return {"offline_usb_replay": True, "committed_batches": rx.new_commits,
                                                "acknowledged_batches": rx.completed, "postflight_idle": True,
                                                "history": journal.summary()}
                                raise RecordError("offline postflight not confirmed")
                            ack = rx.feed(line)
                            if ack:
                                send(ack)
                        elif len(pending) < 1024:
                            pending.append(b)
                        else:
                            raise RecordError("oversized console line")
                raise RecordError("offline replay timeout")
            except BaseException:
                nack = rx.abort()
                if nack:
                    try:
                        send(nack)
                    except Exception:
                        pass
                raise
            finally:
                send("STOP")


def main():
    import json
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--offline-port", required=True, help="explicit USB port of offline R03 test board")
    parser.add_argument("--database", required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(run_serial(args.offline_port, args.database), indent=2))


if __name__ == "__main__":
    main()

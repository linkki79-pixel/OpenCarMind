# Experimental Crafter collection (R03)
Public review source, not a production firmware release. BA/5176 only.
The C supervisor and read-only transport candidate use an exclusive owner,
connection epochs, bounded acquisitions and explicit shutdown/fencing.
OCG2 retains monotonic timestamps and raw group records with CRC32;
the USB receiver acknowledges only after a durable SQLite transaction.
The original 13 groups are unchanged. The USB CLI is offline-only.
The C mock uses wholly synthetic measurement values and timing; it tests
the supervisor and journal/ACK boundary, not the physical TP2 transport.
The original local R03 owner binding is provided as a reference patch
against the local R02 bench baseline, not a patch to apply to upstream main.
The source is isolated under research/crafter and not linked by CMake.
It contains no adapter address, VIN, personal drive log, ECU image or
OEM reference file. Real motion interlock, USB and live collector tests
are outstanding. No live collection or firmware flash is enabled here.

From the repo root on Linux, with cc and Python 3.12+:
run bash research/crafter/test-collector.sh. This does not open a
serial port or vehicle connection. The journal and wire tests include
reconnect, storage failure, stale ACK, corrupt/incomplete records and
process-crash durability. The raw read driver compiles but is not run
by the public synthetic fixture.

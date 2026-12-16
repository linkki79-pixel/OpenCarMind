# Crafter LT3 body/diagnostic expansion (offline R01)

Do not replace the proven BA/5176 engine profile or installed firmware.
The 2008 Crafter is not the 2016 OM651 in WiCAN. Reference routes are
candidates only. No raw transmission, session change, clear, security
access, actuator operation, or scan is performed by either tool.

Sources:
- [WiCAN W906 documentation](https://github.com/mcgyver78/WiCAN_W906/blob/main/W906.en.md): eighteen physical route pairs observed on a 2016 EU W906.
- [Crafter CAN-B mapping](https://github.com/berikobama/vw-crafter-can-ids/blob/main/docs/canmap.md): selected body signals observed on a 2014 2E; not OBD broadcasts.
- [OpenVehicleDiag](https://github.com/rnd-ash/OpenVehicleDiag): existing CBF conversion approach; and [CBF-Decoder](https://github.com/SerdarMSC/CBF-Decoder) for locally authorized diagnostic definitions. No proprietary CBF database is bundled.
- [Ross-Tech LT3](https://wiki.ross-tech.com/wiki/index.php/VW_Crafter_%282E%29): distinct Mercedes-style diagnostics.
- [Foxwell coverage table, page 45](https://obdwarenhuis.nl/uploads/Producten/Foxwell/Foxwell-NT530-VAG/Foxwell-NT530-Volkswagen-bedrijfswagen-functielijst.pdf#page=45): 2008 B2 parking assist live data support. B2 is a logical diagnostic module designation, not a confirmed physical CAN identifier. PTS906 route, selectors, data layout and unit scaling unknown.

## OBD capture analysis

Build using the existing strict ISO-TP and KWP/UDS parser:

    cc -std=c11 -O2 -Wall -Wextra -Werror -Imain tools/crafter_lt3_review.c main/vag_diag_core.c -o build-r01/crafter_lt3_review
    build-r01/crafter_lt3_review --list
    build-r01/crafter_lt3_review can0 < stationary-diagnostic-capture.log > raw-candidates.jsonl

The reader accepts only paired, positive, complete 21/22 application reads
on the selected interface. Evidence is not a vehicle identity or live
measurement. Missing, negative, wrong selector, malformed and stale
responses never turn into values. The optional two three-digit hex
arguments permit analysis of a separately observed parking-assist route,
not guessing it, and reject collisions with reference routes. The reader
does not initiate traffic or interpret DTCs. Capture a known diagnostic
tool's read-only measurements in a stationary vehicle; correlate each
PTS906 sensor with an independent measurement before promoting any
selector or scale. Use authorized local CBF data if available.

## Optional body-bus analysis

    python3 tools/crafter_body_review.py --body-interface can1 < body-capture.log > body-candidates.jsonl

This is distinct from the OBD capture and the BA/5176 decoder; it labels
selected fields from the comparative 2014 2E map as unverified. It is not
a recommendation to connect CAN hardware, modify vehicle wires, or
inject frames. Adapter compatibility and physical bus must be established
separately. No VIN/key identifier is exported; raw diagnostic pairs might
contain private data and must remain local. No parking distance is
fabricated. Do not feed candidate JSON into production fuel, safety or
camera controls until 2008 physical measurements independently verify it.

Host checks:

    python3 tests/test_crafter_lt3_review.py build-r01/crafter_lt3_review
    python3 tests/test_crafter_body_review.py

Next: resolve PTS906 physical route and measurement selectors from an
authorized diagnostic definition or recorded stationary measurement.
Validate paired requests, ECU identity, sensor units and freshness before
adding a fixed read-only profile to the existing exclusive OBD owner.

## Local vehicle evidence (2026-12-16)

Four previous VCDS autoscan text files on SpeedGarage from July/September
2026 agree on the installed B2 LT3 Park Assist module: software
9064480256, hardware 0004460056, ASAM 3 769, ROD CRFT1_EPH_3_769.rod
(with the VCDS unsupported-data marker). All four showed no faults
at scan time. The scan proves logical reachability and identification,
not a raw CAN route, selector, current health, sensor units, or permission
to start polling. An additional public 2007 Crafter scan corroborates
the same controller identity:
https://mhhauto.com/Thread-VW-CRAFTER-2007-Start-ignition-switch-problem-after-ecu-replacement

The local September scan also lists 91 engine, 92 transmission, 93
immobilizer, 94 restraint, 95 ESP, 96 instruments, 99 ignition, 9A central
locks, 9B driver door, 9C HVAC, B0 roof display, B1 upper console, B2
park assist, B3 trailer, B4 central electronics, B6 steering wheel.
A listed logical address alone is not proof of installation or response
for every module. None is automatically mapped to the 2016 route pairs.
No VIN, shop identifier, scan file or proprietary ROD copied into source.

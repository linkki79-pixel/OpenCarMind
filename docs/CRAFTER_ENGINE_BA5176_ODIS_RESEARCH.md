# Crafter BA/5176 engine read catalogue — 2026-12-16

Research only, no live request, firmware change, coding, ECU write, or production activation performed. Identify the connected engine as 074906032BA/5176 before using this data. Identity was independently confirmed in the 2026-09-05 VCDS and 2026-12-07 physical ESP tests; current live identity has not been rechecked.

## Two engine diagnostic paths

- VCDS logical address 91, not a physical CAN ID.
- SpeedGarage ODIS VN83X vehicle record `VI_VN83X.vi.db` compressed offset 0xABC: LL_EnginContrModulC1KWP2000CAN20 / SFT00091 / PR_KWP2000OnTP20 / PhysLink_CAN1. Engine base variant `0.0.0@BV_EnginContrModulC1KWP2000CAN20.bv.db` (478 bytes) record 0x41: destination 03, tester 02, setup request ID 0x202 / reply 0x203, requested response ID 0x3CA. Positive TP2.0 channel negotiation, previously live-tested, yields ECU reply 0x3CA and tester request 0x3CC or 0x3CD depending on channel allocation; do not assume before negotiation. 500 kbit/s. Historic live test explicitly isolated the OBD owner and closed the channel. This is separate from the PTS906 KWP/ISO-TP route.
- Standard 11-bit ISO-TP OBD physical engine 0x7E0 request, 0x7E8 response; functional 0x7DF. Static original ECU service tables also implement ordinary KWP service 21 in session 89 on physical ISO-TP; manufacturer read over this ISO-TP route has not been physically verified. Functional OBD has a different command table.
- Full ODIS legacy measurement definitions are not provided by the tiny compiled base variant; no protected CLB/DIDB decoded.

## All ordinary measurement group selectors

`CRAFTER_ENGINE_BA5176_GROUP_CATALOG.csv` enumerates **127 ordinary group slots** (decimal 1..127, hex 01..7F). The on-wire application request is 21 group; positive prefix 61 group, then eight 3-byte cells, i.e. 26 bytes total. Catalog stores the original calibration table's format+parameter pairs per cell; it is not raw CAN. Both pages are independently extracted from the hash-verified original `crafterorgfull_ExtFl` on Mico, SHA256 9611653df52e1965024d0635b0cd65a0da3e7e6ea59f7402df8d13110a0a0273, using the existing `factory163_research/trace_shiftmatic_obd_availability.py` / `checksum_shiftmatic.py` lookup logic. For each group, group g supplies cells 1..4 and g+127 supplies cells 5..8.

- 83 groups contain resolved descriptors on each page; 44 groups contain no populated cells. 337 descriptor-resolved cells on page 0, 338 on page 1. These are resolved cell slots, not unique sensors.
- Group 21 differs in cell 2 between pages; group 87 cell 4 has an unresolved descriptor on both pages. No semantic names are fabricated.
- Mask + = resolved descriptor, - = unused calibration index 255, ? = unresolved descriptor. Unused table pairs 0000 are NOT actual response signatures; known live response placeholders are 25 00 00. The CSV's table format signatures are evidence for future read-only qualification, not an instruction to query all groups.
- 13 live raw ESP TP2.0 groups confirmed in the 2026-12-07 stationary test: 1,4,8,11,15,22,24,67,68,69,70,73,75. VCDS log also independently confirms group 3 (MAF specified and actual) plus 11 and 22. Remaining populated groups are static candidates, not proven live support or interpreted measurements.
- Static physical and functional service tables do not advertise service 22. Do not equate internal ECU keys with external UDS DIDs. Other special 21 handlers are outside this ordinary group catalogue.
- Populated cells ≠ fully named and calibrated data. Known meanings are partial; verified physical scales and complete known group layouts are in CRAFTER_CAN.md and CRAFTER_DPF.md.

## Standard OBD Mode 01

Fifteen configured identifier values from both original calibration pages, in hex: 04 05 0B 0C 0D 0F 10 11 1C 1D 23 24 49 4D 4F. Standard fuel rate PID 5E and fuel type 51 are absent statically. Observe the actual capability bitmap before polling. The manufacturer fuel-flow candidate is group 15 cell 3, not PID 5E.

## Powertrain network observations (not necessarily accessible via OBD)

Separately traced IDs 0x308 RPM, 0x312 torque, 0x608 fuel-flow candidate. Static transmission-related descriptors 0x218, 0x418, 0x212 are separate from diagnostic addressing. See CRAFTER_CAN.md for qualifications.

## Sources

Local original ECU and existing read-only research; prior Finance evidence `opencarmind-vcds-private/VLINKER-V13-LIVE-OFF-13OF13-20261207.md`, `LOG-91-003-011-022.CSV` (BA/5176), and ODIS local project. No raw vehicle recordings, identification secrets or ECU image copied into this catalogue.


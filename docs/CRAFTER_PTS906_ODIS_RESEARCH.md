# Crafter 2008 B2 PTS906 — read-only diagnostic research (2026-12-16)

## Evidence and scope

The local SpeedGarage VCDS scans identify B2 as SW 9064480256 / HW 0004460056, ASAM data 3 769 (diagnostic version 03 01). The installed ODIS VN83X project contains compiled PTS906 ODX data (index: PTS906.odx rev 5.0.4, 2013-09-05), including variant PTS906_DIAG_0301. This is static database evidence, NOT a live test of the ESP or vehicle.

Local sources (no vendor definition copied into this repository):
- `C:\ProgramData\OS\MCD-Projects\VWMCD\VN83X\0.0.0@PTS906.bv.db`: 68,004 bytes, SHA256 D08A62EC69D70EA8B67AD8E5DC3F5FFC19815B359EB4956E407488820AEE06BA. 617 contiguous zlib records, independently extracted by following consumed compressed lengths. Companion ASCII and Unicode string tables resolve little-endian 32-bit string hashes. Companion .key is a record index.
- `0.0.0@VI_VN83X.vi.db`, compressed offset 0x86B: LL_ParkiAidLT3KWP2000CANISO -> PT.KWP_CAN_D, BV.PTS906, ISO_14230_3_on_ISO_15765_2, PhysLink_CAN1.
- PTS906 `bv.db` compressed offset 0xEC13: PTS906_DIAG_0301 variant.
- PTS906 `bv.db` compressed offset 0xED51: CP_Baudrate and CP_UniqueRespIdTable, protocol-specific values as below.

## Transport

| Setting | ODIS value |
|---|---|
| Application/transport | KWP2000 (ISO 14230-3) on ISO-TP (ISO 15765-2); NOT VW TP2.0 |
| Logical protocol | KWP_CAN_D |
| Baud | 500000 bit/s |
| CP_CanPhysReqId | 0x733 |
| CP_CanRespUSDTId | 0x4F3 |
| CP_CanFuncReqId | 0x440 (not required for targeted polling) |
| Extended diagnostic session request/expected positive reply | 10 92 / 50 92 (use only if needed during stationary test) |
| Normal default session | 10 81 |
| Configured CAN_D tester-present message | 3E 02 |

The physical request and response IDs are independently named in the unique response table, not derived from B2 or guessed from generic OBD. The baud and identifiers are directly encoded numeric communication parameters. Do not send any requests in this research step. The 11-bit CAN IDs and ISO-TP characteristics must be confirmed on the vehicle before enablement.

## Measurement payloads

Application payloads below exclude ISO-TP PCI and padding. Offsets refer to start of compressed record in PTS906 bv.db. Position numbers below are zero-based in the reassembled diagnostic payload.

| Service | Request | Positive reply prefix | Data bytes | Request/response record offsets |
|---|---|---|---:|---|
| Operating values | 21 01 | 61 01 | 12 | 0x6273 / 0x8BE2 |
| Direct echoes | 21 02 | 61 02 | 10 | 0x5BA3 / 0x82AF |
| Cross echoes | 21 03 | 61 03 | 8 | 0x62CF / 0x8D3D |

Direct echoes: positions 2..11 in order S1..S10, each a single unsigned byte with 1 cm scale, database documentation range 0..255 cm; no-target/error sentinel semantics must be checked on the actual vehicle rather than treating all values as valid distance. Echo DOP compressed offset 0x141B.

Cross echoes: positions 2..9, consecutive sensor pairs S1/S2, S2/S3, S3/S4, S4/S5, S5/S6, S7/S8, S8/S9, S9/S10; same cm scaling. Suggests 6+4 sensor groups. Public ScanDoc data supports 6 front/4 rear but exact sensor-to-bumper-position mapping is NOT proven by the numbered ODIS names.

Operating values:
| Position | Meaning |
|---:|---|
| 2 | Speed in km/h |
| 3 | PTS supply voltage, 0.1 V/count |
| 4 | EZS supply voltage, 0.1 V/count |
| 5 | Sensor voltage, 0.1 V/count |
| 6 | Display voltage, 0.1 V/count |
| 7 | Gear state: 0 P, 1 D, 2 N, 3 R |
| 8 | Ignition terminal state |
| 9 | Left front wheel pulse counter |
| 10 | Right front wheel pulse counter |
| 11 | Flags: bit 0 trailer connected, bit 1 tow module present, bit 2 PTS enabled, bit 3 PTS button internal state, bit 4 night, bit 5 parking brake, bits 6/7 fault fallback state |
| 12, 13 | Additional status flags; not yet decoded |

Negative replies use 7F 21 + NRC; treat as unavailable, not zero distance. ISO-TP multi-frame reassembly is required for all three positive payloads. Validate exact length and prefix, stale time, vehicle identity, sensor mapping and actual readings; do not activate diagnostic writes or actuators. On hardware test, start parked, use a small bounded read-only transaction and log raw request/response. Do not present measurements as a safety-rated parking system.

## External corroboration

- https://scandoc.online/last/1/79/18/8/3/21 — Crafter B2 PTS906 data list, includes ten individual distance sensors, supply, speed, gear, trailer and parking brake status; different vehicle example.
- https://github.com/meatpiHQ/wican-fw/issues/947 — W906 diagnostic CAN at OBD pins 6/14, 500 kbit/s, behind EZS gateway; not specific PTS906 address evidence.
- https://oss-public.fcar.com/public/car-file/a7/cf/cardb/europe/sprinter/v7.00/enfunc.pdf — Sprinter 906 PTS live data support.

## Next step

Implement the isolated read-only KWP-over-ISO-TP profile and replay tests. Do not conflate it with TP2.0 engine transport. Wait for a parked physical verification before enabling it in production or displaying interpreted sensor positions. No firmware or production setting was modified by this investigation.

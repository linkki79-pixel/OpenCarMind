# Crafter BA/5176 DPF measuring groups (offline research)

The following group-cell mappings were independently traced in two Crafter ECU images, then checked against the original BA/5176 group and conversion tables. Both BA calibration pages give the same mappings for these fields. Volkswagen's Crafter 2006 maintenance guide (December 2014, section on ash mass, printed p. 45) independently identifies group 68 as the ash-mass measuring block.

This is static evidence, not a recorded vehicle response. The original BA/5176 service-dispatch tables establish the KWP2000 ReadDataByLocalIdentifier (0x21) application request, with the measuring group number as its one-byte local identifier. The positive response uses 0x61 and echoes the group. The expected application-layer response is 26 bytes, with eight three-byte cells. Static transport tracing also connects physical request CAN ID 0x7E0 to response CAN ID 0x7E8 using normal-addressed ISO-TP. Functional CAN ID 0x7DF selects a different OBD service table. The on-car bus speed, session requirements, adapter behavior, current ECU software identity and real-vehicle compatibility remain unverified. There is no active diagnostic client or enabled firmware profile.

| Group (decimal) | Read-only application request (hex) | Positive reply prefix (hex) |
| --- | --- | --- |
| 67 | 21 43 | 61 43 |
| 68 | 21 44 | 61 44 |
| 70 | 21 46 | 61 46 |
| 73 | 21 49 | 61 49 |
| 75 | 21 4B | 61 4B |

These are application messages, not CAN frames. Do not use the separately identified service-22 response routine to infer a two-byte DID for these measuring groups. For generic KWP measuring-block framing, see [CANExplorer's description](https://akj7.github.io/CANExplorer/user-guide/kwp2000-tp20/); the BA/5176-specific layout comes from the static audit, not a claim that the Crafter uses VW TP2.0.

| Group (decimal) | Cell | Candidate signal | Format/parameter (hex) | Nominal quantization |
| --- | ---: | --- | --- | --- |
| 67 | 3 | Differential pressure | 71 FF | 2.5 hPa |
| 67 | 4 | Differential-pressure sensor offset | 71 FF | 2.5 hPa |
| 68 | 1 | Maximum soot-load ratio | 17 65 | 100/255 percentage points |
| 68 | 2 | Ash mass | 08 0A | 1 g |
| 68 | 3 | Learned ash-load ratio | 17 65 | 100/255 percentage points |
| 70 | 2 | Cumulative regeneration maximum-timer variable | 3E C3 | 50 s |
| 70 | 3 | Regeneration lock counter | 30 00 | Raw byte |
| 70 | 4 | Counter-reset status | 30 00 | Raw byte |
| 73 | 1 | DPF fuel-volume accumulator | 13 1B | 10/37 L |
| 73 | 2 | Distance since regeneration | 5C 0A | 10 km |
| 73 | 3 | Time since regeneration | 08 78 | 10000/14 s (about 11.9 min) |
| 73 | 4 | Maximum soot-load ratio | 17 65 | 100/255 percentage points |
| 75 | 3 | Maximum soot-load ratio | 17 65 | 100/255 percentage points |

The maximum soot-load ratio is not a soot mass in grams. The distance and time candidates are coarse counters. In particular, they are not enough to determine the exact end time of a regeneration. Neither these values nor a DPF warning flag establish whether active regeneration is happening. The fuel-volume accumulator is integrated from an ECU fuel-consumption variable and reset by a DPF counter-reset condition. It is not a measurement of additional fuel caused by regeneration, and the precise reset event has not yet been established. The cumulative timer is not necessarily the duration of a current or completed regeneration. Raw status/counter bytes have no inferred flag semantics.

## Decode a full application-layer response

~~~sh
python3 tools/crafter_dpf_group.py 68 "6144 17657F 080A50 176530 250000 250000 250000 250000 250000" --response
~~~

This is a synthetic response, not a vehicle recording. Full-response mode checks the 26-byte length, positive service, echoed local identifier and all eight cell signatures. It also checks the exact unavailable placeholders and retains unidentified populated cells as raw values. Group 67 has four populated supplementary cells; the other listed groups have unavailable supplementary cells. Negative responses, mismatched replies and truncated replies are rejected. The result remains marked as not vehicle-validated, even if its layout matches.

## Decode normalized recorded cells

Use only a recorded payload whose group identity and cell boundaries were established independently. Remove the service identifier, diagnostic identifier and other framing before calling this tool. The input must consist of four or eight three-byte cells; the tool interprets only the listed fields in the first four cells. Other fields remain raw. It does not infer a group from bytes or assume that a measuring group number equals a service-22 identifier.

~~~sh
python3 tools/crafter_dpf_group.py 68 "17657F 080A50 250000 250000"
~~~

The example is synthetic. The decoder checks the format and parameter bytes and returns candidate physical intervals for numeric cells, or raw status bytes, not an exact measurement. The synthetic ash byte 0x50 corresponds to 80.0–80.9 g in the candidate conversion. Code 255 is clipped at the upper end; the upper bound is left unknown. Code zero may be clipped at the lower end. A 25 00 00 placeholder is reported as unavailable. A mismatched format is rejected rather than guessed. Intervals assume the normal, non-overflowing encoder range and the physical factors inferred from the reference measurements.

The mappings are specific to BA/5176. Verify real captured data against independent diagnostic readings before displaying or using it for learning. The script does not read or write a CAN device, start a diagnostic session, alter a control unit, or request regeneration. No ECU ROM or proprietary calibration database is distributed.

## Adapter framing

The ordinary ELM327 CAN auto-formatting path already supports the required multi-frame reply. A 26-byte application response is expected to appear as a length line of 01A followed by four numbered segments (6 + 7 + 7 + 6 bytes), or as one assembled application payload. The opt-in custom PID ReplyBytes setting checks the expected complete length and prefix and rejects missing, reordered or duplicate segments and multiple response messages. The dedicated offline DPF decoder additionally checks every expected field signature. The optional ReplyPattern checks the full expected data layout and the selected cell against saturation. ReplyHeader requests adapter filtering for 7E8 and restores the default filter after each group read. A clone must be independently verified to obey these settings. No Crafter profile is enabled automatically. Verify the actual vehicle transport and identity, session, response layout, and physical readings before enabling it.

## Experimental firmware profile

The repository includes [an experimental BA/5176 profile](../examples/crafter-ba5176.custom_pids.example.csv), using all eight existing Internals slots. It does not get loaded by default. Keep the existing custom PID configuration; only after confirming the ECU identity and comparing live captures with independent readings should a test operator copy the profile to custom_pids.csv. The runtime reads only groups 67, 68 and 73. Rows sharing each group are coalesced, so the eight values require three application requests per complete custom-poll rotation. Ordinary OBD scheduling and existing UI are retained.

The values are explicitly coarse candidate estimates, not exact measurements. Positive pressure uses the nominal 2.5 hPa scale; the other estimates use bin centres (approximately half a quantization step uncertainty, plus unverified physical scaling). Even zero-coded counters may display a nonzero midpoint. The pressure fields reject both clipped endpoints; other displayed fields reject the upper clipped endpoint. The offline decoder gives candidate intervals rather than a scalar estimate. The profile does not use a raw DPF flag as active regeneration, start diagnostic sessions, request regeneration, or use these fields as diesel injection/fuel-model learning labels.

Receive-filter setup/restore failures invalidate affected values. The test harness checks the full three-command sequence, unavailable adapters, timeouts, user stop, failed restoration, malformed payloads and shared-group decode. A real adapter/vehicle test is still required; an acknowledged filter does not prove sender identity. Use the already supported auto-detected CAN protocol rather than forcing an assumed bitrate or opening a guessed diagnostic session.

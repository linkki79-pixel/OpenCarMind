# Crafter BA/5176 DPF measuring groups (offline research)

The following group-cell mappings were independently traced in two Crafter ECU images, then checked against the original BA/5176 group and conversion tables. Both BA calibration pages give the same mappings for these fields. Volkswagen's Crafter 2006 maintenance guide (December 2014, section on ash mass, printed p. 45) independently identifies group 68 as the ash-mass measuring block.

This is static evidence, not a recorded vehicle response. The external diagnostic identifier, session, addressing and complete reply framing have not been established. There is no active diagnostic client or enabled firmware profile.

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

## Decode normalized recorded cells

Use only a recorded payload whose group identity and cell boundaries were established independently. Remove the service identifier, diagnostic identifier and other framing before calling this tool. The input must consist of four or eight three-byte cells; the tool interprets only the listed fields in the first four cells. Other fields remain raw. It does not infer a group from bytes or assume that a measuring group number equals a service-22 identifier.

~~~sh
python3 tools/crafter_dpf_group.py 68 "17657F 080A50 250000 250000"
~~~

The example is synthetic. The decoder checks the format and parameter bytes and returns candidate physical intervals for numeric cells, or raw status bytes, not an exact measurement. The synthetic ash byte 0x50 corresponds to 80.0–80.9 g in the candidate conversion. Code 255 is clipped at the upper end; the upper bound is left unknown. Code zero may be clipped at the lower end. A 25 00 00 placeholder is reported as unavailable. A mismatched format is rejected rather than guessed. Intervals assume the normal, non-overflowing encoder range and the physical factors inferred from the reference measurements.

The mappings are specific to BA/5176. Verify real captured data against independent diagnostic readings before displaying or using it for learning. The script does not read or write a CAN device, start a diagnostic session, alter a control unit, or request regeneration. No ECU ROM or proprietary calibration database is distributed.

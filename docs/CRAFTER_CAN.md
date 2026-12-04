# Crafter 2.5 TDI CAN research

Offline only. The decoder in `main/crafter_can.c` is tested on a computer. It is not linked into either board's firmware, does not send CAN messages, and has not run on a car. The profile is specific to the Bosch EDC16CP34 BA/5176 software; do not assume the same fields or scales on other variants.

| CAN ID | Data bytes (zero-based) | Value | Evidence |
| --- | --- | --- | --- |
| 0x308 | 1–2 | Unsigned big-endian RPM | Static encoder trace; 0xFFFF is unavailable. |
| 0x312 | 0–1, 2–3, 4–5, 6–7 | Low 13 bits times 0.25 minus 500 Nm | Static encoder trace; static torque and three limits. Ceiling 0x1FFE and reserved 0x1FFF are not exact measurements. |
| 0x608 | 5–6 | Fuel rate candidate | Matching fuel-calculation code in two Crafter ECU versions and a reference variable scaled in 0.01 L/h. The physical mapping still needs a vehicle capture. |

For the fuel word, the ECU's integer transform is `min(65534, floor(694*x/217))`. The decoder accepts only words below the ceiling that exactly match the transform of a nonnegative integer x, and reports the candidate `x/100` L/h. It retains the raw word even when the candidate is unavailable. This matches the approximate scale of the Sprinter 906 PSM fuel signal to within 0.22%, but that PSM signal ID is not a CAN frame identifier.

Reference: [Mercedes-Benz Sprinter model series 906 Body/Equipment Mounting Directives (21 August 2006), p. 231](https://www.diysprinter.co.uk/reference/UK-body-builders-arl_sprinterbm906_uk.pdf#page=231), current fuel use signal 0x301B (PSM).

Before using the candidate on the board, record the correct powertrain CAN bus with a listen-only interface. Verify cadence, frame availability, decoding and agreement with an independent fuel reference. The OBD connector may expose a separate diagnostic CAN bus. An ELM327 that supports normal OBD queries does not necessarily expose the powertrain broadcasts. No DPF regeneration flag is claimed. D7 bit 5 is a text-warning candidate and D7 bit 4 is a rear-window-heater/load-request candidate. Static traces identify the reference variables as PFlt_stTxtMsg and the combined PFlt_stRearWinHtg/OxiCat_stRearWinHtg. They do not establish active regeneration, soot mass or diagnostic PID support. BA never sets D7 bit 6; an inconsistent byte keeps its raw value but does not produce candidate status bits. No proprietary ECU image or calibration database is included.

Run `make -C tests/host` for the synthetic frame tests, including all 65,536 possible fuel words. These tests prove decoder consistency, not vehicle compatibility.

## Replay a passive capture

Build the read-only tool and select exactly one recorded CAN interface:

```sh
cc -std=c11 -O2 -Wall -Wextra -Imain tools/crafter_can_replay.c main/crafter_can.c -o /tmp/crafter_can_replay
/tmp/crafter_can_replay can0 < capture.log > decoded.csv
```

Input is the classic CAN log format from candump -L. There is one output row per recognized frame, with raw payload, time, interval since the same frame type, decoded values and explicitly named candidates. Empty fields mean unavailable, not zero. No values are carried forward. The program opens no CAN socket, ignores other channels, extended IDs, CAN FD and RTR, and returns a nonzero exit status for malformed records or backwards timestamps. Do not interpret text-warning or heater-request bits as active regeneration. The CSV can be aligned with independently recorded ECU measurements. The replay tests use synthetic frames only.


## Compare the capture to independent measurements

Export the reference measurement to a separate CSV with columns `time_s,rpm,fuel_lph`. Time must be in seconds, ordered, with one row per reference timestamp. Leave an unavailable value empty. Convert any measured units explicitly before comparison. Do not copy the candidate CAN values into the reference file. For example, use the ECU's independently documented fuel-rate measurement and RPM, if available.

```sh
python3 tools/crafter_can_validate.py decoded.csv reference.csv \
  --reference-source "Independent ECU fuel-rate and RPM readings" \
  --offset-s 0 --max-age-s 0.5 --max-gap-s 2 --pairs pairs.csv > comparison.json
```

The example timing limits are not vehicle specifications. Set them from the observed sample cadence and clock uncertainty. The offset maps the reference timestamp to the CAN clock; use zero only for aligned clocks. The optional clock scale is applied to elapsed reference time from its first row. Fix alignment independently, for example using RPM changes, before evaluating fuel errors. Do not tune the offset or fuel scale to make the same fuel observations agree.

The report shows frame cadence, usable-frame fraction, coverage, signed bias, MAE, RMSE, scale diagnostics and matched-volume difference. A comparison uses only a preceding frame within the age limit, not a future frame or a value carried across an invalid frame. Volume integrates the held CAN values and linearly interpolated reference values only on fully covered reference intervals. The coverage denominator excludes missing reference endpoints and long reference gaps. This is not a full-trip volume or a vehicle approval.

A zero exit code means both signals had at least one match, not that the scale is correct. Exit 1 means missing matches; exit 2 means invalid input. Repeat the comparison on independent drives and operating conditions, including idle, steady load, fuel cut and naturally occurring regeneration if independently identified. No regeneration is triggered by these tools. Record the ECU software identity, bus, clock alignment and measurement source with the result.

The tests use synthetic logs. Without real, independent measurements the physical fuel scale remains a candidate.

## Engine diagnostic cross-check (BA/5176)

Static analysis of the original ECU group tables, matching measurement metadata in the 383309 reference and homologous code writers identifies the following ordinary KWP ReadDataByLocalIdentifier fields. All listed mappings agree on both BA calibration pages. The existing physical 7E0/7E8 ISO-TP route applies statically; real adapter/session behavior remains untested.

| Group (decimal) | Cell | Request (hex) | Candidate signal | Format/parameter | BA internal quantization |
| --- | ---: | --- | --- | --- | --- |
| 1 | 1 | 21 01 | Engine average speed | 01 69 | 10000/480 rpm |
| 1 | 2 | 21 01 | Injection quantity request | 27 46 | 100/370 mg/cycle |
| 15 | 1 | 21 0F | Engine average speed | 01 69 | 10000/480 rpm |
| 15 | 3 | 21 0F | ECU-calculated fuel volume rate | 23 14 | 100/510 L/h |
| 67 | 6 | 21 43 | Injection quantity request (same cell as 1.2) | 27 46 | 100/370 mg/cycle |

Group 15.3 points to the exact same ECU variable used by CAN 0x608. Both encodings are modeled separately. The diagnostic field is a single code with 0.196078... L/h steps, whereas the valid CAN encoding retains the internal 0.01 L/h candidate resolution. Generic VAG tables describe format 23 as A*B/100 L/h and 27 as A*B/256 mg/stroke ([PyVCDS formula table](https://github.com/baconwaifu/PyVCDS/blob/master/vw.py)); these conventional display approximations differ slightly from the traced BA integer encoders. The offline decoder uses the latter with the reference metadata scale, not a generic table copied into the Crafter profile. The raw zero code is a quantization bin, not proof of exactly zero fuel or engine speed. Upper clipping leaves the upper bound unknown.

Group 1.2 is the InjCtl_qSetUnBal injection request, not an independently measured sum of all delivered injections. Its value is copied into the fuel-calculation input. Do not configure it as the optional total injection fuel-estimation input. Group 15.2 and 15.4 have different sources and format 34; their precise physical interpretation is intentionally left unmapped rather than borrowing a generic group-15 description. No torque/gearbox mappings have been added in this step.

The separate [engine profile](../examples/crafter-ba5176.engine.custom_pids.example.csv) uses three existing custom slots (two distinct grouped read requests) for candidate display values. It verifies all eight cell signatures and rejects upper-clipped selected values. The scalar formulas use bin centres and are coarse estimates; ordinary OBD speed and fuel sources are unchanged. No profile is automatically loaded or used as a model-training label. The remaining five display slots may be filled with individually verified, compatible rows. Preserve the existing configuration and independently check the ECU identity and measurements before enabling.

## Simulated ECU replies without hardware

Run the deterministic host-only simulator:

~~~sh
python3 tools/crafter_engine_sim.py --rpm 2000 --injection-cmg 1000 --fuel-clph 361
~~~

Inputs are explicit synthetic values (centi-mg/cycle, centi-L/h), not a physical engine model. The simulator encodes known group 1 and 15 fields with the traced integer encoder and fills other populated fields with synthetic zero bytes. It emits complete application replies and ELM numbered segments, plus an offline decode and a same-source diagnostic/CAN encoding check. The latter requires a coincident raw sample and tests exact representability, not physical accuracy. The CAN signal and diagnostic value are not independent reference measurements. The host C tests exercise the production filter transaction helper, strict framing parser and configured formula/pattern decoding with synthetic normal, idle, fuel-cut and loaded cases, as well as wrong group/scale, clipping, truncated reply, negative reply, timeout and filter-restoration failure. This does not emulate BLE timing, adapter firmware, the full ESP32 task or actual CAN electrical behavior.

All nonnegative signed-16-bit fuel input codes (32768) are checked for consistency of the diagnostic and CAN integer encodings, excluding saturation from exact comparisons. Independent physical data remain required for calibration/learning. No hardware connection, transmission or firmware installation is necessary for these host tests.

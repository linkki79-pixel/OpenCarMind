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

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

Group 1.2 is the InjCtl_qSetUnBal injection request, not an independently measured sum of all delivered injections. Its value is copied into the fuel-calculation input. Do not configure it as the optional total injection fuel-estimation input. Subsequent static tracing identifies group 15.2 as FMTC_trqInr (modeled internal torque) and 15.4 as AccPed_trqInrDesSig (driver internal-torque request), not the gearbox-input torque. See the engine-load section below. The initial fuel-group work did not infer torque mappings from generic VAG group descriptions.

The separate [engine profile](../examples/crafter-ba5176.engine.custom_pids.example.csv) uses three existing custom slots (two distinct grouped read requests) for candidate display values. It verifies all eight cell signatures and rejects upper-clipped selected values. The scalar formulas use bin centres and are coarse estimates; ordinary OBD speed and fuel sources are unchanged. No profile is automatically loaded or used as a model-training label. The remaining five display slots may be filled with individually verified, compatible rows. Preserve the existing configuration and independently check the ECU identity and measurements before enabling.

## Simulated ECU replies without hardware

Run the deterministic host-only simulator:

~~~sh
python3 tools/crafter_engine_sim.py --rpm 2000 --injection-cmg 1000 --fuel-clph 361
~~~

Inputs are explicit synthetic values (centi-mg/cycle, centi-L/h), not a physical engine model. The simulator encodes known group 1 and 15 fields with the traced integer encoder and fills other populated fields with synthetic zero bytes. It emits complete application replies and ELM numbered segments, plus an offline decode and a same-source diagnostic/CAN encoding check. The latter requires a coincident raw sample and tests exact representability, not physical accuracy. The CAN signal and diagnostic value are not independent reference measurements. The host C tests exercise the production filter transaction helper, strict framing parser and configured formula/pattern decoding with synthetic normal, idle, fuel-cut and loaded cases, as well as wrong group/scale, clipping, truncated reply, negative reply, timeout and filter-restoration failure. This does not emulate BLE timing, adapter firmware, the full ESP32 task or actual CAN electrical behavior.

All nonnegative signed-16-bit fuel input codes (32768) are checked for consistency of the diagnostic and CAN integer encodings, excluding saturation from exact comparisons. Independent physical data remain required for calibration/learning. No hardware connection, transmission or firmware installation is necessary for these host tests.

## Engine load, pressure and injection timing

A subsequent static audit verifies 16 field correspondences using original BA/5176 code writers, unique 25-instruction local matches in the 383309 comparison images, physical reference metadata, and both BA calibration pages. The diagnostic encoder reads signed 16-bit cells and uses truncation toward zero, offset and clipping to a single byte. The following units are reference-backed candidates; no independent vehicle calibration has been performed.

| Group.cell (decimal) | Reference variable | Candidate interpretation | Format / parameter | Nominal step |
| --- | --- | --- | --- | --- |
| 4.2 | InjCrv_phiMI1Des | Main injection desired signed crank angle | 1B 1F | 0.30478 deg |
| 4.3 | InjCrv_tiMI1ET | Main injection electrical energization time | 16 0A | 10 us |
| 4.4, 22.3 | RailCD_pPeak | Rail pressure peak, not mean pressure | 64 45 | 6.80272 bar |
| 8.2, 15.4 | AccPed_trqInrDesSig | Driver internal torque request | 34 7A | 2.43902 Nm |
| 8.3 | EngPrt_trqLim | Engine protection torque limit | 34 7A | 2.43902 Nm |
| 8.4 | FMTC_trqInrLimSmk | Smoke-related internal torque limit | 34 7A | 2.43902 Nm |
| 11.2 | PCR_pBDes | Boost pressure target | 12 FF | 10.20408 hPa |
| 11.3, 24.4 | BPSCD_pFltVal | Filtered boost pressure | 12 FF | 10.20408 hPa |
| 11.4 | PCR_rBPACD | Boost-control ratio, not measured actuator position | 17 65 | 0.39216 percentage points |
| 15.2 | FMTC_trqInr | Modeled internal torque | 34 7A | 2.43902 Nm |
| 22.2 | Rail_pSetPoint | Rail pressure target | 64 45 | 6.80272 bar |
| 24.2 | APSCD_pVal | Ambient pressure | 12 FF | 10.20408 hPa |
| 24.3 | IPSCD_pFltVal | Filtered intake pressure | 12 FF | 10.20408 hPa |

Groups 4, 8, 11, 15, 22 and 24 have their full eight-cell response signatures checked in the offline decoder. Pressure fields are candidate absolute readings; subtract independently verified ambient pressure when calculating gauge boost, not a constant guessed from atmospheric conditions. The dashboard profile now uses a single group 24 read (2118): slot 4 BPSCD_pFltVal minus slot 2 APSCD_pVal. Both use the same 10.20408 hPa wire step, so the relative pressure in bar is (L-F)*10/980, with the two code-bin centres cancelling their common half-step. Both endpoints 00 and FF are rejected for either input, and the complete 26-byte reply layout is checked. The estimate retains negative pressure differences. The maximum difference error caused solely by the traced integer encoder is bounded by approximately 0.0102 bar; physical sensor accuracy and scaling still require independent on-car verification. The separate engine-load profile continues to expose absolute target and filtered pressures. Rail pressure is converted from the reference scale of 100 hPa per internal count to 0.1 bar per count. The angle factor is 3/128 degree per raw count; its sign/reference relative to TDC remains unverified. It is not a measured start of combustion or proof of actual hydraulic injection timing. The electrical energization interval is not a measured injection duration or fuel mass. No timing/pressure setpoints have been modified.

The separate [engine-load profile](../examples/crafter-ba5176.engine-load.custom_pids.example.csv) uses eight display slots with four distinct ordinary read-only requests (15, 11, 22, 4). Signed estimates use the nominal code value relative to its offset (truncation-toward-zero quantization), and nonnegative fields use bin-centre estimates. Signed clipping endpoints and positive upper clipping are rejected. The offline decoder gives candidate intervals instead of false precision. Existing profiles are retained and no profile is automatically loaded.

## Historical VCDS display-grid cross-check

The offline tool `tools/crafter_vcds_review.py` audits historical BA/5176 VCDS exports with groups 003, 011 and 022. It checks the ECU identification in the file header, the group and field order, units, finite numeric values and each group's own strictly increasing timestamps. The header alone is not evidence that every later reply has the same layout. A gap (default two seconds, an analysis setting) starts a separate segment. All twelve displayed measurement columns must remain compatible with the expected quantized display scales in that segment. Missing or incompatible values quarantine the entire segment, not just individual surprising readings.

~~~sh
python3 tools/crafter_vcds_review.py /path/to/closed-vcds-log.csv --max-gap-s 2
~~~

Conventional display steps used for this review are 21 rpm, 5 mg/str for group 003 air-mass columns, 10.2 mbar for group 011 absolute pressures, 6.9 bar for group 022 rail pressures, and 101/256 percentage points for the duty columns. The printed decimal precision is accounted for. These assumptions are display-grid checks, not independent documentation of every actual ECU reply. An alternate 2.44 or 10.2 step in a differently labelled column is a diagnostic hint only. The tool does not silently rename channels, accept partial segments, or use those values for calibration.

For compatible segments the tool compares inferred byte codes for the already statically traced group 011 and 022 fields to the BA integer inverse intervals. It excludes clipping endpoints 00 and FF from the bounded comparison. Inferred codes are not recorded wire bytes. A numerical difference between the conventional VCDS display formula and the BA inverse centre is not an error measured against a physical pressure sensor. Group 022's actual pressure label still does not establish that the internal variable is mean pressure rather than peak pressure. No atmospheric pressure is assumed to derive gauge boost. No group 015 fuel, DPF regeneration, CALID, transport or live identity is verified by these exports.

An optional `--secondary-log /path/to/normalized-pull.csv` reviews a separate normalized pull with timestamps and the seven columns RPM, specified and actual air mass, boost and rail pressures. It has no ECU identity header and may contain held or repeated readings. The report retains separate counts and the number of unique inferred codes, never pools it as independent evidence. The report includes input hashes, segment coverage and numeric summaries, not raw rows, VIN or VCID. Keep actual logs and their reports private. Exit 0 means at least one primary compatible segment; exit 1 means no primary compatible segment; exit 2 means invalid input. Synthetic tests exercise header, clock, missing data, changed layout, clipping and source separation. Existing firmware and learned state are unchanged.

## Apparent drivetrain-input power and fuel efficiency

The homologous reference writer and measurement metadata for BA CAN 0x312 D0-D1 identify its static torque source as CoDT_trqGbx (gearbox-related torque, internal scale 0.1 Nm/raw). This is separate from the FMTC_trqInr internal torque variable: the traced calculation includes correction terms and a subtraction before the CAN encoding. It is an ECU-model output, not measured dynamometer torque. The existing passive CAN decoder is unchanged.

The offline tool crafter_efficiency.py uses the existing replay CSV. It computes candidate power from static torque and RPM, and an apparent specific fuel consumption/energy ratio using candidate ECU fuel rate. Both density (kg/L) and lower heating value (MJ/kg), as well as a freshness limit and minimum positive power, must be supplied explicitly. Example with illustrative fuel properties, not measured properties of this vehicle:

~~~sh
python3 tools/crafter_efficiency.py decoded.csv --max-age-s 0.1 --density-kg-l 0.832 --lhv-mj-kg 42.6 --min-power-kw 1
~~~

For each 608 fuel observation, only preceding RPM and torque observations within the stated age are considered. Invalid readings are barriers. A signed power candidate may be reported for negative torque; apparent fuel-per-kWh and energy ratio are only reported for sufficient positive power and positive fuel with a valid BA layout. Power is torque * RPM * 2*pi / 60000 in kW. Fuel energy rate is volume rate * density * LHV / 3.6 in kW, and apparent g/kWh is mass flow in g/h divided by candidate kW. An energy ratio above one is rejected, not clamped. These are sample-wise estimates, not integrated trip efficiency, calibrated brake-specific fuel consumption, wheel power or measured engine efficiency. The same ECU model supplies both torque and fuel, so agreement is not independent evidence. The software does not train a model or modify any control parameter. Causal alignment and all invalid paths are exercised with synthetic captures, including C replay through the Python calculation.

## Shiftmatic passive CAN evidence

The BA/5176 engine receiver has separate standard eight-byte descriptors for 218 (incoming torque-request/status), 418 (incoming supplementary gearbox status) and 212 (outgoing engine torque/status). A static audit ties the receiver's actual-gear, target-gear and clutch-state outputs to reference measurement metadata FrmMng_stGear, FrmMng_numGearDes and FrmMng_stClth. No matching ordinary engine measurement descriptor for these three RAM variables was found. A follow-up audit of both BA calibration pages checked all 127 ordinary group numbers per page (337 and 338 resolved field slots) and the configured descriptor table. Neither physical nor functional service table contains service 22. The physical table has three service-21 entries including two special handlers, but neither special handler has been verified as a gear read. This is negative evidence limited to the engine ECU's configured ordinary diagnostic route, not a proof that J514 cannot report its measurements through a separate diagnostic address. [Ross-Tech's LT3 documentation](https://www.ross-tech.com/vcds/tour/LT3.php) does not advertise measuring-value support. No speculative custom-PID request or live gear indication is enabled. This is not a trace of J514's own firmware or proof of its reception of engine messages.

| CAN ID | Data bytes (zero-based) | Static interpretation |
| --- | --- | --- |
| 218 | 0–1 | Low 13 bits: requested torque; D0 bits 7/6/5: toggle/minimum/maximum flags |
| 218 | 2 | Target gear (high nibble), actual gear (low nibble) |
| 218 | 3 | Clutch-state mask E0, shift/manual bit candidates |
| 218 | 5 bit 7 | Even parity covering the complete 16-bit request word |
| 418 | 2 | Transmission temperature byte, FF unavailable |
| 418 | 4 | Supplementary target/actual gear nibbles |
| 212 | 2–3, 4–5, 6–7 | Three torque words with low-13-bit scaling |
| 212 | 6 bits 6/5 | Raw request acknowledgement/enable bits |

The engine receiver selects either 218 D2 or 418 D4 according to its internal transmission configuration and message availability. Both nibbles are separately dispatched through gear calibration tables; code FF at byte level is treated as unavailable. Both pages support ordinary forward gear-code mapping, but some internal table entries are flags or aliases, not gear numbers. The offline replay retains both sources and every raw nibble. It labels only common neutral, 1–6 and reverse code 11 as gear candidates, cross-referenced to the public [W211 CAN matrix](https://github.com/rnd-ash/mb-w211-pc/blob/main/can_spec_canc.txt). Other codes are not converted to ordinary gears. No automatic source selection or physical gear-completion claim is made.

Clutch state is decoded exactly as the BA receiver's D3 high-bit mapping: 20→10, 40→01, 80→04, A0→08, C0→02, all other masks→80 (hex). The comparative [Mercedes CAN C descriptions](https://github.com/rnd-ash/W203-canbus/blob/master/DAT_TRANSLATOR/DECODED/w211_w219%20CAN%20C%20ENGLISH.txt) associate the three single bits with closed/open/slipping indications. The BA metadata corroborates that the resulting variable is clutch state, but the physical meaning of mixed states and behavior of this J514 require independent confirmation. Keep raw/mapped values rather than inventing a clutch travel or torque. D3 bit 1 and bit 0 of 218 and D3 bit 5 of 418 are shift/manual status candidates based on the comparative matrix, not independently verified actual shift transitions.

The torque request parity check is the XOR parity of all 16 bits of D0–D1 together with D5 bit 7. It does NOT cover the gear or clutch data. The receiver also monitors the changing toggle bit and other state conditions. The offline decoder reports nominal wire torque 0.25*raw13 - 500 Nm and BA's integer-decoded candidate (floor(raw13*25/10)-5000)/10 Nm; their rounding may differ by 0.05 Nm. It emits neither numeric request for no request flag, parity failure, simultaneous min/max flags, reserved 1FFF or conservative ceiling 1FFE. This classification is not the ECU's complete accept/reject state machine. A valid number does not demonstrate that the ECU accepted or applied it. The 212 torque fields are separately preserved with candidate labels from the comparative matrix. Its D6 bits are independent of numeric-word validity; the original ECU derives them using internal request flags and torque comparisons. They are not definitive acknowledgement of any individual observed frame.

418 D2 is converted in the BA receiver to 2231+10*raw in tenths of kelvin with an internal clamp and FF fallback. This supports candidate display raw-50 degrees C, consistent with the comparative temperature description; no vehicle measurement has confirmed the sensor's physical identity. The decoder rejects FF rather than substituting the internal fallback.

The expanded replay retains all prior CSV columns, adds the three frame types and new shift fields at the end, and keeps fields of other frame types blank. No transport is added. All 65536 request words with both parity bit settings (131072 combinations), all 256 gear/clutch/temperature codes, and malformed/non-classic frame conditions are exercised by the host tests. Existing CAN/fuel/efficiency tools retain compatibility; efficiency analysis ignores the three additional frame types rather than treating a requested torque as output torque.

For an offline review of a closed decoded capture:

~~~sh
python3 tools/crafter_shift_review.py decoded.csv --max-age-s 0.1 --max-gap-s 0.2
~~~

Both time limits are operator-supplied analysis parameters, not factory timing thresholds. The review rechecks the relevant decoded fields against the raw frame, compares 218 and 418 observations at most once per pair, reports disagreement and unknown codes, records gear-code changes within each individual source, and counts the 218 toggle transitions and gaps. Invalid/unmapped gear codes and excessive gaps break per-source transition continuity. It reports 212 response bits following a preceding fresh eligible 218 request; the association is temporal, not proof of causal acknowledgement. Missing/stale observations are counted separately. No shifts are declared physically completed. Exit 0 means at least one of each frame type, not a passed vehicle test. Exit 1 means missing frame coverage; exit 2 means invalid input. Synthetic captures exercise the same C decoder and Python analysis. No ECU write, active transmission, runtime board change, or J514 diagnosis is implied. The review also summarizes candidate gear-code counts separately for each source and the 418 temperature range (raw byte minus 50, FF unavailable). An explicit, local [dashboard appendix](DASHBOARD.md#optional-shiftmatic-evidence) can present this evidence alongside an existing drive report without claiming their clocks are aligned.

### Cross-source gear observation episodes

The offline review additionally requires two successive, mutually agreeing 218/418 pairs with equal actual and target gear codes before establishing an observed origin. An episode opens on a mutually agreeing changed target with the prior actual code or neutral. It retains observed divergence, first target agreement and repeated target agreement separately. A direct jump from one settled code to another is not an observed divergence episode. Raw clutch-state counts and both shift bits are retained for accepted pairs. A second target change, unexpected actual code, renewed divergence, duplicate source timestamp, unpaired replacement, stale pair, unmapped code, source gap or source disagreement terminates continuity. Every pair consumes one observation per source; unequal source cadences may reduce coverage. The reported span is measured between accepted pair completion timestamps, not the physical shift time. A capture boundary is not a completed shift. No physical shift count, verified clutch movement or accepted command is inferred.

VW's [SSP 372, Shiftmatic 0B81](https://www.diysprinter.co.uk/reference/Shiftmatic%20Gearbox%200B81%20Self-study%20Programme%20SSP_372.pdf) identifies G270 as the hydraulic pressure sensor, G162 as the clutch travel sender and G604 as the gear position sensor. The documented pressure control switches the pump on below 39 bar and off at 55 bar (training reference, not a diagnostic acceptance threshold). These sensors are connected to J514; the manual does not establish a read-only diagnostic identifier or CAN scale for hydraulic pressure or clutch travel. Neither is guessed from the engine-side messages. The [LT3 VCDS support description](https://www.ross-tech.com/vcds/tour/LT3.php) does not advertise measuring values. J514 identity and actual measurement availability must be checked independently on the vehicle using supported read-only tools. Preserve the capture and exact source timestamps; do not activate the hydraulic pump or command shifts from OpenCarMind.

The separate [experimental condition review](SHIFT_HEALTH.md) can assess signed clutch speed differences and pump/pressure observations from independently identified, synchronized reference CSV data. It does not supply or guess ASG906 diagnostic identifiers.

## BA/5176 Mode 09 identity support

The original physical and functional application tables both select the same Mode 09 wildcard handler. Its calibration pointer selects the same nine Mode9PID slots on both BA calibration pages: 00 01 02 03 04 00 00 00 00. The reference metadata names nine contiguous Carb_Mode9PID0_C through Carb_Mode9PID8_C slots; reference values differ and are not substituted for the BA table. The code dispatches through the configured identifier list. VIN has a CAN single-item/17-byte path and CALID has a CAN count plus 16 bytes per item path. A generic CVN handler exists, but 06 is absent from the BA-selected nine-slot list. The runtime list-count initialization was not independently recovered, so 49 00 01 50 00 00 00 is a predicted support reply if the listed entries are used, not a recorded response. The generic handler alone does not establish support. No independent alternative engine calibration checksum was verified. The current vehicle software has not been identified live.

The production identity scan reads the physical engine's 0900 reply before individual identifiers, with an explicit receive filter restored after each query. A valid bitmap that excludes 06 prevents an unnecessary CVN query; VIN and CALID can still be acquired when advertised. The strict memory key is not weakened: absent CVN means no persistent learning; the explicit local legacy identity pin described in [the model documentation](MODEL.md#vehicle-bound-diesel-learning-memory) permits session-only learning if the complete identity matches. Without the pin only generic readings are enabled. No checksum is guessed, substituted from another car, or computed from the CALID string and called CVN. A later older-ECU persistence policy would need an explicitly accepted alternative identity contract and reflash handling. An exact older-ECU support bitmap is not hardcoded. See [Mode 09 definitions](https://py-obdii.readthedocs.io/en/latest/api/modes/mode_09.html).

Synthetic host tests run the same capability/identity scanner and filter helper, cover the BA-predicted bitmap, all required identifiers, explicit NO DATA capability response, unsupported/malformed/multiple replies, VIN conflict, count mismatch, filter restoration failure and link change. Session metadata records the identification result and the observed bitmap/counts, without adding raw VIN or CALID values. No source ECU image or vehicle data is included in the repository. No diagnostic session, write, or physical test was performed.

## BA/5176 Mode 01 support

Both original BA calibration pages select the same 25-entry Mode 01 identifier table through the calibration pointer at r15 + 0x12c. Static dispatch and descriptor tracing verify the following 15 distinct configured measurement identifiers (24 has two descriptor entries): 04, 05, 0B, 0C, 0D, 0F, 10, 11, 1C, 1D, 23, 24, 49, 4D and 4F. The remaining slots contain the unused sentinel. Load, coolant, speed and accelerator pedal D have one-byte values; RPM and MAF have two-byte values. This verifies the configured IDs and response widths, not independent sensor calibration. Fuel type 51 and direct fuel rate 5E are absent. No live OBD replies have been captured.

The statically predicted 0100, 0120 and 0140 masks are 983B8019, 30000001 and 008A0000, respectively, including status and continuation bits. These are synthetic test expectations, never hardcoded replacements for the connected ECU's actual replies. The opt-in BA profile supplies diesel identity and the separately validated 015.3 ECU fuel proxy. The lack of a standard fuel-rate PID is not evidence that an unvalidated manufacturer value measures physical fuel flow.

A host cadence regression uses these three expected masks, the production reply parser, the opt-in profile, and simulated manufacturer reads every fifth polling cycle. The 140-cycle fixture has 28 label rows; after the required 16 training and eight validation labels, it has 20 intervening prediction opportunities. The earlier request-first feature selection yielded zero predictions in those 20 rows; the corrected standard-first selection yields 20, without training on predictions. The other 92 rows remain missing before validation. Separate request-only cells are still tested. This proves behaviour in the synthetic fixture, not actual adapter speed, real-world coverage, or fuel-rate accuracy.

## Engine-side readiness and on-vehicle acceptance

The current experimental BA/5176 implementation has generic Mode 01 readings, opt-in strict manufacturer-specific decoding, diesel fuel-source guarding, an isolated adaptive diesel fit and a closed-drive research report. The following distinguishes implemented software from physical validation. Historical VCDS display-grid compatibility is evidence only for the labelled historical measurements, not raw reply or live device validation.

| Feature | Implemented evidence path | Remaining physical acceptance |
| --- | --- | --- |
| RPM, speed, coolant, load, pedal | Generic read/strict diesel-tail parser | Connected ECU capabilities, freshness and reference comparison |
| Boost target, actual absolute and relative | BA group 011 and 024 candidates; same-response ambient subtraction | Actual raw replies, ambient and pressure reference; historical display-grid check only |
| Rail target/peak | BA 022 and 004 candidates | Raw reply and distinction between actual peak and mean pressure |
| Injection and torque | BA groups 001, 015, 004, 008; desired angle and request, not measured delivered injection or crank torque | Independent reference and sign/scale validation |
| Fuel rate | Direct PID 5E if available, explicit ECU proxy and separately validated diesel fit | Verify support and compare against independent fuel measurement; proxy not a direct measurement |
| DPF/EGT | BA 067, 068, 069, 070, 073, 075 candidates | Raw replies, independently observed thermal behavior and counter resets |
| DPF duration, spacing and partial litres | Offline observation runs, conditional spans and chronological fuel-reference comparison | Independently observed events, verified counter semantics and actual additional fuel; no forced regeneration |
| ECU identity | Physical Mode 09 scan, strict CVN or explicit local CALID/VIN pin | Actual vehicle identity acquisition, safe fallback and reconnect test |

All example profiles are off by default, with at most eight custom display slots per selected profile. The acquisition/report modes are not a claim that every signal is simultaneously displayed. No hardware flash, physical regeneration, CAN transport or live model accuracy has been established by the host tests. Use stationary read-only acceptance first and safe normal driving only after successful device/adapter verification. Retain the original logs privately and share only independently reviewed, non-identifying findings. See [the dashboard report](DASHBOARD.md#control-observation-duration-spacing-and-partial-fuel-volume) for the observation bounds.

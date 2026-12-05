# The on-board models: CarMind E.V and CarMind R.E.V

The firmware carries two models and runs one at a time. Most of this page is about CarMind E.V. [CarMind R.E.V](#carmind-rev) is a smaller model that keeps learning your car's fuel use on the board. The firmware on `main` starts a new S3 board on R.E.V. The tagged 2.5.1 release starts it on E.V.

One highly generalized and small convolutional network runs on the ESP32-S3 and answers two questions every time an OBD row arrives. What is the car doing right now, and what are three things the OBD port does not report? This page is for people who use the board. The model is a small quantised network run by ESP-DL. It takes about 89 KB on the chip and about 3.5 ms per run.

## What it reads

The model looks at the last 5 seconds, cut into five one-second bins. Ten channels are defined, in this order: rpm, speed, engine load, MAF, throttle, short-term fuel trim, long-term fuel trim, coolant temperature, intake temperature and MAP. The model reads the first nine. MAP is always fed as missing (`trained` is false for it in `ml/onboard/norm.json`).

Cars report different PIDs, so the model is told which values are present. A channel the car does not report is marked missing, and the model still answers. Rpm and speed matter most, so keep them in your adapter's PID list.

The firmware builds the window when a row arrives. The newest bin ends when the row arrives, each earlier bin ends one second before the next, and each takes the latest sample in its second. If a channel has no sample in time, its last value is held for up to 3 seconds (`CARMIND_ML_HOLD_S`), and after that the bin is marked missing. At 1.4 s per row, a 5 s window holds about three rows.

## What it answers

Manoeuvre, one of four classes in this order: stopped, braking, accelerating, cruising.

Three estimates:

| Estimate | Unit | `.ml.csv` column |
|---|---|---|
| brake pressure | bar | `est_brake_pressure_bar` |
| flywheel torque | N m | `est_flywheel_torque_nm` |
| fuel rate | L/h | `est_fuel_rate_lph` |

The firmware uses the fuel estimate only when the car reports neither a fuel-rate PID nor MAF. It is then shown in amber.

## Where the answers appear

- Page 5 of the board shows what the model sees and its three estimates for the newest window.
- Every row adds one line to the drive's `sNNNNNN.ml.csv` file on the SD card. The columns are `window_seq`, `start_ms`, `end_ms`, `model`, `manoeuvre`, `p_stopped`, `p_braking`, `p_accelerating`, `p_cruising`, `est_brake_pressure_bar`, `est_flywheel_torque_nm`, `est_fuel_rate_lph`, `latency_us`, `queue_ms` and `model_name` (`ev` or `rev`), followed by the R.E.V columns, empty with E.V. The `p_` columns are the class probabilities. The `model` column holds the first 12 hex digits of the model file's hash, so every answer can be traced to the exact weights. [CONFIGURATION.md](CONFIGURATION.md) has the rest of the file layout.

## Scores

Scores of the version on the chip, on data held out from training:

| Test set | Manoeuvre | Fuel R² |
|---|---|---|
| Public KIA drives | macro-F1 0.887 | 0.947 |
| Two drives of my car | 98.5 % in an allowed class | 0.884 |
| 37 VED cars the model never saw | 96.1 % in an allowed class | 0.940 (0.688 with MAF hidden) |

"In an allowed class" means the answer is one of the classes the labels allow for that window. Where there is no brake switch, "braking or cruising" counts as correct either way. The VED score with MAF partly measures the fuel formula, because the target is computed from MAF. The "MAF hidden" score is the one that matters, since that is when the board uses the estimate. Brake pressure (R² 0.46) is the weakest estimate.

## Limits

- Outside one data set there is no brake-switch signal, so braking and cruising are partly ambiguous.
- No diesel car is in the data.
- Brake pressure is the weakest estimate.
- The fuel estimate on MAF cars has not been checked against a measured fuel rate.
- The road numbers for this model are not measured yet.

## CarMind R.E.V

R.E.V reads the same inputs and gives the same answers as E.V, from a model about half the size (about 64 KB on the chip). It adds learning on the board, for fuel only:

- While the car reports its fuel rate or its airflow, R.E.V checks how its own fuel estimate would have done without the airflow reading, and slowly adjusts that estimate to your car. A change is kept only if it does better on the most recent part of the drive, and it goes back to the factory setting if it ever does worse.
- On cars that report engine load, it also learns how much air your engine takes in, which gives a second fuel estimate.
- When the airflow reading is missing, the board uses whichever estimate has been closest on your car. It is shown in amber, like every estimate.
- Fill-ups: you enter the fuel you pump in the desktop app's Fuel page (litres or gallons, filled to the click-off or not), or the car's trip-computer average. The board compares that with the fuel it counted between full tanks and corrects all its fuel figures by one factor. This works with E.V too.

Switch models on the desktop app's Board page, over the USB cable. The choice is kept after a restart. What R.E.V learned is saved on the SD card (`obd/rev_state.bin`) and kept when you switch back to E.V. In safe mode nothing learns, and the fill-up correction stays as it was.

R.E.V is newer than E.V. The firmware on `main` starts a new S3 board on R.E.V, and the tagged 2.5.1 release starts it on E.V. With R.E.V, every `.ml.csv` line also has the measured fuel over the last 5 s, the factory and learned estimates with the airflow reading hidden, and the learning counters. Every main CSV row has the fuel rate before the fill-up correction (`fuel_lph_raw`), the factor (`fuel_cal`) and the uncorrected trip total (`trip_fuel_raw_l`). A forecast of the next moment's manoeuvre is planned for a later R.E.V.

## Files

| File | What it is |
|---|---|
| `ml/onboard/onboard.espdl` | the model |
| `ml/onboard/norm.json` | channel order, means, standard deviations and which channels were trained |
| `ml/onboard/targets.json` | class names, estimate names, means and standard deviations |
| `ml/onboard/export.json` | model name, file sizes and hashes, target chip and quantisation type |
| `main/ml_params.h` | generated from the files above by `tools/gen_ml_params.py` |
| `ml/onboard/rev/` | the same four files for CarMind R.E.V |
| `main/ml_params_rev.h` | generated from them by `tools/gen_ml_params.py ml/onboard/rev main/ml_params_rev.h MLR` |

## Data

Trained on public data, the HCRL Driving Dataset (Kwak, Woo and Kim, PST 2016) and the Vehicle Energy Dataset (Oh, LeBlanc and Peng, 2020, Apache-2.0), plus drives from my own car. The full model description is kept privately.

## Experimental diesel local learner

The embedded E.V/R.E.V neural networks were trained without diesel data. The diesel path deliberately does not retrain their weights, infer diesel fuel from the commanded equivalence ratio (PID 44), or use their gasoline airflow/friction priors. PID 44 reports a commanded lambda, not independently measured diesel air/fuel ratio; its encoded range is approximately 0–2 ([J1979 PID listing](https://www.dashlogic.com/docs/technical/obdii_pids)). The fuel identity is established using PID 51 (diesel values 4, 19, 23), or an explicitly configured diesel custom profile. On a connection that reports PID 51 support, factory predictions remain suppressed while identity is unresolved. A recognized diesel stays diesel for that connection; conflicting non-diesel identification disables the diesel estimator. If PID 51 is unsupported and no explicit diesel configuration is supplied, legacy unknown-fuel behavior remains, since the board cannot identify the fuel type from absence alone.

The local estimator is part of the existing R.E.V selection, not another embedded neural network. It keeps up to 64 bounded cells in RAM per drive. It learns a separate fuel-rate mean within a narrow RPM and demand cell, using either:

- Fresh standard RPM, calculated load and accelerator-pedal D signals (preferred); or
- Fresh standard RPM and a separately verified manufacturer injection-quantity request when the standard feature set is unavailable (not a fuel label).

Only warm-engine rows (coolant 60–120 °C, no more than 10 s old) with paired, newly read features and a fresh rate observation no more than 2 s old can teach it. On CAN the engine must be physically selected and verified by the existing discovery path. Strict one-reply parsing is used for the relevant standard PIDs. Acknowledged adapter filtering is still not independent proof of sender identity.

Labels are the ECU-reported fuel rate PID 5E, or, if that PID is not supported, one explicitly opted-in manufacturer ECU fuel-rate proxy. The latter is not a direct physical flow measurement. Source families never share fitted cells. If the selected label source changes during a polling attempt, the old fit cannot be used even before the first label from the replacement source arrives; prediction permission requires a fresh observation. No old-source estimate fills the gap. Total-injection estimates, commanded lambda, gasoline predictions, the diesel model's own predictions and injection-quantity requests are not labels. Custom proxy and request groups are co-scheduled in the same slow rotation; each existing query is performed once per rotation rather than polled twice. Standard features take precedence during both training and prediction: a fit must remain usable between the slower manufacturer queries. The injection-request feature family remains available separately when load or pedal is missing. Each label is counted only once.

Each cell requires 16 chronological training observations followed by eight later validation observations, with at least two seconds between counted labels. The candidate mean is frozen during validation. Its held-out mean absolute error must be at most 0.25 + 0.10*mean L/h and maximum error at most 0.5 + 0.20*mean L/h. The cell must also have positive mean and the later features must lie within observed training support. These are engineering acceptance thresholds, not a claim about physical accuracy. Predictions use only a validated cell within its observed feature bounds and with a supporting label no more than 120 s old. A new contradicting label revokes the estimate; correlated labels are not counted twice. A zero/near-zero label is not fitted into a positive-fuel mean. It revokes positive prediction permission and discards the contradicted feature cell when the feature is identifiable. The next positive fit must train and validate again. Invalid, stale and out-of-support inputs yield no estimate. No extrapolation across cells. Cell capacity is fixed; the oldest cell can be replaced when full.

Fuel source order for known diesel: fresh direct rate (pid), explicit manufacturer proxy (diesel_ecu), verified total-injection estimate (inj), then validated local fit (diesel_fit). The last three are estimates. Missing or malformed label acquisitions do not teach; a present but invalid/clipped proxy prevents a fallback on that attempt. All prior source enumeration values are preserved. The gasoline network's history/results are invalidated across drive and suppression changes, and gasoline fuel/physics/calibration/tank learning is not updated from diesel rows. No old learned file is deleted or reinitialized. Legacy gasoline fill-up and torque/tank estimates are not applied to diesel in this initial implementation. The general pattern layer is separate. The diesel fit retains vehicle-bound training statistics when strict ECU identification and storage checks succeed. A verified identity without usable storage, or an explicit legacy identity match, permits session-local learning only. Without verified identity the fit is disabled. No synthetic calibration or restored prediction permission is shipped. Session metadata records the label source, counts, accepted cells, invalidations and estimates. A local fit is still only an estimate of its ECU label, not a certified physical fuel rate.

The [optional Crafter learning profile](../examples/crafter-ba5176.diesel-learning.custom_pids.example.csv) uses the already traced 015.3 ECU flow and 001.2 injection request. Do not activate that template before confirming the actual ECU version, physical engine address, adapter behavior and both field scales against independent data. Existing Crafter display profiles mark diesel but leave those roles inactive. There is no automatic training on the synthetic simulator's values. Torque, pressure and timing fields remain separately available for research; they are not yet features of this first local model. The BA/5176 static Mode 01 support table includes RPM, load, pedal D, coolant and speed, but does not include fuel type (51) or fuel rate (5E). An explicitly verified diesel profile and manufacturer fuel proxy are therefore necessary on this ECU; see [the static support audit](CRAFTER_CAN.md#ba5176-mode-01-support). The persistent learner still needs actual independently validated diesel data. The neural networks themselves have not been retrained.

Host tests exercise the production C learner, separate identities and label provenance, strict chronological training/validation, source change, invalid/repeated labels, cold/range eligibility, cell support, timestamp wrap, fuel cut, drift and expiration. A deterministic synthetic two-cell comparison demonstrates the fitting logic against a pooled-mean baseline; it is not a road test or measured diesel accuracy.

### Vehicle-bound diesel learning memory

On an active, non-safe-mode R.E.V diesel connection, the firmware attempts a bounded read-only Mode 09 identification sequence after the physical engine is selected. This implementation supports normal-addressed 11-bit ISO-TP (ELM protocol 6 or 8, request address 7E0–7E7). A strict, receive-filtered 0900 capability request precedes the VIN (0902), calibration identifiers (0904), and calibration verification numbers (0906). An explicit, complete NO DATA response to 0900 retains the strict individual-read route; malformed/ambiguous replies, timeouts and filter failures stop identification. Advertised unsupported identifiers are not queried. VIN and CALID are still acquired if advertised, even when CVN is not. All required identifiers must come from the physical engine. Missing CVN does not enable persistent memory. Complete replies are checked for item count and exact length. One to four fixed-size 16-byte CALID and matching four-byte CVN items are accepted; missing/placeholder/mismatched values fail closed. See [Mode 09 definitions](https://py-obdii.readthedocs.io/en/latest/api/modes/mode_09.html). These are ECU-reported identifiers, not cryptographic proof of the installed calibration or adapter authenticity.

For an older ECU that explicitly advertises VIN and CALID but not CVN, an optional local identity pin can authorize experimental diesel custom readings and session-only estimates. Place a single line in `diesel_legacy_id.txt` next to `custom_pids.csv`, using the format `OCM-LEGACY-1 PROTOCOL HEADER VIN CALIDHEX`. Replace each placeholder with independently verified readings from that physical engine: protocol 6 or 8, three-character request address, exact 17-character VIN, and 32 uppercase hexadecimal characters per 16-byte CALID item, concatenated in ECU response order including padding. The VIN must agree with the physical engine and any broadcast VIN. The adapter's engine selection and RPM support must also verify. A timeout, malformed reply, advertised CVN that fails to read, mismatched pin, unsupported protocol or absent file cannot authorize this path. There is no shipped pin and no automatic enrollment. The local pin contains private vehicle data; do not commit or publish it. Remove it after ECU replacement or reflash and independently reverify all profiles and identifiers before recreating it. CALID is not a checksum and can remain unchanged after a reflash.

To collect the exact identifier without transcribing raw hexadecimal replies, create the optional local file `diesel_legacy_capture.txt` in the same `obd` directory, containing only `OCM-LEGACY-CAPTURE-1` (with or without a final newline). On a later connection, if a valid legacy identity is read and no active pin exists, the firmware can save `diesel_legacy_candidate.txt` locally. No additional diagnostic commands are sent. The candidate does not enable any experimental reading. It is created exclusively, never overwritten, and must be independently checked against the actual engine and intended calibration/profile before being copied to `diesel_legacy_id.txt`. Remove the capture marker afterwards. If a candidate already exists, including an incomplete file left by a power cut, remove it yourself before collecting a new one. The firmware does not promote or repair a candidate. The same logger lock used for checkpoint I/O protects the file operations. These files contain private vehicle identifiers; keep them on local storage and do not include them in logs, reports or uploads.

Without accepted identity the experimental diesel profile is not polled, manufacturer/injection/learned fuel estimates are disabled, and only generic readings (including a valid direct ECU fuel-rate PID if present) remain. With a matching legacy pin, the explicitly loaded experimental profile can be polled; learned estimates still require fresh validation. No legacy checkpoint is loaded or written. The session metadata records strict, legacy or generic-only matching without adding the pin or raw CALIDs. Actual compatibility and field scaling remain unverified.

The canonical key includes VIN/CALID/CVN bytes, protocol, physical request address, reported fuel type, supported PID bitmap, label source, and exact manufacturer proxy/request definitions including formula, units, response pattern and addressing. A later identity conflict disables reuse and writes. Unknown identity, unsupported transport, unavailable storage or a changed configuration does not silently inherit another car's model. Session-local learning requires verified strict identity or the explicit legacy match.

Two independently checked files in the local state directory hold alternating generations. The name contains a VIN and compact key CRC locator, while the full key inside the record must match exactly. Treat these files as private vehicle data. Each 2964-byte record has magic DSLM, version 1, generation, canonical key, fixed-width training statistics and trailing IEEE CRC32. Semantic checks cover source, counts, finite bounds/sums, cell keys and uniqueness. Incompatible cell/bin/validation changes must bump the version. The newest valid generation is restored. Save writes only the inactive slot, checks write/flush/fsync/close, and reopens it for verification. A torn new record falls back to the remaining valid one. An interrupted first write can use the missing second slot. Unknown versions, valid foreign records, ambiguous generations or both damaged slots fail closed. This is not a guarantee against filesystem-wide or card/controller failure.

Partial training cells retain their counts, sum and feature bounds. Completed cells retain their frozen mean via those sufficient statistics. Every restored cell starts unready: previous holdout progress, timestamps and prediction permission are not restored. A completed cell requires eight fresh validation observations from its original source and support; partial cells finish training first. Historical counters survive, and revalidation can increment them. New contradictions and expiry revoke eligibility.

The OBD task owns the model. The logger lock serializes checkpoint operations with log writes, unmount and quiesce; SD quiet mode prevents new checkpoint I/O. Dirty state is saved at most once per minute and at orderly drive end. Unexpected power loss can discard changes since the last confirmed write. Failed writes are reported. Session metadata records persistence mode, generation, restored labels/cells, saved label count and save failure. A changed link epoch ends the previous polling loop. The owning task binds its command attempt to one subscribed connection, rejects replies after an epoch change, and does not restore an old receive filter on a replacement connection. Host tests cover interruptions at all four boundaries of a filtered read and all 13 boundaries of a complete four-query identity scan. They do not prove physical BLE scheduling or adapter behavior. The gasoline rev_state.bin, calibration and tank memory remain separate.

Host tests cover changed identity/roles, Mode 09 counts and lengths, partial and completed cells across an unrelated uptime, fresh validation, changed fuel relationship, stale writers, CRC/semantic corruption, unknown format, and all 2964 truncated lengths of a new record while retaining an earlier valid record. These are host simulations, not physical SD power-cut or live vehicle acceptance tests.

### Acquisition timing and simulated drive acceptance

The production diesel poll loop moves supported RPM, load, pedal D, coolant, speed and direct fuel-rate requests to the end of the polling cycle, after ordinary slow reads, raw-only queries, adapter voltage and DTC work. Already-due proxy/request groups also move to the tail and remain grouped; the injection request is read before the proxy when both are due. Coolant is promoted to the tail if supported. A short slow list is visited at most once per cycle. The shared rev_diesel_cycle gate uses the complete acquisition interval (start through completion), not only the reply completion time. Fuel/features and speed must be from the current cycle within 2 s; coolant must be newly read within 10 s and in the warm range. The strict standard parser distinguishes an explicitly completed NO DATA reply from malformed/negative/partial replies, timeouts, sentinel values and disconnects. A stale valid reply is not equivalent to a missing response. The separate manufacturer inputs also require complete signature-checked replies. Invalid primary labels revoke positive prediction eligibility; an independent fresh rate source can still supply an explicitly marked value. Source families remain separate. Total delivered injection estimates require both complete fresh reads and are not learning labels.

Diesel trip integration uses trapezoidal averages of consecutive valid speed and fuel endpoints, not the current value applied retroactively to a missing interval. Invalid rows, entire failed cycles, and gaps greater than 10 s break continuity. Instantaneous economy also requires a fresh speed value. Trip distance and litres therefore cover only accepted intervals, not a reconstruction of omitted distance or fuel.

The host C tests use the shared production Mode 01 parser, strict KWP reply and CSV formula decoder, fuel gate, learner, source picker, trip integrator and actual checkpoint file routines. A synthetic clock compares a 5 s diagnostic delay before/after the fuel read: 0/24 fresh pairs in the earlier ordering versus 24/24 in the tail ordering at the chosen 100 ms response latency. Three synthetic proxy operating cells receive 72 chronological training/validation labels and 24 later intentional NO DATA observations, with 24 fit results and MAE 0.052 L/h against the synthetic input rates. A separate 2400-cycle stress case spans uptime wrap, 5 s diagnostic delays, stale/malformed responses, no-data, identity/link changes, cold engine, and fuel cut. The final result is 2088 direct PID rows, 192 fit rows, 120 missing rows and zero invariant violations. The new zero-label rule was prompted by this stress case: positive fits no longer mix a cut sample into their mean. Save/reload of the proxy model preserves training statistics; eight fresh observations are needed before its restored cell can predict. Older checkpoint records remain structurally compatible and still require fresh validation.

These are deterministic synthetic host experiments, not tests of actual BLE timing, the full FreeRTOS OBD task, physical CAN, adapter filters, or real engine accuracy. Actual cadence, measurement coverage, calibration and performance still require a device and independent reference measurements. No synthetic observations are installed as learned state.

### Experimental DPF-aware offline fuel comparison

The [optional closed-drive DPF fuel review](DASHBOARD.md#optional-dpf-fuel-comparison) keeps candidate thermal-control observations out of its clear-mask research reference and validates the latter chronologically before calculating signed differences. It uses the existing raw capture and report, with no change to the live R.E.V learner or stored checkpoints. A control-mask candidate is not yet a verified physical regeneration state. Independent vehicle evidence and a prospective comparison are required before using this signal to gate live learning.

# Crafter BA/5176 DPF measuring groups (offline research)

The following group-cell mappings were independently traced in two Crafter ECU images, then checked against the original BA/5176 group and conversion tables. Both BA calibration pages give the same mappings for these fields. Volkswagen's Crafter 2006 maintenance guide (December 2014, section on ash mass, printed p. 45) independently identifies group 68 as the ash-mass measuring block.

This is static evidence, not a recorded vehicle response. The original BA/5176 service-dispatch tables establish the KWP2000 ReadDataByLocalIdentifier (0x21) application request, with the measuring group number as its one-byte local identifier. The positive response uses 0x61 and echoes the group. The expected application-layer response is 26 bytes, with eight three-byte cells. Static transport tracing also connects physical request CAN ID 0x7E0 to response CAN ID 0x7E8 using normal-addressed ISO-TP. Functional CAN ID 0x7DF selects a different OBD service table. The on-car bus speed, session requirements, adapter behavior, current ECU software identity and real-vehicle compatibility remain unverified. There is no active diagnostic client or enabled firmware profile.

| Group (decimal) | Read-only application request (hex) | Positive reply prefix (hex) |
| --- | --- | --- |
| 67 | 21 43 | 61 43 |
| 68 | 21 44 | 61 44 |
| 69 | 21 45 | 61 45 |
| 70 | 21 46 | 61 46 |
| 73 | 21 49 | 61 49 |
| 75 | 21 4B | 61 4B |

These are application messages, not CAN frames. Do not use the separately identified service-22 response routine to infer a two-byte DID for these measuring groups. For generic KWP measuring-block framing, see [CANExplorer's description](https://akj7.github.io/CANExplorer/user-guide/kwp2000-tp20/); the BA/5176-specific layout comes from the static audit, not a claim that the Crafter uses VW TP2.0.

| Group (decimal) | Cell | Candidate signal | Format/parameter (hex) | Nominal quantization |
| --- | ---: | --- | --- | --- |
| 67 | 1 | Pre-turbo temperature candidate | 05 3C | 6 °C display step |
| 67 | 2 | Pre-DPF model/selected temperature candidate | 05 3C | 6 °C display step |
| 67 | 3 | Differential pressure | 71 FF | 2.5 hPa |
| 67 | 4 | Differential-pressure sensor offset | 71 FF | 2.5 hPa |
| 68 | 1 | Maximum soot-load ratio | 17 65 | 100/255 percentage points |
| 68 | 2 | Ash mass | 08 0A | 1 g |
| 68 | 3 | Learned ash-load ratio | 17 65 | 100/255 percentage points |
| 69 | 1–4 | EGT control-state word (big-endian bytes) | 10 FF | Raw bytes |
| 70 | 1 | EGT control-state low byte | 10 FF | Raw byte |
| 70 | 2 | Cumulative regeneration maximum-timer variable | 3E C3 | 50 s |
| 70 | 3 | Regeneration lock counter | 30 00 | Raw byte |
| 70 | 4 | Counter-reset status | 30 00 | Raw byte |
| 73 | 1 | DPF fuel-volume accumulator | 13 1B | 10/37 L |
| 73 | 2 | Distance since regeneration | 5C 0A | 10 km |
| 73 | 3 | Time since regeneration | 08 78 | 10000/14 s (about 11.9 min) |
| 73 | 4 | Maximum soot-load ratio | 17 65 | 100/255 percentage points |
| 75 | 1 | Pre-turbo temperature candidate (same source as 67.1) | 05 3C | 6 °C display step |
| 75 | 2 | Pre-DPF temperature candidate | 05 3C | 6 °C display step |
| 75 | 3 | Maximum soot-load ratio | 17 65 | 100/255 percentage points |
| 75 | 4 | Post-DPF temperature candidate | 05 3C | 6 °C display step |

The maximum soot-load ratio is not a soot mass in grams. The distance and time candidates are coarse counters. In particular, they are not enough to determine the exact end time of a regeneration. Neither these values nor a DPF warning flag establish whether active regeneration is happening. The fuel-volume accumulator is integrated from an ECU fuel-consumption variable and reset by a DPF counter-reset condition. It is not a measurement of additional fuel caused by regeneration, and the precise reset event has not yet been established. The cumulative timer is not necessarily the duration of a current or completed regeneration. The lock-counter byte remains raw. The follow-up static trace identifies bit 0 of the reset-status byte as a counter-reset request (see below); other reset bits are not interpreted.

## Regeneration control status

The statically verified BA/5176 group 69 returns the four bytes of the EGT_st control word, from most significant to least significant, each with format 10 FF. Group 70 cell 1 repeats the least significant byte. The descriptor conversion uses a zero multiplier to select a right shift followed by an 8-bit mask, not a physical scaling or saturation.

The DPF request-generation code has a monitored mask 0x03 on both calibration pages. It shifts stage bits left by eight under a specific interlock condition. The EGT control word is a selected, state-machine-mediated output of that request path, so it need not track the unprocessed request without delay. [Ross-Tech's general PD/PPD-TDI documentation](https://wiki.ross-tech.com/wiki/index.php/Diesel_Particle_Filter_Emergency_Regeneration) independently describes group 70.1 bits 0 and 1 as normal and forced regeneration indications on related engines. That is a cross-reference, not on-car confirmation of BA/5176 subtype labels.

The offline decoder exposes the raw word (when all four bytes are available), low-byte mask 0x03, shifted-byte mask 0x03, and remaining low bits separately. A mask of 0 means neither of those two bits is set; it does not prove that no heating stage or soot oxidation is occurring. A shifted bit is a candidate indication of an interlocked request, not a definitive pause state. Other flag meanings, physical regeneration status and actual vehicle behavior remain unverified. Accordingly the decoder leaves regeneration_active unknown. These bits must not be used to command an ECU or automatically start a regeneration.

~~~sh
python3 tools/crafter_dpf_group.py 69 "6145 10FF80 10FF00 10FF02 10FF01 250000 250000 250000 250000" --response
~~~

This synthetic response has control word 80000201, low thermal mask 1 and shifted thermal mask 2. It is not a recorded vehicle state.

### Counter-reset evidence

A subsequent hash-checked BA/5176 code and descriptor trace verifies group 70 cell 4 as the raw PFlt_stCntRes byte on both calibration pages. Its bit 0 selects the branch that zeros the fuel accumulator and saves the current time/distance counter baselines. This establishes the software's reset-request semantics, not that regeneration completed successfully. Multiple internal conditions can request the reset. The original regeneration-monitor output and internal stage variable have no matching configured measurement descriptors. Consequently the direct internal stage is still unavailable through the verified ordinary group path.

The decoder exposes `counter_reset_evidence.raw` and `request_bit` separately. A value of FF is a valid status byte, not a clipped numeric reading. No reset bit is used to write the ECU or alter regeneration.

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

Receive-filter setup/restore failures invalidate affected values. On stop or search the filter is restored on the same connection. If that connection drops or changes epoch, no further command in the old transaction is sent, and a fresh adapter reset must be confirmed before polling resumes. Replies spanning the link change are discarded. The test harness checks the full three-command sequence, unavailable adapters, timeouts, user stop, failed restoration, link loss at each command boundary, malformed payloads and shared-group decode. A real adapter/vehicle test is still required; an acknowledged filter does not prove sender identity. Use the already supported auto-detected CAN protocol rather than forcing an assumed bitrate or opening a guessed diagnostic session.

## Alternative regeneration-focused profile

The separate [regeneration-focused BA/5176 example](../examples/crafter-ba5176.regen.custom_pids.example.csv) keeps the original eight-slot limit. It replaces the learned ash-load ratio and pressure-offset display slots with two raw control masks, Therm ctl bits and Therm shft bits, derived from the same group 69 reply. Each mask is 0–3 (bit 0, bit 1, or both). The four distinct read-only queries are groups 69, 68, 67 and 73. The earlier three-query profile is unchanged. Choose one only after confirming the ECU and validating the real adapter and measurements. Both remain disabled by default.

No firmware code change is necessary: the existing guarded custom-PID reader and formula evaluator handle the two masks. All 256 possible status-byte values are tested, including FF as a valid bitfield, not a saturation indicator. Incorrect or incomplete signatures invalidate the readings. Neither profile is a regeneration controller, and the alternative does not establish a definitive burning/not-burning state. Live acceptance must compare group 69, group 70 and independently identified natural regeneration events; do not trigger a regeneration for this test.

## Exhaust temperatures and phase evidence

The original BA/5176 group tables and integer encoders agree on both calibration pages for the five temperature cells above. Their signed internal raw values are encoded as clamp(trunc(167*x/10000)+54,0,255). Four distinct runtime cells were matched to corresponding 383309 writers. The input to 67.2 follows a different selected/model calculation path than 75.2; do not assume these two values are interchangeable. The private reference metadata did not establish the physical raw temperature unit.

[Autologic's VAG DPF measuring tables](https://static.autologic.com/uploads/February/Friday%20Fault%20to%20Fix%20no.%2014%20-%20DPF%20light%20on%20-%20Measuring%20Tables%20%28VAG%29.pdf) independently identify the sensor positions for groups 67 and 75. The conventional [VAG measurement format 05](https://gist.github.com/mnaberez/453fb349a9a46283ac4f789181b792ac) displays 0.1*A*(B-100) degrees Celsius. For parameter A=60 this is 6*(B-100) degrees Celsius. This is a cross-referenced display conversion, not a separately verified physical calibration. The decoder returns that candidate display value and the encoder's internal raw bounds separately, and does not invent a physical temperature interval. Codes 00 and FF suppress the display value because the encoder clips them. Actual sensor positions, substitutes, faults and scale require independent validation. The generic references are not proof of BA/5176-specific thermal thresholds.

The new [thermal profile](../examples/crafter-ba5176.thermal.custom_pids.example.csv) includes three EGT estimates, two control masks, soot ratio, pressure difference and distance since regeneration. Eight existing slots use four distinct read-only requests (69, 75, 67, 73); the earlier two profiles are retained. The firmware already supports the formulas and validation patterns. No profile is automatically loaded.

The offline tool crafter_regen_timeline.py accepts paired application-layer replies from an independently identified BA/5176 ECU. CSV columns are control_time_s,temperature_time_s,reply69_hex,reply75_hex. Both timestamp columns must increase strictly and use the same time base. Supply limits appropriate to the recorded sampling cadence; no default synchronization tolerance is assumed.

~~~sh
python3 tools/crafter_regen_timeline.py capture.csv --max-pair-skew-s 0.5 --max-gap-s 2
~~~

The example timing limits are not vehicle specifications. Output is one JSON record per input pair. It reports separately the raw control word, control-mask evidence, candidate temperatures and trends in the DPF temperature pair and soot code. A malformed, negative, truncated or over-skewed reply produces an unavailable observation. Missing or clipped temperature values prevent temperature-trend inference. A gap or invalid pair breaks trend continuity. The trend criterion of two temperature display steps (12 °C) and two soot codes is a conservative analysis choice, not a factory control threshold.

Control bits plus rising temperatures support warming evidence; falling temperatures after the control bits clear support cooling evidence. Shifted and simultaneous masks are kept distinct. Soot-code decrease is only evidence of a change in the ECU's modeled load, not a direct measurement of oxidation. A zero status word does not establish that no passive regeneration occurs. The original stage-to-word mapping [0,1,2,4,2,0,1] is not injective and is further mediated by the EGT state machine; therefore exact internal stage or successful combustion cannot be inferred. The analysis leaves regeneration_active unknown and never issues vehicle commands. Confirm the stages against independently documented measurements from naturally occurring regeneration before implementing a categorical live indicator.

## Natural-regeneration capture and independent review

The separate [capture profile](../examples/crafter-ba5176.capture.custom_pids.example.csv) uses the eight existing display slots and five distinct read-only group queries (68, 69, 70, 73, 75). Each definition sets ReplyCapture=1. It is not automatically loaded. Preserve the existing configuration and independently check the ECU part/software identity, adapter compatibility, bus and ordinary diagnostic session before opting in. It does not open a new diagnostic session or request forced regeneration. Do not copy it to a different ECU version based only on VIN/model year.

Capture starts after the first ordinary logged row. The same custom-group reads supply the display and evidence log: there are no additional vehicle requests for logging. The session raw CSV retains its three columns uptime_ms,pid,hex and existing 01xx records. C1 records use the tag C1:request:tx_header:rx_filter:status:start_ms and an ASCII/byte adapter reply encoded as hexadecimal. uptime_ms is the end of the complete acquisition attempt, including adapter header/filter setup, read and restoration. The start and end bound the acquisition time rather than claim the exact ECU sampling instant. Failed/skipped attempts retain a status and any received text (which may be partial, malformed or empty). framing_ok means only that the strict firmware reply framing check passed. The configured RX filter is not an observed CAN sender ID. No additional device identity is inferred from it.

Capture has a separate 2 MiB per-session budget; if it is exhausted or writing fails, the logger stops these records and attempts to record custom_capture_incomplete in session metadata. The existing logger's durability limitations still apply: power loss, storage failures and the absence of an incomplete flag do not establish completeness. The .raw file and JSON are already part of the normal session save/export lifecycle.

After the drive is closed, copy its .raw and .json files. Run:

~~~sh
python3 tools/crafter_capture_review.py s000001.raw s000001.json --ecu-identity 074906032BA/5176 --max-pair-window-ms 2000 --max-gap-ms 5000
~~~

Timing values are illustrative; choose them from actual measurement cadence and synchronization uncertainty. The supplied ECU identity must be independently checked (e.g. diagnostic identification); the tool cannot discover it from C1 rows. It reassembles and verifies the complete application message independently, checks the five group layouts, reports attempted/decoded counts and coverage, pairs group 69/70 low-byte observations and summarizes group 69/75 phase evidence. The entire acquisition window must fit the pair limit. Each pair uses each observation at most once; a failed acquisition breaks continuity. A mismatch can reflect a genuine state change between requests, not necessarily a wrong decoder. Unpaired replies are not a complete event history.

For independent measurements, add a separate CSV with time_ms and one or more of turbo_c,pre_dpf_c,post_dpf_c,soot_pct,ash_g,distance_km,regen_control_active (0/1/blank). Use known physical units and a documented independent measurement source. For example:

~~~sh
python3 tools/crafter_capture_review.py s000001.raw s000001.json --ecu-identity 074906032BA/5176 --max-pair-window-ms 2000 --max-gap-ms 5000 --reference reference.csv --reference-source "Independent diagnostic measurements" --reference-offset-ms 0 --max-reference-age-ms 3000
~~~

The reference clock plus the supplied offset equals the capture uptime clock. Zero is appropriate only for independently aligned clocks. The tool uses only a preceding completed acquisition and the conservative age from its start; it does not carry a value past a failed acquisition or clipped measurement. Output includes bias, MAE, maximum error, coverage, raw control-mask/reference counts and SHA-256 provenance. An independent control-state label is not proof of actual soot oxidation. Exit 0 means at least one validly decoded reply for each of the five groups, not that measurements pass an accuracy requirement. Exit 1 means missing group coverage; exit 2 means invalid input. No pass/fail threshold for physical calibration is invented.

Acceptance still requires a genuine naturally occurring regeneration, independently identified ECU and comparable reference values, including baseline and cooling observations. Do not induce a regeneration to obtain the data. A synthetic fixture or successful compilation is not vehicle validation.

### Automatic control-episode evidence from the existing capture review

The same `crafter_capture_review.py` command now also returns `episode_evidence`. No additional diagnostic queries or changes to the capture profile are required. The analysis uses complete, non-overlapping acquisition windows containing groups 69, 70, 73 and 75, with each reply used at most once. Both copies of the EGT low byte must agree. Repeated groups before a window is complete, failed reads, filter reinitialization, link change, excessive window width or a continuity gap break the evidence sequence. Group 68 is still included in the existing capture-coverage review. A clipped pre/post temperature or upper-clipped soot code breaks thermal evidence; clipped counter codes cannot establish a counter drop.

The report distinguishes clear, low-mask request, shifted-only request, mixed masks, warming without a low-mask request, heating accompanied by modeled soot decrease, and observed clearing/cooling. It records the first and last observed request-window bounds, preceding clear baseline if available, number of request windows, corroborating windows, and why each candidate interval ended. At least two request windows are needed for sustained-control evidence. Heating-plus-soot evidence requires both candidate temperatures to rise at least two display steps (12 °C) and the soot code to decrease at least two codes relative to the same baseline. The thresholds are analysis choices, not physical thresholds or an ECU state decoder. A shift/mixed mask, loss of continuity or end of capture never implies a completed event.

The reset review counts the traced bit-0 request independently of thermal evidence. A drop of at least two codes in at least two of the three bounded fuel/distance/time counters, together with a reset-request bit in the current or immediately preceding valid window, is reported as corroborated counter-reset evidence. Unflagged counter drops are kept separate. Even a reset with falling soot and cooling is not proof of successful regeneration. Exact event duration, oxidation, sensor scale, actual software version and false-positive rate remain unverified.

Synthetic C1 tests exercise a sustained request with heating/soot decrease and cooling/reset evidence, hot operation without a request, shifted/mixed masks, sustained request without soot evidence, clipped values, a counter drop without a flag, duplicate/late/mismatched reads, transport changes, gaps, and an open or incomplete capture. All 256 reset-byte values are checked. The detector never assigns `regeneration_active` true or false. Real independent reference observations during natural regeneration and normal hot-load operation are still required before a definitive live indicator is accepted. An incomplete capture cannot establish that no event occurred.

### Existing dashboard integration

The optional `--timeline` argument adds the underlying acquisition-window observations and timestamped continuity barriers to the existing capture-review JSON. The default summary remains compact. A link change or adapter reinitialization invalidates preceding reference values from every group, even when it was reported by another captured group.

The [optional DPF appendix in the existing drive report](DASHBOARD.md#optional-ba5176-dpf-evidence) uses that same analysis and checks the closed CSV session against its raw log and metadata before drawing the timeline. It shows candidate temperatures and modeled soot codes, request/clear/shifted-mask observations and reset evidence without claiming successful soot oxidation. No additional capture profile, ECU command or firmware change is required.

## S3 display profile

The [dashboard example](../examples/crafter-ba5176.dashboard.custom_pids.example.csv) selects eight already traced candidate indicators for the original 172x320 S3 display. The boost slot now reports gauge boost (Boost rel est) in bar, from group 24 filtered boost minus ambient pressure in the same response. Both pressure codes must be non-clipped (01–FE). It does not enable fuel-proxy learning or replace the separate engine/thermal/research profiles. No automatic activation. The optional sixth display page shows every configured custom slot and its full configured name/unit, with missing or stale values marked unavailable. Its fuel-source footer describes the selected economy source separately from the display-only ECU fuel candidate.

`make -C tests/host s3_custom_ui` builds and renders the real S3 display with LVGL (9.6 tested) using synthetic data, checks all eight example profiles in both themes, page cycling, visible labels, geometry, invalid values and fuel-source captions. The host renderer uses a 128 KiB LVGL pool because it is a 64-bit executable; it is not an MCU RAM measurement. A shared page-dot overlay replaces per-page duplicate indicators and preserves the original five-page cycle without a profile. Actual S3 memory headroom, button behavior and panel appearance still require on-board validation.

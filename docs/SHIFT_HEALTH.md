# Shiftmatic offline condition evidence (experimental)

This tool adds analysis to OpenCarMind, not a live Shiftmatic data source.
The first-generation Crafter ASG906 controller's exact diagnostic identifiers,
payloads, scale factors, and installed variant remain unverified. A public
[ScanDoc ASG906 measurement list](https://scandoc.online/last/1/79/0/419)
names clutch speed, clutch position, clutch temperature, hydraulic pressure and
pump relay, but its displayed example is not a measurement of the target
vehicle. Do not copy its sample values into an actual capture. No commands are
sent to an ECU by this tool. No adaptation, coding, or actuator test is needed.

## Reference data contract

Use an independently identified source, validate units and the meaning of
each signal, and synchronize the acquisition clocks before normalizing the
data. In particular, input_rpm means rotational speed on the **gearbox input
side of the clutch**, not output shaft, wheel speed, a guessed gear ratio, or
an unverified CAN field. A "closed" clutch state must mean actual engagement
rather than the controller's desired clutch state. The "steady" shift state
must also be independently established; do not infer it from gear equality
alone. Raw identifiers are deliberately not included.

One CSV file, with precisely the header in the
[synthetic example](../samples/shiftmatic/health-synthetic.csv), contains:

| Field | Meaning |
| --- | --- |
| time_s | Common capture clock; finite, nonnegative, strictly increasing |
| drive_start_s, drive_end_s | Start and end of the joint drivetrain acquisition window, in seconds |
| engine_rpm, input_rpm | Nonnegative revolutions per minute at engine and gearbox input |
| actual_gear, target_gear | 1 through 6, N, R, unknown or empty |
| clutch_state | closed, open, slipping, unknown or empty |
| shift_state | steady, shifting, unknown or empty |
| hyd_start_s, hyd_end_s | Start and end of the joint pump/pressure acquisition window, in seconds |
| pump_state | on, off, unknown or empty |
| pressure_bar | Nonnegative, measured hydraulic pressure in bar; empty if unavailable |

For each group, every observation must originate in the specified window on
the common clock. A window ends no later than its row timestamp; acquisition
windows for the same group must not overlap or repeat. Unknown measurements
are empty (enumerated states can also be unknown). If either group has no
measurement, leave both of its window timestamps and all its measurements
empty. Do not interpolate, zero-fill, reuse cached readings or manufacture
timestamps. Reversed, duplicate, malformed and future timestamps reject the
file. Over-wide and stale windows are counted and break continuity. A reset
of the source clock requires a new capture, not a sort of the old rows.

A common clock and the input source must be explicitly asserted on the
command line. This is the operator's assertion, not a hardware validation or
an automatic clock alignment. The tool records the input SHA-256 and rejects
changes during reading. Two separate unaligned logs must not be joined.

## Run the synthetic example

From the repository root:

```sh
python3 tools/crafter_shift_health.py samples/shiftmatic/health-synthetic.csv \
  --source synthetic --confirm-common-clock \
  --max-age 0.25 --max-window 0.1 --max-gap 1.1 \
  --min-rpm 700 --settle-s 1 --threshold 100 --min-episode 2
```

All settings are required, finite and strictly positive. Time settings are
seconds, speed settings rpm; max-window cannot exceed max-age. These example
values are synthetic research parameters, **not factory fault thresholds**.
Use operator_verified_reference only for independently checked measurements.

## Interpreting the report

Clutch evidence compares signed engine-minus-input speed in a stable,
matching forward gear, only with confirmed closed clutch, confirmed steady
shift state, sufficient engine rpm and fresh samples. After a gear change,
missing value, unknown state or continuity gap, a new settling period is
required. Normal shifting and neutral/reverse are excluded. Both endpoints
of each covered interval must pass the criteria. Above-threshold evidence
uses same-sign endpoints; crossing zero breaks an episode. Only qualifying
observed spans are counted. The weighted absolute speed difference uses
endpoint magnitudes, not a physical clutch thermal model. A candidate
episode is not proof of slip or wear; even matching endpoints cannot exclude
an unseen intermediate change. Single samples have zero observed span and
do not establish sustained slip.

Hydraulic evidence counts transitions only between consecutive, fresh pump
state observations within the continuity limit. It sums observed same-state
intervals and reports their fraction of the acquisition span. Transition
intervals, gaps and unknown pump states are not assigned to on/off time.
Pressure change/rate uses only consecutive measured pressures within the
same pump state, not differences across missing pressure or state changes.
Rates aggregate signed endpoint pressure differences divided by covered
seconds. Pressure min/max use fresh pressure observations, even if pump state
is unknown. Low coverage must not be interpreted as zero runtime or good
condition. Without an accepted interval, time-based estimates are unavailable.

The example yields one 150 rpm difference episode spanning 3 s, one observed
pump start and stop, 2 s observed on and 3 s off (5/7 s coverage), and signed
pressure rates +8 bar/s and -4 bar/s. All values are invented for a regression
fixture, not observed on a Crafter. The analysis does not report an actual
clutch fault, hydraulic fault, remaining service life, actual complete shift
duration, pressure accumulator failure or calibrated leakage.

The previous [passive CAN evidence](CRAFTER_CAN.md#cross-source-gear-observation-episodes)
can be used separately to review gear-code agreement. A future combined
review requires independent time alignment and signal semantics. The current
tool does not assign physical meanings to those CAN code candidates.

## Acceptance gate

Before interpreting a real capture, verify ECU identity and matching
read-only acquisition channels; compare sensor semantics, units and times
against an independent diagnostic reference. Keep private captures local.
The feature is offline and opt-in. The firmware and normal dashboard are
unchanged.

# Dashboard

OpenCarMind pairs with [Dashy](https://github.com/Lissy93/dashy), an open-source, self-hosted dashboard. You run it with Docker on your own computer or home server, and it shows your latest drive next to links to every report. Nothing leaves your machine.

## What Dashy does here

Dashy is a start page with widgets and cannot plot a CSV file by itself, so the work is split in two:

- `tools/ocm_report.py` reads the sessions from the SD card and writes a small local website: one report per drive with charts of speed, engine speed, coolant and throttle, the model's manoeuvre classes underneath, an index page, and a `summary.json` file. The charts are inline SVG, so a report makes no requests to the internet.
- Dashy reads `summary.json` with its `customapi` widget, embeds the latest report with its `iframe` widget, and links to the index.

## How the data gets there

Dashy runs wherever you start the Docker container. If that is your Mac, the dashboard is local to your Mac. If it is a Raspberry Pi in the hallway, it is local to your home network. It is only on the internet if you expose that machine yourself.

The board does not talk to Dashy. Data travels by SD card, or through the desktop app (see the last section):

1. The board saves every session to the card (`/obd/sessions`), flushing at least every 10 seconds.
2. You put the card in your computer. On a Mac it appears as `/Volumes/<card name>`.
3. `ocm_report.py` reads the card and writes the website into `dashboard/site`.
4. A small web server container (nginx) serves that folder, and Dashy reads from it.

To rebuild automatically whenever the card is in, leave `python3 tools/ocm_report.py /Volumes/<card name>/obd dashboard/site --watch 30` running. It rebuilds every 30 seconds while the card is mounted and waits quietly while it is not.

## Set up

You need Docker (with Docker Compose) and Python 3.

```sh
python3 tools/ocm_report.py /Volumes/<card name>/obd dashboard/site
cd dashboard
docker compose up -d
```

Open Dashy at <http://localhost:4000> and the plain reports at <http://localhost:4001>. The Dashy configuration is `dashboard/dashy/conf.yml`. Dashy reads it from `/app/user-data`, which the compose file mounts from `dashboard/dashy`.

Two details to know:

- The widget that embeds the latest drive points at `http://localhost:4001/latest.html`. That works in a browser on the machine running Docker. To open the dashboard from a phone or another computer, replace `localhost` in `conf.yml` with the machine's name or address.
- The `customapi` widget fetches `http://reports/summary.json` through Dashy's own server (`useProxy: true`), using the compose network, so it needs no CORS settings.

If you only want the reports, skip Docker. Open `dashboard/site/index.html` in a browser.

## What is in the report

For each session: start time (or "clock not set" when the board never reached Wi-Fi), rows, minutes, median seconds between rows, maximum speed, an estimated distance (speed integrated over the row gaps), and, when the session has a `.ml.csv` file, the share of time in each manoeuvre class and the mean of the three estimates. Distance is an estimate from the OBD speed signal and is not an odometer reading.

## Optional Shiftmatic evidence

The original report can include a separate offline CAN replay for a Crafter BA/5176 research drive. This is opt-in and does not change standard reports. Follow the [passive replay documentation](CRAFTER_CAN.md#replay-a-passive-capture). Only use a replay generated successfully (exit 0) by the existing offline decoder, from a closed capture whose vehicle and bus have been identified independently.

Copy that decoded CSV beside its associated drive as, for example, `s000001.shift.csv`. The user is responsible for matching the drive; the filename is only an association, not proof of vehicle identity or synchronized time. Both analysis limits must be set explicitly:

~~~sh
python3 tools/ocm_report.py /path/to/obd dashboard/site --shiftmatic-max-age-s 0.1 --shiftmatic-max-gap-s 0.2
~~~

The example limits are analysis settings, not measured factory timing requirements. The report uses the same raw-frame consistency checks as the Shiftmatic review tool. It lists frame coverage, actual and target gear-code counts per source, paired-source agreement, temperature candidates, clutch states, torque request/response evidence, and up to the first 100 observed gear-code changes on the replay's own relative clock. Missing frames are marked incomplete, malformed replay data is rejected without partial results, and ordinary OBD charts remain available. No real shift completion, accepted torque command or verified live gear is inferred. The `summary.json` latest session includes the optional appendix status and counts. Keep captures local; no new CAN transport or vehicle request is introduced.

## Optional BA/5176 DPF evidence

The existing local report can also show the acquisition windows from the [DPF capture review](CRAFTER_DPF.md#natural-regeneration-capture-and-independent-review), without enabling another logger or querying the car. Copy a closed session's CSV, C1 raw log and JSON metadata together. Select only a session whose BA/5176 identity has been independently checked:

~~~sh
python3 tools/ocm_report.py /path/to/obd dashboard/site --ba5176-dpf-session s000001 --dpf-max-window-ms 2000 --dpf-max-gap-ms 5000
~~~

Both time limits are required, in milliseconds. Choose them for the recorded acquisition cadence; the examples are not factory thresholds. The selection applies to one exact session, not every drive in the directory. Ordinary reports are unchanged when it is omitted. The DPF appendix checks contiguous CSV row numbers, ordered uptime timestamps, session identity, the closed-drive end marker, the metadata row count, acquisition bounds and unchanged input hashes. These checks do not prove vehicle identity or that storage was fault-free.

The original report uses the same episode-analysis implementation as the offline review. Temperature candidates, modeled soot codes, control evidence, reset requests and corroborated reset observations share the selected drive's relative uptime axis. The markers represent observation windows, not a continuous regeneration state. No interpolation across missing or rejected evidence is performed. Failed acquisitions and continuity gaps are indicated separately. Hover over a marker to see its acquisition interval. The episode table gives observed bounds, evidence counts and ending reasons, not exact regeneration durations.

Missing, invalid or unclosed captures are not presented as evidence. Incomplete group coverage, rejected windows, clipped values, an incomplete-capture marker, or unobserved leading/trailing portions of the drive beyond the selected gap limit are marked incomplete. Even candidate-only reports cannot prove the absence or completion of physical regeneration. The selected session's summary and source SHA-256 digests appear under `dpf_review` in summary.json; the latest ordinary session is still the latest, even when an older session was selected for DPF review. The optional CLI `--timeline` flag of crafter_capture_review.py exports the same individual observations for independent review. Neither tool starts regeneration or provides a validated live status indicator.

## Status

Checked: `ocm_report.py` on the two replay sessions in `samples/replay` (it runs, the reports render, and no report contains an external address), and the YAML of `docker-compose.yml` and `conf.yml` parses. The widget names and options come from the Dashy documentation. Not checked: the containers themselves. Docker was not available where this was written, so Dashy has not been started with this configuration. The model band was tested on a fixture `.ml.csv` that uses the firmware's column names, not on a file recorded by a board.

## Automatic upload over Wi-Fi (off in 2.5.0)

In 2.5.0 drives reach the app over the USB cable. The Wi-Fi upload is being reworked. With it on, a board paired with the desktop app ([desktop/README.md](../desktop/README.md)) sends new data to the app over TLS every 10 seconds while parked, and the app stores it per board in its data folder. Point `ocm_report.py` at that folder to feed Dashy: `python3 tools/ocm_report.py <app data>/received/<board>/sessions dashboard/site --watch 30`.

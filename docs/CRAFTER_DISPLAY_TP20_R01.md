# Crafter display TP2.0 R01 (parked qualification)

Base: 2e34656 (Waveshare display, SD logger, stack fix). Transport:
9635125 V14; its fixed BA/5176 stationary idle 13-group test succeeded
on the previous headless ESP32-S3. This port does not replace the ordinary
OBD task, board display, SD logger, USB authentication, or fuel learner.

- Authenticated USB `OCM1 CRAFTER-STATUS` reports busy/fenced/status.
- Only a deliberately parked, stationary, operator-supervised bench test
  may use `OCM1 CRAFTER-READ PARKED` after ordinary logging begins.
  Do not invoke while driving; not an automatic production poller.
- The existing OBD owner queues one link-epoch-bound request, takes the
  transaction lock, runs original V14 idle checks and exact adapter and
  ECU identification, then the fixed read set. No arbitrary commands.
- On successful close and verified restore, the session JSON contains
  `crafter_tp20_r01` with raw group hex, group numbers, uptime bounds,
  transport, profile and candidate provenance. It is not a passive CAN
  capture or a validated direct fuel reading. Check the actual SD JSON
  after the session closes before counting it as persisted.
- On restore uncertainty, normal requests are fenced until reboot.
- R03 continuous/multi-round collection and independent stationary
  provider are not ported by this change. Do not remove that requirement
  to move from this explicit parked qualification to autonomous use.

Host V14 selftests: raw_fail=0, follow_fail=0. Physical display hardware,
memory margin, SD write, and USB retrieval require verification.

R02: On the Waveshare display with a working ordinary link, three short
BOOT taps (each separated by less than 450 ms) request the same parked
read without USB. Operator must remain parked with the engine idling
until the display reports completion. UI speed/engine checks are only
an extra gate; V14's raw ECU and adapter checks remain unchanged. The
ordinary single/double click and long hold behavior is retained. The
result banner is transport status, not proof of durable SD persistence.
No autonomous or moving TP2.0 collection has been enabled.

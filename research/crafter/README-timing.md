# Experimental fuel-priority cadence planner (R02)
Offline-only simulation of a faster measurement schedule, not an active
transport scheduler. The original observed 13-group cadence was modeled
against a fuel-priority pair and separated auxiliary blocks. In the previous
local V14 idle archive-based model, at a 10 ms planning margin per command,
the original cycle mean was 4.280/5.393 s (observed/envelope model) versus
0.641/0.830 s for the core pair. These are modeled means, not measured
new vehicle performance or guaranteed deadlines. Five extra decoder groups
are static-only. Unknown group timings are extrapolated; tests are synthetic.
Use the planner with an independently accepted local archive and log.
No private log is included; no change to live timing or model training.

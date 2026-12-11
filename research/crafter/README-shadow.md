# Experimental Crafter R.E.V diesel shadow (R01)
A separate shadow learner using the existing R.E.V normalization, encoder
interface, robust learner and factory prior. Inputs retain actual feature
provenance, label quantization intervals and causal time alignment.
The C adapter has no production promotion or persistence path. It rejects
mixed origins, stale/missing required features and overlapping windows;
the offline admission audit cannot invent synchronized feature samples.
The integration patch is review-only against the original local bench
baseline. No existing model binary, weights, firmware wiring or gasoline
learner has been changed in this publication. Native test uses a fixed
reference encoder output and synthetic labels (not real diesel training).
Actual eligible training windows remain zero. Independent fuel reference,
same-clock ordinary features and vehicle validation remain outstanding.

Run bash research/crafter/test-review.sh from the repository root on Linux.
The published native test links the upstream rev_learn.c and harden.c.
No model download, physical serial, BLE or vehicle I/O occurs.

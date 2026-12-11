# Experimental fuel and DPF analytics (R05/R06)
Offline analysis of OCG2 and recorded captures. It separates quantization
intervals, missing values, clock gaps and epochs. It integrates candidate
ECU-calculated fuel rate only over qualified observations, reports coverage,
and distinguishes DPF control evidence from confirmed regeneration.
The engine-feature decoder is the expanded PR #62; no new live polling.
All tests generate synthetic records. No real log or journal is distributed.
Neither ECU-derived fuel rate nor a temperature display candidate establishes
independent physical accuracy; no production economy or regen predictor.

From the repository root, set PYTHONPATH="$PWD/tools:$PWD/research/crafter/tools".
Then use the Python tools under research/crafter/tools. The tests in this
directory cover clock and source boundaries and DPF ambiguity; the full
review test runner exercises them with the earlier collector.

#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
repo="$PWD"
r="$repo/research/crafter"
b="$(mktemp -d)"
trap 'rm -rf "$b"' EXIT
export PYTHONDONTWRITEBYTECODE=1
export PYTHONPATH="$repo/tools:$r/tools"
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -I "$r/main" -c "$r/main/vlinker_raw_test.c" -o "$b/raw.o"
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -I "$r/main" -c "$r/main/vag_diag_core.c" -o "$b/vag.o"
src=("$r/main/vlinker_collect_supervisor.c" "$r/tests/host/synthetic_collect_replay.c")
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -fPIC -shared -I "$r/main" "${src[@]}" -o "$b/collect-replay.so"
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -I "$r/main" "${src[@]}" "$r/tests/host/test_vlinker_collect_supervisor.c" -o "$b/collect-supervisor"
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -I "$r/main" "${src[@]}" "$r/main/vlinker_collect_wire.c" "$r/tests/host/test_vlinker_collect_pipe.c" -o "$b/collect-pipe"
"$b/collect-supervisor"
export OCM_COLLECT_REPLAY_LIB="$b/collect-replay.so" OCM_COLLECT_PIPE="$b/collect-pipe"
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -I "$r/main" -I "$repo/main" "$r/tests/host/test_rev_crafter_shadow.c" "$r/main/rev_crafter_shadow.c" "$repo/main/rev_learn.c" "$repo/main/harden.c" -lm -o "$b/rev-shadow"
"$b/rev-shadow"
python3 -B -W error::ResourceWarning -m unittest discover -s "$r/tests" -v

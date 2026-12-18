#!/bin/bash
# SPDX-License-Identifier: MIT
# backends/gestures.sh against a temp config (conf= points at it): no real
# user config is touched.
set -euo pipefail
src=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d); trap 'rm -rf -- "$tmp"' EXIT
conf=$tmp/edge-gestures.conf
run() { conf="$conf" bash "$src/backends/gestures.sh" "$@" || true; }
eq() { [[ $1 == "$2" ]] || { echo "FAIL: got $1, want $2" >&2; exit 1; }; }

# no file yet: the defaults
eq "$(run get)" '{"available":true,"actions":["none","back","forward"],"left":"back","right":"forward"}'
# set each edge; the change persists and reads back
eq "$(run set left none)" '{"available":true,"actions":["none","back","forward"],"left":"none","right":"forward"}'
eq "$(run set right back)" '{"available":true,"actions":["none","back","forward"],"left":"none","right":"back"}'
eq "$(run get)" '{"available":true,"actions":["none","back","forward"],"left":"none","right":"back"}'
eq "$(run set left forward)" '{"available":true,"actions":["none","back","forward"],"left":"forward","right":"back"}'
# bad input is refused and changes nothing
eq "$(run set left zoom)" '{"error":"unknown action"}'
eq "$(run set middle back)" '{"error":"unknown edge"}'
eq "$(run get)" '{"available":true,"actions":["none","back","forward"],"left":"forward","right":"back"}'
eq "$(run nonsense)" '{"error":"usage: get|set"}'
# a junk value in the file falls back to the default for that edge
printf 'left=bogus\nright=back\n' > "$conf"
eq "$(run get)" '{"available":true,"actions":["none","back","forward"],"left":"back","right":"back"}'
echo "gestures backend: ok"

#!/bin/bash
# SPDX-License-Identifier: MIT
# omamobile-osk against a scratch home and fake keyboards: the choice, the
# fallback to squeekboard (Tactus not installed, or failing at its start),
# and how a change of keyboard is carried out.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
F=$t/fakes; H=$t/home; mkdir -p "$F" "$H"
fake() { printf '#!/bin/bash\n%s\n' "$2" >"$F/$1"; chmod +x "$F/$1"; }
# Only the fakes and the few real tools the script and the fakes use: a keyboard installed on the
# machine that runs the tests (tactus in /usr/bin) must not count
for tool in bash head tr id mkdir mv seq sleep sed rm; do ln -s "$(command -v "$tool")" "$F/$tool"; done
fake squeekboard 'echo "squeekboard runs"'
# pgrep: a keyboard runs while $T/running-NAME exists; pkill stops it
fake pgrep 'name=${!#}; [[ -e $T/running-$name ]]'
fake pkill 'name=${!#}; echo "pkill $name" >>"$T/calls"; rm -f "$T/running-$name"'
fake hyprctl 'echo "hyprctl $*" >>"$T/calls"'
fake uwsm-app 'echo "uwsm-app $*" >>"$T/calls"'
fake setsid 'echo "setsid $*" >>"$T/calls"'
# systemctl: the keyboard's unit is active while $T/unit-active exists
fake systemctl 'echo "systemctl $*" >>"$T/calls"; [[ $* != *is-active* || -e $T/unit-active ]]'
osk() { env -i HOME="$H" T="$t" PATH="$F" "${EXTRA[@]}" bash bin/omamobile-osk "$@"; }
EXTRA=(X=1)
calls() { cat "$t/calls" 2>/dev/null || true; }

# Only squeekboard installed
[[ $(osk which) == squeekboard && $(osk list) == squeekboard ]] || fail "with nothing chosen and one keyboard: squeekboard"
rc=0; osk use tactus 2>"$t/err" || rc=$?
[[ $rc == 1 && ! -e $H/.config/omamobile/keyboard ]] && grep -c "tactus is not installed" "$t/err" >/dev/null || fail "a keyboard that isn't installed can't be chosen"
rc=0; osk use other 2>/dev/null || rc=$?; [[ $rc == 2 ]] || fail "only the two keyboards have names"
rc=0; osk frobnicate 2>"$t/err" || rc=$?; [[ $rc == 2 ]] && grep -c "omamobile-osk use NAME" "$t/err" >/dev/null || fail "anything else prints the usage"
[[ $(osk) == "squeekboard runs" ]] || fail "run: squeekboard"
pass "one keyboard: squeekboard, and nothing else can be chosen"

# Tactus installed beside it
fake tactus 'echo "tactus runs"'
[[ $(osk list | tr '\n' ' ') == "squeekboard tactus " && $(osk which) == squeekboard ]] || fail "installing Tactus chooses nothing"
touch "$t/running-squeekboard"; : >"$t/calls"
EXTRA=(HYPRLAND_INSTANCE_SIGNATURE=x)
osk use tactus
[[ $(cat "$H/.config/omamobile/keyboard") == tactus && $(osk which) == tactus ]] || fail "the choice is kept"
grep -cx 'pkill -u [0-9]* -x squeekboard\|pkill squeekboard' "$t/calls" >/dev/null || fail "the keyboard that ran is stopped: $(calls)"
grep -cxF 'hyprctl dispatch hl.dsp.exec_cmd("uwsm-app -- omamobile-osk")' "$t/calls" >/dev/null || fail "the other is started through Hyprland, as the autostart starts it: $(calls)"
if grep -c 'pkill.*tactus\|systemctl --user restart' "$t/calls" >/dev/null; then fail "nothing else is stopped or restarted: $(calls)"; fi
[[ $(osk) == "tactus runs" ]] || fail "run: the chosen keyboard"
pass "a change of keyboard: the choice kept, the old one stopped, the new one started through Hyprland"

# Outside Hyprland (a terminal, SSH)
touch "$t/running-tactus"; : >"$t/calls"
EXTRA=(X=1)
osk use squeekboard
grep -cx 'setsid -f uwsm-app -- omamobile-osk' "$t/calls" >/dev/null || fail "without Hyprland it is started detached: $(calls)"
[[ $(osk which) == squeekboard ]] || fail "back to squeekboard"
pass "without Hyprland the keyboard is started detached"

# A session that runs the keyboard as squeekboard's user unit
touch "$t/unit-active" "$t/running-squeekboard"; : >"$t/calls"
osk use tactus
grep -cx 'systemctl --user restart mobi.phosh.OSK.service' "$t/calls" >/dev/null || fail "the unit is restarted: $(calls)"
if grep -c 'pkill\|hyprctl\|setsid' "$t/calls" >/dev/null; then fail "with the unit nothing is stopped or started by hand: $(calls)"; fi
rm -f "$t/unit-active"
pass "where the keyboard runs as a unit, the unit is restarted"

# The choice outlives nothing it shouldn't
rm -f "$F/tactus"
[[ $(osk which) == squeekboard && $(osk) == "squeekboard runs" ]] || fail "Tactus chosen and then removed: squeekboard"
fake tactus 'echo "tactus runs"'
printf 'something else\n' >"$H/.config/omamobile/keyboard"
[[ $(osk which) == squeekboard ]] || fail "anything else in the file: squeekboard"
printf '  tactus  \nmore\n' >"$H/.config/omamobile/keyboard"
[[ $(osk which) == tactus ]] || fail "the first word is the choice"
pass "a choice that can't be met, or isn't one, means squeekboard"

# Tactus chosen and installed but failing at its start: squeekboard follows. A Tactus that quit,
# ran past its first seconds, or was stopped by a signal (pkill on a change of keyboard, or a
# signal to omamobile-osk, passed on) is not followed by anything.
printf 'tactus\n' >"$H/.config/omamobile/keyboard"
EXTRA=(OMAMOBILE_OSK_GRACE=5)
started() { fake tactus "$1"; out=$(osk 2>"$t/err") || true; }
started 'echo "tactus runs"; exit 1'
[[ $out == $'tactus runs\nsqueekboard runs' ]] && grep -c 'tactus ended at its start (status 1): squeekboard instead' "$t/err" >/dev/null \
  || fail "an error at Tactus's start brings squeekboard: $out / $(cat "$t/err")"
started 'echo "tactus runs"; kill -SEGV $$'
[[ $out == $'tactus runs\nsqueekboard runs' ]] || fail "a crash at Tactus's start brings squeekboard: $out"
started 'echo "tactus runs"; kill -TERM $$'
[[ $out == "tactus runs" ]] || fail "a Tactus stopped by a signal from elsewhere is not followed: $out"
started 'echo "tactus runs"; exit 0'
[[ $out == "tactus runs" ]] || fail "a Tactus that quits is not followed: $out"
EXTRA=(OMAMOBILE_OSK_GRACE=1)
started 'echo "tactus runs"; sleep 1.5; exit 1'
[[ $out == "tactus runs" ]] || fail "an error past the first seconds is not followed: $out"
EXTRA=(OMAMOBILE_OSK_GRACE=5)
# This one ends with an error on SIGTERM, as a program may: still nothing follows
fake tactus 'trap "exit 1" TERM; echo "tactus runs"; sleep 5 & wait'
# (env execs bash, so $p is omamobile-osk itself, not a subshell around it)
env -i HOME="$H" T="$t" PATH="$F" "${EXTRA[@]}" bash bin/omamobile-osk >"$t/out" 2>"$t/err" & p=$!
for _ in $(seq 50); do grep -c 'tactus runs' "$t/out" >/dev/null 2>&1 && break; sleep 0.1; done
s0=$SECONDS; kill -TERM "$p"; rc=0; wait "$p" || rc=$?
[[ $(cat "$t/out") == "tactus runs" ]] && ((SECONDS - s0 < 3)) || fail "a signal to omamobile-osk stops Tactus, and nothing follows: $(cat "$t/out") (status $rc)"
fake tactus 'echo "tactus runs"'
pass "a Tactus that fails at its start is followed by squeekboard; one that quits, runs on or is stopped is not"

# squeekboard that crashes is started again (#1142); one that ends on its own, or is stopped, is not.
# The wait before a new start is 0 s here, so the cases run at once.
rm -f "$H/.config/omamobile/keyboard"
EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0)
cat >"$F/squeekboard" <<'EOS'
n=0; [[ ! -e $T/n ]] || read -r n <"$T/n"
echo $((n + 1)) >"$T/n"
echo run >>"$T/runs"
if ((n < ${CRASHES:-0})); then kill -"${CRASH_SIG:-ABRT}" $$; fi
echo "squeekboard runs"
exit "${END_STATUS:-0}"
EOS
chmod +x "$F/squeekboard"
reset_runs() { rm -f "$t/n" "$t/runs" "$t/sig"; }
runs() { grep -c run "$t/runs" 2>/dev/null || true; }

reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0 CRASHES=2)
out=$(osk 2>"$t/err")
[[ $out == "squeekboard runs" && $(runs) == 3 && $(grep -c 'squeekboard crashed (status 134), starting it again in 0s' "$t/err") == 2 ]] \
  || fail "two crashes (SIGABRT) are followed by a working squeekboard: $out / runs $(runs) / $(cat "$t/err")"
reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0 CRASHES=1 CRASH_SIG=SEGV)
out=$(osk 2>"$t/err")
[[ $out == "squeekboard runs" && $(runs) == 2 ]] || fail "a SIGSEGV is followed too: $out / runs $(runs)"
reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0 CRASHES=1 CRASH_SIG=KILL)
out=$(osk 2>"$t/err")
[[ $out == "squeekboard runs" && $(runs) == 2 ]] && grep -c 'status 137' "$t/err" >/dev/null \
  || fail "a SIGKILL (the kernel out of memory) is followed: $out / runs $(runs)"

reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0 END_STATUS=1)
rc=0; out=$(osk 2>"$t/err") || rc=$?
[[ $rc == 1 && $(runs) == 1 ]] || fail "an error of its own is not followed, and its status is kept: status $rc, runs $(runs)"
reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0 CRASHES=1 CRASH_SIG=TERM)
rc=0; out=$(osk 2>"$t/err") || rc=$?
[[ $rc == 143 && $(runs) == 1 ]] || fail "a stop by SIGTERM from elsewhere (a change of keyboard) is not followed: status $rc, runs $(runs)"
reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0)
out=$(osk 2>"$t/err")
[[ $out == "squeekboard runs" && $(runs) == 1 && ! -s $t/err ]] || fail "a squeekboard that works is started once, in silence: $out / runs $(runs)"

# A signal to omamobile-osk reaches the running squeekboard and nothing follows it
cat >"$F/squeekboard" <<'EOS'
trap 'echo got-term >>"$T/sig"; exit 0' TERM
echo run >>"$T/runs"
sleep 5 & wait
EOS
reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=0)
env -i HOME="$H" T="$t" PATH="$F" "${EXTRA[@]}" bash bin/omamobile-osk >"$t/out" 2>"$t/err" & p=$!
for _ in $(seq 50); do [[ -e $t/runs ]] && break; sleep 0.1; done
s0=$SECONDS; kill -TERM "$p"; rc=0; wait "$p" || rc=$?
[[ $rc == 0 && $(runs) == 1 && $(cat "$t/sig" 2>/dev/null) == got-term ]] && ((SECONDS - s0 < 3)) && [[ ! -s $t/err ]] \
  || fail "a signal to omamobile-osk stops squeekboard and ends it: status $rc, runs $(runs), sig $(cat "$t/sig" 2>/dev/null), $(cat "$t/err")"

# ...also while it waits to start squeekboard again
cat >"$F/squeekboard" <<'EOS'
echo run >>"$T/runs"
kill -ABRT $$
EOS
reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=30)
env -i HOME="$H" T="$t" PATH="$F" "${EXTRA[@]}" bash bin/omamobile-osk >"$t/out" 2>"$t/err" & p=$!
for _ in $(seq 50); do grep -c 'crashed' "$t/err" >/dev/null 2>&1 && break; sleep 0.1; done
s0=$SECONDS; kill -TERM "$p"; rc=0; wait "$p" || rc=$?
[[ $rc == 0 && $(runs) == 1 ]] && ((SECONDS - s0 < 3)) \
  || fail "a signal while waiting ends it at once, with no new squeekboard: status $rc, runs $(runs), took $((SECONDS - s0)) s"

# The wait doubles up to its cap: 1, 2, 4 and then 4 again with a cap of 4
cat >"$F/squeekboard" <<'EOS'
n=0; [[ ! -e $T/n ]] || read -r n <"$T/n"
echo $((n + 1)) >"$T/n"
echo run >>"$T/runs"
if ((n < 5)); then kill -ABRT $$; fi
EOS
reset_runs; EXTRA=(OMAMOBILE_OSK_RESTART_DELAY=1 OMAMOBILE_OSK_RESTART_MAX=4 OMAMOBILE_OSK_STABLE=1000)
out=$(osk 2>"$t/err")
waits=$(grep -o 'again in [0-9]*s' "$t/err" | tr -dc '0-9\n' | tr '\n' ' ')
[[ $waits == "1 2 4 4 4 " && $(runs) == 6 ]] || fail "the wait doubles up to its cap: '$waits', runs $(runs)"
fake squeekboard 'echo "squeekboard runs"'
EXTRA=(X=1)
pass "squeekboard is started again after a crash, with a growing wait; its own end, a status and a stop are not followed; a signal ends it at once"

#!/bin/bash
# SPDX-License-Identifier: MIT
# ResumeWatch (omamobile#1205): the clocks that read the time again after a wake from
# suspend. The copies are the same file, every SystemClock of the shell's plugins is switched
# off and on by it, and, where Quickshell is installed, a real one sees a gap in time (a
# stopped process: the monotonic timer keeps counting, the wall clock moves on) and a
# SystemClock is switched off and on once, and not before.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
t=$(mktemp -d); qs_pid=
trap '[[ -z $qs_pid ]] || kill -KILL "$qs_pid" 2>/dev/null; rm -rf "$t"' EXIT

# One file in each plugin that has a clock, all alike
copies=(plugins/omamobile.bar/ResumeWatch.qml plugins/omamobile.quicksettings/ResumeWatch.qml plugins/omamobile.home/ResumeWatch.qml)
for c in "${copies[@]:1}"; do
  cmp -s "${copies[0]}" "$c" || fail "$c is not the same file as ${copies[0]}"
done
grep -c 'SPDX-License-Identifier: MIT' "${copies[0]}" >/dev/null || fail "ResumeWatch has its SPDX header"
pass "the plugins' ResumeWatch files are alike"

# Every SystemClock under plugins/ that waits a minute or an hour is held off while a wake is being
# handled, by a ResumeWatch in its own file. One that ticks every second catches up within one on
# its own (TimePanel). widgets/examples is a copy-and-edit example for owners, kept to one idea.
python3 - <<'PY' || fail "every SystemClock of the plugins is switched off and on by ResumeWatch"
import pathlib, re, sys
bad = []
n = 0
for f in sorted(pathlib.Path("plugins").rglob("*.qml")):
    s = f.read_text()
    for m in re.finditer(r"SystemClock\s*\{", s):
        n += 1
        block = s[m.end(): s.index("}", m.end())]
        if "SystemClock.Seconds" in block:
            continue
        if "!resumeWatch.refreshing" not in block:
            bad.append(f"{f}: a SystemClock whose enabled doesn't include !resumeWatch.refreshing")
        elif not re.search(r"ResumeWatch\s*\{\s*id:\s*resumeWatch\s*\}", s):
            bad.append(f"{f}: no ResumeWatch {{ id: resumeWatch }}")
if n == 0:
    bad.append("no SystemClock found at all")
print("\n".join(bad), file=sys.stderr)
sys.exit(1 if bad else 0)
PY
pass "every SystemClock in the plugins is switched off and on by a ResumeWatch in its file"

# A real Quickshell, headless
qs_bin=$(command -v qs || command -v quickshell || true)
if [[ -z $qs_bin ]]; then
  echo "ok - ResumeWatch against a real Quickshell # SKIP no quickshell"
  exit 0
fi
cp plugins/omamobile.bar/ResumeWatch.qml "$t/"
cat >"$t/shell.qml" <<'QML'
import QtQuick
import Quickshell

ShellRoot {
  // A short interval so the test is quick; the logic is the same
  ResumeWatch {
    id: watch
    interval: 200
    slack: 500
    onRefreshingChanged: console.log("refreshing=" + refreshing)
  }
  SystemClock {
    precision: SystemClock.Seconds
    enabled: !watch.refreshing
    onEnabledChanged: console.log("clock.enabled=" + enabled)
  }
  Component.onCompleted: console.log("ready")
  Timer { interval: 30000; running: true; onTriggered: Qt.quit() }
}
QML
out=$t/out.txt
env -u WAYLAND_DISPLAY QT_QPA_PLATFORM=offscreen "$qs_bin" -p "$t/shell.qml" >"$out" 2>&1 &
qs_pid=$!
wait_for() { local i; for ((i = 0; i < 100; i++)); do grep -q "$1" "$out" && return 0; sleep 0.1; done; return 1; }
wait_for 'ready' || fail "Quickshell starts the test shell: $(cat "$out")"
sleep 1.5
grep -q 'refreshing=true' "$out" && fail "no sleep seen while it ticks on time: $(cat "$out")"
kill -STOP "$qs_pid"; sleep 2; kill -CONT "$qs_pid"
wait_for 'refreshing=false' || fail "a gap in time is seen and handled: $(cat "$out")"
sleep 0.5
seq=$(grep -o -E 'refreshing=(true|false)|clock\.enabled=(true|false)' "$out" | tr '\n' ' ')
[[ $seq == "refreshing=true clock.enabled=false refreshing=false clock.enabled=true " ]] \
  || fail "one gap makes the clock switch off and on once, in that order: $seq"
pass "ResumeWatch against a real Quickshell: nothing while on time; a gap switches the clock off and on once"

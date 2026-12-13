#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests for lib/zram-recompress and its systemd service, timer and zram0 drop-in.
# Operates strictly on temporary fake sysfs directories; never touches /sys/block/zram0.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT

./install "$t/stage" >/dev/null
u=$t/stage/usr/lib/systemd/system
bin=$t/stage/usr/lib/omamobile-omarchy/zram-recompress

[[ -x $bin ]] || fail "zram-recompress staged executable"
for f in omamobile-zram-recompress.service omamobile-zram-recompress.timer \
         systemd-zram-setup@zram0.service.d/10-omamobile-recompress.conf; do
  [[ -f $u/$f ]] || fail "not staged: $f"
done

svc=$u/omamobile-zram-recompress.service
tmr=$u/omamobile-zram-recompress.timer
dropin=$u/systemd-zram-setup@zram0.service.d/10-omamobile-recompress.conf

grep -qxF 'ConditionPathExists=/sys/block/zram0/recompress' "$svc" || fail "service checks zram0/recompress"
grep -qxF 'ExecStart=/usr/lib/omamobile-omarchy/zram-recompress' "$svc" || fail "service runs zram-recompress"
grep -qxF 'Nice=19' "$svc" || fail "service runs at Nice=19"
grep -qxF 'CPUSchedulingPolicy=idle' "$svc" || fail "service runs with idle CPU scheduling"
grep -qxF 'IOSchedulingClass=idle' "$svc" || fail "service runs with idle IO scheduling"

grep -qxF 'OnActiveSec=15min' "$tmr" || fail "timer starts 15min after activation"
grep -qxF 'OnUnitActiveSec=15min' "$tmr" || fail "timer repeats every 15min"
grep -q '^WakeSystem=' "$tmr" && fail "timer must not set WakeSystem="

grep -qxF 'Wants=omamobile-zram-recompress.timer' "$dropin" || fail "zram0 setup wants recompress timer"

if command -v systemd-analyze >/dev/null; then
  vr=$t/verify-root
  vu=$vr/usr/lib/systemd/system
  mkdir -p "$vu"
  cp -r "$svc" "$tmr" "$u/systemd-zram-setup@zram0.service.d" "$vu/"
  printf '[Unit]\nDescription=Create swap on /dev/%%i\n[Service]\nType=oneshot\nExecStart=/bin/true\n' \
    > "$vu/systemd-zram-setup@.service"
  out=$(systemd-analyze verify --root="$vr" --man=no \
    "$vu/omamobile-zram-recompress.service" "$vu/omamobile-zram-recompress.timer" \
    "$vu/systemd-zram-setup@zram0.service" 2>&1 \
    | grep -v "Failed to prepare filename\|is not executable" || true)
  [[ -z $out ]] || fail "systemd-analyze verify zram-recompress: $out"
fi
pass "zram-recompress units and zram0 drop-in are staged and valid"

# Supported kernel: marks 600s idle and triggers type=idle recompression.
sys=$t/zram0
mkdir -p "$sys"
: > "$sys/idle"
: > "$sys/recompress"
OMAMOBILE_ZRAM_SYSFS=$sys "$bin" || fail "recompress exits 0 when supported"
[[ $(<"$sys/idle") == 600 ]] || fail "idle written as 600 (got '$(<"$sys/idle")')"
[[ $(<"$sys/recompress") == "type=idle" ]] || fail "recompress written as type=idle (got '$(<"$sys/recompress")')"
# Idempotent second run.
OMAMOBILE_ZRAM_SYSFS=$sys "$bin" || fail "recompress is idempotent"
[[ $(<"$sys/idle") == 600 && $(<"$sys/recompress") == "type=idle" ]] || fail "second run writes cleanly"
pass "zram-recompress marks 600s idle and requests type=idle recompression"

# Unsupported kernel (missing recompress): exits 0 cleanly and leaves idle untouched.
sys_no_recomp=$t/zram0-no-recomp
mkdir -p "$sys_no_recomp"
: > "$sys_no_recomp/idle"
OMAMOBILE_ZRAM_SYSFS=$sys_no_recomp "$bin" || fail "missing recompress exits 0"
[[ ! -s $sys_no_recomp/idle ]] || fail "idle is not touched when recompress is missing"

# Missing sysfs directory altogether: exits 0 cleanly.
OMAMOBILE_ZRAM_SYSFS=$t/missing "$bin" || fail "missing zram0 dir exits 0"

# Unwritable sysfs node (simulates EINVAL/unsupported write): exits 0 cleanly.
sys_ro=$t/zram0-ro
mkdir -p "$sys_ro"
: > "$sys_ro/idle"
: > "$sys_ro/recompress"
chmod 0444 "$sys_ro/recompress"
OMAMOBILE_ZRAM_SYSFS=$sys_ro "$bin" || fail "write rejection exits 0 cleanly"
chmod 0644 "$sys_ro/recompress"
pass "zram-recompress exits 0 cleanly when kernel support is absent"

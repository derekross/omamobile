#!/bin/bash
# SPDX-License-Identifier: MIT
# systemd/archlinux-keyring-wkd-sync.timer.d/10-omamobile.conf: verify the
# staged drop-in holds off archlinux-keyring's x86_64 WKD sync timer via
# ConditionPathExists= (never an /etc mask and never owning the vendor timer),
# and verify with systemd-analyze and systemctl when available.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT

./install "$t/stage" >/dev/null
f=$t/stage/usr/lib/systemd/system/archlinux-keyring-wkd-sync.timer.d/10-omamobile.conf
[[ -f $f ]] || fail "WKD timer drop-in staged in usr/lib/systemd/system/archlinux-keyring-wkd-sync.timer.d"
[[ $(grep -vE '^[[:space:]]*(#|$)' "$f") == $'[Unit]\nConditionPathExists=/etc/omamobile/archlinux-wkd-sync' ]] \
  || fail "drop-in contains only [Unit] and ConditionPathExists=/etc/omamobile/archlinux-wkd-sync"
[[ ! -e $t/stage/etc/systemd/system/archlinux-keyring-wkd-sync.timer && ! -L $t/stage/etc/systemd/system/archlinux-keyring-wkd-sync.timer ]] \
  || fail "drop-in does not install an /etc mask"
[[ ! -e $t/stage/usr/lib/systemd/system/archlinux-keyring-wkd-sync.timer && ! -L $t/stage/usr/lib/systemd/system/archlinux-keyring-wkd-sync.timer ]] \
  || fail "drop-in does not conflict with archlinux-keyring's vendor timer"
pass "WKD timer drop-in is staged with ConditionPathExists opt-in and no mask"

r=$t/root
cp -a "$t/stage" "$r"
mkdir -p "$r/usr/lib/systemd/system/timers.target.wants"
printf '[Unit]\nDescription=Refresh existing PGP keys of archlinux-keyring\n[Timer]\nOnCalendar=weekly\n' \
  > "$r/usr/lib/systemd/system/archlinux-keyring-wkd-sync.timer"
printf '[Unit]\nDescription=Refresh existing PGP keys of archlinux-keyring\n[Service]\nType=oneshot\nExecStart=/usr/bin/true\n' \
  > "$r/usr/lib/systemd/system/archlinux-keyring-wkd-sync.service"
ln -sfn ../archlinux-keyring-wkd-sync.timer \
  "$r/usr/lib/systemd/system/timers.target.wants/archlinux-keyring-wkd-sync.timer"

if command -v systemctl >/dev/null; then
  state=$(systemctl --root="$r" is-enabled archlinux-keyring-wkd-sync.timer 2>/dev/null || true)
  [[ $state == static ]] || fail "timer stays static (not masked) under drop-in (got $state)"
  pass "systemctl sees archlinux-keyring-wkd-sync.timer as static (not masked)"
fi

if command -v systemd-analyze >/dev/null && systemd-analyze verify --help >/dev/null 2>&1; then
  out=$(systemd-analyze verify --root="$r" --man=no /usr/lib/systemd/system/archlinux-keyring-wkd-sync.timer 2>&1) \
    || { echo "$out"; fail "systemd-analyze verify on archlinux-keyring-wkd-sync.timer"; }
  [[ -z $out ]] || { echo "$out"; fail "systemd-analyze verify reported warnings: $out"; }
  cat_out=$(systemd-analyze cat-config --root="$r" systemd/system/archlinux-keyring-wkd-sync.timer 2>&1) \
    || { echo "$cat_out"; fail "systemd-analyze cat-config on archlinux-keyring-wkd-sync.timer"; }
  grep -qxF 'ConditionPathExists=/etc/omamobile/archlinux-wkd-sync' <<<"$cat_out" \
    || fail "systemd-analyze merges ConditionPathExists=/etc/omamobile/archlinux-wkd-sync into the timer"
  pass "systemd-analyze verifies and merges the WKD timer drop-in"
else
  pass "systemd-analyze verifies the drop-in # SKIP systemd-analyze not installed"
fi

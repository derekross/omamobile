#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests for systemd/system-generators/omamobile-low-ram and
# tmpfiles/omamobile-mglru.conf. Nothing on the host is touched.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }

t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
gen=$PWD/systemd/system-generators/omamobile-low-ram

# Staging check
./install "$t/stage" >/dev/null
[[ -x $t/stage/usr/lib/systemd/system-generators/omamobile-low-ram ]] \
  || fail "omamobile-low-ram generator staged executable"
mglru=$t/stage/usr/lib/tmpfiles.d/omamobile-mglru.conf
[[ -f $mglru ]] || fail "omamobile-mglru.conf staged in usr/lib/tmpfiles.d"
[[ $(grep -vE '^[[:space:]]*(#|$)' "$mglru") == "w- /sys/kernel/mm/lru_gen/min_ttl_ms - - - - 1000" ]] \
  || fail "omamobile-mglru.conf has expected single w- rule"
pass "install stages the low-RAM generator and MGLRU tmpfiles rule"

check_ancestor_chain() { # OUT_DIR
  local out=$1
  local f
  for f in \
    "$out/user.slice.d/10-omamobile-low-ram.conf" \
    "$out/user-.slice.d/10-omamobile-low-ram.conf" \
    "$out/session-.scope.d/10-omamobile-low-ram.conf"; do
    [[ -f $f ]] || fail "missing drop-in: ${f#"$out"/}"
    grep -qxF 'MemoryLow=192M' "$f" || fail "${f#"$out"/} missing MemoryLow=192M"
  done
  grep -qxF '[Slice]' "$out/user.slice.d/10-omamobile-low-ram.conf" \
    || fail "user.slice drop-in uses [Slice]"
  grep -qxF '[Slice]' "$out/user-.slice.d/10-omamobile-low-ram.conf" \
    || fail "user-.slice drop-in uses [Slice]"
  grep -qxF '[Scope]' "$out/session-.scope.d/10-omamobile-low-ram.conf" \
    || fail "session-.scope drop-in uses [Scope]"
}

# 1. <= 4 GiB devices emit full cgroup v2 ancestor chain
for kb in 3876540 4194304; do
  printf 'MemTotal:        %s kB\nMemFree:          512000 kB\n' "$kb" > "$t/meminfo"
  rm -rf "$t/out"; mkdir -p "$t/out"
  OMAMOBILE_MEMINFO=$t/meminfo "$gen" "$t/out" "$t/out-early" "$t/out-late"
  check_ancestor_chain "$t/out"
done
pass "low-RAM devices (<= 4 GiB) emit MemoryLow=192M across user.slice, user-.slice, and session-.scope"

# Verify generated drop-ins parse cleanly with systemd-analyze
if command -v systemd-analyze >/dev/null; then
  vroot=$t/verify-root
  u=$vroot/usr/lib/systemd/system
  mkdir -p "$u"
  cp -a "$t/out"/. "$u/"
  printf '[Unit]\nDescription=User Slice\n' > "$u/user.slice"
  printf '[Unit]\nDescription=User 1000 Slice\n' > "$u/user-1000.slice"
  systemd-analyze verify --root="$vroot" --man=no "$u/user.slice" "$u/user-1000.slice" 2>&1 \
    | grep -v "Failed to prepare filename\|is not executable" | grep . \
    && fail "systemd-analyze verify generated MemoryLow drop-ins"
  pass "systemd-analyze verifies generated low-RAM slice drop-ins"
else
  pass "systemd-analyze verifies generated low-RAM slice drop-ins # SKIP systemd-analyze not installed"
fi

# 2. > 4 GiB devices (boundary 4194305 kB and 8 GiB) emit nothing
for kb in 4194305 8000000; do
  printf 'MemTotal:        %s kB\nMemFree:         4000000 kB\n' "$kb" > "$t/meminfo"
  rm -rf "$t/out"; mkdir -p "$t/out"
  OMAMOBILE_MEMINFO=$t/meminfo "$gen" "$t/out" "$t/out-early" "$t/out-late"
  [[ -z $(ls -A "$t/out") ]] || fail ">4 GiB ($kb kB) should emit nothing"
done
pass "devices with > 4 GiB RAM receive no low-RAM drop-ins"

# 3. Custom OMAMOBILE_LOW_RAM_KB threshold override and missing meminfo
printf 'MemTotal:        3145728 kB\n' > "$t/meminfo"
rm -rf "$t/out"; mkdir -p "$t/out"
OMAMOBILE_MEMINFO=$t/meminfo OMAMOBILE_LOW_RAM_KB=2097152 "$gen" "$t/out"
[[ -z $(ls -A "$t/out") ]] || fail "3 GiB with 2 GiB threshold should emit nothing"

printf 'MemTotal:        2097152 kB\n' > "$t/meminfo"
OMAMOBILE_MEMINFO=$t/meminfo OMAMOBILE_LOW_RAM_KB=2097152 "$gen" "$t/out"
check_ancestor_chain "$t/out"

rm -rf "$t/out"; mkdir -p "$t/out"
OMAMOBILE_MEMINFO=$t/no-such-meminfo "$gen" "$t/out"
[[ -z $(ls -A "$t/out") ]] || fail "missing meminfo should emit nothing"
pass "OMAMOBILE_LOW_RAM_KB override and missing meminfo behave cleanly"

# 4. systemd-tmpfiles applies MGLRU rule when sysfs exists and ignores when absent
if command -v systemd-tmpfiles >/dev/null; then
  mkdir -p "$t/root-yes/sys/kernel/mm/lru_gen"
  printf '0\n' > "$t/root-yes/sys/kernel/mm/lru_gen/min_ttl_ms"
  systemd-tmpfiles --root="$t/root-yes" --create "$mglru" \
    || fail "systemd-tmpfiles failed on existing min_ttl_ms"
  [[ $(<"$t/root-yes/sys/kernel/mm/lru_gen/min_ttl_ms") == "1000" ]] \
    || fail "expected min_ttl_ms=1000, got $(<"$t/root-yes/sys/kernel/mm/lru_gen/min_ttl_ms")"

  mkdir -p "$t/root-no"
  systemd-tmpfiles --root="$t/root-no" --create "$mglru" \
    || fail "systemd-tmpfiles w- failed when min_ttl_ms is absent"
  [[ ! -e $t/root-no/sys/kernel/mm/lru_gen/min_ttl_ms ]] \
    || fail "w- must not create min_ttl_ms when absent"
  pass "systemd-tmpfiles sets MGLRU min_ttl_ms=1000 when present and ignores when absent"
else
  pass "systemd-tmpfiles sets MGLRU min_ttl_ms=1000 # SKIP systemd-tmpfiles not installed"
fi

#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests for lib/big-cores-workqueue and systemd/omamobile-big-cores.service.
# Uses synthetic sysfs trees; nothing under /sys on the host is touched.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }

t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
tool=$PWD/lib/big-cores-workqueue

# Staging and systemd unit verification
./install "$t/stage" >/dev/null
u=$t/stage/usr/lib/systemd/system
[[ -x $t/stage/usr/lib/omamobile-omarchy/big-cores-workqueue ]] \
  || fail "big-cores-workqueue staged executable"
[[ -f $u/omamobile-big-cores.service ]] \
  || fail "omamobile-big-cores.service staged"
[[ $(readlink "$u/multi-user.target.wants/omamobile-big-cores.service") == ../omamobile-big-cores.service ]] \
  || fail "omamobile-big-cores.service enabled in multi-user.target.wants"
grep -qxF 'Type=oneshot' "$u/omamobile-big-cores.service" \
  || fail "omamobile-big-cores.service is Type=oneshot"
grep -qxF 'ConditionPathExists=/sys/devices/virtual/workqueue/cpumask' "$u/omamobile-big-cores.service" \
  || fail "omamobile-big-cores.service guards on workqueue cpumask"
grep -qxF 'ExecStart=/usr/lib/omamobile-omarchy/big-cores-workqueue' "$u/omamobile-big-cores.service" \
  || fail "omamobile-big-cores.service invokes big-cores-workqueue"
if command -v systemd-analyze >/dev/null; then
  systemd-analyze verify --root="$t/stage" --man=no "$u/omamobile-big-cores.service" 2>&1 \
    | grep -v "Failed to prepare filename\|is not executable" | grep . \
    && fail "systemd-analyze verify omamobile-big-cores.service"
fi
pass "install stages big-cores-workqueue and its systemd unit cleanly"

make_cpus() { # DIR ID:CAP ...
  local dir=$1 pair id cap
  rm -rf "$dir"; mkdir -p "$dir"
  shift
  for pair in "$@"; do
    id=${pair%%:*}
    cap=${pair#*:}
    mkdir -p "$dir/cpu$id"
    if [[ -n $cap ]]; then
      printf '%s\n' "$cap" > "$dir/cpu$id/cpu_capacity"
    fi
  done
}

# 1. Heterogeneous 4+2+2 (CPUs 0-3 little, 4-5 mid, 6-7 big -> 0xc0)
make_cpus "$t/cpu" 0:300 1:300 2:300 3:300 4:700 5:700 6:1024 7:1024
printf 'ff\n' > "$t/cpumask"
OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "c0" ]] || fail "4+2+2 expected c0, got $(<"$t/cpumask")"
pass "4+2+2 heterogeneous topology selects top capacity tier (c0)"

# 2. Heterogeneous 4+4 big.LITTLE (CPUs 0-3 little, 4-7 big -> 0xf0)
make_cpus "$t/cpu" 0:400 1:400 2:400 3:400 4:1024 5:1024 6:1024 7:1024
printf 'ff\n' > "$t/cpumask"
OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "f0" ]] || fail "4+4 expected f0, got $(<"$t/cpumask")"
pass "4+4 big.LITTLE topology selects big cores (f0)"

# 3. >32 CPUs hex 32-bit comma grouping
# 3a. CPUs 0-31 little (400), CPUs 32-39 big (1024) -> ff,00000000
rm -rf "$t/cpu"; mkdir -p "$t/cpu"
for (( i = 0; i < 32; i++ )); do
  mkdir -p "$t/cpu/cpu$i"; printf '400\n' > "$t/cpu/cpu$i/cpu_capacity"
done
for (( i = 32; i < 40; i++ )); do
  mkdir -p "$t/cpu/cpu$i"; printf '1024\n' > "$t/cpu/cpu$i/cpu_capacity"
done
printf 'ff,ffffffff\n' > "$t/cpumask"
OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "ff,00000000" ]] || fail ">32 CPUs (32-39) expected ff,00000000, got $(<"$t/cpumask")"

# 3b. Big cores straddling the 32-bit boundary (CPUs 28-35 -> f,f0000000)
for (( i = 0; i < 40; i++ )); do
  if (( i >= 28 && i <= 35 )); then
    printf '1024\n' > "$t/cpu/cpu$i/cpu_capacity"
  else
    printf '400\n' > "$t/cpu/cpu$i/cpu_capacity"
  fi
done
printf 'ff,ffffffff\n' > "$t/cpumask"
OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "f,f0000000" ]] || fail ">32 CPUs straddling boundary expected f,f0000000, got $(<"$t/cpumask")"

# 3c. >64 CPUs (CPU 0 little, CPU 64 big -> 1,00000000,00000000)
make_cpus "$t/cpu" 0:400 64:1024
printf '1,00000000,00000001\n' > "$t/cpumask"
OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "1,00000000,00000000" ]] || fail ">64 CPUs expected 1,00000000,00000000, got $(<"$t/cpumask")"
pass ">32 and >64 CPU bitmasks group in 32-bit comma-separated hex words"

# 4. Homogeneous CPUs: no-op
make_cpus "$t/cpu" 0:1024 1:1024 2:1024 3:1024
printf 'sentinel\n' > "$t/cpumask"
OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "sentinel" ]] || fail "homogeneous CPUs modified cpumask: $(<"$t/cpumask")"
pass "homogeneous CPUs are left untouched"

# 5. Missing cpu_capacity / missing sysfs / absent or read-only workqueue cpumask
make_cpus "$t/cpu" 0: 1: 2: 3:
printf 'sentinel\n' > "$t/cpumask"
OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "sentinel" ]] || fail "missing cpu_capacity modified cpumask"

OMAMOBILE_SYS_CPU=$t/does-not-exist OMAMOBILE_WQ_CPUMASK=$t/cpumask "$tool"
[[ $(<"$t/cpumask") == "sentinel" ]] || fail "missing sys_cpu modified cpumask"

OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/absent/cpumask "$tool"
[[ ! -e $t/absent/cpumask ]] || fail "absent cpumask path should not be created"

if [[ $(id -u) != 0 ]]; then
  make_cpus "$t/cpu" 0:400 1:1024
  printf 'readonly\n' > "$t/ro-cpumask"
  chmod 0444 "$t/ro-cpumask"
  OMAMOBILE_SYS_CPU=$t/cpu OMAMOBILE_WQ_CPUMASK=$t/ro-cpumask "$tool"
  [[ $(<"$t/ro-cpumask") == "readonly" ]] || fail "read-only cpumask was changed"
  chmod 0644 "$t/ro-cpumask"
fi
pass "missing sysfs and absent or read-only cpumask exit 0 gracefully"

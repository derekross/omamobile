#!/bin/bash
# SPDX-License-Identifier: MIT
# tmpfiles/omamobile-memory.conf: staged rules disabling zswap and transparent
# huge pages with "-" tolerance for missing sysfs paths.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT

./install "$t/stage" >/dev/null
f=$t/stage/usr/lib/tmpfiles.d/omamobile-memory.conf
[[ -f $f ]] || fail "omamobile-memory.conf staged in usr/lib/tmpfiles.d"

want=$'w- /sys/module/zswap/parameters/enabled - - - - N\nw- /sys/kernel/mm/transparent_hugepage/enabled - - - - never\nw- /sys/kernel/mm/transparent_hugepage/defrag - - - - never'
[[ $(grep -vE '^[[:space:]]*(#|$)' "$f") == "$want" ]] \
  || fail "omamobile-memory.conf has exact zswap and THP rules"
pass "omamobile-memory.conf is staged with zswap=N and THP=never rules"

if command -v systemd-tmpfiles >/dev/null; then
  # Present sysfs nodes are written (systemd-tmpfiles `w` writes without O_TRUNC,
  # matching kernel sysfs attributes, so stub files start empty).
  r=$t/root
  mkdir -p "$r/sys/module/zswap/parameters" "$r/sys/kernel/mm/transparent_hugepage"
  : > "$r/sys/module/zswap/parameters/enabled"
  : > "$r/sys/kernel/mm/transparent_hugepage/enabled"
  : > "$r/sys/kernel/mm/transparent_hugepage/defrag"
  systemd-tmpfiles --root="$r" --create "$f" || fail "systemd-tmpfiles applies memory rules"
  [[ $(<"$r/sys/module/zswap/parameters/enabled") == N ]] || fail "zswap disabled"
  [[ $(<"$r/sys/kernel/mm/transparent_hugepage/enabled") == never ]] || fail "THP enabled set to never"
  [[ $(<"$r/sys/kernel/mm/transparent_hugepage/defrag") == never ]] || fail "THP defrag set to never"

  # Missing sysfs nodes are ignored cleanly because of w-.
  empty=$t/empty-root
  mkdir -p "$empty"
  systemd-tmpfiles --root="$empty" --create "$f" || fail "w- tolerates missing sysfs nodes"
  pass "systemd-tmpfiles applies omamobile-memory.conf and tolerates missing sysfs paths"
else
  pass "systemd-tmpfiles applies omamobile-memory.conf # SKIP no systemd-tmpfiles"
fi

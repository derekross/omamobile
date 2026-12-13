#!/bin/bash
# SPDX-License-Identifier: MIT
# systemd-oomd session protection drop-ins: staged paths, keys, and verification
# with systemd-analyze verify.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT

./install "$t/stage" >/dev/null
u=$t/stage/usr/lib/systemd/system

root_slice=$u/-.slice.d/10-omamobile-oomd.conf
user_svc=$u/user@.service.d/10-omamobile-oomd.conf
session_scope=$u/session-.scope.d/10-omamobile-oomd.conf

for f in "$root_slice" "$user_svc" "$session_scope"; do
  [[ -f $f ]] || fail "not staged: ${f#$u/}"
done

[[ $(grep -vE '^[[:space:]]*(#|$)' "$root_slice") == $'[Slice]\nManagedOOMSwap=kill' ]] \
  || fail "-.slice drop-in sets ManagedOOMSwap=kill"
[[ $(grep -vE '^[[:space:]]*(#|$)' "$user_svc") == $'[Service]\nManagedOOMMemoryPressure=kill\nManagedOOMMemoryPressureLimit=60%' ]] \
  || fail "user@.service drop-in sets ManagedOOMMemoryPressure=kill and 60% limit"
[[ $(grep -vE '^[[:space:]]*(#|$)' "$session_scope") == $'[Scope]\nManagedOOMPreference=avoid' ]] \
  || fail "session-.scope drop-in sets ManagedOOMPreference=avoid"
pass "systemd-oomd drop-ins are staged with expected directives"

if command -v systemd-analyze >/dev/null; then
  # Verify drop-in parsing against minimal base units in a temporary root so
  # systemd-analyze checks sections and directives without touching host units.
  # (.scope units are transient-only, so systemd-analyze verify cannot load a
  # static .scope file; session-.scope.d is verified by exact content above.)
  vr=$t/verify-root
  vu=$vr/usr/lib/systemd/system
  mkdir -p "$vu"
  cp -r "$u/-.slice.d" "$u/user@.service.d" "$vu/"
  printf '[Unit]\nDescription=Root Slice\n' > "$vu/-.slice"
  printf '[Unit]\nDescription=User Manager\n[Service]\nExecStart=/bin/true\n' > "$vu/user@.service"

  out=$(systemd-analyze verify --root="$vr" --man=no "$vu/-.slice" "$vu/user@1000.service" 2>&1 \
    | grep -v "Failed to prepare filename\|is not executable" || true)
  [[ -z $out ]] || fail "systemd-analyze verify oomd drop-ins: $out"
  pass "systemd-analyze verify accepts the systemd-oomd drop-ins"
else
  pass "systemd-analyze verify accepts the systemd-oomd drop-ins # SKIP no systemd-analyze"
fi

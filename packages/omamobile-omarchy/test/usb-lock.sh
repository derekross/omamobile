#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests for lib/usb-lock against synthetic USB sysfs trees. Nothing under /sys
# on the host is touched.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }

t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
tool=$PWD/lib/usb-lock

# Staging check
./install "$t/stage" >/dev/null
[[ -x $t/stage/usr/lib/omamobile-omarchy/usb-lock ]] \
  || fail "usb-lock staged executable"
pass "install stages usb-lock executable"

# 1. Host controllers: lock, unlock, status, mixed state; existing devices untouched
usb=$t/usb
mkdir -p "$usb/usb1" "$usb/usb2" "$usb/1-1" "$usb/udc0"
printf '1\n' > "$usb/usb1/authorized_default"
printf '1\n' > "$usb/usb2/authorized_default"
printf '1\n' > "$usb/1-1/authorized"

[[ $(OMAMOBILE_USB_DEVICES=$usb "$tool" status) == "unlocked" ]] \
  || fail "initial status should be unlocked"

OMAMOBILE_USB_DEVICES=$usb "$tool" lock
[[ $(<"$usb/usb1/authorized_default") == "0" && $(<"$usb/usb2/authorized_default") == "0" ]] \
  || fail "lock sets authorized_default=0 on all usb* root hubs"
[[ $(<"$usb/1-1/authorized") == "1" ]] \
  || fail "lock must not touch already-authorized child devices"
[[ $(OMAMOBILE_USB_DEVICES=$usb "$tool" status) == "locked" ]] \
  || fail "status after lock should be locked"

# Mixed state (one controller locked, one unlocked)
printf '1\n' > "$usb/usb2/authorized_default"
[[ $(OMAMOBILE_USB_DEVICES=$usb "$tool" status) == "mixed" ]] \
  || fail "mixed controller state should report mixed"

OMAMOBILE_USB_DEVICES=$usb "$tool" unlock
[[ $(<"$usb/usb1/authorized_default") == "1" && $(<"$usb/usb2/authorized_default") == "1" ]] \
  || fail "unlock sets authorized_default=1 on all usb* root hubs"
[[ $(OMAMOBILE_USB_DEVICES=$usb "$tool" status) == "unlocked" ]] \
  || fail "status after unlock should be unlocked"
pass "usb-lock lock/unlock/status manages all host controllers without disturbing existing devices"

# 2. Peripheral-only boot: no usb* host controllers (empty dir or missing dir)
mkdir -p "$t/usb-gadget-only/udc0"
for cmd in lock unlock; do
  OMAMOBILE_USB_DEVICES=$t/usb-gadget-only "$tool" "$cmd" \
    || fail "peripheral-only $cmd should exit 0"
  OMAMOBILE_USB_DEVICES=$t/no-such-usb "$tool" "$cmd" \
    || fail "missing sysfs $cmd should exit 0"
done
[[ $(OMAMOBILE_USB_DEVICES=$t/usb-gadget-only "$tool" status) == "none" ]] \
  || fail "peripheral-only status should report none"
[[ $(OMAMOBILE_USB_DEVICES=$t/no-such-usb "$tool" status) == "none" ]] \
  || fail "missing sysfs status should report none"
pass "peripheral-only boots with no usb* host controllers exit 0 gracefully"

# 3. Invalid arguments exit 2
rc=0; "$tool" >/dev/null 2>&1 || rc=$?
[[ $rc == 2 ]] || fail "missing subcommand should exit 2 (got $rc)"
rc=0; "$tool" bogus >/dev/null 2>&1 || rc=$?
[[ $rc == 2 ]] || fail "unknown subcommand should exit 2 (got $rc)"
pass "invalid usage is refused with exit code 2"

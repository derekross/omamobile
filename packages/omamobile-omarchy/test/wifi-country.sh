#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests for Wi-Fi regulatory domain persistence: lib/wifi-country,
# networkmanager/90-omamobile-wifi-country and systemd/omamobile-wifi-country.service.
# Uses a fake iw on PATH and a temporary state file; never touches host wireless state.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT

./install "$t/stage" >/dev/null
u=$t/stage/usr/lib/systemd/system
helper=$t/stage/usr/lib/omamobile-omarchy/wifi-country
disp=$t/stage/usr/lib/NetworkManager/dispatcher.d/90-omamobile-wifi-country
svc=$u/omamobile-wifi-country.service

[[ -x $helper ]] || fail "wifi-country helper staged executable"
[[ -x $disp ]] || fail "NetworkManager dispatcher script staged executable"
[[ -f $svc ]] || fail "omamobile-wifi-country.service staged"
[[ $(readlink "$u/multi-user.target.wants/omamobile-wifi-country.service") == ../omamobile-wifi-country.service ]] \
  || fail "omamobile-wifi-country.service enabled in multi-user.target.wants"
grep -qxF 'Before=NetworkManager.service' "$svc" || fail "service runs before NetworkManager"
grep -qxF 'ConditionPathExists=/var/lib/omamobile/wifi-country' "$svc" || fail "service checks state file"
grep -qxF 'ExecStart=/usr/lib/omamobile-omarchy/wifi-country apply' "$svc" || fail "service runs wifi-country apply"
# Must not ship /etc/bluetooth/main.conf (owned by bluez).
[[ ! -e $t/stage/etc/bluetooth/main.conf ]] || fail "must not stage /etc/bluetooth/main.conf"

if command -v systemd-analyze >/dev/null; then
  out=$(systemd-analyze verify --root="$t/stage" --man=no "$svc" 2>&1 \
    | grep -v "Failed to prepare filename\|is not executable" || true)
  [[ -z $out ]] || fail "systemd-analyze verify omamobile-wifi-country.service: $out"
fi
pass "wifi-country helper, dispatcher, and systemd unit are staged and valid"

mkdir -p "$t/fake"
cat > "$t/fake/iw" <<'SH'
#!/bin/bash
if [[ $1 == reg && $2 == get ]]; then
  cat "$FAKE_IW_OUT"
  exit 0
fi
if [[ $1 == reg && $2 == set ]]; then
  printf '%s\n' "$3" >> "$FAKE_IW_LOG"
  exit 0
fi
exit 1
SH
chmod +x "$t/fake/iw"

state=$t/state/wifi-country
export FAKE_IW_OUT=$t/iw.out
export FAKE_IW_LOG=$t/iw.log

# World domain 00 and self-managed 99 must not be saved.
printf 'global\ncountry 00: DFS-UNSET\n\nphy#0\ncountry 99: DFS-UNSET\n' > "$FAKE_IW_OUT"
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state OMAMOBILE_WIFI_COUNTRY_BIN=$helper \
  "$disp" wlan0 up || fail "dispatcher exits 0 on 00/99"
[[ ! -e $state ]] || fail "00/99 regdom must not be saved"

# Non-up dispatcher actions must do nothing even when a valid country is present.
printf 'global\ncountry DE: DFS-ETSI\n\nphy#0\ncountry 99: DFS-UNSET\n' > "$FAKE_IW_OUT"
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state OMAMOBILE_WIFI_COUNTRY_BIN=$helper \
  "$disp" wlan0 down || fail "dispatcher ignores down"
[[ ! -e $state ]] || fail "down event must not write state"

# Interface up saves valid 2-letter country atomically (leaving no temp files).
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state OMAMOBILE_WIFI_COUNTRY_BIN=$helper \
  "$disp" wlan0 up || fail "dispatcher saves DE on up"
[[ $(<"$state") == DE ]] || fail "saved country is DE (got '$(<"$state")')"
[[ -z $(find "$t/state" -name '.wifi-country.*') ]] || fail "no leftover temp files after atomic save"

# PHY-level country is picked up when global is still 00.
printf 'global\ncountry 00: DFS-UNSET\n\nphy#0\ncountry US: DFS-FCC\n' > "$FAKE_IW_OUT"
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state "$helper" save || fail "save picks phy#0 US"
[[ $(<"$state") == US ]] || fail "saved country updated to US (got '$(<"$state")')"

# Later 00 output does not overwrite an already-saved valid country.
printf 'global\ncountry 00: DFS-UNSET\n' > "$FAKE_IW_OUT"
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state "$helper" save || fail "save ignores 00"
[[ $(<"$state") == US ]] || fail "00 must not clobber saved US"
pass "wifi-country saves valid 2-letter non-00 domains atomically on up"

# Apply calls `iw reg set <country>`.
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state "$helper" apply || fail "apply runs iw reg set"
[[ $(<"$FAKE_IW_LOG") == US ]] || fail "apply passed US to iw reg set (got '$(<"$FAKE_IW_LOG")')"

# Corrupt/invalid saved content is ignored cleanly without calling iw.
: > "$FAKE_IW_LOG"
printf '00\n' > "$state"
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state "$helper" apply || fail "apply ignores 00"
printf 'bad;rm\n' > "$state"
PATH="$t/fake:$PATH" OMAMOBILE_WIFI_COUNTRY_FILE=$state "$helper" apply || fail "apply ignores garbage"
[[ ! -s $FAKE_IW_LOG ]] || fail "invalid state must never invoke iw reg set"
pass "wifi-country apply restores valid countries and ignores invalid state"

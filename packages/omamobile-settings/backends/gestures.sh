#!/bin/bash
# SPDX-License-Identifier: MIT
# Screen-edge gesture settings for the Settings app. Reads and writes the edge
# -> action map that omamobile-edge-gestures obeys, so each screen edge can be
# remapped from the menu. The daemon re-reads the file when its mtime changes,
# so a set takes effect at once. Prints one line of JSON.
#   gestures.sh get                 {"available":true,"actions":["none","back","forward"],"left":"back","right":"forward"}
#   gestures.sh set left ACTION     ACTION is one of none|back|forward
#   gestures.sh set right ACTION
# The config lives in the user's config dir (XDG_CONFIG_HOME or ~/.config):
# omamobile/edge-gestures.conf, "key=value" lines (left=, right=). Absent keys
# default to left=back, right=forward. The test points $conf at a temp file.
set -euo pipefail
set +x
verb=${1:-}; key=${2:-}; value=${3:-}
fail() { printf '{"error":"%s"}\n' "$1"; exit 2; }

actions='none back forward'
conf=${conf:-"${XDG_CONFIG_HOME:-$HOME/.config}/omamobile/edge-gestures.conf"}

read_edge() {  # $1 = left|right ; echoes the configured action or the default
  local def line v
  [[ $1 == right ]] && def=forward || def=back
  if [[ -r $conf ]]; then
    line=$(grep -E "^[[:space:]]*$1[[:space:]]*=" "$conf" | tail -n1 || true)
    v=${line#*=}; v=$(echo "$v" | tr -d '[:space:]' | tr '[:upper:]' '[:lower:]')
    case " $actions " in *" $v "*) echo "$v"; return ;; esac
  fi
  echo "$def"
}

write_edge() {  # $1 = left|right ; $2 = action
  local l r tmp dir
  l=$(read_edge left); r=$(read_edge right)
  [[ $1 == left ]] && l=$2 || r=$2
  dir=$(dirname "$conf"); mkdir -p "$dir"
  tmp=$(mktemp "$dir/.edge-gestures.XXXXXX") || fail "cannot write config"
  printf '# omamobile-edge-gestures: screen-edge swipe actions (none|back|forward)\nleft=%s\nright=%s\n' "$l" "$r" > "$tmp"
  mv -f "$tmp" "$conf"
}

out() { printf '{"available":true,"actions":["none","back","forward"],"left":"%s","right":"%s"}\n' "$(read_edge left)" "$(read_edge right)"; }

case $verb in
  get) out ;;
  set)
    case $key in left|right) ;; *) fail "unknown edge" ;; esac
    case " $actions " in *" $value "*) ;; *) fail "unknown action" ;; esac
    write_edge "$key" "$value"
    out ;;
  *) fail "usage: get|set" ;;
esac

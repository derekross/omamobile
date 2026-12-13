#!/bin/bash
# SPDX-License-Identifier: MIT
# Patch 0040 on top of 0034 against the real omarchy-launch-shell
# (OMARCHY_PKG_ROOT, an extracted omarchy package): passes --no-detailed-logs
# to quickshell, prunes dead $XDG_RUNTIME_DIR/quickshell/by-id/* directories
# while preserving live ones referenced by by-pid/*, and sets a default
# MALLOC_CONF that shell-env.d/*.conf can override.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }
package_root=${OMARCHY_PKG_ROOT:?an extracted omarchy package}
src=$package_root/usr/share/omarchy
[[ -f $package_root/.PKGINFO ]] || fail "the extracted package has no .PKGINFO version"
version=$(sed -n 's/^pkgver = //p' "$package_root/.PKGINFO")
case $version in
  4.5.0-*) ;;
  *) pass "the shell's memory and log hygiene (0040) # SKIP not in the $version family"; exit 0 ;;
esac
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT

mkdir -p "$t/omarchy/bin" "$t/fake" "$t/home" "$t/env.d" "$t/override.d" "$t/runtime"
cp "$src/bin/omarchy-launch-shell" "$t/omarchy/bin/"
(cd "$t/omarchy" && patch -p1 --fuzz=0 -s) <patches/0034-launch-shell-a-device-environment-for-the-shell.patch \
  || fail "0034 applies to the real omarchy-launch-shell"
(cd "$t/omarchy" && patch -p1 --fuzz=0 -s) <patches/0040-launch-shell-memory-and-log-hygiene.patch \
  || fail "0040 applies cleanly after 0034"
launch=$t/omarchy/bin/omarchy-launch-shell
bash -n "$launch" || fail "patched omarchy-launch-shell parses"

cat >"$t/fake/systemd-cat" <<'SH'
#!/bin/bash
while [[ $# -gt 0 && $1 != -- ]]; do shift; done
shift
exec "$@"
SH
cat >"$t/fake/quickshell" <<'SH'
#!/bin/bash
printf '%s\n' "$*" >"$OUT.args"
env >"$OUT.env"
SH
chmod +x "$t/fake/"*

# Set up runtime dir with:
# - live-id: referenced by a live PID (our own subshell sleep)
# - dead-pid-id: referenced by a dead PID
# - orphan-id: unreferenced by any by-pid symlink
mkdir -p "$t/runtime/quickshell/by-id/live-id" \
         "$t/runtime/quickshell/by-id/dead-pid-id" \
         "$t/runtime/quickshell/by-id/orphan-id" \
         "$t/runtime/quickshell/by-pid"
printf 'keep\n' >"$t/runtime/quickshell/by-id/live-id/log.qslog"
printf 'drop\n' >"$t/runtime/quickshell/by-id/dead-pid-id/log.qslog"
printf 'drop\n' >"$t/runtime/quickshell/by-id/orphan-id/log.qslog"

sleep 60 &
live_pid=$!
trap 'kill "$live_pid" 2>/dev/null || true; rm -rf "$t"' EXIT
# Spawn and wait on a short-lived process to get a guaranteed dead PID.
(exit 0) &
dead_pid=$!
wait "$dead_pid"

ln -s "$t/runtime/quickshell/by-id/live-id" "$t/runtime/quickshell/by-pid/$live_pid"
ln -s "$t/runtime/quickshell/by-id/dead-pid-id" "$t/runtime/quickshell/by-pid/$dead_pid"

printf 'FD_MESA_DEBUG=sysmem\n' >"$t/env.d/50-gpu.conf"
printf 'MALLOC_CONF=narenas:2\n' >"$t/override.d/50-malloc.conf"

run() {
  (cd "$t" && env -u MALLOC_CONF -u FD_MESA_DEBUG HOME="$t/home" \
    XDG_RUNTIME_DIR="$t/runtime" OMARCHY_PATH=/omarchy OUT="$t/out" \
    OMARCHY_SHELL_ENV_DIR="$1" PATH="$t/fake:$PATH" timeout 10 bash "$launch") \
    || fail "the launcher ends cleanly ($1)"
}

run "$t/env.d"
[[ $(<"$t/out.args") == "--no-detailed-logs -n -p /omarchy/shell" ]] \
  || fail "quickshell receives --no-detailed-logs ($(<"$t/out.args"))"
grep -qx 'MALLOC_CONF=narenas:1,tcache:false,dirty_decay_ms:0,muzzy_decay_ms:0' "$t/out.env" \
  || fail "default MALLOC_CONF reaches quickshell"
grep -qx 'FD_MESA_DEBUG=sysmem' "$t/out.env" || fail "shell-env.d still reaches quickshell"
for v in QS_DISABLE_FILE_WATCHER=1 QS_NO_RELOAD_POPUP=1; do
  grep -qx "$v" "$t/out.env" || fail "Omarchy's own $v kept"
done
[[ -d $t/runtime/quickshell/by-id/live-id ]] || fail "live by-id directory is kept"
[[ -L $t/runtime/quickshell/by-pid/$live_pid ]] || fail "live by-pid symlink is kept"
[[ ! -e $t/runtime/quickshell/by-id/dead-pid-id ]] || fail "dead-pid by-id directory is pruned"
[[ ! -L $t/runtime/quickshell/by-pid/$dead_pid ]] || fail "stale by-pid symlink is pruned"
[[ ! -e $t/runtime/quickshell/by-id/orphan-id ]] || fail "unreferenced by-id directory is pruned"
pass "0040 passes --no-detailed-logs, sets default MALLOC_CONF and prunes dead by-id dirs"

rm -f "$t/out."*
run "$t/override.d"
grep -qx 'MALLOC_CONF=narenas:2' "$t/out.env" \
  || fail "shell-env.d can override MALLOC_CONF"
pass "0040 lets shell-env.d override MALLOC_CONF"

# Missing XDG_RUNTIME_DIR still launches cleanly.
rm -f "$t/out."*
(cd "$t" && env -u XDG_RUNTIME_DIR -u MALLOC_CONF HOME="$t/home" \
  OMARCHY_PATH=/omarchy OUT="$t/out" OMARCHY_SHELL_ENV_DIR="$t/missing.d" \
  PATH="$t/fake:$PATH" timeout 10 bash "$launch") \
  || fail "missing XDG_RUNTIME_DIR launches cleanly"
[[ -s $t/out.args ]] || fail "quickshell launched without XDG_RUNTIME_DIR"
pass "0040 handles missing XDG_RUNTIME_DIR cleanly"

#!/bin/bash
# SPDX-License-Identifier: MIT
# lib/power-profile against a scratch cpufreq tree shaped like the Pixel 9a's
# three clusters, and its watch loop against stub busctl and gdbus. Run from
# the package directory (test/all does).
set -euo pipefail
fail() { printf 'not ok - %s\n' "$1" >&2; exit 1; }
pass() { printf 'ok - %s\n' "$1"; }

t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
tool=$PWD/lib/power-profile
export OMAMOBILE_CPUFREQ=$t/cpufreq OMAMOBILE_POWER_PROFILE_CONF=$t/power-profile.conf OMAMOBILE_POWER_PROFILE_OFF=$t/off
export OMAMOBILE_PROC_KERNEL=$t/proc-kernel OMAMOBILE_DEVFREQ=$t/devfreq OMAMOBILE_POWER_PROFILE_STATE=$t/state

policy() { # NAME TOP STEPS...
  local d=$t/cpufreq/$1; mkdir -p "$d"
  echo "$2" > "$d/cpuinfo_max_freq"; echo "$2" > "$d/scaling_max_freq"
  echo "$3" > "$d/cpuinfo_min_freq"; echo "$3" > "$d/scaling_min_freq"
  shift 2; echo "$* " > "$d/scaling_available_frequencies"
}
policy policy0 1950000 324000 610000 820000 955000 1098000 1197000 1328000 1425000 1548000 1696000 1849000 1950000
policy policy4 2367000 357000 578000 648000 787000 910000 1065000 1221000 1328000 1418000 1549000 1795000 1945000 2130000 2245000 2367000
policy policy7 2687000 700000 1164000 1396000 1557000 1745000 1885000 1999000 2147000 2294000 2363000 2499000 2687000
ceilings() { cat "$t"/cpufreq/policy{0,4,7}/scaling_max_freq | tr '\n' ' '; }
floors() { cat "$t"/cpufreq/policy{0,4,7}/scaling_min_freq | tr '\n' ' '; }
bottoms="324000 357000 700000 "

# Optional scheduler/GPU trees do not exist yet: everything must run cleanly
# without warnings or creating unnecessary snapshot state.
err=$("$tool" apply power-saver 2>&1 >/dev/null)
[[ -z $err ]] || fail "missing optional knobs produced stderr: $err"
[[ ! -e $t/state/boot-values ]] || fail "no boot-values created when all optional knobs are absent"
[[ $(ceilings) == "1098000 1418000 1557000 " ]] || fail "power-saver caps each cluster at the step under 60 %: $(ceilings)"
"$tool" apply balanced >/dev/null
[[ $(ceilings) == "1950000 2367000 2687000 " ]] || fail "balanced gives the top back: $(ceilings)"
[[ $(floors) == "$bottoms" ]] || fail "power-saver and balanced leave the floor at the bottom: $(floors)"
"$tool" apply power-saver >/dev/null; "$tool" apply performance >/dev/null
[[ $(ceilings) == "1950000 2367000 2687000 " ]] || fail "performance gives the top back: $(ceilings)"
[[ $(floors) == "955000 1065000 1164000 " ]] || fail "performance raises each floor to the step under 50 %: $(floors)"
"$tool" apply power-saver >/dev/null
[[ $(ceilings) == "1098000 1418000 1557000 " && $(floors) == "$bottoms" ]] || fail "performance to power-saver: $(floors)/ $(ceilings)"
"$tool" apply performance >/dev/null; "$tool" restore >/dev/null
[[ $(ceilings) == "1950000 2367000 2687000 " && $(floors) == "$bottoms" ]] || fail "restore gives the full range back: $(floors)/ $(ceilings)"
pass "power-saver caps every cluster a step under 60 %, performance raises the floor a step under 50 %, balanced and restore give the full range back (with optional knobs absent)"

printf 'POWER_SAVER_PERCENT=80\nPERFORMANCE_PERCENT=70\n' > "$t/power-profile.conf"
"$tool" apply power-saver >/dev/null
[[ $(ceilings) == "1548000 1795000 2147000 " ]] || fail "POWER_SAVER_PERCENT=80: $(ceilings)"
"$tool" apply performance >/dev/null
[[ $(floors) == "1328000 1549000 1745000 " ]] || fail "PERFORMANCE_PERCENT=70: $(floors)"
for bad in 5 101 abc 60x; do
  printf 'POWER_SAVER_PERCENT=%s\nPERFORMANCE_PERCENT=%s\n' "$bad" "$bad" > "$t/power-profile.conf"
  "$tool" apply power-saver >/dev/null
  [[ $(ceilings) == "1098000 1418000 1557000 " ]] || fail "POWER_SAVER_PERCENT=$bad falls back to 60: $(ceilings)"
  "$tool" apply performance >/dev/null
  [[ $(floors) == "955000 1065000 1164000 " ]] || fail "PERFORMANCE_PERCENT=$bad falls back to 50: $(floors)"
done
rm -f "$t/power-profile.conf"
"$tool" restore >/dev/null
pass "the configured percentages are used, and an out-of-range or malformed one falls back to the default"

rm "$t/cpufreq/policy4/scaling_available_frequencies"
"$tool" apply power-saver >/dev/null
[[ $(cat "$t/cpufreq/policy4/scaling_max_freq") == $((2367000 * 60 / 100)) ]] || fail "no step list: the plain 60 %"
"$tool" restore >/dev/null
pass "a cluster with no step list gets the plain percentage"

# Scheduler knobs: per-policy schedutil/rate_limit_us and RT uclamp default,
# with board-native boot values snapshotted once and restored on balanced/restore.
mkdir -p "$t/cpufreq/policy0/schedutil" "$t/cpufreq/policy4/schedutil" "$t/cpufreq/policy7/schedutil" "$t/proc-kernel"
echo 4000 > "$t/cpufreq/policy0/schedutil/rate_limit_us"
echo 1000 > "$t/cpufreq/policy4/schedutil/rate_limit_us"
echo 2000 > "$t/cpufreq/policy7/schedutil/rate_limit_us"
echo 1024 > "$t/proc-kernel/sched_util_clamp_min_rt_default"
rates() { cat "$t"/cpufreq/policy{0,4,7}/schedutil/rate_limit_us | tr '\n' ' '; }

"$tool" apply power-saver >/dev/null
[[ -s $t/state/boot-values ]] || fail "boot-values snapshot file was created"
[[ $(rates) == "10000 10000 10000 " ]] || fail "power-saver sets schedutil rate_limit_us to 10000: $(rates)"
[[ $(cat "$t/proc-kernel/sched_util_clamp_min_rt_default") == 0 ]] || fail "power-saver zeroes sched_util_clamp_min_rt_default"

"$tool" apply performance >/dev/null
[[ $(rates) == "500 500 500 " ]] || fail "performance sets schedutil rate_limit_us to 500: $(rates)"
[[ $(cat "$t/proc-kernel/sched_util_clamp_min_rt_default") == 1024 ]] || fail "performance restores boot sched_util_clamp_min_rt_default"

"$tool" apply balanced >/dev/null
[[ $(rates) == "4000 1000 2000 " ]] || fail "balanced restores exact per-policy boot rate_limit_us: $(rates)"
[[ $(cat "$t/proc-kernel/sched_util_clamp_min_rt_default") == 1024 ]] || fail "balanced restores boot sched_util_clamp_min_rt_default"

"$tool" apply power-saver >/dev/null
"$tool" restore >/dev/null
[[ $(rates) == "4000 1000 2000 " ]] || fail "restore restores exact per-policy boot rate_limit_us: $(rates)"
[[ $(cat "$t/proc-kernel/sched_util_clamp_min_rt_default") == 1024 ]] || fail "restore restores boot sched_util_clamp_min_rt_default"

# Read-only optional knob is skipped gracefully
chmod 444 "$t/cpufreq/policy7/schedutil/rate_limit_us"
err=$("$tool" apply power-saver 2>&1 >/dev/null)
[[ -z $err ]] || fail "read-only knob skipped without stderr: $err"
[[ $(cat "$t/cpufreq/policy7/schedutil/rate_limit_us") == 2000 ]] || fail "read-only knob stays untouched"
chmod 644 "$t/cpufreq/policy7/schedutil/rate_limit_us"
"$tool" restore >/dev/null
pass "schedutil rate_limit_us and RT uclamp snapshot boot defaults, tune per profile, restore cleanly, and skip read-only knobs"

# GPU devfreq and runtime PM autosuspend knobs
devfreq_node() { # NAME GOV POLL UP DOWN AUTOSUSPEND [DRM]
  local d=$t/devfreq/$1
  mkdir -p "$d/device/power"
  [[ ${7:-} == drm ]] && mkdir -p "$d/device/drm/card0"
  echo "$2" > "$d/governor"
  echo "$3" > "$d/polling_interval"
  echo "$4" > "$d/upthreshold"
  echo "$5" > "$d/downdifferential"
  echo "$6" > "$d/device/power/autosuspend_delay_ms"
}
devfreq_node 3d00000.gpu   simple_ondemand 50 85 15 200 drm
devfreq_node 1f000000.mali simple_ondemand 40 75 10  30
devfreq_node 28000000.gpu  simple_ondemand  0 80  5  -1 drm
devfreq_node 1c500000.gpu  performance     50 80 10   0 drm
devfreq_node 1d84000.ufshc simple_ondemand 50 70  5 150
# Generic name identified only via device/drm, exposed through a symlink like real sysfs
mkdir -p "$t/devfreq-real/devfreq0/device/drm/card1" "$t/devfreq-real/devfreq0/device/power"
echo simple_ondemand > "$t/devfreq-real/devfreq0/governor"
echo 35 > "$t/devfreq-real/devfreq0/polling_interval"
echo 78 > "$t/devfreq-real/devfreq0/upthreshold"
echo 12 > "$t/devfreq-real/devfreq0/downdifferential"
echo 120 > "$t/devfreq-real/devfreq0/device/power/autosuspend_delay_ms"
ln -s "$t/devfreq-real/devfreq0" "$t/devfreq/devfreq0"

df_vals() {
  local d=$t/devfreq/$1
  printf '%s %s %s %s' "$(<"$d/polling_interval")" "$(<"$d/upthreshold")" "$(<"$d/downdifferential")" "$(<"$d/device/power/autosuspend_delay_ms")"
}

# Watch 28000000.gpu/device/power with inotify to prove -1 is never written at all
inotify_writes() { # DIR CMD...
  python3 -I - "$@" <<'PY'
import ctypes, os, struct, subprocess, sys
watch_dir = sys.argv[1]
cmd = sys.argv[2:]
libc = ctypes.CDLL("libc.so.6", use_errno=True)
fd = libc.inotify_init1(0x800)  # IN_NONBLOCK
assert fd >= 0, ctypes.get_errno()
wd = libc.inotify_add_watch(fd, watch_dir.encode(), 0x8)  # IN_CLOSE_WRITE
assert wd >= 0, ctypes.get_errno()
subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
names = []
while True:
    try:
        buf = os.read(fd, 4096)
    except BlockingIOError:
        break
    if not buf:
        break
    off = 0
    while off < len(buf):
        _, _, _, nlen = struct.unpack_from("iIII", buf, off)
        off += 16
        names.append(buf[off:off + nlen].rstrip(b"\0").decode())
        off += nlen
os.close(fd)
print(" ".join(names))
PY
}

as_writes=$(inotify_writes "$t/devfreq/28000000.gpu/device/power" "$tool" apply power-saver)
[[ -z $as_writes ]] || fail "autosuspend_delay_ms=-1 must never be written on power-saver (got: $as_writes)"
[[ $(df_vals 3d00000.gpu) == "100 90 5 50" ]] || fail "power-saver on 3d00000.gpu: $(df_vals 3d00000.gpu)"
[[ $(df_vals 1f000000.mali) == "100 90 5 30" ]] || fail "power-saver ceiling keeps autosuspend 30 <= 50: $(df_vals 1f000000.mali)"
[[ $(df_vals devfreq0) == "100 90 5 50" ]] || fail "power-saver on symlinked DRM devfreq0: $(df_vals devfreq0)"
[[ $(df_vals 28000000.gpu) == "0 90 5 -1" ]] || fail "power-saver keeps polling 0 and autosuspend -1: $(df_vals 28000000.gpu)"
[[ $(df_vals 1c500000.gpu) == "50 80 10 0" ]] || fail "non-simple_ondemand GPU and autosuspend 0 untouched: $(df_vals 1c500000.gpu)"
[[ $(df_vals 1d84000.ufshc) == "50 70 5 150" ]] || fail "non-GPU devfreq node untouched: $(df_vals 1d84000.ufshc)"

as_writes=$(inotify_writes "$t/devfreq/28000000.gpu/device/power" "$tool" apply performance)
[[ -z $as_writes ]] || fail "autosuspend_delay_ms=-1 must never be written on performance (got: $as_writes)"
[[ $(df_vals 3d00000.gpu) == "20 60 10 200" ]] || fail "performance on 3d00000.gpu: $(df_vals 3d00000.gpu)"
[[ $(df_vals 1f000000.mali) == "20 60 10 30" ]] || fail "performance on 1f000000.mali: $(df_vals 1f000000.mali)"
[[ $(df_vals devfreq0) == "20 60 10 120" ]] || fail "performance on symlinked DRM devfreq0: $(df_vals devfreq0)"
[[ $(df_vals 28000000.gpu) == "0 60 10 -1" ]] || fail "performance keeps polling 0 and autosuspend -1: $(df_vals 28000000.gpu)"
[[ $(df_vals 1c500000.gpu) == "50 80 10 0" ]] || fail "performance leaves non-simple_ondemand GPU untouched: $(df_vals 1c500000.gpu)"
[[ $(df_vals 1d84000.ufshc) == "50 70 5 150" ]] || fail "performance leaves non-GPU devfreq untouched: $(df_vals 1d84000.ufshc)"

as_writes=$(inotify_writes "$t/devfreq/28000000.gpu/device/power" "$tool" apply balanced)
[[ -z $as_writes ]] || fail "autosuspend_delay_ms=-1 must never be written on balanced (got: $as_writes)"
[[ $(df_vals 3d00000.gpu) == "50 85 15 200" ]] || fail "balanced restores 3d00000.gpu boot values: $(df_vals 3d00000.gpu)"
[[ $(df_vals 1f000000.mali) == "40 75 10 30" ]] || fail "balanced restores 1f000000.mali boot values: $(df_vals 1f000000.mali)"
[[ $(df_vals devfreq0) == "35 78 12 120" ]] || fail "balanced restores symlinked DRM devfreq0 boot values: $(df_vals devfreq0)"
[[ $(df_vals 28000000.gpu) == "0 80 5 -1" ]] || fail "balanced restores 28000000.gpu boot values: $(df_vals 28000000.gpu)"

"$tool" apply power-saver >/dev/null
as_writes=$(inotify_writes "$t/devfreq/28000000.gpu/device/power" "$tool" restore)
[[ -z $as_writes ]] || fail "autosuspend_delay_ms=-1 must never be written on restore (got: $as_writes)"
[[ $(df_vals 3d00000.gpu) == "50 85 15 200" ]] || fail "restore restores 3d00000.gpu boot values: $(df_vals 3d00000.gpu)"
[[ $(df_vals 1f000000.mali) == "40 75 10 30" ]] || fail "restore restores 1f000000.mali boot values: $(df_vals 1f000000.mali)"
[[ $(df_vals devfreq0) == "35 78 12 120" ]] || fail "restore restores symlinked DRM devfreq0 boot values: $(df_vals devfreq0)"
# boot-values must have recorded every key once, with no duplicates after repeated transitions
[[ $(cut -f1 "$t/state/boot-values" | wc -l) == $(cut -f1 "$t/state/boot-values" | sort -u | wc -l) ]] \
  || fail "boot-values contains duplicate entries"
pass "GPU devfreq polling, thresholds, autosuspend ceiling (-1/0 untouched), and non-GPU/governor filtering work and restore boot values"

# Ordered-swap test: lowering upthreshold below old downdifferential (80/70 -> 60/10)
# must write downdifferential first; raising downdifferential above old upthreshold
# (60/10 -> 80/70) must write upthreshold first.
mkdir -p "$t/devfreq-order/3d00000.gpu"
echo simple_ondemand > "$t/devfreq-order/3d00000.gpu/governor"
echo 80 > "$t/devfreq-order/3d00000.gpu/upthreshold"
echo 70 > "$t/devfreq-order/3d00000.gpu/downdifferential"

order_down=$(OMAMOBILE_DEVFREQ=$t/devfreq-order OMAMOBILE_POWER_PROFILE_STATE=$t/state-order \
  inotify_writes "$t/devfreq-order/3d00000.gpu" "$tool" apply performance)
[[ $order_down == "downdifferential upthreshold" ]] \
  || fail "lowering upthreshold (80/70 -> 60/10) must write downdifferential first: $order_down"
[[ $(<"$t/devfreq-order/3d00000.gpu/upthreshold") == 60 && $(<"$t/devfreq-order/3d00000.gpu/downdifferential") == 10 ]] \
  || fail "ordered-swap down final values wrong"

order_up=$(OMAMOBILE_DEVFREQ=$t/devfreq-order OMAMOBILE_POWER_PROFILE_STATE=$t/state-order \
  inotify_writes "$t/devfreq-order/3d00000.gpu" "$tool" apply balanced)
[[ $order_up == "upthreshold downdifferential" ]] \
  || fail "raising downdifferential (60/10 -> 80/70) must write upthreshold first: $order_up"
[[ $(<"$t/devfreq-order/3d00000.gpu/upthreshold") == 80 && $(<"$t/devfreq-order/3d00000.gpu/downdifferential") == 70 ]] \
  || fail "ordered-swap up final values wrong"
pass "GPU devfreq threshold transitions preserve downdifferential <= upthreshold via ordered-swap writes"

touch "$t/off"
echo 1098000 > "$t/cpufreq/policy0/scaling_max_freq"
echo 3333 > "$t/cpufreq/policy0/schedutil/rate_limit_us"
echo 512 > "$t/proc-kernel/sched_util_clamp_min_rt_default"
echo 77 > "$t/devfreq/3d00000.gpu/polling_interval"
echo 120 > "$t/devfreq/3d00000.gpu/device/power/autosuspend_delay_ms"
for c in "apply power-saver" "apply performance" "apply balanced" "restore"; do
  OMAMOBILE_POWER_PROFILE_STATE=$t/state-off "$tool" $c >/dev/null || fail "off: $c succeeds"
done
[[ $(cat "$t/cpufreq/policy0/scaling_max_freq") == 1098000 ]] || fail "off: a cap someone else set stays, restore included"
[[ $(cat "$t/cpufreq/policy0/schedutil/rate_limit_us") == 3333 ]] || fail "off: schedutil rate_limit_us untouched"
[[ $(cat "$t/proc-kernel/sched_util_clamp_min_rt_default") == 512 ]] || fail "off: RT uclamp untouched"
[[ $(cat "$t/devfreq/3d00000.gpu/polling_interval") == 77 ]] || fail "off: GPU devfreq untouched"
[[ $(cat "$t/devfreq/3d00000.gpu/device/power/autosuspend_delay_ms") == 120 ]] || fail "off: GPU autosuspend untouched"
[[ ! -e $t/state-off ]] || fail "off: no state directory created"
rm "$t/off"
echo 4000 > "$t/cpufreq/policy0/schedutil/rate_limit_us"
echo 1024 > "$t/proc-kernel/sched_util_clamp_min_rt_default"
echo 50 > "$t/devfreq/3d00000.gpu/polling_interval"
echo 200 > "$t/devfreq/3d00000.gpu/device/power/autosuspend_delay_ms"
"$tool" restore >/dev/null
pass "a device that ships power-profile-off: nothing is written, restore included"

"$tool" apply 'power saver' >/dev/null 2>&1 && fail "a malformed profile is refused"
"$tool" bogus >/dev/null 2>&1 && fail "an unknown command is refused"
pass "malformed profiles and unknown commands are refused"

# watch: the stub daemon reports power-saver, then balanced after one change
# signal, then leaves the bus
mkdir -p "$t/bin"
cat > "$t/bin/busctl" <<'EOF'
#!/bin/bash
n=$(cat "$STUB/count" 2>/dev/null || echo 0); echo $((n + 1)) > "$STUB/count"
(( n == 0 )) && echo 's "power-saver"' || echo 's "balanced"'
EOF
cat > "$t/bin/gdbus" <<'EOF'
#!/bin/bash
[[ "$*" == "monitor --system --dest org.freedesktop.UPower.PowerProfiles --object-path /org/freedesktop/UPower/PowerProfiles" ]] || exit 9
until [[ -s $STUB/count ]]; do sleep 0.05; done
cat "$STUB/cpufreq/policy7/scaling_max_freq" > "$STUB/seen"
cat "$STUB/devfreq/3d00000.gpu/device/power/autosuspend_delay_ms" > "$STUB/seen_as"
echo "/org/freedesktop/UPower/PowerProfiles: org.freedesktop.DBus.Properties.PropertiesChanged ('org.freedesktop.UPower.PowerProfiles', {'PerformanceDegraded': <''>}, @as [])"
echo "/org/freedesktop/UPower/PowerProfiles: org.freedesktop.DBus.Properties.PropertiesChanged ('org.freedesktop.UPower.PowerProfiles', {'ActiveProfile': <'balanced'>}, @as [])"
EOF
chmod +x "$t/bin/busctl" "$t/bin/gdbus"
rc=0; STUB=$t PATH=$t/bin:$PATH timeout 10 "$tool" watch > "$t/out" 2>&1 || rc=$?
[[ $rc == 1 ]] || fail "watch exits 1 when the daemon leaves the bus (rc $rc)"
[[ $(cat "$t/seen") == 1557000 ]] || fail "watch applied the starting profile before listening"
[[ $(cat "$t/seen_as") == 50 ]] || fail "watch applied GPU autosuspend ceiling on starting power-saver profile"
[[ $(cat "$t/count") == 2 ]] || fail "watch re-read the profile only on ActiveProfile: $(cat "$t/count") reads"
grep -qx 'power-profile: power-saver' "$t/out" && grep -qx 'power-profile: balanced' "$t/out" || fail "watch logs each profile"
[[ $(ceilings) == "1950000 2367000 2687000 " && $(floors) == "$bottoms" ]] || fail "watch leaves the full range when the daemon goes"
[[ $(rates) == "4000 1000 2000 " && $(df_vals 3d00000.gpu) == "50 85 15 200" ]] || fail "watch restores boot scheduler and GPU knobs when the daemon goes"
pass "watch applies the profile at start and on each change, and gives the top and boot values back when the daemon goes"

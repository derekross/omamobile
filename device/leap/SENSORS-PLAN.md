<!-- SPDX-License-Identifier: MIT -->
# leap: sensor-DSP bring-up for fold state

Status (2026-11-19): S0 passive phone inventory complete; the client tools
are built offline and hexagonrpcd's file handling is reviewed (see Results).
S1 passed: the ADSP advertises the sensor core service. The owner approved
the goalpost below on 2026-11-19. Kernel branch `leap`, worktree
`~/omamobile-kernel/linux`, is clean at `758985b29`. No sensor change has
been built or run; S0 only read existing state. If kernel changes prove
necessary, use a separate
`omamobile-leap-sensors` branch, `~/omamobile-kernel/wt-leap-sensors` and
`~/omamobile-kernel/out-leap-sensors`; none exists as part of this plan.

The handoff reports the phone on the L1B always-on test image
`out-leap-display-fb/chain-display-hall`. S0 confirmed the reported kernel
release but did not fingerprint the live DT to distinguish that test from
the default. The default remains
`~/omamobile-kernel/out-leap-display/chain-leap/images/boot-chain.img`,
release `7.3.0-rc6-omamobile-push1-g74adcc83924d`. A normal boot uses that
default only when invoked through `bringup/boot`; a hardware reset must
not be assumed to return to Linux.

## Goalpost (approved 2026-11-19)

Obtain a timestamped, repeatable live hinge angle from Linux through the
existing ADSP sensor framework. Prefer Motorola's hinge algorithm. Pass
means ten attended close/open cycles with distinguishable closed,
approximately right-angle and fully open readings, plus a fixed-hinge
orientation check. Agree angle tolerance and latency targets before that
measurement gate, once the event format and units are known.

Charging, the battery guard, fresh USB SSH and the existing display session
must remain healthy. Sensor discovery or two accelerometer streams alone
are intermediate results. Automatic output/touch switching follows as a
separate task after this goalpost; the eventual requirement remains cover
only when closed and inner only when open.

## Sources and checked facts

Paths below are local evidence, not files to publish:

- `L/`: `~/omamobile-kernel/linux` at `758985b29`.
- `V/`: `~/android/work-leap/super/ex1`, the extracted vendor image.
- `F/`: `~/android/work-leap/fw/qcom/sm8750/motorola/leap`.
- Previous phone observations: [NOTES](NOTES.md#fold-state-where-it-lives-2026-11-19).

1. [V, previous phone observations] No GPIO change was found on folding;
   tlmm 54 is the case sensor. Vendor configs identify `mot_hinge` and two
   LSM6DSO IMUs on the DSP's I3C bus. This is the selected route.
2. [V, source] `L/arch/arm64/boot/dts/qcom/sm8750-motorola-leap.dts:699`
   enables ADSP with this phone's firmware. The SoC's ADSP GLINK node has
   an ADSP FastRPC endpoint at `L/arch/arm64/boot/dts/qcom/sm8750.dtsi:2330`.
   This describes source, not proof that the endpoint is bound at runtime.
3. [V, source] `L/drivers/soc/qcom/qcom_pd_mapper.c:599` includes
   `msm/adsp/sensor_pd` in the domain table selected for SM8750 at line
   665. `F/adsps.jsn:10` also names `sensor_pd`. Missing domain metadata
   is therefore a question to check, not an established cause.
4. [V, source] `V/etc/init/vendor.sensors.sscrpcd.rc:32` starts
   `/vendor/bin/sscrpcd sensorspd adsp`. `V/etc/sensors/sns_reg_config:3`
   points registry output into Android's persist tree. Do not give a Linux
   file server access to that partition.
5. [V, build configuration] `out-leap-display/.config` enables QRTR,
   FastRPC, the ADSP remoteproc driver and the in-kernel PD mapper as
   modules. Availability in a build does not prove runtime attachment.
6. [V, upstream] [hexagonrpc][rpc] provides a FastRPC reverse file server
   with sensor config and registry path mappings. [libssc documentation][ssc]
   describes QMI sensor discovery and its CLI. Its listed sensor types
   do not include Motorola hinge angle; a custom request/decoder may be
   needed. Neither source proves support for this phone's firmware.

[rpc]: https://github.com/linux-msm/hexagonrpc
[ssc]: https://libssc.dylanvanassche.be/docs/

## Design and open questions

Separate transport availability, sensor-domain attachment, registry/file
service, sensor discovery and hinge streaming into individual gates.
Inspect each dependency before changing it. Do not assume a new DT node,
kernel rebuild, daemon or firmware replacement is needed.

Questions after the first inventory: is ADSP FastRPC already bound; which
tools are installed; is the sensor domain already advertising a service;
which firmware/config/calibration files it requests; and what sensor name,
event format and units Motorola exposes. QRTR service discovery and sensor
requests are later protocol operations, not part of the passive inventory.

If the hinge algorithm is unavailable, separately evaluate both IMUs with
their axis transforms and timestamps. An angle between gravity vectors
alone is not a general hinge-angle solution: rotation about a vertical
hinge leaves both gravity measurements unchanged. Do not substitute that
calculation for the goalpost without resolving observability and motion.

## Safety and recovery

- Keep ADSP running: it also supplies charging. Do not stop/restart its
  remoteproc, unload its drivers, or take ownership of the DSP's I3C bus.
- Keep vendor binaries, sensor configs, registry and calibration private.
  Any future file service must use a reviewed, isolated root on userdata
  or temporary storage, with no path to real Android partitions. Check its
  path handling and write behavior before starting it.
- Verify the current per-phone backup before active DSP/firmware work.
  A stock boot requires a fresh read-only backup. A mismatch stops work.
- Active attachment, driver loads and streaming need an attended runbook,
  host log stream and a verified watchdog/recovery arrangement. The trial
  boot timer alone does not prove recovery from a kernel hang.
- Every reboot or RAM test boot needs fresh human approval. Use the
  existing trial helpers only for an approved image trial. No boot
  partition writes are part of this plan.
- Recovery for a hung phone follows the device's recorded button route:
  Power about 20 s, then Volume Down + Power, keeping Volume Down held
  through the unlocked warning. Do not leave it charging in fastboot.
  Returning to the default RAM image also needs approval and the battery
  check in `bringup/boot`; do not boot stock as an automatic recovery.

## S0: passive inventory on the current boot

Risk: low. Read existing sysfs state, device names and command availability
over one fresh SSH session. Do not open FastRPC devices, load modules,
mount debugfs, start daemons, send sensor requests or change the screen.
The initial inventory is common to all proposed goalpost choices.

From the repository root, save private output locally:

```sh
mkdir -p logs/leap-sensors-20261119
log="logs/leap-sensors-20261119/s0-$(date -u +%Y%m%dT%H%M%SZ).txt"
timeout 30 env OMAMOBILE_SSH_CONFIG=/dev/null \
  tools/phone-ssh --fresh 'sh -s' >"$log" 2>&1 <<'PHONE'
set -eu
tr '\000' '\n' </sys/firmware/devicetree/base/compatible | \
  grep -x 'motorola,leap' >/dev/null
printf 'device=leap\nkernel='; uname -r
printf 'guard='; systemctl is-active omamobile-leap-guard.service
b=/sys/class/power_supply/qcom-battmgr-bat
for property in capacity voltage_now current_now temp status; do
  printf 'battery.%s=' "$property"; cat "$b/$property"
done
[ "$(cat "$b/capacity")" -ge 20 ]
[ "$(cat "$b/voltage_now")" -ge 3700000 ]
[ "$(cat "$b/temp")" -lt 450 ]
for r in /sys/class/remoteproc/remoteproc*; do
  [ -d "$r" ] || continue
  printf '%s.name=' "${r##*/}"; cat "$r/name"
  printf '%s.state=' "${r##*/}"; cat "$r/state"
done
for p in /sys/bus/rpmsg/devices/*; do
  [ -r "$p/name" ] || continue
  printf 'rpmsg.name='; cat "$p/name"
  if [ -L "$p/driver" ]; then
    driver=$(readlink "$p/driver")
    printf 'rpmsg.driver=%s\n' "${driver##*/}"
  fi
done
for d in /dev/fastrpc*; do
  [ -e "$d" ] && printf 'device-node=%s\n' "$d"
done
for tool in qrtr-lookup qmicli hexagonrpcd ssccli; do
  if command -v "$tool" >/dev/null 2>&1; then
    printf 'tool.%s=present\n' "$tool"
  else
    printf 'tool.%s=absent\n' "$tool"
  fi
done
printf 'inventory=complete\n'
PHONE
```

Expect/pass: the command exits zero, identifies `leap`, records the actual
kernel, reports an active guard and a healthy gauge, lists the running
ADSP and available interfaces, and ends with `inventory=complete`.
An absent FastRPC node or client tool is a finding, not permission to load
or install it. Battery temperature is in tenths of a degree Celsius;
voltage/current are microvolts/microamps.

Stop: SSH fails or times out, the device is not leap, the guard/gauge is
unavailable, capacity is below 20%, voltage below 3.7 V, battery temperature
at least 45 C, or ADSP is not running. If the phone stops answering, stop
commands and ask the owner about its state.

Rollback: none for these reads. Stop after the inventory and inspect the
private log. A failure does not authorize a restart, reconnect loop or
recovery boot.

## S1: list QRTR services (read-only)

Risk: low. `qrtr-lookup` opens one `AF_QIPCRTR` socket, sends a single
`NEW_LOOKUP` to the kernel's name server and prints the advertisements
until the end marker. It starts no domain, opens no FastRPC node and
sends nothing to a DSP service. The binary and its library go to `/tmp`
on the phone (tmpfs) and are not installed. Nothing on the screen changes.

The question it answers: does the ADSP already advertise the Snapdragon
Sensor Core service (service 400) without a Linux file server? If it does,
S2 (hexagonrpcd) may not be needed for discovery.

From the repository root:

```sh
d=logs/leap-sensors-20261119
(cd $d/tools && sha256sum -c SHA256SUMS)
tar -C $d/tools/qrtr/usr -cf - bin/qrtr-lookup lib/libqrtr.so.1 lib/libqrtr.so.1.2 |
  timeout 30 env OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh \
  'mkdir -p /tmp/omamobile-sensors && tar -C /tmp/omamobile-sensors -xf -'
log="$d/s1-$(date -u +%Y%m%dT%H%M%SZ).txt"
timeout 40 env OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh 'sh -s' >"$log" 2>&1 <<'PHONE'
set -eu
uname -r
printf 'battery='; cat /sys/class/power_supply/qcom-battmgr-bat/capacity
for r in /sys/class/remoteproc/remoteproc*; do echo "$(cat $r/name) $(cat $r/state)"; done
LD_LIBRARY_PATH=/tmp/omamobile-sensors/lib timeout 10 /tmp/omamobile-sensors/bin/qrtr-lookup
for r in /sys/class/remoteproc/remoteproc*; do echo "after: $(cat $r/name) $(cat $r/state)"; done
printf 'lookup=complete\n'
PHONE
grep -nE ' 400 |Sensor Core|lookup=complete' "$log"
```

Expect/pass: the ADSP is `running` before and after, the lookup prints a
service table and the log ends with `lookup=complete`. Record whether
service 400 is listed, on which node and port, and the other services the
ADSP node advertises.

Stop: SSH fails, the ADSP is not `running`, or the lookup hangs past its
timeout. Do not retry in a loop; ask the owner about the phone's state.

Rollback: `rm -r /tmp/omamobile-sensors` on the phone (also gone at the
next boot).

## Later gates, to make concrete after S1

1. (S1 above.)
2. If needed, review and build a bounded sensor-domain file server offline.
   Document exact private inputs, writable paths, backup check, watchdog,
   timeout and recovery before an attended attachment. Risk: medium;
   closing a daemon may not undo DSP initialization. Do not retry in place
   until its lifetime and effects are understood.
3. Discover sensor identities/attributes, then request one bounded hinge
   stream. Record names and formats actually observed. Risk: medium;
   stop on ADSP/charging/USB errors and follow the approved recovery.
4. Validate angle semantics, cycling, fixed-hinge orientation and health.
   Any reboot-repeatability test is separately approved. Only then plan
   the device-package output and touchscreen policy.

These are planning gates, not executable runbooks or authorization to
start daemons. Expand each with commands, expect/pass, stop and rollback
before running it.

## Results

### S0 passed (2026-11-19)

Kernel `7.3.0-rc6-omamobile-push1-g74adcc83924d`, one fresh USB SSH session.
Private log: `logs/leap-sensors-20261119/s0-20261119T135345Z.txt`.

- ADSP remoteproc is running. RPMsg `IPCRTR` is bound to
  `qcom_smd_qrtr`; `fastrpcglink-apps-dsp` is bound to `qcom,fastrpc`.
  `/dev/fastrpc-adsp-secure` exists; it was not opened.
- The guard is active. Battery: 55%, 3.937 V, 22 C. The gauge reports
  `Charging` but net current is -114 mA; that status word alone does not
  prove the battery is gaining charge on the computer's USB port.
- `qrtr-lookup`, `qmicli`, `hexagonrpcd` and `ssccli` are absent from PATH.
  No service advertisements, sensor identities or hinge events were
  queried. No daemon was started and no driver was loaded by the check.

The first attempt was blocked by the laptop sandbox before phone contact
(`socket: Operation not permitted`). The permitted network retry completed
the same read-only inventory; there was no phone timeout or recovery.

Next: review/build the missing userspace discovery tool offline, then make
S1's bounded QRTR service query concrete (done below).

### Client tools built offline (2026-11-19)

- `ssccli` (libssc 0.4.4) and `qmicli` (libqmi 1.38.0) are packaged in Arch
  Linux ARM's `extra`; installing them needs only `pacman -S libssc`, which
  is a package change on the phone and so the owner's call.
- `qrtr-lookup` (AUR only) and `hexagonrpcd` (not packaged) were built in
  the project's ALARM build container from upstream sources:
  `linux-msm/qrtr` at `29e36ae164389580a0f8ea7a7fdb728140ae978d`
  (v1.2-18) and `linux-msm/hexagonrpc` at
  `da7a3742ab8d5273a281b70ee11f16fb2cb6a690` (v0.5.0-20). Binaries and
  checksums are local in `logs/leap-sensors-20261119/tools/`.
- hexagonrpcd review: every served file is opened `O_RDONLY`, and the
  DSP's `fopen` with mode `w` or `a` is refused (`apps_std.c:169`), so
  the daemon cannot write through its root. `..` is resolved inside its
  virtual tree, but each mapped directory is a real directory opened with
  `openat`, which follows symlinks: the served root must be a plain copy
  with no symlinks, owned by root and readable by an unprivileged user.
  It maps `sensors/registry` to a registry directory; that is a private
  copy on userdata, never `persist`. Since writes are refused, a registry
  the DSP wants to update is not saved, which may matter for calibration.
- Upstream's sensorspd unit attaches to `/dev/fastrpc-adsp`. This phone
  exposes only `/dev/fastrpc-adsp-secure` (S0), so S2 must pass `-f`
  explicitly, and whether sensorspd attach works on the secure node is a
  question for S2. The existing transport is present;
there is no evidence yet that a kernel change is required. Sensor-domain
startup, file service and the hinge protocol remain untested. The goalpost
choice remains open; do not treat this inventory as agreement to later gates.

### S1 passed (2026-11-19)

Kernel `7.3.0-rc6-omamobile-push1-g74adcc83924d`, battery 98 %, two fresh
USB SSH sessions (copy, then lookup). Private log: `logs/leap-sensors-20261119/s1-20261119T225035Z.txt`.

- Service 400 (Snapdragon Sensor Core, version 1, instance 0) is
  advertised on node 5 (the ADSP), port 21, with no hexagonrpcd running.
  The sensor domain is up on its own; S2 is not needed for discovery.
  Whether the sensors that need registry or config files (the hinge
  algorithm among them) come up without it is still open.
- The ADSP node also advertises the subsystem control (43), service
  registry notification (66), SLIMbus control (769), CoreSight tracing
  (51), test (15) services and an unknown service 5017 v10. Node 1 has the
  service registry locator (64); node 7 is the Wi-Fi chip.
- The only remoteproc is the ADSP, `running` before and after the lookup.
- `qrtr-lookup` and `libqrtr` remain in `/tmp/omamobile-sensors` on the
  phone until the next boot.

### Hinge data types (offline, 2026-11-19)

- Stock's sensor HAL (`vendor/lib64/sensors.qsh.so`) asks the sensor core
  for the data types `mot_hinge` (Android's `hinge_angle`; its event log
  line prints one value, `value=%.1f`) and `mot_hingeposture`
  (Motorola's `hinge_posture`, three values). Both clients are built on
  `sns_client_event_msg`, the standard sensor-core event message.
- `ssccli` (libssc 0.4.4) knows only fixed types (accelerometer, gyroscope,
  magnetometer, compass, light, proximity, rotation vector) and has no
  generic lookup by data type, so it cannot ask for `mot_hinge`.

Next: S3a, offline first. Write a small client for service 400 that sends
one SUID lookup for a given data type (`mot_hinge`, `mot_hingeposture`,
and `accel` as a control) and prints the SUIDs returned, streaming
nothing. Then a runbook and approval for running it on the phone. If
`mot_hinge` resolves, S3b requests its attributes, then one bounded
stream.

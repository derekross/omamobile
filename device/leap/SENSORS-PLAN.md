<!-- SPDX-License-Identifier: MIT -->
# leap: sensor-DSP bring-up for fold state

Status (2026-11-19): S0 passive phone inventory complete; the client tools
are built offline and hexagonrpcd's file handling is reviewed (see Results).
S2's second attach crashed the ADSP's sensor process and took the phone
out of Linux into stock recovery (2026-11-19, see Results). Sensor work is
stopped until the phone is back on the default image, the NV check passes
and the crash is understood. The owner approved the goalpost below on
2026-11-19. Kernel branch `leap`, worktree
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

## S2: sensor-domain file server (medium risk)

S3a (below) found the sensor core answering but only 16 framework
sensors registered: no `registry`, no IMU, no hinge. The physical drivers
wait for the registry, which the DSP reads through FastRPC from the apps
side. S2 serves it read-only with hexagonrpcd.

Served root, built on the laptop and copied to
`/var/lib/omamobile-sensors/root` (userdata, root-owned, mode 0700; plain
files only, checked with `find -type l` and `find ! -type f ! -type d`):

- `sensors/config/`: the vendor image's `etc/sensors/config` (68 files).
- `sensors/sns_reg.conf`: the vendor image's `etc/sensors/sns_reg_config`.
- `sensors/registry/`: stock's parsed registry, read with `debugfs rdump`
  from `persist.img` of the verified 2026-11-18 NV backup (397 files, with
  this phone's factory IMU calibration). Never from the live `persist`.
- `dsp/adsp/`: the `adsp` directory of the `dsp_a` backup image.
- `socinfo/`: regular-file copies of `/sys/devices/soc0` made on the phone.

None of it is committed: it holds vendor files and per-phone calibration.

The daemon runs as a transient unit, attached to the already-running
sensor PD on the secure node (the only one this phone has), with no
restart, no network, a closed device policy except that node and a
read-only file system:

```sh
systemd-run --unit=omamobile-x-hexagonrpcd -p Restart=no \
  -p NoNewPrivileges=yes -p ProtectSystem=strict -p ProtectHome=yes \
  -p PrivateNetwork=yes -p RestrictAddressFamilies=AF_UNIX \
  -p DevicePolicy=closed -p 'DeviceAllow=/dev/fastrpc-adsp-secure rw' \
  -E LD_LIBRARY_PATH=/tmp/omamobile-sensors/lib \
  /tmp/omamobile-sensors/bin/hexagonrpcd -f /dev/fastrpc-adsp-secure \
  -d adsp -s -R /var/lib/omamobile-sensors/root
```

Before: the NV backup check (six partitions, ro=1, unmounted, sha256
equal to the backup) and a kernel log stream to the laptop. After 20 s:
the unit's journal, the kernel log, the ADSP state, the gauge, then
`ssc-probe suid registry accel mot_hinge mot_hingeposture`.

Expect/pass: the daemon stays up and logs the DSP's file opens; the ADSP
stays `running` and the gauge readable; `registry` and `accel` resolve.

Stop: an ADSP crash or subsystem restart, a FastRPC error loop, the
gauge gone, or USB SSH lost. Do not restart the daemon in the same boot.

Rollback: `systemctl stop omamobile-x-hexagonrpcd`. Whatever the DSP
initialized stays until a reboot; a reboot needs the owner's approval.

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

### S3a: SUID lookups (2026-11-19)

`device/leap/bringup/ssc-probe`, a small Python client for service 400
(the libssc protocol: QMI request 0x20 carrying a protobuf client request,
indications 0x21/0x22, the SUID lookup sensor at UID `abab...abab`).
Private logs: `logs/leap-sensors-20261119/s3a-*`.

- The first runs used wrong QRTR control codes (4 and 2 instead of
  `NEW_LOOKUP` 10 and `NEW_SERVER` 4), so they sent the name server
  `NEW_SERVER` packets. The kernel rejected each one ("failed while
  handling packet"); `qrtr-lookup 400` afterwards listed only the ADSP's
  server. Fixed in the tool.
- The SUID sensor answers. An empty data type returns 16 sensors, all
  framework or virtual ones: `suid`, `ois_manager`,
  `ois_manager_lens_protector`, `client_sensor`, `ccd_binary_input`,
  `device_mode`, `mot_log`, `mot_powerinfo`, `upd_presence`, `proximity`
  (QTI's UPD proxy), four `camera_*` detectors, `camera_frame` and
  `wifi_svc`. No `registry`, no accelerometer, gyroscope, magnetometer or
  pressure, no `mot_hinge` or `mot_hingeposture`.
- Stock's own list (`persist:/sensors/sensors_list.txt` in the NV backup,
  43 types) includes `accel`, `gyro`, `mot_hinge` and `mot_hingeposture`.
  So the physical drivers and Motorola's algorithms are missing because the
  registry never loaded, as expected without the file server.

### S2: file server, two attaches (2026-11-19)

NV check before (six partitions ro=1, unmounted, sha256 equal to the
2026-11-18 backup); kernel log streamed to the laptop
(`logs/leap-sensors-20261119/s2-kmsg.txt`).

1. Upstream hexagonrpcd (23:01:40 UTC). The sensor PD asked for
   `oemconfig.so` (absent), tried to open the registry directory for
   writing (refused), then opened an apps-side interface `sns_registry`
   that hexagonrpcd does not have ("Could not find local interface
   sns_registry"), called it with handle 0xffffffff, and the listener
   exited on "Unsupported handle". The ADSP stayed `running`, the gauge
   read 98 %, the kernel logged nothing, and no new sensor appeared.
2. Stock's `vendor/lib64/libsns_registry_skel.so` has one method,
   `sns_registry_get_property` (method 0: a name and an output buffer of
   at least 92 bytes; it returns `property_get(name, "")`). A patch,
   `device/leap/bringup/hexagonrpcd-sns-registry.patch`, adds that
   interface to hexagonrpcd, answering every property as unset (empty,
   success). Built with verbose logging.
3. The patched daemon (23:04:07 UTC, a second attach in the same boot,
   which upstream's own unit does on every restart; the S2 text above said
   not to restart in place, and this went against it). About 0.3 s later
   the ADSP's sensor process faulted and the whole ADSP went down:

   ```text
   PDM: service 'qsh_process' crash: 'EX:qsh_process:0x4:SNS_SEE_H_1_4:0x10000027:PC=0xb246f600'
   qcom_q6v5_pas 6800000.remoteproc: fatal error received: err_qdi.c:1215:EX:qsh_process:0x4:SNS_SEE_H_1_4:0x10000027:PC=0xb246f600:LR=0xb205ad4c
   remoteproc remoteproc0: crash detected in adsp: type fatal error
   remoteproc remoteproc0: recovering adsp
   ucsi_glink.pmic_glink_ucsi pmic_glink.ucsi.0: failed to send UCSI write request: -5
   ```

   Nothing more reached the laptop; the SSH session in flight returned
   nothing. Minutes later the phone was on USB as `22b8:2e81` with an ADB
   interface, and `adb devices` showed it in stock **recovery**: Linux
   had gone down and the bootloader started slot A, which cannot read our
   `userdata`. Whether Linux panicked or the SoC was reset is not known
   (no console, no pstore read yet).

Not known: whether the crash came from the second attach itself (the
first session's state on the DSP), from the new interface's answer (an
empty property where the firmware expects a path), or from the registry
contents. The daemon's own log was not retrieved.

Before any further sensor step:

- The owner brings the phone back from recovery without a factory reset
  (recovery's reboot to bootloader, then `bringup/boot`).
- NV check against the 2026-11-18 backup. Slot A started, so if
  `persist` or `modemst1/2` differ, take a fresh read-only snapshot and
  record it.
- Read the daemon's journal from the lost boot if the journal kept it
  (`journalctl -b -1 -u omamobile-x-hexagonrpcd2`) and pstore.
- Do not attach a file server again until the cause is narrowed. If the
  ADSP crash takes Linux with it, every attempt costs a boot through
  stock recovery: the next attempt must be the first attach of a boot.

### Back on Linux, and what the lost boot left (2026-11-19)

- The owner took the phone from recovery to the bootloader; `bringup/boot`
  RAM-booted the default image (battery 4.36 V), SSH after about 18 s.
- NV check against the 2026-11-18 backup: `fsc`, `modem_a/b` and
  `modemst1/2` equal, `persist` changed (stock's boot into recovery wrote
  it). A fresh read-only snapshot of all six is in
  `~/android/reference/leap-backup-20261119-nv` (each copy equal to a
  second live read; ro=1, unmounted). It is the new reference.
- The lost boot's journal ends before the crash (its last minute was not
  synced): no daemon log, no kernel lines after 23:03:30 UTC. pstore is
  empty. So whether Linux panicked (`panic=10` reboots, and a reboot from
  RAM boot lands in stock) or the SoC was reset is still unknown.
- ADSP remoteproc has `recovery=enabled`, `coredump=disabled`.

### Candidate causes, from the stock files (offline)

- The sensor PD reads Android properties through `sns_registry`. The
  config files filter on one, `vendor.sensor.use_prc_config` (`true` for
  the China build, `false` otherwise; this is a `retus` phone). Answering
  it empty matches neither filter.
- Config filters also use `hw_platform` and `soc_id` from socinfo. Mainline
  `/sys/devices/soc0` has no `hw_platform`, so the served `socinfo/` lacks
  it.
- The served registry is only stock's `registry/registry`. Stock keeps
  `sns_reg_version` and `parsed_file_list.csv` beside it, and the PD tried
  to open the registry for writing at once: it was probably re-parsing the
  JSON configs and writing a new registry, which hexagonrpcd refuses.
- The second attach in one boot may itself be the cause.

### Next attempt, if the owner accepts the cost (not run)

Each failure so far costs a trip through stock recovery by hand and a
`persist` rewrite. So the next attempt is the first attach of a fresh boot
and arms two nets first: `recovery=disabled` on the ADSP remoteproc, so a
crashed ADSP stays down rather than restarting (no charging or gauge until
the next boot), and `kernel.panic=0`, so a panic halts with the console on
the inner panel instead of rebooting into stock. Recovery from either is
the button route to fastboot and `bringup/boot`, without stock. The
daemon then answers `vendor.sensor.use_prc_config` with `false`, serves a
`hw_platform` file, and lets the registry writes go to a scratch copy on
userdata instead of failing them (a hexagonrpcd change to review first).

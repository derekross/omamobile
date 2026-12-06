<!-- SPDX-License-Identifier: MIT -->
# leap: sensor-DSP bring-up for fold state

Status: **parked on 2026-12-01** by the owner's time-box. S2 remains open.
Without TCS3720 the sensor PD runs and finds proximity, but no
accelerometer, gyroscope, pressure, hall or light sensor. Neither
unused-resource cleanup nor the stock rails L1B and L2B
([fifth boot](#l1b-and-l2b-on-2026-11-30)) changed that. The sensor PD's own
FARF messages should say why its drivers did not register, and our
`hexagonrpcd` can ask for them
([FARF through the listener](#farf-through-the-listener-offline-2026-11-30)).
Two attaches on 2026-12-01 got no FARF. The first deadlocked before the
listener ([result](#farf-attach-2026-12-01)). The second, with the calls
after the listener, stopped on `apps_std.fopen_with_env_fd`, which the
daemon doesn't serve ([result](#second-farf-attach-2026-12-01)).

**To resume.** Make unknown listener methods non-fatal (answer
`AEE_EUNSUPPORTED` and keep serving). Decode and log
`fopen_with_env_fd`'s file name and answer it as not found. Then run one
attach with the [FARF attach runbook](#farf-attach-runbook-waits-for-approval).
If the PD then needs the file mapped, that is host DMA memory, the same
blocker as `init3`. The private kits and harness stay in
`logs/leap-sensors-20261122/`. The phone's trial directories were archived
there (`phone-trials-20261201.tar.zst`, scratch registries only) and
removed.

The owner approved the goalpost below on 2026-11-19. The sensor work uses
the existing kernel. The recorded kernel branch is `leap`, worktree
`~/omamobile-kernel/linux`, at `758985b29`. If kernel changes prove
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

Historical procedure for the November 19 results. Use the attended preflight
below for a future attempt.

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

### Proposed first attach after recovery (2026-11-19)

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

### Offline preparation (2026-11-22)

- The local stock build sets `vendor.sensor.use_prc_config=false`. Its init
  override sets it true for a PRC product. The registry on this phone lists
  42 groups from `pakala_qrd_default_sensors.json`. That config accepts only
  `QRD`, and its groups exist in the November 19 backup. This is indirect
  evidence for the stock platform string. The private kit stages `QRD` and
  the SM8750 SoC ID `618`. The preflight checks both against the running phone.
- The previous property handler indexed output buffer 1. Method 0 has two
  inputs (lengths and name) and one output (value), which the listener
  allocates at index 0. The corrected handler uses that slot, checks stock's
  92-byte minimum, returns `false` for the regional selector and the empty
  default for other names. The lost daemon log leaves crash attribution open.
- `hexagonrpcd -s -R DIR -W` maps the complete registry under
  `DIR/sensors/registry-scratch`. Both DSP paths, `/persist/sensors/registry`
  and `/mnt/vendor/persist/sensors/registry`, use that copy. It contains
  397 group files plus the three sibling metadata files from the verified
  backup. Other mappings stay read-only. Omitting `-W` keeps the original
  read-only layout. The file server supports the observed `fopen_with_env`
  entry point, write, flush and close. It checks the target before truncating
  and confines scratch lookup with Linux `openat2`.
  [FastRPC file interface](https://github.com/qualcomm/fastrpc/blob/master/inc/apps_std.h)
- The host test uses the actual listener dispatcher with synthetic files.
  It checked property output, read-only mode, creation, truncation, append,
  readback through both aliases and rejection of writes through other maps,
  links and a FIFO. Sanitizers also caught an upstream descriptor lifetime
  problem during teardown. The patch keeps parent handles alive until the
  last child closes. The regression test and upstream's three host tests passed.
- The ARM64 daemon was built against the pinned source in the local Arch
  Linux ARM build image. Its help and the same registry regression test
  passed under ARM64 emulation. Private artifacts are
  in `logs/leap-sensors-20261122/kit/`, including `SHA256SUMS`. All six local
  NV images matched their manifest before extraction. The trial has no
  on-phone result or new kernel release.

To repeat the laptop regression check, use a clean checkout of hexagonrpc
at `da7a3742ab8d5273a281b70ee11f16fb2cb6a690`. From this repository:

```sh
git -C "$HEXAGONRPC_SRC" apply "$PWD/device/leap/bringup/hexagonrpcd-sns-registry.patch" \
  "$PWD/device/leap/bringup/hexagonrpcd-listener-continuation.patch" \
  "$PWD/device/leap/bringup/hexagonrpcd-registry-rename.patch"
device/leap/bringup/test-sensor-registry "$HEXAGONRPC_SRC"
(cd logs/leap-sensors-20261122/kit-rename && sha256sum --strict --status -c SHA256SUMS)
```

### Attended preflight

**Read-only, low risk.** Use the default RAM image. Record `uname -r` and
the boot ID in the private log. The owner must know this is the first sensor
file-server attachment since boot. A reboot or RAM boot needs separate approval.
In Bash on the laptop:

```sh
set -euo pipefail
umask 077
trial=$(mktemp -d "$PWD/logs/leap-sensors-20261122/run.XXXXXXXX")
nv="$HOME/android/reference/leap-backup-20261119-nv"
phone() { timeout 90 env OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh "$@"; }
(cd "$nv" && sha256sum --strict --status -c SHA256SUMS)
phone 'bash -se' >"$trial/live.sha256" <<'PHONE'
set -euo pipefail
test "$(tr '\0' '\n' </proc/device-tree/compatible | head -1)" = motorola,leap
for part in fsc modem_a modem_b modemst1 modemst2 persist; do
  mapfile -t hits < <(grep -lxF "PARTNAME=$part" /sys/class/block/*/uevent)
  test "${#hits[@]}" -eq 1
  block=${hits[0]%/uevent}
  test "$(cat "$block/ro")" = 1
  test -b "/dev/${block##*/}"
  awk -v dev="$(cat "$block/dev")" '$3 == dev {found=1} END {exit found}' /proc/self/mountinfo
  digest=$(sha256sum <"/dev/${block##*/}")
  printf '%s  %s.img\n' "${digest%% *}" "$part"
  test "$(cat "$block/ro")" = 1
done
PHONE
diff -q <(LC_ALL=C sort "$nv/SHA256SUMS") <(LC_ALL=C sort "$trial/live.sha256")
phone 'bash -se' >"$trial/health" <<'PHONE'
set -euo pipefail
uname -r
cat /proc/sys/kernel/random/boot_id
systemctl is-active omamobile-leap-guard.service
pgrep -x Hyprland >/dev/null
r=/sys/class/remoteproc/remoteproc0
test "$(cat "$r/name")" = adsp && test "$(cat "$r/state")" = running || exit 1
test "$(cat /sys/kernel/debug/qcom_socinfo/hardware_platform)" = 11
test "$(cat /sys/devices/soc0/soc_id)" = 618
b=/sys/class/power_supply/qcom-battmgr-bat
test "$(cat "$b/capacity")" -ge 20
test "$(cat "$b/voltage_now")" -ge 3700000
test "$(cat "$b/temp")" -lt 450
cat "$b"/{status,current_now} "$r/recovery" /proc/sys/kernel/panic
echo preflight=complete
PHONE
```

Pass requires six matching hashes, healthy charging and guard, fresh SSH,
the expected kernel and `preflight=complete`. Stop on any mismatch, an
unavailable reading, stock boot since the snapshot, or a previous attach.
The hardware-platform number is the SoC information driver's cached SMEM
value. Downstream maps 11 to `QRD`. The read-only gate requires no rollback.
[Downstream socinfo](https://android.googlesource.com/kernel/msm.git/+/a70fac8a1606e46484717ac9f39f3348d4b47e6e/drivers/soc/qcom/socinfo.c)

**Single attach, high risk.** A repeat crash can stop charging and USB or
return the phone to stock recovery. Stop at preflight until the owner is
present, accepts button recovery and approves this attempt. Verify the
watchdog arrangement for this RAM boot first. The trial-boot timer alone
cannot recover a kernel hang, and a hardware watchdog reset can still
reach stock even with `kernel.panic=0`.

1. Copy the verified kit into a new root-owned mode-0700 directory on
   userdata. Use a fresh directory for every trial, verify its manifest
   on the phone, and refuse links, special files and nested mounts. Start
   two laptop log streams before attachment and confirm both SSH sessions
   are live. Use `journalctl -k -f` and
   `journalctl -f -u omamobile-x-leap-sensors`. Keep logs private.
2. On the phone, arm the one-attempt marker with
   `mkdir /run/omamobile-leap-sensor-attach`. Stop if it exists. Leave it
   for this boot. Record the original panic and ADSP recovery settings.
   Set `kernel.panic=0` and write `disabled` to the running ADSP's
   `recovery` attribute. Read both back. If either setting fails, stop
   and restore the recorded settings while the ADSP is healthy.
3. With `kit` set to the verified absolute on-phone directory, make one
   bounded attach. Line buffering sends the daemon's output to the journal
   as it runs.

   ```sh
   systemd-run --unit=omamobile-x-leap-sensors -p Restart=no -p RuntimeMaxSec=90 \
     -p NoNewPrivileges=yes -p ProtectSystem=strict -p ProtectHome=yes \
     -p PrivateNetwork=yes -p RestrictAddressFamilies=AF_UNIX \
     -p DevicePolicy=closed -p 'DeviceAllow=/dev/fastrpc-adsp-secure rw' \
     -p "ReadWritePaths=$kit/root/sensors/registry-scratch" \
     -E "LD_LIBRARY_PATH=$kit/lib" stdbuf -oL -eL "$kit/bin/hexagonrpcd" \
     -f /dev/fastrpc-adsp-secure -d adsp -s -R "$kit/root" -W
   ```

4. After 20 seconds, confirm the unit is active, the ADSP is running and
   the gauge is readable. From fresh SSH run
   `timeout 30 "$kit/bin/ssc-probe" suid registry accel mot_hinge mot_hingeposture`.
   Pass requires nonempty `registry` and `accel` replies, working charging,
   an active guard, both log streams and the existing display session.
   Record the hinge replies separately. Streaming is a later gate.
5. Stop on an ADSP fault, daemon exit, repeated RPC errors, lost gauge or
   lost SSH. While Linux and the ADSP are healthy, stop the unit and
   restore both recorded settings. Preserve the private scratch changes
   for comparison. Never reattach in the same boot. If the ADSP is down,
   leave recovery disabled and follow the attended button route above. If
   the phone stops responding, stop commands and ask the owner. Any
   recovery RAM boot needs fresh approval.

### Preflight result (2026-11-22)

Kernel `7.3.0-rc6-omamobile-push1-g74adcc83924d`. Fresh USB SSH sessions
reported the same boot ID. All six live partitions were read-only, unmounted
and matched the verified November 19 backup. The hardware platform read
`11` (QRD) and the SoC ID read `618`, confirming the staged values.

The ADSP was running, the battery guard was active and Hyprland was running.
The gauge read 62%, 4.026 V and 20 °C. No sensor-attach marker,
`hexagonrpcd` process or daemon journal entry was found for this boot.
ADSP recovery was enabled and `kernel.panic` was 10.

On the laptop port the gauge reported `Charging` at −112 mA.
Five more readings over 12 seconds all showed net discharge, from −145 to
−46 mA. USB input reported 394 mA at 4.975–5.005 V.

**Wall charging verified.** From 15:22 to 15:55 UTC the guard recorded
34 consecutive positive battery-current samples. Charge rose from 62% to
84% in 33 minutes. Battery current peaked at +3.385 A and then ranged from
+1.751 to +1.923 A. Battery temperature rose from 20 to 23 °C. After
reconnection, fresh USB SSH reached the same boot with the guard active
and the ADSP running. The live reading on the laptop was −67 mA with
394 mA USB input at 4.974 V. The phone-side checks were read-only.

### Watchdog recovery check (2026-11-22)

Fresh USB SSH confirmed the same boot of
`7.3.0-rc6-omamobile-push1-g74adcc83924d`. Linux had zero registered
watchdogs and no `/dev/watchdog*`. PID 1 reported `RuntimeWatchdogUSec=0`.
Its ten-minute reboot watchdog setting applies during shutdown. The trial
dead-man timer was absent, both trial markers were absent, and the battery
guard was active. A userspace timer needs a functioning kernel to run.
ADSP recovery was enabled and `kernel.panic` was 10. These observations
leave automatic recovery from a hard hang unverified.

`/sys/bus/platform/devices/gunyah-wdt` exists without a bound driver.
The running kernel's config has Qualcomm SCM and SMCCC discovery enabled
and `CONFIG_GUNYAH_WATCHDOG` unset. In this kernel SCM creates the platform
device after discovering the hypervisor. The driver itself checks service
availability at probe, then issues a watchdog stop request before registering
with Linux. Enumeration alone does not demonstrate that the service works.

On the laptop, the unmodified `drivers/watchdog/gunyah_wdt.c` from
`74adcc83924d` built as an isolated external module with Android Clang
r596125 against `out-leap-display`. The final `W=1` build was clean. The
ARM64 ELF, platform alias, vermagic and all eight imported symbols matched
the build. The module and checksum are in
`logs/leap-sensors-20261122/watchdog/`. Nothing was installed on the phone.

**Recovery available to the owner.** The default laptop RAM image is
byte-identical to the `chain-display-fb6` image previously booted four
times. The documented route out of a hung boot is to unplug, hold Power
about 20 seconds, then hold Volume Down + Power and keep Volume Down held
through the unlocked warning. On November 19 the owner reached the
bootloader from stock recovery and the default RAM image brought SSH back.
This check did not exercise a reset. [Display bring-up results](NOTES.md#d2-results-so-far-2026-11-1718-early-hang)

**Watchdog probe procedure, high risk.** Check the laptop artifact
with `(cd logs/leap-sensors-20261122/watchdog && sha256sum -c SHA256SUMS)`.
Before any driver load, agree with the owner on recovery coverage for the
first probe with no Linux watchdog available, confirm readiness for button
recovery, and verify a live kernel log stream to the laptop. Loading the
module can change hypervisor watchdog state. Keep the test copy in
temporary storage and out of the installed module tree.

Pass for that probe would be a bound `gunyah-wdt` platform device, a new
watchdog character device, and fresh SSH with the ADSP and gauge healthy.
Registration alone leaves timeout recovery untested. Stop on probe error,
loss of SSH or gauge, or any reset. Do not retry or attach the sensor daemon
in that test. A return to the default RAM image needs fresh boot approval.

### Watchdog probe result (2026-11-22)

**Passed** on `7.3.0-rc6-omamobile-push1-g74adcc83924d`. The owner confirmed
readiness for button recovery. With the kernel journal streaming to the
laptop, the module was copied to `/run/omamobile-leap-watchdog-probe` on
tmpfs, checked against its SHA-256 and loaded once. The platform device
bound to `gunyah-wdt`. A fresh SSH login confirmed the same boot and
`/dev/watchdog0` (244:0), with its sysfs parent pointing to that platform
device. The ADSP and Hyprland were running, the battery guard was active,
and the gauge read 85%, 4.335 V and 21 °C.

The kernel reported the expected out-of-tree module taint. The module was
left loaded for this boot. Systemd reported `RuntimeWatchdogUSec=0`, and
this kernel does not export the watchdog state attribute. The probe did
not open the character device, exercise a timeout, reboot or attach the
sensor daemon.

### Attended watchdog control test (2026-11-22)

On `7.3.0-rc6-omamobile-push1-g74adcc83924d`, the owner approved one
arm, keepalive and disarm. The kernel journal streamed to the laptop.
The [test helper](bringup/watchdog-check) ran as a transient service on
the phone so a lost SSH connection could not interrupt feeding or disarming.
It checked the boot ID and the character device's sysfs parent before
opening it. Laptop tests with simulated ioctl responses covered countdown
and keepalive failures and repeated disarm errors. On a disarm error the
helper holds the descriptor open, feeds locally and retries the stop.

Opening `/dev/watchdog0` armed the default 32-second timer. The reported
time remaining fell from 32 to 29 seconds over three seconds. One
`WDIOC_KEEPALIVE` restored it to 32. The first explicit
`WDIOC_SETOPTIONS(WDIOS_DISABLECARD)` succeeded. The helper closed the
descriptor and exited successfully.

**Passed.** After waiting 40 seconds after the disarm report, a fresh USB
SSH login confirmed the same boot, an exited helper with no process,
the battery guard active and the ADSP and Hyprland running. The gauge read
82%, 4.292 V and 20 °C. The kernel stream contained no watchdog error,
ADSP crash or kernel fault report during the test. The Gunyah driver
remains bound for this boot. Timeout expiry and sensor attachment were
outside this test.

### Attended first attach (2026-11-22)

On `7.3.0-rc6-omamobile-push1-g74adcc83924d`, all six live NV checksums
matched the November 19 backup. The owner confirmed attendance and a first
attach on this boot. All 551 kit files matched their manifest on userdata.
The laptop captured both journals. A local supervisor fed the 32-second
watchdog and monitored the USB heartbeat during the single attach.

The daemon opened 395 distinct registry groups for reading. After reading
`chre_dynamic_sensors.json`, it opened `fstempfile` for writing in the
private scratch registry. Its next message was
`Large (>256B) input buffers aren't implemented`. Systemd reported a
successful exit before the 20-second discovery gate. The message did not
identify the method or exact request length. No SUID query ran.

Fresh USB SSH confirmed the same boot, both trial processes stopped, the
watchdog disarmed, ADSP recovery restored to `enabled`, and `kernel.panic`
restored to 10. The ADSP, battery guard and Hyprland were running. USB
input was online and the gauge read 79% at 19 °C. The scratch comparison
found one added file. Every file from the original registry copy still
matched its checksum.

Keep the one-attempt marker for this boot. Before another attended boot,
exercise an input larger than 256 bytes through the listener's request
transport on the laptop and verify the bytes written to a synthetic
scratch file.

### Listener boundary test (2026-11-22)

The laptop test used the trial's source at `da7a374` with the Leap patch,
then added the [candidate listener commit](https://github.com/FadyAckad/hexagonrpc/commit/f0dfd5095d3b7defc3b368f227337bfc6d6aef42)
in a separate checkout. The test supplied synthetic replies at the FastRPC
ioctl boundary. The real userspace listener decoded each request and
dispatched it to the registry file server. The test reopened the scratch
file and compared its length and contents with the original payload.

| Encoded request | File payload | Original listener | Candidate listener |
| --- | --- | --- | --- |
| 256 bytes | 232 bytes | Exact match | Exact match, inline |
| 257 bytes | 233 bytes | Exited before dispatch | Exact match, one continuation |
| 1,024 bytes | 1,000 bytes | Untested | Exact match, one continuation |

Both continuations requested the remaining bytes from offset 256 using
the original request context. The candidate passed under AddressSanitizer
and UndefinedBehaviorSanitizer. The existing registry regression also
passed. This result covers valid host-side transfers. The ARM64 binary in
the phone kit still has the original listener.

The ARM64 candidate daemon and library built in the offline Arch Linux ARM
container. Its help ran under emulation, and the ARM64 test harness passed
all three cases with UndefinedBehaviorSanitizer. The build reported a
format warning in `apps_mem.c` and a possible uninitialized variable in
the library's `hexagonrpc.c`. Both files match the baseline sources.

The candidate receives the required length from `get_in_bufs2` but does
not check it. Qualcomm's [reference listener](https://github.com/qualcomm/fastrpc/blob/89508eaeed55833bcb381fafa91e2224201f4ad7/src/listener_android.c#L211-L245)
checks it against the allocated buffer. Review this check and exercise
continuation errors offline before selecting a daemon for the phone.

### Continuation error test (2026-11-22)

The [Leap continuation patch](bringup/hexagonrpcd-listener-continuation.patch)
uses the fork's large-input fetch and preserves the existing dispatch policy.
For this trial it requires both calls on the same request to report the
same total length. This is stricter than Qualcomm's upper-bound check.
A mismatch logs both lengths and stops the listener before decoding.
Leap firmware's convention still needs confirmation on hardware.

The [regression test](bringup/test-sensor-continuation.c) exercised the
listener loop and the real registry file server with a synthetic FastRPC
device. Three valid writes produced the exact expected scratch-file contents.
Zero, short and long reported lengths and two fetch failures all stopped
before the write. The test compared the whole existing file after each
case. All eight cases and the existing registry checks passed on the laptop
with AddressSanitizer and UndefinedBehaviorSanitizer and under ARM64
emulation with UndefinedBehaviorSanitizer.

The private kit for the next trial is `logs/leap-sensors-20261122/kit-continuation/`.
All 551 manifest entries verified. Only the daemon changed, and its help
ran against the kit's original shared library. The existing ARM64 compiler
warnings in `apps_mem.c` and `libhexagonrpc/hexagonrpc.c` remain.
After approval for a fresh RAM boot, repeat the attended preflight and
re-establish watchdog coverage on that boot before requesting the single
attach. S2 still requires live `registry` and `accel` replies.

### Fresh RAM boot (2026-11-23 UTC)

Fastboot accepted the verified default image at 4,117 mV. Fresh USB SSH
confirmed a new boot of `7.3.0-rc6-omamobile-push1-g74adcc83924d` with
the ADSP and Hyprland running and the battery guard active. The gauge read
69%, 4.109 V and 20 °C. USB input was online and the battery supplied a
net 96 mA on the laptop port. All six NV partitions were read-only,
unmounted and matched the verified November 19 backup.

ADSP recovery was enabled and `kernel.panic` was 10. The sensor daemon
was stopped and its one-attempt marker was absent. The trial timer was
inactive and `/dev/watchdog0` was absent. The next attended step is to
load the previously verified Gunyah watchdog module with the kernel log
streaming to the laptop.

### Watchdog registration (2026-11-23 UTC)

On `7.3.0-rc6-omamobile-push1-g74adcc83924d`, the laptop captured the
kernel journal before the load. The checksum matched on the laptop and on
the phone's tmpfs. One module load bound `gunyah-wdt`; fresh USB SSH
confirmed the same boot and matched `/dev/watchdog0` (244:0) to that
platform device. The probe interval showed no watchdog or kernel fault.

The ADSP, battery guard and Hyprland were running. USB input was online;
the gauge read 65%, 4.062 V and 23 °C. The sensor daemon was stopped and
the one-attempt marker was absent. This step left the watchdog unopened.
The next attended check is one arm, keepalive and explicit disarm.

### Watchdog control cycle (2026-11-23 UTC)

On `7.3.0-rc6-omamobile-push1-g74adcc83924d`, the verified phone-local
helper armed the 32-second Gunyah watchdog once. The countdown fell from
32 to 29 seconds in three seconds. One keepalive restored it to 32.
The first explicit disarm succeeded and the helper closed the descriptor.

After 40 seconds, fresh USB SSH confirmed the same boot and an exited
helper with no process. The ADSP and Hyprland were running, the battery
guard was active, USB input was online, and the battery read 62%, 4.032 V
and 24 °C. The streamed kernel journal showed no watchdog, ADSP or kernel
fault during the test. The sensor daemon was stopped and the one-attempt
marker was absent. Watchdog expiry remains untested.

### Continuation trial (2026-11-23 UTC)

The updated daemon attached once on `7.3.0-rc6-omamobile-push1-g74adcc83924d`.
The kit's 551 files matched their manifest on userdata. Both journals and
the USB heartbeat were live before the attach. The daemon opened 395
distinct scratch registry groups for reading, opened `fstempfile` for
writing and closed it. Its next diagnostic was
`Unsupported method: 33 (1f030000)`. It exited before the 20-second
discovery gate. No registry, accelerometer or hinge lookup ran.

The scratch comparison found one added file, `fstempfile` (231 bytes).
Every original scratch file still matched its checksum. The sequence is
consistent with a rename request. The log did not identify the interface
handle or either pathname for method 33.
[Qualcomm file interface dispatch](https://github.com/qualcomm/fastrpc/blob/89508eaeed55833bcb381fafa91e2224201f4ad7/src/apps_std_skel.c#L659-L668)

Fresh USB SSH confirmed the same boot, both trial processes stopped, the
watchdog disarmed, ADSP recovery enabled and `kernel.panic` restored to
10. The ADSP, display session and battery guard were running. USB input
was online, and the gauge reported 62% at 24 °C. All six NV partitions
still matched the preflight hashes. The one-attempt marker remains set.

### Rename and remove (2026-11-24)

The [rename patch](bringup/hexagonrpcd-registry-rename.patch) applies on
top of the registry and continuation patches. It serves `apps_std` method 33
(`frename`) and method 24 (`fremove`), numbered and shaped as in Qualcomm's
skeleton: method 33 arrives as method 31 with its number in the first input
word, followed by the two path lengths. Both operations exist only on the
scratch registry mapping, so without `-W` they report unsupported, as other
writes do.

Each path must be absolute and end in a plain name. Its parent is resolved
through the same no-symlink, no-mount-crossing walk as writes. Both parents
must be scratch registry directories. The source must be a regular file with
one link, and so must the target if it exists. The daemon logs every rename
and removal with both paths, so a trial journal identifies them.

On the laptop the [registry test](bringup/test-sensor-registry.c) replays
the trial's sequence. It writes `fstempfile` and renames it over an existing
registry group through the `/mnt/vendor` alias, then renames a second file
to a new group. Rename refused 12 targets and 8 sources, including the
read-only configuration, links, a FIFO, a directory, a path through a
symlinked directory, `..` escapes, empty, `.` and `..` names, and relative
paths. Removal deleted one scratch file, refused 10 other paths and
rejected an unterminated name. The read-only layout reported both methods
unsupported. Afterwards the harness checked every file on disk. The test
also checks that each method's table index matches its number. All cases,
the continuation cases and the earlier registry cases passed with
AddressSanitizer and UndefinedBehaviorSanitizer.

In the rebuilt Arch Linux ARM container, upstream's three meson tests and
the same harness under ARM64 emulation with UndefinedBehaviorSanitizer
passed. The daemon was built with the previous producer flags
(`-g -O2 -std=gnu11`, GCC 16.1.1) and its help ran against the kit's
original shared library. The build reported only the existing
possibly-uninitialized warning in `libhexagonrpc/hexagonrpc.c`.

The private kit for the next trial is `logs/leap-sensors-20261122/kit-rename/`.
Its 551 manifest entries verified and only `bin/hexagonrpcd` differs from
`kit-continuation`. The attended run's `ReadWritePaths` already covers
renames inside the scratch registry. The next attach still needs a fresh
RAM boot, the preflight, NV check and watchdog coverage on that boot, and
the owner's approval. S2 still requires live `registry` and `accel` replies.

### Rename trial (2026-11-30)

**Charging on the laptop.** The phone reached the bootloader at about
3.5 V. In the bootloader, the laptop's USB-C ports supplied only default
USB current, and the battery fell about 70 mV in 90 minutes. A portable
charger raised it. Under Linux on the same laptop port, the gauge reported
UCSI at 3.0 A and the battery charging at about +2.2 A. The RAM boot went
ahead at 3,827 mV after the owner approved `--force-low-battery`, with a
stop rule of 3.55 V or 15%. The rule was not needed, because the phone
charged from 13% to 50% before the attach.

**Preflight and NV.** On `7.3.0-rc6-omamobile-push1-g74adcc83924d`, five
NV partitions matched the 2026-11-19 snapshot. `persist` differed, after a
failed stock boot and recovery loop while the phone charged. A fresh
read-only snapshot of all six partitions is in
`~/android/reference/leap-backup-20261130-nv`. Each copy matched a second
live read. It is the new reference. A file comparison of both `persist`
images found the same 577 files. Two `secnvm/` files changed content. Three
`data/pfm/licenses/` files changed only their timestamps. The sensor
registry did not change. The health checks passed.

**Watchdog.** The verified `gunyah_wdt.ko` loaded once from tmpfs and bound
`gunyah-wdt` as `/dev/watchdog0` (244:0). One attended cycle reported
32/29/32 s, and the first explicit disarm succeeded. Fresh SSH confirmed
the same boot after 40 seconds.

**Attach.** The kit was copied to a fresh root-owned mode-0700 directory,
and all 551 entries verified on the phone. The 2026-11-23 monitor and
supervisor ran unchanged. Both journals and the USB heartbeat were live
before the attach. The supervisor fed the watchdog, set `kernel.panic=0`
and set ADSP recovery to `disabled`, then started the rename build.

The sensor PD asked for `oemconfig.so` (absent). It read
`vendor.sensor.use_prc_config`, which was answered `false`. It tried
`/vendor/etc/sensors/config/sns_presence_detect.json` (absent). Over about
1.1 s it then wrote and renamed 335 registry files through `fstempfile`.
That included `parsed_file_list.csv` and `registry/sns_reg_config`. The
scratch registry afterwards held the same 400 files. Only
`sns_reg_config` differed, and only in each config's recorded timestamp:
stock's `1230768000` (2009-01-01) against the served files' modification
times. So the PD re-parsed because the timestamps differed, and it
produced the same registry as stock.

About 130 ms after the last rename, the PD faulted:

```text
PDM: service 'qsh_process' crash: 'EX:qsh_process:0x4:SNS_SEE_H_1_4:0x10000027:PC=0xb246f600'
qcom_q6v5_pas 6800000.remoteproc: fatal error received: err_qdi.c:1215:EX:qsh_process:0x4:SNS_SEE_H_1_4:0x10000027:PC=0xb246f600:LR=0xb205ad4c
remoteproc remoteproc0: crash detected in adsp: type fatal error
```

The program counter and link register match the 2026-11-19 crash.
Discovery did not run. The supervisor saw the ADSP down and disarmed the
watchdog. As designed, it left recovery disabled and `kernel.panic` at 0.
Linux, SSH and the display survived. Charging and the gauge stopped with
the ADSP. The daemon unit was stopped by hand and the journal synced.
The owner then took the phone to the bootloader with the buttons
(4,072 mV). Stock did not start.

**What this rules out.** This was the first attach of a fresh boot. The
property was answered `false`, and the registry writes succeeded and left
the content unchanged. So none of the 2026-11-19 candidates explains the
crash. The 2026-11-22 and 2026-11-23 attaches ended in the daemon before
this point. Every attach that got past registry setup crashed at this PC.

**Next, offline.** Find what runs in `SNS_SEE` after the registry is
built. Candidates are a sensor driver probing hardware that Linux has not
set up (rails, I3C, interrupts or GPIOs), and the camera `qsh_camera_*`
sensors, whose registry groups were among the last written. Serving the
configs with stock's timestamps would avoid the re-parse and make the next
attach closer to stock. Private logs are in
`logs/leap-sensors-20261122/run.mgrTsRqC/`.

### Crash analysis (offline, 2026-11-30)

The ADSP image was rebuilt from `adsp.mdt` and its split segments on the
build host. The fault PC `0xb246f600` is the first packet of a function,
`call …; allocframe(#0x28)`. Exception cause 0x27 is a Hexagon stack
overflow: `allocframe` took SP below `FRAMELIMIT`
([Hexagon PRM, software stack](https://docs.qualcomm.com/doc/80-N3040-23/topic/v75-prm-software-stack.html)).
The strings around the function belong to the TCS3720 light and proximity
driver (`TCS3720`, `tcs3720_platform.config`, its prox and ALS
parameters). The caller at LR `0xb205ad4c` is in a framework function at
`0xb205aa90` that calls itself. The `SNS_SEE_H_1_4` thread therefore ran
out of stack in a recursion as it entered the TCS3720 code. The disassembly
stays on the build host, as vendor firmware.

### Without TCS3720 (2026-11-30)

`kit-notcs` is `kit-rename` with two changes:

- The configuration files carry stock's timestamp `1230768000`, which the
  daemon's `stat` passes through.
- `tcs3720_0.json` is removed everywhere: from `json.lst`, from its 23
  registry groups, from `parsed_file_list.csv` and from `sns_reg_config`.

A second fresh RAM boot started at 4,198 mV on
`7.3.0-rc6-omamobile-push1-g74adcc83924d`. Linux charged at about +1.1 A
on the laptop port. Linux had not claimed TLMM GPIO 55, 64 or 65. All three
were inputs reading high. GPIO 55 has a pull-down and the other two have no
pull. All six NV partitions matched `leap-backup-20261130-nv`. The watchdog
loaded and completed one 32/29/32 s cycle with an explicit disarm. The
supervisor and monitor were unchanged.

The PD renamed 10 registry files instead of 335: `mot_face_detect_flip`,
`sns_reg_config`, `parsed_file_list.csv` and six `ccd_*` groups. It
reported only the absent `oemconfig.so` and `sns_presence_detect.json`.
There was no ADSP fault. At the 20-second gate, `ssc-probe` returned one
`registry` SUID. It returned no SUID for `accel`, `mot_hinge` or
`mot_hingeposture`, so discovery did not pass. Cleanup stopped the daemon,
restored ADSP recovery and `kernel.panic`, and disarmed the watchdog. The
ADSP, guard and display were healthy at 72%.

A few minutes later, with the daemon stopped, one read-only lookup
returned:

| Type | SUIDs |
| --- | --- |
| registry | 1 |
| proximity | 1 |
| accel, gyro, mag, ambient_light, pressure, hall, mot_hinge, mot_hingeposture | 0 |

The ADSP stayed running. Grouped by the bus each configuration names:

| Bus | Configured sensors | Found |
| --- | --- | --- |
| I2C instance 2 | STK3BFX (0x48), MMC56x3x magnetometer (0x30) | proximity only |
| I2C instance 4 | TCS3720 (0x39), BMP5 pressure (0x47), MXM1120 and OCH8801 hall (0x0c, 0x18) | none |
| I3C instance 1 | two LSM6DSO (0x6a, 0x6b) | none |

Likely the PD found STK3BFX, because TCS3720 was not served. Its light
sensor did not register, and neither did the magnetometer on the same bus.
Linux's LPASS LPI pin controller is bound but has claimed none of its 23
pins. The kernel turned off no regulators. It disabled unused clocks and
power domains at 2.8 s, as on every boot. The only dynamic sensor library
is `sns_tppe.so`, and it is served. The drivers themselves are in the ADSP
image.

**Next, offline.** Find what I2C instance 4 and I3C instance 1 need that
Linux does not provide: clocks or power domains that the unused-resource
cleanup may disable, the sensor rails, or the island QUP. The OnePlus 13
(dodge) runs the same SoC and kernel series, and its accelerometer
works. Compare what that kernel and its device tree leave on for the
ADSP. Reconsider TCS3720 once bus 4 works, because a missing device on a
dead bus fits the recursion.

### With `clk_ignore_unused` and `pd_ignore_unused` (2026-11-30)

Leap's chain image has booted without these options since 2026-11-17. The
OnePlus 13 (dodge) chain boots with both, and its sensors work. So one test
image differed from the default only in its stage-2 command line:
`rdinit=/init clk_ignore_unused pd_ignore_unused panic=10 console=tty0`.
It was packed from the stage-2 kernel, DTB and initramfs embedded in the
default image, because the DTB in the build tree had changed since. All
three are byte-identical to the default's. The image is
`~/omamobile-kernel/out-leap-display-fb/chain-display-fb6-ignore-unused/images/boot-chain.img`
(sha256 prefix `7b35cbafe6e10b7e`). The build host's container,
`omamobile-build:24.04`, had to be rebuilt from `docker/Dockerfile` first.

The phone came back to the bootloader by the button route, and stock
reached the Motorola logo first. `persist` changed again: only the two
`secnvm/` files. A fresh read-only snapshot,
`~/android/reference/leap-backup-20261130b-nv`, is the new reference.
To avoid this, press Volume Down together with Power immediately after the
20-second Power hold.

The test image booted at 4,357 mV. The kernel logged
`clk: Not disabling unused clocks`. Pins, health, watchdog cycle and
`kit-notcs` staging matched the previous boot. The attach gave the same
result: 10 renames, the same two absent files, no ADSP fault, and one SUID
each for `registry` and `proximity`. Accelerometer, gyroscope,
magnetometer, light, pressure, hall and hinge returned no SUIDs. Cleanup
restored every setting.

**Stock's detected sensors.** Stock's sensor HAL keeps
`persist/sensors/sensors_list.txt`, last written on 2026-10-23. It lists
`accel`, `gyro`, `pressure`, `proximity`, `proximity_1`, `ambient_light`,
`ambient_light_1`, `mot_hall`, `mot_flip`, `mot_hinge`,
`mot_hingeposture` and Motorola's virtual sensors. It does not list
`mag`. This unit has no magnetometer, so the empty `mag` lookup is
correct. It has two light/proximity sensors, so TCS3720 on bus 4 is
probably fitted.

**Also ruled out:**

- Every configuration's `hw_platform` and `soc_id` filter matches the
  served `QRD` and `618`.
- `oemconfig.so` appears only in Android's generic FastRPC libraries, and
  stock does not ship it.
- `persist/sensors` also holds `sensors_list.txt`, `mot_flip_count`,
  `als_mpc_rawdata` and a camera registry dump. The PD did not ask for any
  of them.

**Next, offline.** Map the ADSP's sensor bus instances to `SSC_QUP_0`
serial engines and their pins in the ADSP device tree (`adsp_dtb`,
`ssc_tlmm` at `0x75c0000`). Check whether instance 4 and I3C instance 1
use main-SoC (TLMM) pins or QUPs that Linux touches, and what the working
instance 2 uses.

### Sensor bus map (offline, 2026-11-30)

In the ADSP's own device tree (`adsp_dtb`), all 15 sensor serial engines
(`SSC_QUP_0_SE_0` to `_14`, controller at `0x7900000`) take their pins
from the ADSP's sensor pin controller `ssc_tlmm` at `0x75c0000`. Linux's
tree has no node at either address. All engines are `disabled` in that
tree, and the four overlays after it configure only the charger, audio,
sensor and OIS processes.

The ADSP's PMIC client names its rails: BOB B1/B2 and LDO B1, B2, B5, B15,
D2, F1, G3, I3 and M7. Stock's kernel sets L1B to 1.8 V. Its hall driver
(`hall_phone_case_detect`) is the only real consumer and switches L1B on.
Stock sets L2B to 3.0-3.04 V. Leap's Linux tree defined neither rail. L5B
(3.1 V) and L15B (1.8 V) are defined in both.

### L1B on (2026-11-30)

The fourth image differed from the default only in its stage-2 DTB. It
was the DTB embedded in the default image with one added PMIC-B node,
`ldo1`, named `vreg_l1b_1p8`: 1.8 V fixed, HPM, always-on. The image is
`~/omamobile-kernel/out-leap-display-fb/chain-display-fb6-l1b/images/boot-chain.img`
(sha256 prefix `e1455d3cbfb86ec0`).

This time the owner pressed Volume Down together with Power immediately
after the Power hold. Stock did not reach its logo, and all six NV
partitions matched `leap-backup-20261130b-nv`.

On boot `e172567d` the regulator read `enabled` at 1,800,000 µV. Pins,
health, watchdog cycle and `kit-notcs` staging matched the earlier boots.
The attach gave the same result as the second and third boots: 10
renames, the same two absent files, no ADSP fault, and SUIDs only for
`registry` and `proximity`. Cleanup restored every setting.

L1B alone is therefore not the missing piece. STK3BFX's light sensor
never registered either, although its proximity sensor did on the same
chip and bus. Something besides bus power keeps most drivers from
publishing. Candidates are a dependency that stock's userspace provides
and the trial does not, such as Motorola's sensor services or the device
mode the HAL sends, and per-sensor registry or calibration state.

### L1B and L2B on (2026-11-30)

The fifth image added `vreg_l2b_3p0` to the L1B DTB, at stock's
3,008,000 µV fixed, HPM and always-on. Nothing else changed. The image is
`~/omamobile-kernel/out-leap-display-fb/chain-display-fb6-l1b-l2b/images/boot-chain.img`
(sha256 prefix `9ebf59905327f4c6`).

On boot `8f68ba1c` both rails read `enabled`, at 1.800 V and 3.008 V. The
NV partitions matched `leap-backup-20261130b-nv`, and the watchdog cycle
passed. The attach gave the same result as the three boots before it: 10
renames, the same two absent files, no fault, and SUIDs only for
`registry` and `proximity`. Cleanup restored every setting.

The OnePlus 13 notes record its light sensor as "not found" too, while its
accelerometer, proximity sensor and compass work. A missing light sensor
may therefore have its own cause, such as the display-based compensation
in stock's `etc/sensors/als_comp_*`, and need not point at the buses.

On the ADSP's sensor pin controller, the pins of both failing buses (ssc
0/1 for I3C and 8/9 for bus 4) carry sleep configuration `0x161`. The
working bus's pins (2/3) carry `0x45`. This has not been interpreted.

**Next.** Make the sensor PD's reasons visible instead of guessing at
rails. Its drivers log hardware probe failures through the DSP's
diagnostic channel. Find a way to read those messages on Linux: the FARF
runtime log through the FastRPC listener, or the ADSP's diag/ulog
buffers. Alternatively, ask the SEE for the attributes of the proximity
SUID to confirm STK3BFX, and look at which registry groups the PD reads
for the missing drivers.

### Offline: how to read sensor PD diagnostics (2026-11-30)

Checked Qualcomm's FastRPC docs and tree (`qualcomm/fastrpc` development),
`linux-msm/hexagonrpc`, this phone's vendor sensor configs on holodeck, and
the last attach's `daemon.log`. No phone change in this step. The live
default boot still has no FARF reader, no `/dev/diag`, and no
`hexagonrpcd` installed ([handoff](../../logs/agent-handoff-leap.md)).

**Path A — FARF via `adspmsgd` (the real probe text).** Qualcomm's
daemon docs state that static-PD FARF messages reach syslog only when a
default listener serves `adspmsgd` (plus `apps_std` / `apps_mem`). The
listener registers `adspmsgd_apps`; `adspmsgd_init` maps a ~256 KiB shared
buffer (`DEFAULT_MEMORY_SIZE`) and a reader thread prints NUL-terminated
DSP strings into the host log. Runtime verbosity needs a `.farf` file
with a mask (Qualcomm's example for a test app used `0x1f001f` under the
served RFS path; process name matters). Without `adspmsgd`, FARF is
dropped even if the file server is healthy. Sources:
[Docs/daemons.md](https://github.com/qualcomm/fastrpc/blob/development/Docs/daemons.md),
[Docs/adspmsgd.md](https://github.com/qualcomm/fastrpc/blob/development/Docs/adspmsgd.md),
[issue #140](https://github.com/qualcomm/fastrpc/issues/140),
[issue #269](https://github.com/qualcomm/fastrpc/issues/269).

**Gap on our listener.** Upstream `hexagonrpcd` and our patched kits
implement `apps_std` and `apps_mem` only. Strings and source show no
`adspmsgd`. Attach logs already print file opens and
`Unsupported method: …`; they never show DSP driver probe lines. So the
current S2 daemon cannot deliver Path A until someone adds `adspmsgd`
(port from Qualcomm fastrpc into the patched daemon) or runs Qualcomm's
`adsprpcd sensorspd` against this phone's only node,
`/dev/fastrpc-adsp-secure`, with the same isolated scratch root. The
Qualcomm binary is unproven here: it expects secure/non-secure device
selection, Android-style PD create strings, and its own RFS layout.
Treat a first try as a separate attended gate, not a drop-in.

**Path B — SEE attributes (narrow, already tooled).**
`device/leap/bringup/ssc-probe attrs proximity` asks the published
proximity SUID for name/vendor/hw_id. That confirms STK3BFX vs a guess,
but it cannot explain missing accel/hall drivers. Needs a live sensor
core after an attach (or the always-on PD if it still answers). Still
requires human approval for any attach boot.

**Path C — registry open audit (passive on existing logs).** Last attach
already served LSM6DSO registry groups under the scratch tree and logged
renames; `sns_presence_detect.json` was absent. Diffing opened groups
and missing `fopen`s against stock's expected set is offline-safe and
may show a config gap, not a bus failure. It still will not print I2C
NACKs.

**Path D — Qualcomm `sns_diag` / `/dev/diag`.** Vendor
`sns_diag_filter.json` enables per-datatype diag into Qualcomm's diag
framework (QXDM / mini-dm), not into Linux syslog. This boot has no
`/dev/diag`. `ulog_msg_mask` in `sns_dae.json` is a DSP-side mask; it
still needs Path A or diag as the sink. Do not chase diag until FARF or
attrs are exhausted.

**Recommended order.** (1) Offline: decide FARF vehicle — patch
`adspmsgd` into the existing hexagonrpcd kit vs a quarantined Qualcomm
`adsprpcd sensorspd` trial; draft the attended runbook (fresh boot,
watchdog, isolated root, `.farf` mask, host log stream). (2) Optional
same boot as that attach: `ssc-probe attrs proximity`. (3) Keep Path C as
a parallel desk check on saved `daemon.log` files. Stop condition: no
sixth blind rail/DT boot.

### FARF through the listener (offline, 2026-11-30)

Qualcomm's FastRPC user library shows that FARF does not start by itself.
The host has to ask the DSP process for it. When the library finds a
runtime `.farf` file, it does two things
([log_config.c](https://github.com/qualcomm/fastrpc/blob/development/src/log_config.c)):

- It starts message logging with `adspmsgd_adsp1.init3`, which gives the
  DSP a 256 KiB shared buffer. If the DSP reports init3 as unsupported, the
  library calls `init2` instead.
- It sets the FARF level mask with
  `adsp_current_process1.set_logging_params2`.

After `init2` the DSP has no shared buffer. It sends its records back
through the listener's `adspmsgd_apps.log` method, as fixed 256-byte
records ([adspmsgd_printf.c](https://github.com/qualcomm/fastrpc/blob/development/src/adspmsgd_printf.c)).
So a listener that only served `adspmsgd_apps` would stay silent. This
corrects Path A above. Neither interface was ever opened in our attaches.

[`hexagonrpcd-farf.patch`](bringup/hexagonrpcd-farf.patch) applies on top
of the three earlier patches and makes two changes:

- **Serve `adspmsgd_apps.log`.** The daemon prints each record as
  `adsprpc: LEVEL file:line:0xthread: text`. Each field is bounded by its
  record, control characters become `?`, and trailing partial records are
  reported and dropped.
- **Add `-F MASK`.** Once the listener runs, a thread of its own calls
  `init2` on `adspmsgd_adsp1`, falling back to
  `adspmsgd_adsp`. Then it calls `set_logging_params2(MASK)` with no file
  filter on `adsp_current_process1`, falling back to
  `adsp_current_process`. Qualcomm's library uses the same order. The
  first version made these calls before the listener registered, and they
  hung on the phone ([FARF attach](#farf-attach-2026-12-01)). Method
  numbers and argument layouts follow Qualcomm's generated stubs. Each
  result is printed with a `farf:` prefix. A failure doesn't stop the
  file server. The handles stay open for the life of the daemon.

`init3` is not implemented. It needs DMA memory mapped on the host, and our
`apps_mem` refuses DMA buffer requests. If the DSP answers `init2` as
unsupported, init3 is the next step.

The [FARF test](bringup/test-sensor-farf) feeds four records through the
listener's real dispatcher: a normal record, one with control characters
and an unknown level, one with both strings unterminated, and an empty
record. It also sends 17 trailing bytes, an empty sequence and a short
sequence. Against a fake FastRPC ioctl it checks the method number, the
scalars and the buffer contents of every call. It covers three paths:
both "1" interfaces present, the fallback to the older interfaces, and
calls that fail and close their handles. On the laptop it passes with
AddressSanitizer and UndefinedBehaviorSanitizer. In the Arch Linux ARM
container (GCC 16.1.1, the earlier producer flags `-g -O2 -std=gnu11`)
the following passed:

- upstream's three meson tests;
- the FARF test under UndefinedBehaviorSanitizer and AddressSanitizer,
  with leak detection off, because it fails under qemu;
- the registry and continuation harness.

The build added no warnings. The ARM64 daemon's help ran against the kit's
original shared library.

`logs/leap-sensors-20261122/kit-farf/` is `kit-notcs` with only
`bin/hexagonrpcd` replaced (sha256 prefix `77d6f7fc52f0bb29`). All 527
manifest entries verified. `attach-farf/` holds the last attach's
`attend.py` and the reference `supervise.py`. The only change is
`-F 0x1f001f` at the end of the daemon's arguments. That mask is
Qualcomm's documented example: all five levels in both 16-bit halves.

### FARF attach runbook (waits for approval)

**High risk, one attach per boot.** The steps are the same as the last
attended attach ([Without TCS3720](#without-tcs3720-2026-11-30)), which
cleaned up after itself. The only difference is that the daemon asks for
FARF. These two calls into the sensor PD have never run on this phone.

1. **Fresh RAM boot (owner's approval).** Use `bringup/trial-boot.sh` on
   the default `chain-leap` image, with the trial guard armed. Charge
   first. The stop rule is 3.55 V or 15%. Stop if the phone returns to
   fastboot or SSH is not up within 150 s.
2. **Preflight (read-only).** Check that all six NV partitions match
   `~/android/reference/leap-backup-20261130-nv`, then run the health
   checks of the [attended preflight](#attended-preflight). Stop on any
   mismatch. A stock boot since the snapshot means taking a fresh backup
   first. Since the stock boot of 2026-11-30 the reference is
   `leap-backup-20261130b-nv` (`persist` changed). The `health` record must
   carry the boot ID as a `boot=<id>` line, which `attend.py` reads.
3. **Watchdog.** Load the verified `gunyah_wdt.ko` from tmpfs, run one
   attended cycle (expected 32/29/32 s) and disarm it explicitly. Stop if
   it doesn't disarm.
4. **Kit.** Copy `kit-farf2` to a fresh root-owned mode-0700
   `/var/lib/omamobile-sensors/trial.XXXXXXXX`. Verify its 527 entries on
   the phone, then install `attach-farf/supervise.py` for the run.
5. **Attach.** Run `attach-farf/attend.py`, with both laptop log streams
   and the USB heartbeat live, as before.
   - **Expect:** within the first second, `daemon.log` shows
     `farf: requesting DSP FARF, mask 0x1f001f`, then one `ok` or error
     line for each call, then the usual file traffic. If logging started,
     `adsprpc:` lines follow.
   - **Pass:** the daemon reaches the 20-second gate with the ADSP running,
     and every FARF call gives a definite answer: `ok`, an open error or a
     return code. If `adsprpc:` lines name the missing drivers, I2C or I3C
     probes, or registry reads, S2's question has its answer.
   - **`farf: requesting` and then no answer to either call by the gate:**
     the calls are waiting on something other than the listener. Record it.
     The time-box is then spent: park fold state.
   - **No lines with both calls `ok`:** the static PD may only log through
     init3's shared buffer. Implement init3 offline before another attach.
   - **Open errors on all four interfaces:** this PD has no FARF modules.
     Go to Path B (SEE attributes) or Path C (registry audit).
6. **Stop condition:** an ADSP fault, a daemon exit before the gate, lost
   gauge readings or lost SSH. The harness then stops the unit and restores
   ADSP recovery, `kernel.panic` and the watchdog, as in earlier runs.
   Never reattach in the same boot. If the phone stops answering, stop
   sending commands and ask the owner.
7. **Afterwards (offline).** Before quoting FARF text in this plan, grep
   it for identifiers (serials, MACs, addresses). Keep the full logs
   private.

Rollback is the same as for every earlier attach: the unit is transient
and the kit lives in its own directory. A reboot to the default image
leaves only the kit directories on userdata
(`/var/lib/omamobile-sensors/trial.*`), which no service reads. Path B (`ssc-probe attrs proximity`) stays out of
this boot so the attach changes one thing.

### FARF attach (2026-12-01)

On `7.3.0-rc6-omamobile-push1-g74adcc83924d`. The arming `reboot-to
bootloader` hung in the kernel's `device_shutdown`: `msm_kms_shutdown` waited
in `drm_atomic_helper_shutdown` on a fence that never signalled, with
display kworkers in D state and SSH still answering (see
[NOTES](NOTES.md)). The owner chose a remote `sysrq-b`. The reboot
notifier had already stored the `bootloader` reason, and the phone came up
in fastboot. The default image then booted and SSH was up at 27 s. ext4
mounted clean.

All six NV partitions matched `leap-backup-20261130b-nv`. The health
checks passed: Charging at 100%, 4.48 V and 24 °C, ADSP recovery enabled
and `kernel.panic` 10. The watchdog loaded and completed one 32/29/32 s
cycle with a first-try disarm. `kit-farf` was copied to a fresh root-owned
0700 directory, and its 527 entries were verified on the phone. Neither the
directory nor its parents held a link, special file or mount.

The daemon printed `farf: requesting DSP FARF, mask 0x1f001f` 1.6 ms after
it started. Nothing followed for 21 seconds: no `ok` or error line, no
`adsprpc:` record and no file traffic, until the harness stopped it. At
the gate `ssc-probe` found one `proximity` SUID and none for `registry`,
`accel`, `gyro`, `mag`, `ambient_light`, `pressure`, `hall`, `mot_hinge` or
`mot_hingeposture`. Cleanup stopped the unit, restored ADSP recovery and
`kernel.panic`, and disarmed the watchdog. The ADSP, guard and display
stayed healthy and charging stayed on. The kernel log showed no fault.

**Reading.** The daemon blocked inside the first `hexagonrpc_open` or
`init2` call, before `run_fastrpc_listener` registered. A failed call
would have printed. The likely cause is a deadlock. Opening an interface
the PD has not loaded makes the DSP load its skeleton, and the DSP may
call back into the host's file server for it while the host thread waits
for the answer. Qualcomm's library runs this from its own thread once the
listener is serving. None of the runbook's outcomes covered a call that
never returns.

**Next (offline), the time-box's last attach.** Move the FARF requests
onto a thread that starts after the listener registers. Add a test in
which the fake DSP makes a file call before it answers the open. Then run
one attach with the same harness. If that attach does not explain why the
sensor drivers did not register, fold state is parked.

### FARF after the listener (offline, 2026-12-01)

[`hexagonrpcd-farf.patch`](bringup/hexagonrpcd-farf.patch) now makes the
FARF calls from a thread of their own. That thread starts once
`adsp_listener_init2` has returned, before the listener fetches its first
request. `listener.c` gained `run_fastrpc_listener_ready()`, which calls a
hook at that point. The old entry point wraps it with no hook. `farf.c`
starts `enable_dsp_farf()` from that hook on a new thread, so the listener
stays free to serve whatever the DSP asks for while it opens the FARF
interfaces. Without `-F` the daemon runs as before.

The [FARF test](bringup/test-sensor-farf) gained a listener case. Its fake
DSP answers an `open` only after the listener has asked for work. A FARF
call made before then waits two seconds, and the test aborts with
"deadlock". The same test with the calls made synchronously, as in the
first version, aborts that way, and with the patch it passes. The laptop
run passes with AddressSanitizer and UndefinedBehaviorSanitizer. On
holodeck the Arch Linux ARM container (GCC 16.1.1, `-g -O2 -std=gnu11`,
meson and ninja installed in the throwaway container) passed:

- upstream's three meson tests;
- the FARF test under both sanitizers, with leak detection off;
- the registry and rename harness.

The only compiler warnings are two `-Wmaybe-uninitialized` in upstream's
`libhexagonrpc/hexagonrpc.c`, which no patch touches.

`logs/leap-sensors-20261122/kit-farf2/` is `kit-farf` with only
`bin/hexagonrpcd` replaced (sha256 prefix `57f966733a847732`). All 527
manifest entries verified. The new daemon's help ran against the kit's own
`libhexagonrpc.so.0.5`. The harness is still `attach-farf/`, unchanged. The
next step is the [FARF attach runbook](#farf-attach-runbook-waits-for-approval)
with `kit-farf2`: a fresh RAM boot and one attach, the last one of the
time-box. It waits for the owner's approval.

### Second FARF attach (2026-12-01)

On `7.3.0-rc6-omamobile-push1-g74adcc83924d`, boot `27efffa7`. The arming
reboot was clean, and SSH was up at 26 s. All six NV partitions matched
`leap-backup-20261130b-nv`. The health checks passed: Charging at 100%,
4.51 V and 23 °C, ADSP recovery enabled and `kernel.panic` 10. The watchdog
completed one 32/29/32 s cycle with a first-try disarm. `kit-farf2`'s 527
entries verified in a fresh root-owned 0700 directory.

The listener now ran. Within 1 ms of the FARF request (monotonic 76.675 s)
it served a file open (`oemconfig.so`, absent as before). Then came
`Unsupported method: 36 (1f050100)`, and the daemon exited, 4.3 ms after
it started. The dispatcher treats an unknown method as fatal. Neither FARF
call had answered, and no `adsprpc:` record arrived. The harness stopped
at "file server did not reach running state", before discovery. Cleanup
restored ADSP recovery and `kernel.panic` and disarmed the watchdog. The
ADSP, guard and display stayed healthy, with charging on. The kernel log
showed no fault.

Method 36 on `apps_std` is `fopen_with_env_fd`, with five input buffers and
one output
([skeleton](https://github.com/qualcomm/fastrpc/blob/89508eaeed55833bcb381fafa91e2224201f4ad7/src/apps_std_skel.c#L671-L672)).
Qualcomm's host searches the environment path, reads the file into an
rpcmem DMA buffer, maps it into the DSP and returns the descriptor and
length. A missing file is an ordinary error, which the DSP expects while
it tries each search path
([implementation](https://github.com/qualcomm/fastrpc/blob/89508eaeed55833bcb381fafa91e2224201f4ad7/src/apps_std_imp.c#L308)).
No earlier attach without `-F` asked for it, so the FARF setup most likely
triggered it. The file name was not decoded.

By the time-box agreed on 2026-12-01, this attach was the last one, and it
did not explain why the sensor drivers did not register.

<!-- SPDX-License-Identifier: MIT -->
# Motorola razr ultra 2025 / razr 60 ultra (leap, XT2551)

Status (2026-11-19): Arch Linux ARM / Omamobile runs on one XT2551-1
(`retus`, SM8750) from the `userdata` partition, with the kernel started from
RAM by `fastboot boot` on every boot. Nothing is written to a boot partition.
Both displays (inner and cover, through MDSS), both touchscreens, UFS, USB
networking and SSH work. GPU rendering, Wi-Fi association, battery monitoring,
charging and thermal throttling have been tested. Fold state, Bluetooth,
sound, modem, cameras, suspend and untethered boot remain unsupported.

Kernel: [`mrlund/linux-omarchy-mobile` tag `dodge-v3-20261101`][dodge] (the
OnePlus 13 SM8750 series) plus `arch/arm64/boot/dts/qcom/sm8750-motorola-leap.dts`
on a local branch. Userspace: `device/leap/` and `packages/omamobile-device-leap`.

[dodge]: https://github.com/mrlund/linux-omarchy-mobile/tree/dodge-v3-20261101

## Feature matrix (phone-verified through 2026-11-19)

| Block | Status | Notes |
| --- | --- | --- |
| Boot | WIP | RAM-only `fastboot boot` of the kexec chain image (`chainload/pack`), default `out-leap-haptics/chain-leap` since 2026-12-02 (`out-leap-display` before); no slot-B install |
| Storage | testing | UFS, 6 LUNs, 121 partitions; guard leaves only `userdata` (sde36) writable |
| Display | testing | msm/MDSS, both CSOT NT37707 panels at 8 bpc DSC: inner 1224x2992 (DSI-1), cover 1080x1272 (DSI-2); DPMS powers a panel down; brightness untested; both lit at once until fold state exists |
| GPU | testing | Adreno 830 (Freedreno, GLES 3.2), one DRM device with the display (`separate_gpu_kms=0`); Hyprland renders on it; needs a Mesa with Freedreno; Vulkan untested |
| Touch | testing | inner: Goodix GT9916P on SPI4, mainline `goodix,gt9916`; cover: FocalTech FT3658 on SPI15, a panel follower; each bound to its panel by the device package's `device.lua` |
| Buttons | testing | power and volume-down through the PMK8550 PON; volume-up not wired |
| USB net | testing | CDC NCM + ACM, USB 2.0 device mode only; SSH at 172.16.42.1 |
| Reboot to bootloader | testing | `reboot-to bootloader` through the PMK8550 SDAM reboot reason |
| Wi-Fi | testing | WCN7860 ("peach") on PCIe 0, ath12k; `wlp1s0` scans 2.4 and 5 GHz; association confirmed; DHCP, DNS and throughput not qualified |
| Battery | testing | gauge and charging through the ADSP (`qcom_battmgr`); 3.2 A on a wall charger |
| Thermal | testing | passive trips at 70 and 90 C on every CPU and GPU sensor; an 8-thread load holds at 68-71 C |
| Fold state | no | Motorola's hinge algorithm on the ADSP's sensor domain; parked 2026-12-01, see [SENSORS-PLAN](SENSORS-PLAN.md) |
| Haptics | testing | PMIH0108 HAP530_HV with Qualcomm's posted `qcom-spmi-haptics` driver (v7, on kernel branch `omamobile-leap-haptics`), driven by feedbackd through the device package's udev rule and `motorola,leap` theme; test image `out-leap-haptics` only, see [HAPTICS-PLAN](HAPTICS-PLAN.md) |
| Bluetooth, sound, sensors, modem, cameras, NFC, fingerprint, suspend | no | |

## Phone facts

- XT2551-1, `ro.carrier` retus, bootloader `MBM-3.0-leap`, Android 16
  (`W1VLS36H.59-55-5-10-6`) at the time of the port. Bootloader unlocked
  through Motorola's unlock-code portal.
- Stock base DTB `Sun ... v2`, `dtbo_idx` 2 (board-id `<0x41 0xc100>`, pvt1).
  The only public firmware for RETUS was Android 15 (`V2VL35.42-148-2-5-1`);
  its `vendor_boot` and `dtbo` gave the stock device tree used here. It is
  older than the installed build, so it is a reference and not a restore image.
- Panels: both CSOT NT37707, DSC command mode. Inner 1224x2992 on DSI-1,
  cover 1080x1272 on DSI-2.
- Touch: Goodix GT9916P (inner), FocalTech FTS (cover, not started).
- Wi-Fi/Bluetooth WCN7860 ("peach"), NFC ST21, fingerprint FPC1020.
- UFS layout: `userdata` and `super` on LUN `sde` together with `persist`,
  `modemst1/2`, `fsc`, `devinfo`, `utags` and `cid`; slot A boot chain on
  `sdd`, slot B on `sdf`; `xbl` on `sdb`/`sdc`; `hw` and `ddr` on `sda`.

## Boot chain

`fastboot boot` accepts a kernel-only header-v4 image, as on the OnePlus 13,
and starts it on the stock DTB. `chainload/pack` therefore builds the same
two-stage kexec chain as `tools/dodge-chain`, with one difference: there is
no rooted capture of this phone, so stage 1 (`chainload/init`) copies the
memory map the bootloader wrote into the running FDT into stage 2's DTB with
`fdtput` at boot, instead of comparing against a pack-time copy.

`bin/omamobile images` is not used: its qcom-abl path needs `LIVE_DTB`.

## What had to differ from other SM8750 boards

- **Reserved GPIOs.** Stock reserves tlmm 36-43 and 74; the reference boards
  reserve 36-39. The board file carries the stock list.
- **Regulators.** Only the rails this DTS uses are defined, each with the
  stock range: L2D, L3G, L5B, L15B (USB), L1J, L17B, L1D (UFS), L4B, L14B
  (touch). L11B, L14B, L16B, L1I and the PM8010 rails differ from the QRD and
  the OnePlus 13 (L14B is 2.96-3.008 V here, 3.2 V on the QRD and 2.8 V on
  the OnePlus 13): never copy a rail from another board.
- **Reserved memory.** Stock has regions `sm8750.dtsi` lacks (`lost_reg_mem`,
  `lost_reg_mem2`, `mmi_annotate`, `ramoops`, the tail of the Gunyah region)
  and a larger `adspslpi`.
- **userdata is not on sda.** The shared init looked for `userdata` on `sda`
  only; `boot_arch` now searches the LUNs the guard treats as holding
  allowlisted partitions (`sda` and the descriptor's `UFS_RW_LUNS`).
  `tests/initramfs-root-policy.py` covers both cases.
- **The bootloader's fastboot refuses `userdata`** ("flash permission
  denied"). `fastbootd` (`fastboot reboot fastboot`) writes it.

## Display on the bootloader's buffer

The panel shows whatever is in the splash buffer at `0xfc800000`
(`a8r8g8b8`, stride 4896). Three things break it, all seen on this phone:

1. `msm` binding the display subsystem. With no panel nodes, dpu's probe
   dereferenced an empty component match and oopsed; the hung deferred probe
   then made `reboot` block in `wait_for_device_probe`. The controller node
   is disabled in the DTS and `msm` is blacklisted by the device package.
2. `dispcc_sm8750` loading. The picture goes black once it takes over the
   display clocks. Blacklisted by the device package.
3. Hyprland's Aquamarine refusing a display-only DRM device ("no matching
   devices found"). `bringup/build-aquamarine` builds 0.16.0 with bluejay's
   `aquamarine-simpledrm-no-aux-renderer.patch`; the device package's
   `90-omamobile-leap-graphics` selects it and llvmpipe.

The SMMU logs a few context faults for the display stream at boot, before
the identity map for the splash region is installed. They stop there.

## Roadmap (agreed 2026-11-19)

The order the port follows from here; each item gets a short planning
session with its goalpost before work starts, and its results go into the
sections below.

1. Fold state: one panel lit and taking touch at a time (folded: cover
   only; open: inner only), through the sensor DSP (see "Fold state: where
   it lives"). Parked on 2026-12-01 after its
   time-box ran out; [SENSORS-PLAN](SENSORS-PLAN.md) says how to resume.
   Next up: item 4, then 5, with 3 at the desk alongside.
2. Screen-off power with the panels really off (the #867 recipe), against
   the 266 mA floor.
3. Haptics: the PMIC's HV haptics (`qcom,hv-haptics`, PMIH010x) has no
   mainline driver; a minimal force-feedback driver, then shell feedback. Done on the test image 2026-12-02 with Qualcomm's posted driver
   ([HAPTICS-PLAN](HAPTICS-PLAN.md)).
4. A quiet, blanked console in the device package. Done in `omamobile-device-leap` 0.1.13 (2026-12-01).
5. Mesa with Freedreno through the shared package (#500), and the branch
   rebased onto upstream. Waiting as of 2026-12-01. The SM8750 stack stays on
   mrlund/linux-omarchy-mobile (linux-omamobile#115), whose newest tag,
   `dodge-v3-20261101` (`6cc4b65df`), is already `leap`'s base, so the kernel
   moves when that fork tags a new base. #500 is still open. Meanwhile the
   phone runs Arch Linux ARM's Mesa 26.2.7, which ships `msm_dri.so`.
6. Waydroid on the Adreno 830 (building on #935).

## Battery, charging and heat (read before a long session)

The bring-up kernel did not charge the battery and has no thermal
throttling below the SoC's 125 C critical trips. On 2026-11-14 one day's
session took the battery from 3.79 V to 3.03 V. Powered off on a wall
charger the phone then got very hot, and later it was hot with a blank
screen in stock recovery on a computer's USB port. The likely cause is
stock's charge mode and recovery spinning on a `userdata` they cannot read
while charging an empty battery; this was not confirmed.

Results on the phone, 2026-11-15, after stock Android was given a clean
`userdata`, charged the battery to 55 % and Omarchy was flashed again:

- The ADSP starts with the phone's firmware; `charger_pd` and `audio_pd`
  come up; `qcom-battmgr-bat`, `-usb` and `-wls` appear.
- On a wall charger under this kernel the battery took about 3.2 A (input
  about 8.6 V, 1 A) and went from 42 % to 57 % in 14 minutes at 25-27 C.
  On a computer's USB port the input is about 5 V, 0.4 A, less than the
  desktop draws on llvmpipe: the battery falls about 0.6 A there.
- First boot ran the SoC to 99 C before the guard's first 10 s poll; a later
  spike reached 102 C. The guard now polls every second, holds the CPUs at
  half speed and caps them at 80 C. This is a stopgap for missing kernel
  thermal throttling (the SoC dtsi has no cooling maps).
- Stock Android booted and charged normally, cool, as soon as `userdata`
  and `metadata` were erased, which supports the explanation above.

What exists:

- `bringup/boot` reads `battery-voltage` in fastboot and refuses to boot
  the chain image below 3.7 V.
- The board DTS enables the ADSP (firmware from the phone's `modem_a`,
  installed by `bringup/install-firmware`) and a `pmic-glink` node, so
  `qcom_battmgr` can read the gauge and the ADSP's `charger_pd` can charge.
  Whether Motorola's charger domain charges without its own Android-side
  driver (`mmi_glink_charger`) is unknown.
- `omamobile-leap-guard` (device package) holds the CPUs at half speed, caps them at 80 C,
  powers off at 105 C, at a battery temperature of 50 C, below 3.45 V or at
  3 %, and after two hours when there is no gauge at all.

Until charging is confirmed: do not leave the phone powered off on a
charger with Omarchy on `userdata`; charge it under stock Android with a
clean `userdata`.

## Displays and power

- The cover panel (CSOT NT37707 1080x1272 on DSI-2; stock
  `qcom,platform-sec-reset-gpio` tlmm 73, `sec-vdd-enable-gpio` tlmm 60,
  VDDIO L10B, VCI L16B) kept the bootloader's last frame lit. A GPIO hog
  holds its reset line low: about 110 mA less at the battery. Remove the hog
  with a cover panel driver.
- The inner panel's reset is tlmm 98, TE tlmm 86, VDDIO L12B, VCI L13B; both
  panels share VDD L11B. Blanking it (compositor DPMS off writes black; the
  OLED then emits nothing) saves another 60-90 mA on the lock screen. The
  panel controller itself stays powered: there is no real display-off.
- Idle with both dark is still about 4 W (0.52 A from the battery plus 2 W
  from a computer's USB port), with the CPUs in `cpu-sleep-0` almost all the
  time. `clk_ignore_unused pd_ignore_unused`, Wi-Fi without power save and
  the always-on panel controller are the suspects; not broken down yet.
- simpledrm needs the panel's size (67 x 164 mm) or it assumes 96 dpi and
  squeekboard, which sizes itself in millimetres, draws a tiny keyboard.
- The cover panel's camera cutouts, measured on 2026-11-30 from a photo of a
  labelled 10/50/100 px grid shown full-screen on DSI-2 (±10 px, in the
  panel's own 1080x1272 pixels; Hyprland scale 3). The two lenses and the
  flash sit over the panel, which keeps drawing and taking touch around
  them:

  | Cutout | Centre (x, y) | Radius | Covers |
  | --- | --- | --- | --- |
  | Left lens | 130, 178 | about 105 | x 24-235, y 72-283 |
  | Right lens | 358, 178 | about 105 | x 254-463, y 72-284 |
  | Flash | 541, 180 | about 32 | x 509-573, y 147-213 |

  The top corners are rounded, radius about 110-130 (the top row shows from
  x 120 to 970, the side columns from y 115); the bottom corners are nearly
  square, radius about 20-30, and the whole bottom row is visible. So the
  block x 0-470, y 70-290 hides content: the cover's status bar (0-130)
  clears the lenses, with the clock (y 40-90) just touching the left lens'
  top, but anything below the bar should start under y 300 on the left half
  or right of x 580.
- `omarchy theme set` run over SSH (or `runuser`) without the session's
  environment returns 0 but renders none of the theme's templates when
  `OMARCHY_PATH` is unset: the theme folder kept only `colors.toml`, foot
  then failed on its `include` of `foot.ini`, and terminals lost Glassy
  windows' see-through background. Take the environment from the running
  shell (`/proc/$(pgrep -u USER -x quickshell)/environ`: `OMARCHY_PATH`,
  `PATH`, `XDG_*`, `WAYLAND_DISPLAY`, `HYPRLAND_INSTANCE_SIGNATURE`, the
  D-Bus address). A theme switch also resets the background to the theme's
  first image, so set it again afterwards.

- `reboot-to bootloader` can hang in the kernel's shutdown (2026-12-01,
  after 21 h 42 min up, theme with the per-screen background renderer).
  `msm_kms_shutdown` waited in `drm_atomic_helper_shutdown` on a fence that
  never signalled. Display kworkers sat in D state, and `sync` hung too, but
  SSH still answered. The 1-minute reboot watchdog doesn't cover a hang in
  `device_shutdown`. The reboot notifier runs before `device_shutdown` and
  had already stored the `bootloader` reason, so `echo b >
  /proc/sysrq-trigger` brought the phone up in fastboot. ext4 mounted clean
  on the next boot. Reboots on this kernel used to work, and the cause is
  not known yet. If `reboot-to` doesn't drop USB within about 30 s, check
  its stack (`/proc/<pid>/stack`) before you guess.

- The current tree's initramfs (2026-12-01, `bin/omamobile initramfs` with the
  active-slot work) packs `etc/omamobile-ufs-rw-slot`. Its init maps the
  allowlist's `X_b` to the slot the phone runs from. Leap runs stock's
  bootloader on slot A, so leap's `UFS_RW="boot_b userdata"` would make
  **`boot_a` writable**: stock's own boot image, the way back. Leap's
  chain images keep the older initramfs (from `out-leap-display`, which
  maps nothing) until the descriptor is fixed. The fix is
  `UFS_RW="userdata"`. Leap writes no boot partition anyway (RAM boot only,
  and no `CONTRIBUTING` §3.1 entry), and dropping a name only tightens the
  guard. Done the same day (owner's yes): `UFS_RW="userdata"`.

- USB loss, two different causes (2026-12-01 and 12-02). On the evening of
  12-01, on a data cable, the phone's gadget re-enumerated and then stopped
  answering. After a replug the laptop logged `device descriptor
  read/64, error -71` and "not accepting address" on two ports, with the
  phone's UDC at `default`. A gadget rebind could not be tried (no
  keyboard then). Only the button route to fastboot and a RAM boot brought
  it back. The cause is unknown. The haptics tests around it left the
  eUSB2 repeater's registers unchanged. On the morning of 12-02, a cable
  that carries power only gave the laptop no USB event at all, and the
  phone's UDC said `not attached`. A data cable on the same boot brought
  SSH straight back. So `not attached` with silence on the host means the
  cable, while `default` with `-71` on the host is the unexplained case.

## 2026-12-02: the first s2idle resets the phone into stock

On the haptics image with `mem_sleep_default=s2idle` on stage 2's command
line (`chainload/pack`), `/sys/power/mem_sleep` read `[s2idle] deep`, as
intended. One attended test on the cable: `rtcwake -m no -s 30`, then
`systemctl suspend` through logind. The journal on disk ends at `PM:
suspend entry (s2idle)`: journald was frozen by then. The phone never came
back. It reset, booted stock from slot A, and stock stopped at its recovery
screen (the owner chose nothing there). `pstore` was empty on the next
Linux boot, so there is no record of a hang, an oops or a watchdog. The
Vol Down + Power route to fastboot and a RAM boot brought Linux back with
ext4 clean.

- **Do not suspend leap** until the cause is known. The shell's auto-sleep
  (`omamobile-sleepd`) runs but its toggle is off, so leap does not sleep
  on its own. Keep it off.
- **NV.** Stock's start into recovery rewrote `persist` this time; the five
  radio partitions matched. A new backup `leap-nv-20261202-s2idle-reset`
  is the reference from now on.
- **USB after it.** On that next boot, large transfers over
  `tools/phone-ssh` stalled at times. Two NV backups failed on `modem_a`
  at different offsets, and two 500 MB test streams timed out. Ping and
  plain `ssh` worked in between (100 MB in 4 s), and a third backup
  passed with 12 chunk re-reads. The eUSB2 repeater's registers matched
  the morning's, and NetworkManager did not flap. Not explained. The
  `UFW BLOCK` lines on `usb0` are the laptop's RSTs for connections
  that had already died, not the cause.
- **Next for suspend:** catch the kernel's last words first. Options: a
  ramoops region in the DT so `pstore` keeps a console, or netconsole
  over Wi-Fi. Then one cycle with `pm_test` levels (`freezer`, `devices`,
  `platform`) to find which stage fails before a real s2idle.

## 2026-12-02: screen-off floor with both panels off

The #867 recipe, parts A to C, on `7.3.0-rc6-omamobile-push1-g7f1f1ecdad64`
(the haptics image), device-leap 0.1.15, shell 0.2.127.1, omarchy 4.5.0-3.
A detached unit with a sleep inhibitor waited for the cable to come out,
turned both panels off through Hyprland DPMS (both read off at the start
and end of the window), waited 10 minutes and logged the gauge every 15 s
for 3 minutes. Wi-Fi was associated with power save off. There is no modem
driver. The battery was at 98% and 22.0 C, discharging throughout.

- **Median 108 mA** (97 to 136 mA, 12 samples). That is down from 266 mA on
  2026-11-15, when there was no panel driver and the panel stayed
  powered.
- 1311 interrupts/s and 1513 context switches/s, with the CPUs 97% idle.
  The top users: `quickshell` 2.2%, `omamobile-leap-guard` 1.3% (it polls
  every second, a stopgap for the missing thermal throttling),
  `voxtype-osd-gtk` 0.7%.
- Part A: `psci_idle` with WFI and `cpu-sleep-0` in use, `schedutil`. The
  display, GPU, camera and video power domains are off with the screen off.
  `mem_sleep` defaults to `deep`. The device package's `sleep.conf` keeps
  systemd on s2idle, but a raw write to `/sys/power/state` would not.
- The cable came back with no USB trouble. The private logs are in
  `logs/leap-power-20261202/`.

## 2026-11-15: idle-power baseline and Wi-Fi power save

Measured on `7.3.0-rc6-omamobile-push1-g8b5a8faba1b0`, kernel branch `leap`
at `8044eace3`. The phone remained on the computer's USB port, with the
cover held in reset and Hyprland reporting the inner display's DPMS off
before and after every interval. No display setting was changed. Both
`clk_ignore_unused` and `pd_ignore_unused` were present, Wi-Fi was associated,
the battery was at 97-98 % and 26-27 C, and the guard was active.

Each interval sampled battery and USB voltage/current once per second for
30 seconds, under a temporary sleep inhibitor. Estimated input power is
`USB voltage * USB current - battery voltage * battery current`; battery
current is negative while discharging. Each product was calculated per
sample before averaging. These are gauge-based estimates including power
conversion losses, not an external measurement of the SoC rails.

| Wi-Fi power save | Battery current, mean | USB input, mean | Battery discharge, mean | Total, mean (sample standard deviation) |
| --- | --- | --- | --- | --- |
| Off, initial baseline | -539.1 mA | 1.977 W | 2.385 W | 4.362 W (0.366 W) |
| On, after a 5 s settling period | -494.9 mA | 1.981 W | 2.186 W | 4.167 W (0.142 W) |
| Off, restored control | -499.4 mA | 1.975 W | 2.205 W | 4.179 W (0.297 W) |

The restored off control differed from power save on by only 0.012 W,
whereas the two off intervals differed by 0.183 W. This short comparison
does not establish a power saving. Idle draw remains about 4.2 W. Power
save was restored to off, the independent 70 s rollback timer was stopped,
and the phone still had no failed systemd units. CPU frequency limits were
unchanged across the intervals. CPU0 spent about 29.10 s of the initial
interval in `cpu-sleep-0`; that state was enabled. The kernel log streamed
during the Wi-Fi test contained no new warning, oops, GPU fault or UFS
error-handler line.

Before changing Wi-Fi power save, the private full backup from 2026-11-14
passed its local checksum check for the six radio/calibration partitions.
Live checks differed for `persist` and `modemst1/2`, following the stock
Android boot recorded above; `fsc` and `modem_a/b` matched. A fresh private
six-partition NV snapshot was therefore taken, with every partition found
by `PARTNAME`, read-only and unmounted, and every file checked against two
live reads. The old full backup was retained. No partition was written.

Sample reports, the sampler, private kernel log and build verification
records are local in `logs/leap-idle-power-20261115/`. The host UTC start times were
2026-11-16 02:41:12, 02:47:29 and 02:48:52 respectively (2026-11-15 locally).

### Next trial: remove only `pd_ignore_unused` (not booted)

An isolated RAM image is ready at
`~/omamobile-kernel/out/chain-leap-idle-no-pd/images/boot-chain.img`.
It was built with `KERNEL_DIR=~/omamobile-kernel/linux`,
`KERNEL_OUT=~/omamobile-kernel/out` and its own `CHAIN_OUT` cloned from the
existing chain build. Its embedded stage-2 command line is:

```text
rdinit=/init clk_ignore_unused panic=10 console=tty0
```

The header-v4 image was checked against the rebuilt stage-1 kernel, and
the compressed initramfs embedded in that kernel was unpacked to verify
the command line and payloads. The stage-2 kernel, DTB and initramfs match
the existing files byte for byte. The known-good image at
`~/omamobile-kernel/out/chain-leap/images/boot-chain.img` is unchanged.
Only stage 1 was rebuilt; the running stage-2 release and its module set
are unchanged. No stage-2 kernel build or reprovisioning was needed.

Gated runbook, with one variable changed:

1. **Read-only preflight. Risk: low.** Check the candidate, known-good and
   stage-2 hashes and the phone's battery and guard:

   ```sh
   sha256sum -c logs/leap-idle-power-20261115/no-pd.sha256
   sha256sum -c logs/leap-idle-power-20261115/known-good.sha256
   sha256sum -c logs/leap-idle-power-20261115/stage2.sha256
   OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh \
     'uname -r; cat /sys/class/power_supply/qcom-battmgr-bat/capacity; systemctl is-active omamobile-leap-guard; iw dev wlp1s0 get power_save'
   ```

   Expect all hashes to match, the release above, at least 40 % battery,
   an active guard and power save off. Stop on any mismatch or a hot phone.
   Rollback: none; this step writes nothing.

2. **Reboot and RAM boot only after the human explicitly approves this
   trial and its automatic recovery reboot. Risk: high.** Announce that
   the display will restart. Confirm no modem service is running. First
   stage and enable the prepared `leap-idle-no-pd-guard.service` from the
   local log directory under `/etc/systemd/system/` on the phone, with
   `/var/lib/omamobile/` present. It runs only when `pd_ignore_unused` is
   absent, writes and syncs a pending marker, then arms
   `leap-idle-no-pd-deadman.timer` to return to the bootloader after 90 s.
   A leftover `/var/lib/omamobile/leap-idle-no-pd-pending` forbids another
   trial until the failed attempt has been reviewed. `systemd-analyze verify`
   passed for a temporary copy on the phone; that copy was removed. The unit
   is not installed or enabled before approval. After approval, install it
   without starting it in the current boot:

   ```sh
   OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh \
     'set -eu
      grep -qw pd_ignore_unused /proc/cmdline
      test ! -e /var/lib/omamobile/leap-idle-no-pd-pending
      test ! -e /etc/systemd/system/leap-idle-no-pd-guard.service
      umask 077
      cat > /tmp/leap-idle-no-pd-guard.service
      systemd-analyze verify /tmp/leap-idle-no-pd-guard.service
      mkdir -p /var/lib/omamobile
      install -m 644 /tmp/leap-idle-no-pd-guard.service /etc/systemd/system/
      rm /tmp/leap-idle-no-pd-guard.service
      systemctl daemon-reload
      systemctl enable leap-idle-no-pd-guard.service' \
     < logs/leap-idle-power-20261115/leap-idle-no-pd-guard.service
   ```

   Start a private kernel-log stream to the laptop before rebooting and
   reconnect it when the new USB link appears. Request bootloader mode,
   then use the guarded helper once fastboot is present:

   ```sh
   OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh \
     'sync; nohup sh -c "sleep 1; /usr/local/bin/reboot-to bootloader" >/dev/null 2>&1 & exit 0'
   device/leap/bringup/boot \
     "$HOME/omamobile-kernel/out/chain-leap-idle-no-pd/images/boot-chain.img"
   ```

   Expect the helper to accept `leap`, battery voltage at least 3.7 V,
   fresh USB SSH within 60 s and the display to return. Confirm through a
   fresh USB SSH login before cancelling the 90 s timer; a shared connection
   does not count. Stop if the helper refuses, USB is lost or the display
   stays black; do not retry or proceed to the clock flag. A panic can
   restart into stock Android with foreign
   `userdata`, so recovery must be attended. The dead-man can recover a
   userspace boot with broken USB, but cannot cover an early kernel hang.
   Rollback: let the approved timer return to the bootloader, or ask for a
   recovery reboot, reach the bootloader with Volume Down + Power, then
   RAM boot the unchanged known-good image through `bringup/boot` with
   the human's approval. Never flash or change the active slot.

3. **Health and measurement. Risk: low after a healthy boot.** Set the
   phone clock from the host as in the bring-up procedures, repeat step 1's
   health checks, and confirm `/proc/cmdline` keeps `clk_ignore_unused`
   without `pd_ignore_unused`. Check the storage guard and the new kernel
   log, then cancel `leap-idle-no-pd-deadman.timer` over fresh SSH and
   remove the pending marker only after those checks pass. Save and announce
   any DPMS change, blank the inner screen, repeat the same 30 s sampler
   with Wi-Fi power save off, then restore its prior display state. Expect healthy USB,
   storage, touch, GPU and battery monitoring, no new warning or fault, and
   comparable power samples. Stop at the first regression and request
   rollback as in step 2. Record the date, release and result before planning
   a separate `clk_ignore_unused` trial. Disable and remove the temporary
   guard unit and reload systemd after this trial; do not leave it enabled
   for future boots.

### 2026-11-16: third flat battery, recovery, trial still not booted

The phone was found in the bootloader at 2950 mV on the morning after the
baseline above. Recovery was the usual one: `userdata` and `metadata`
erased in the bootloader, charged under stock Android on a wall charger to
4446 mV, `root2.simg` flashed through `fastbootd`, the known-good image RAM
booted, `bringup/provision` run, one reboot. Release
`7.3.0-rc6-omamobile-push1-g8b5a8faba1b0`.

- `provision` stopped silently at step 3 on the first run: the fresh image's
  clock was about 6.5 days behind, so pacman rejected the package signature
  and the `grep` in that step matched nothing. Setting the clock from the
  host first (`date -u -s @<epoch>`) and running it again completed all five
  steps. `provision` should set the clock itself.
- After the reboot: gauge at 100 %, guard active, `card0`/`card1`/
  `renderD128` present, `wlp1s0` present, no oops, UFS error-handler or
  io-pgtable line. `systemctl is-system-running` stays at `starting` while
  `archlinux-keyring-wkd-sync.service` waits for a network.
- A fresh private six-partition NV snapshot was taken after the stock boot
  (same method as on 2026-11-15). `persist` and `modemst1/2` differ from the
  2026-11-15 snapshot; `fsc` and `modem_a/b` match.
- Step 1 of the runbook above passed for the hashes, release, battery and
  guard. Two differences from the baseline conditions: Wi-Fi is not
  associated (the saved network went with `userdata`) and power save reads
  on. Associate and set power save off before measuring, or the trial is
  not comparable. No pending marker or guard unit is on the phone.
- On a computer's USB port, lock screen lit: battery about -0.47 A (ten
  samples, -0.43 to -0.52 A) with 0.39 A from USB. That is roughly ten hours
  from full.
- The phone was left in the bootloader. The bootloader's
  `battery-voltage` held at 4426-4429 mV over eight minutes on the
  computer's port. Overnight, plugged in and still in the bootloader, the
  phone overheated on a wall charger (very hot to the touch, the owner's
  estimate about 150 F / 65 C); the next morning it read 4305 mV. The battery was
  already nearly full, so this is the fourth heat event and the first with
  neither stock Android nor a foreign `userdata` running: the bootloader
  itself (display lit, no thermal management of its own that we know of)
  is enough. Do not leave the phone in the bootloader while it charges.

### 2026-11-17: `pd_ignore_unused` removed, result

Run under the gated runbook above, attended, on the computer's USB port,
battery 87 %, Wi-Fi associated with power save off, inner display DPMS off,
cover held in reset. Same stage-2 release,
`7.3.0-rc6-omamobile-push1-g8b5a8faba1b0`; only the command line differs.

- The no-pd image booted; fresh USB SSH answered 26 s after `fastboot boot`.
  The kernel logged `genpd: Disabling unused power domains` and nothing
  else new: no oops, UFS error-handler or io-pgtable line. GPU (`card0`,
  `card1`, `renderD128`), touch (`goodix_berlin_spi`), Wi-Fi (`ath12k`,
  associated), the gauge, the guard and Hyprland all came up, and the
  display returned. The storage guard left only `userdata` writable. A boot
  spike reached 83.8 C, then 60 C a minute later. The dead-man was stopped
  after these checks; the pending marker and the temporary guard unit were
  removed afterwards.
- A same-day baseline was taken on the known-good image just before, at
  the same battery level, because it read higher than on 2026-11-15:

| Boot | Battery current, mean | USB input, mean | Total, mean (sample standard deviation) |
| --- | --- | --- | --- |
| `clk_ignore_unused pd_ignore_unused` | -595.5 mA | 1.978 W | 4.544 W (0.178 W) |
| `clk_ignore_unused` only | -550.4 mA | 1.979 W | 4.349 W (0.213 W) |

The difference, 0.195 W, is about the size of the 0.183 W seen between two
identical runs on 2026-11-15, so this does not show a saving from removing
`pd_ignore_unused`. It does show that the phone boots and runs without it.
Idle stays above 4 W; unused power domains are not the main draw. Reports
are local in `logs/leap-idle-power-20261117/`. Next candidates: a separate
`clk_ignore_unused` trial, and the always-on inner panel controller.

### Next trial: also remove `clk_ignore_unused` (built, not booted)

A RAM image is ready at
`~/omamobile-kernel/out/chain-leap-idle-no-clk/images/boot-chain.img`,
built like the no-pd image (its own `CHAIN_OUT`, cloned from the no-pd
build, stage 1 only). Its stage-2 command line is:

```text
rdinit=/init panic=10 console=tty0
```

The compressed initramfs was unpacked from the rebuilt stage-1 kernel; its
command line is the one above and its stage-2 kernel, DTB and initramfs
match `logs/leap-idle-power-20261115/stage2.sha256`. The image's SHA-256 is
in `logs/leap-idle-power-20261117/no-clk.sha256`. Against the no-pd image,
which has now booted, this changes one thing.

What the flag protects, read on the running phone on 2026-11-17
(`clk_summary`, clocks enabled in hardware with no enable count) and the
stage-2 config:

- `clk_disable_unused` runs once, at late init. It only reaches clocks of
  built-in providers: GCC, GPU_CC, TCSR_CC and RPMh here. The camera and
  video clock controllers are modules, so their PLLs, which the bootloader
  leaves running (camera PLLs at 300-600 MHz), are untouched either way.
- **`gcc_disp_hf_axi_clk` would be turned off.** It is the display
  engine's path to memory, and the splash framebuffer has no consumer for
  it: `splash_fb` lists no `clocks`. The likely result is a frozen or black
  inner display, with USB and SSH unaffected.
- Also turned off, with no expected consequence: `gpu_cc_cx_gmu_clk` and
  the GPU hub clocks (msm takes them when it loads), the USB3 PHY's aux and
  pipe clocks (the gadget runs on the USB2 PHY), `gcc_qupv3_wrap1_s6/s7`
  and the wrap1 core clocks, `gcc_ddrss_gpu_axi_clk`, `gcc_boot_rom_ahb_clk`.

simpledrm enables the clocks listed in its node
(`simpledrm_device_init_clocks`). So the clean order is:

1. A DTB with `clocks = <&gcc GCC_DISP_HF_AXI_CLK>;` in `splash_fb`,
   booted with both flags still present. Pass: `clk_summary` shows the
   clock with an enable count of 1, and the display works. Built in its
   own output directory, so the known-good stage-2 hashes stay valid.
2. Then this trial, with that DTB. Without step 1, a black display is the
   expected outcome and the boot measures something else.

Both images for that order are built (2026-11-17, not booted). The DTB
change is kernel commit `ce631fedf` on `leap`; it was built with `W=1`
into `~/omamobile-kernel/out-leap-fbclk`, and the decompiled DTB differs
from the known-good one only by `clocks = <0x2a 0x10>` in the framebuffer
node, where phandle 0x2a is `clock-controller@100000` and 0x10 is
`GCC_DISP_HF_AXI_CLK`. `dt-validate` is not in the build container, so the
schema check was not run. The stage-2 kernel and initramfs are unchanged,
so the release and the phone's modules stay valid. Each image's embedded
initramfs was unpacked and checked:

| Step | Image (under `~/omamobile-kernel/out-leap-fbclk/`) | Stage-2 command line | Hash file |
| --- | --- | --- | --- |
| 1 | `chain-fbclk/images/boot-chain.img` | both flags | `fbclk.sha256` |
| 2 | `chain-fbclk-no-clk/images/boot-chain.img` | `rdinit=/init panic=10 console=tty0` | `fbclk-no-clk.sha256` |

Step 1 needs no dead-man (both flags present, so nothing new is gated);
the known-good image is the rollback. Pass for step 1: the display works
and `/sys/kernel/debug/clk/clk_summary` shows `gcc_disp_hf_axi_clk` with an
enable count of 1 and simpledrm's device as its consumer. Stop if simpledrm
fails to probe (`dmesg | grep -i simpledrm`) or the display is black.

**Step 1 result, 2026-11-17:** passed. `chain-fbclk` booted (fresh USB SSH
after 26 s), simpledrm probed at 0.18 s, and `clk_summary` lists
`gcc_disp_hf_axi_clk` with enable and prepare counts of 1 and
`framebuffer@fc800000` as consumer. GPU, Hyprland and the guard came up, no
fault line, 58 C. Control measurement on this boot (both flags, 81 %,
Wi-Fi associated, power save off, DPMS off): -545.4 mA, USB 1.975 W,
total 4.274 W (0.176 W), in `fbclk-control.json`. Within the spread of
the earlier baselines (4.18-4.54 W).

**Step 2 result, 2026-11-17:** failed safely. `chain-fbclk-no-clk` booted
into userspace (the guard ran and left its marker; Hyprland started), but
USB never enumerated:

```text
dwc3-qcom a600000.usb: DWC3 controller soft reset failed.
udc a600000.usb: failed to start g1: -110
```

The USB node uses only the eUSB2 PHY, yet the core still takes its PIPE
clock from the USB3 PHY, whose `gcc_usb3_prim_phy_pipe_clk` only the
bootloader had left on; without the flag it was gated. The 90 s dead-man
returned the phone to the bootloader. The inner display showed the
kernel console and was black later; when it went black was not observed.
The ten SMMU context faults on SID 0x800 (the splash stream) at early
boot are present on good boots too. Rollback through `chain-fbclk` was
clean; the guard unit and marker were removed and the failed boot's
journal kept on the phone at `/root/leap-no-clk-failed-boot.journal`.

Fix: kernel `366f6e175` adds `qcom,select-utmi-as-pipe-clk` to `&usb`
(dwc3-qcom then disables the PIPE clock requirement, as on other boards
without an SS PHY). Built in `~/omamobile-kernel/out-leap-utmi`; the DTB
differs from the fbclk one only by that property; both images verified
like the others (`utmi.sha256`, `utmi-no-clk.sha256`):

| Step | Image (under `~/omamobile-kernel/out-leap-utmi/`) | Flags |
| --- | --- | --- |
| 2a | `chain-utmi/images/boot-chain.img` | both |
| 2b | `chain-utmi-no-clk/images/boot-chain.img` | `clk_ignore_unused` removed |

Both boots run under `logs/leap-idle-power-20261117/leap-trial-guard.service`,
a one-shot guard armed by creating `/var/lib/omamobile/leap-trial-arm`
before the reboot (it deletes the arm file, writes
`leap-trial-pending`, and starts the 90 s `leap-trial-deadman`), so a boot
that loses USB returns to the bootloader whatever its command line.

**Results 2a and 2b, 2026-11-17:** both passed. With the UTMI setting the
gadget appeared on the host's bus 22 s after `fastboot boot` and SSH
answered at 26 s, with and without `clk_ignore_unused`.
`gcc_usb3_prim_phy_pipe_clk` now has an enable count of 0 on both boots,
so nothing needs it. Without the flag, simpledrm still holds
`gcc_disp_hf_axi_clk`, the display works, GPU, touch, Wi-Fi, gauge and
guard came up, and no fault line was logged; Hyprland took a few seconds
longer to appear than the first health check allowed. The dead-man was
stopped and the guard unit removed.

| Boot | Battery | Battery current, mean | USB input, mean | Total, mean (sample standard deviation) |
| --- | --- | --- | --- | --- |
| `chain-fbclk`, both flags | 81 % | -545.4 mA | 1.975 W | 4.274 W (0.176 W) |
| `chain-utmi-no-clk`, neither flag | 79 % | -627.1 mA | 1.974 W | 4.600 W (0.214 W) |

Removing both flags shows no saving: the difference is in the other
direction and inside today's spread (4.27-4.54 W with the flags). Unused
clocks and power domains of the built-in providers are not where the
4 W idle goes. The phone runs without either flag once the splash claims
its clock and USB uses UTMI. Left: the always-on inner panel controller,
the camera and video PLLs (module providers, untouched by either flag),
CPU idle depth, and the Wi-Fi chip.

### 2026-11-17: the SoC never sleeps (interconnect and power-domain hand-off)

Read-only, on the no-flag boot (`chain-utmi-no-clk`, idle on the lock
screen):

- `/sys/kernel/debug/qcom_stats`: `ddr`, `cxsd` and `aosd` counts are 0, and
  every `ddr_stats` low-power mode count is 0. DDR never enters a
  low-power mode and CX never collapses.
- `qnoc-sm8750 1700000.interconnect` and `interconnect-1`: `sync_state()
  pending due to 1dfa000.crypto`. Until sync_state, icc-rpmh keeps every
  node at its maximum vote; `interconnect_summary` shows 2147483647 on
  `ebi` and `llcc_mc`. Nothing binds the crypto node:
  `CONFIG_CRYPTO_DEV_QCOM_QCE` is not set.
- `qcom-rpmhpd 16500000.rsc:power-controller`: pending due to
  `af00000.clock-controller` (dispcc, blacklisted because loading it blanks
  the panel). Until sync_state, rpmhpd holds its rails at their highest
  level. Also pending: GCC and GPU_CC on `3d37000.gmu` (no driver of its own
  binds it), GCC on dispcc.
- The camera clock controller's PLLs (nine outputs, 320-600 MHz) run with
  no user, but every camera and video GDSC is off; likely a small share.
- CPU idle: `cpu-sleep-0`/`cpu-sleep-1` and the cluster and system genpd
  states are entered normally.

First change: kernel `f75065836` disables the crypto node, so the
interconnect providers reach sync_state. Image (both flags, otherwise the
`chain-utmi` DTB) at `~/omamobile-kernel/out-leap-icc/chain-icc/images/boot-chain.img`,
verified as above, hash in `icc.sha256`. Risk: after sync_state the
display engine, which has no interconnect vote of its own (the display
subsystem is disabled), may get too little DDR bandwidth for scanout:
expect possible flicker or a black screen, not a hang. Run under the
marker-armed guard. Pass: the interconnect sync_state message is gone, the
display is intact, and a measurement at the same battery level against
the 4.27 W control. The rpmhpd hand-off is the next step and needs the
display's MMCX vote handled first.

**Result, 2026-11-17:** the crypto node disabled, the interconnect
providers reach sync_state; only GCC, GX_CLKCTL, GPU_CC (on the GMU) and
rpmhpd (on dispcc) remain pending. `ebi` and `llcc_mc` dropped from
2147483647 to 240000 average and about 2 GB/s peak (the sum of the USB,
UFS, PCIe and PMU votes). The display survived with no visible change,
USB came up in 26 s, no fault line. `ddr`, `cxsd` and `aosd` still count
0: rpmhpd still holds the rails, and the display engine keeps reading the
splash from DDR.

Measured with the recipe from omamobile#867 (part B: cable out, DPMS
off, Wi-Fi associated, power save off, a sleep inhibitor, 10 min settle,
then 12 gauge readings 15 s apart), both boots without either ignore flag:

| Boot | Battery | Current, median (range) | Hottest zone |
| --- | --- | --- | --- |
| `chain-utmi-no-clk` | 78 % | 656.5 mA (595-730) | 51.1 C |
| `chain-icc-no-clk` (crypto disabled) | 69 % | 506.0 mA (458-571) | 44.6 C |

About 150 mA (23 %) less, and about 6 C cooler, at a lower battery level,
which if anything understates the saving. Interrupt and context switch
rates were unchanged (about 1190/s and 1320/s); the CPU was 98 % idle
both times. Raw outputs in `logs/leap-power-recipe-20261117/`.

Next: the rpmhpd hand-off. It waits on dispcc, which is blacklisted
because loading it blanks the panel. Disabling the dispcc node lets
rpmhpd reach sync_state and drop MMCX, which the bootloader-configured
display engine needs, so the framebuffer node must hold an MMCX vote at a
sufficient level first.

### Next: the rpmhpd hand-off (built 2026-11-17, not booted)

Two images, both without the ignore flags and on top of the crypto change,
one change each:

| Step | Image | Change | Hash file |
| --- | --- | --- | --- |
| R1 | `~/omamobile-kernel/out-leap-mmcx/chain-mmcx-no-clk/images/boot-chain.img` | kernel `024534f72`: `splash_fb` gets `power-domains = <&rpmhpd RPMHPD_MMCX>` and `required-opps = <&rpmhpd_opp_nom_l1>` | `mmcx-no-clk.sha256` |
| R2 | `~/omamobile-kernel/out-leap-dispcc/chain-dispcc-no-clk/images/boot-chain.img` | kernel `ffef1d5a3`: `&dispcc` disabled | `dispcc-no-clk.sha256` |

The framebuffer has one power domain, so the driver core attaches it and
genpd applies `required-opps` as the default performance state
(`genpd_set_required_opp`); simpledrm does not use runtime PM, so the
domain stays on. `nom_l1` (level 320) covers the top of the MDP OPP table
(575 MHz); the bootloader's MDP rate is not known. Each decompiled DTB
differs from the one before by those lines only.

R1 changes nothing in practice while rpmhpd still clamps every rail to its
maximum. Pass: `pm_genpd_summary` lists the framebuffer under `mmcx` with
performance state 320, display and USB as before.

R2 lets rpmhpd reach sync_state, so CX, MX and MMCX fall to the levels
their consumers vote. Risks: a block that relied on the clamp without a
vote of its own (display PHY, UFS, PCIe, the ADSP's charger) may misbehave.
Stop on a black or corrupted display, lost USB (dead-man), any UFS error
handler or I/O error line, ext4 errors, or a charger that stops reporting.
Pass: no `rpmhpd ... sync_state() pending` line, and `cxsd`/`aosd` start
counting in `qcom_stats`. Then the #867 recipe again, against 506.0 mA.

**R1 and R2 results, 2026-11-17:** both passed.

- R1: `pm_genpd_summary` shows `mmcx` on at 320 with
  `fc800000.framebuffer` as its consumer at 320. USB at 26 s, no fault.
- R2: no `rpmhpd ... sync_state() pending` line; only GCC, GX_CLKCTL and
  GPU_CC still wait on `3d37000.gmu`. Rails after sync_state: `cx` 320
  (it follows MMCX, its parent on this SoC, so the splash's vote sets it),
  `mx` 64, `mmcx` 320, the rest off. No UFS error handler, I/O or ext4
  error, no SMMU fault, Wi-Fi associated, the charger reporting. The owner
  saw a normal lock screen with no tearing; the UI feels somewhat slower,
  plausibly because the buses and rails are no longer pinned at maximum
  (not measured). The owner prefers keeping the saving.
- `ddr`, `cxsd` and `aosd` still count 0: CX is held at 320 through MMCX,
  and the display engine keeps reading DDR.

The #867 recipe, all three runs on battery with the screen off and no
ignore flags:

| Boot | Battery | Current, median (range) | Hottest zone | Interrupts, context switches /s |
| --- | --- | --- | --- | --- |
| `chain-utmi-no-clk` | 78 % | 656.5 mA (595-730) | 51.1 C | 1185, 1317 |
| `chain-icc-no-clk` (crypto off) | 69 % | 506.0 mA (458-571) | 44.6 C | 1188, 1319 |
| `chain-dispcc-no-clk` (+ MMCX vote, dispcc off) | 58 % | 266.0 mA (255-320) | 39.9 C | 1488, 1902 |

Together the two sync_state fixes take the screen-off floor from 656 mA to
266 mA (-59 %) and the hottest zone from 51 C to 40 C. The raised
interrupt and context-switch rates on the last run are not explained yet.

Follow-ups: whether the splash runs at a lower MMCX level (CX would follow
it down); GPU OPP bandwidth votes and bwmon tuning for responsiveness;
the GMU sync_state waits; make these images the default chain image.

**Default since 2026-11-17:** `device/leap/chainload/pack` builds stage 2
without either ignore flag, and the default image
`~/omamobile-kernel/out/chain-leap/images/boot-chain.img` now carries the
DTB of kernel `ffef1d5a3` (byte-identical to the tested R2 DTB; stage-2
kernel and initramfs unchanged, release `g8b5a8faba1b0`). The previous
default, with both flags and the 2026-11-15 DTB, is kept beside it as
`boot-chain-20261116-flags.img` for rollback.

**Why the UI feels slower after sync_state (2026-11-17, measured):**
during 20 s of swiping and scrolling, the little cluster (policy0) sat at
its 3.53 GHz maximum in most 100 ms samples, the big cluster spiked, and
the GPU stayed at 160 MHz in 196 of 200 samples; the DDR peak vote
followed the CPU bandwidth monitors at 2-8 GB/s. A per-thread `top` over
15 s of use put two kernel workers first (`events_unbound` 18.9 %,
`events_power_efficient` 15.7 %), ahead of quickshell and Hyprland (about
2 % each). Nonblocking atomic commits run in `events_unbound`
(`drm_atomic_helper.c`, `commit_work` on `system_dfl_wq`), and simpledrm
maps the splash `memory-region` write-combined (`devm_memremap(...,
MEMREMAP_WC)`) and copies each damaged region from its shadow plane into
it there. So every frame is a CPU copy of up to 14.6 MB into WC memory,
whose speed follows the DDR and bus clocks. With every vote pinned at
maximum before sync_state the copy was faster. The owner prefers the
power saving. The lasting fix is a real display driver that scans out
GPU buffers directly (which would also allow a real panel off); a
display-time DDR floor would be a stopgap.

The original step 2 runbook was the no-pd runbook with `pd` replaced by `clk`: the guard
unit is `logs/leap-idle-power-20261117/leap-idle-no-clk-guard.service`
(`ConditionKernelCommandLine=!clk_ignore_unused`, the same 90 s dead-man,
marker `/var/lib/omamobile/leap-idle-no-clk-pending`). Stop on a black or
frozen display, lost USB or any new fault line; the dead-man returns the
phone to the bootloader. Compare with a same-day baseline. Keep the phone
on the computer's port, never the wall charger.

### 2026-11-17: charging on a wall charger under Omarchy, second run

Release `g8b5a8faba1b0` with the sync_state DTB (kernel `ffef1d5a3`), the
guard (package 0.1.8) active, display on the lock screen, watched by the
owner and over Wi-Fi SSH every 15 s (a phone-side logger every 5 s):

- 11:47 to 12:42 on a wall charger: 47 % to 100 %. Battery current +3.1 to
  +3.5 A until about 95 %, then a taper (about +0.7 A at 100 %). Input
  8.6-8.8 V at 0.99 A, falling to about 0.58 A in the taper.
- Battery temperature 27-31 C, hottest SoC zone 63 C at one point and
  39-45 C most of the time. No guard action.
- Battery voltage reached 4.557-4.560 V at 100 %. The gauge's
  `voltage_max_design` is 4557000 uV, so the cell is a high-voltage one
  and the ADSP's charger (Motorola's own firmware from `modem_a`) charges
  it to its design maximum; nothing on the Linux side sets the float.
- The charge was still tapering when the log ended; whether it terminates
  cleanly at full was not observed.

Fast charging under Omarchy is confirmed a second time (11-15 was the
first). On the computer's port (5.0 V, 0.39 A) the phone still loses about
200 mA with the screen off: plugged in it draws about 2.8 W against about
1 W on battery alone, not broken down yet.

**Plugged-in check, 2026-11-17** (raw data local in `logs/leap-idle-power-20261117/plugcheck/`). Same boot as run 3, screen off, a phone-side logger only (no SSH during the samples), 30 s settle then 60 s at 1 Hz in each state, one after the other:

| State | Battery current, median | USB input as reported | Battery power out | Reported total |
| --- | --- | --- | --- | --- |
| Battery only | -284 mA @ 4.46 V | n/a | 1.27 W | 1.27 W |
| Wall charger (8.8 V) | +1134 mA @ 4.48 V (taper, near full) | 8.78 V × 691 mA = 6.08 W | -5.09 W | 0.99 W |
| Computer USB port (5.0 V, through a hub) | -217 mA @ 4.42 V | 5.03 V × 394 mA = 1.98 W | 0.96 W | 2.94 W |

The phone's own state was the same in all three: same rails (cx 320, mx 64, mmcx 320), same interconnect votes apart from the CPU bwmon peaks, same interrupt rates within a few per second. So the 2.94 W on the computer port is not real draw. Most likely the reported USB input current (`qcom-battmgr-usb/current_now`, flat at 391-394 mA for the whole minute) isn't what the port actually delivers. Going by the battery, the port nets only about 70 mA, around 0.3 W, so the phone still discharges on it with the screen off. I haven't tried a direct port without the hub.

Also: the UDC reports `configured` / `high-speed` even with the cable out. The board runs the gadget with VBUS forced on (`dr_mode = "peripheral"`, no Type-C role source), so the USB controller never suspends on battery.

Wi-Fi SSH needs a ufw rule (the image allows port 22 on `usb0` only). A
temporary rule for the host was added by the owner for this run. The
phone's Wi-Fi address changed on each association (.49, .52, .53).

## Display: what a real driver needs (D0, read-only, 2026-11-17)

Goal: drive both panels with the display subsystem (DPU, DSI) instead of
simpledrm on the bootloader's splash: a live cover screen, no CPU frame
copy, a real panel off. Source: the stock device tree (Android 15 factory
image, decompiled) and the bootloader's own report. The stock panel nodes
and the decoded command sequences are kept privately in
`~/android/reference/leap-display/`, not in the repository.

The bootloader names the panels it found:
`primary-display: csot_nt37707_697_1224x2992_dsc_cmd_v5`,
`secondary-display: csot_nt37707_1080x1272_dsc_cmd_cli_v5`.

| | Inner (primary) | Cover (secondary) |
| --- | --- | --- |
| Controller | Novatek NT37707, CSOT | Novatek NT37707, CSOT |
| Link | DSI0 + PHY0, 4 lanes, command mode | DSI1 + PHY1, command mode |
| Resolution | 1224 x 2992 | 1080 x 1272 |
| Default timing | 120 Hz; h fp/bp/pw 20/16/16, v 2/2/2 | 120 Hz; h 58/36/16, v 30/16/4 |
| Other stock timings | 165, 120 (x3), 90, 60, 30, 24 Hz | 120, 90, 60, 30, 24, 165 Hz |
| DSI bit clock (default) | 1036 MHz | 667.5 MHz |
| DSC | 1.1, 10 bpc, 8 bpp, slice 612 x 16, 2 slices per packet | 1.1, 10 bpc, 8 bpp, slice 540 x 12, 2 slices per packet |
| Reset | tlmm 98 | tlmm 73 |
| VDD enable GPIO | tlmm 111 | tlmm 60 |
| TE | tlmm 86 | tlmm 87 |
| VDDIO | L12B, 1.8 V | L10B, 1.8 V |
| VCI | L13B, 3.0 V | L16B, 3.0 V |
| VDD | L11B, 1.25 V (shared) | L11B, 1.25 V (shared) |
| Backlight | DCS (0x51), 16 bit, levels 420-15584, default 8190 | same |
| Reset sequence | line low 3 ms, high 1 ms, low 1 ms, high 20 ms (stock `reset-sequence`; reset is active low) | same |
| On sequence | 131 commands, pages 0, 1 and 8 (`f0 55 aa 52 08 xx`), ends in sleep out (120 ms) and display on | 95 commands, pages 0 and 1, same ending |
| Off sequence | display off, 100 ms, sleep in | same |

- The inner panel's wiring matches the SM8750 MTP's panel (reset tlmm 98,
  VDDIO L12B, VCI L13B, VDD L11B, `data-lanes = <0 1 2 3>`) except the
  voltage: **L11B is 1.25 V on leap, 1.0 V on the MTP**. Take the rails
  from stock, not from the MTP.
- Mainline has the pieces around the panels: the SM8750 DPU catalog
  (`dpu_12_0_sm8750.h`), `mdss_dsi0`/`mdss_dsi1` and their PHYs in
  `sm8750.dtsi`, and `panel-novatek-nt37801.c` (the MTP's DSC
  command-mode NT37801 panel, about 300 lines: supplies, reset, an init
  sequence through `mipi_dsi_dcs_write_seq_multi`, a `drm_dsc_config`
  sent as PPS). The NT37707 init sequences use the same Novatek page
  select and the same DCS set (`11 17 26 29 2a 2b 2f 35 51 53 5a 5f`).
- The stock low-power (AOD) sequence on the inner panel is five commands
  (`6b`, `6f`, `35`, `53`, `2f`).
- The cover's stock display node also lists a `tvdd` supply, not yet
  identified.
- Whatever drives the display must drive both panels from the start:
  loading dispcc ends the bootloader's splash, so simpledrm and the DPU
  cannot share the inner panel during bring-up.
- The panel init sequences come from Motorola's device tree. Before
  anything goes upstream, their provenance needs to be acceptable there;
  for local use they are the phone's own data.

Plan: D1 (offline) a panel driver for both NT37707 panels (match data per
panel: mode, DSC, init sequence) and the DT wiring (`&mdss`, both DSI links
and PHYs, the panels, L10B/L11B/L12B/L13B/L16B at stock voltages, the
GPIOs, dispcc back on, the cover reset hog and `splash_fb` removed);
`W=1`, checkpatch and dt-validate where available. D2 test boots under
the dead-man, with a black inner screen an expected failure mode.

### D1 done, D2 runbook (built 2026-11-17, not booted)

- Kernel `c28c6e711` adds `panel-novatek-nt37707.c` (both panels, match data
  per panel; the stock sequences replayed in LPM, then PPS and compression
  mode as nt37801 does; 4 lanes, RGB888, non-continuous clock, EOT kept,
  DSC 1.1 10 bpc 8 bpp with block prediction; backlight DCS 16 bit, max
  15584). checkpatch `--strict` clean, `W=1` clean.
- Kernel `74adcc839` wires `&mdss`, DSI0/PHY0 with the inner panel and
  DSI1/PHY1 with the cover panel (`qcom,te-source = "mdp_vsync_s"`), the
  rails at stock voltages, the panel pin states, re-enables dispcc,
  removes `splash_fb` and the cover reset hog, and moves the splash's
  `iommu-addresses` to `&mdss`. DTB `W=1` clean. No dt-validate (not in the
  container), and the `motorola,leap-nt37707-*` compatibles have no binding.
- `device/leap/kernel.config` adds `CONFIG_DRM_PANEL_NOVATEK_NT37707=m`, so
  this is a new release: `7.3.0-rc6-omamobile-push1-g74adcc83924d`, built in
  `~/omamobile-kernel/out-leap-display` with its modules tarball. Chain
  image: `out-leap-display/chain-display/images/boot-chain.img`, no ignore
  flags, payloads checked (`display.sha256`).
- `omamobile-device-leap` 0.1.10 works with either image: msm loads through
  `leap-msm-modprobe`, which sets `separate_gpu_kms` from the device tree
  (0 with the display subsystem, 1 without); the dispcc blacklist is gone
  (the default image has dispcc disabled in its DT); the uwsm env picks the
  card with DSI connectors, else simpledrm with the patched Aquamarine.

D2 steps, each needing the owner's go:

1. Read-only: hashes, battery at least 50 %, phone on the computer's port.
2. Push the new release's modules beside the running ones (a new
   `/usr/lib/modules/<release>` and `depmod`; the running release is
   untouched) and install 0.1.10. Nothing changes until the next boot.
3. Arm the marker guard, reboot to the bootloader, RAM boot the display
   image. Expected failure modes: a black inner screen (then also no
   compositor), SMMU faults from the bootloader's scanout, the cover dark.
   USB is independent of the display, so SSH should return either way;
   the dead-man covers it if not. Pass: `dmesg` shows dsi/dpu binding and
   both panels probing, `/sys/class/drm/card*-DSI-*` present, the lock
   screen on the inner panel. Rollback: `bringup/boot` with the default
   image (simpledrm), which 0.1.10 handles.

### D2 results so far (2026-11-17/18): early hang

Both boots of the display image hung before userspace: `chain-display`
(no ignore flags) and the same with `clk_ignore_unused`. Both screens
black, the phone cold, no USB gadget, no journal entry for the boot,
pstore empty after the button reset. So `clk_disable_unused` was not the
cause. A hung boot keeps the SoC up: overnight the battery fell to
3.23 V. Getting out: unplug, hold Power about 20 s, then Volume Down +
Power, keeping Volume Down held through the unlocked warning (on charger
power the charge screen leads into a normal stock boot instead).
Recovered the usual way (`userdata` and `metadata` erased, charged under
stock to 100 %, `root2.simg` reflashed, `provision`, reboot). A fresh NV
snapshot was taken afterwards; `persist` and `modemst1/2` changed with the
stock boot, `fsc` and `modem_a/b` did not.

Leading suspect: the display's SMMU stream. The splash identity map now
hangs off `&mdss`, but msm is a module, so between the SMMU's probe and
msm's the bootloader's scanout runs on a stream with no mapping. The next
candidate keeps `splash_fb` (stream, identity map, AXI clock, MMCX vote)
beside MDSS; msm removes it on takeover:
`~/omamobile-kernel/out-leap-display-fb/chain-display-fb/images/boot-chain.img`
(DTB only, same kernel and modules; `display-fb.sha256`). The display
release's modules have to be pushed to the phone again first. If that
also hangs, test the new rails and the display nodes separately.

`provision` reads the release from `$KERNEL_OUT/include/config/kernel.release`;
building only a DTB in `out/` also refreshes that file, so after such a
build point `KERNEL_OUT` at a directory whose release matches the image.

### D2 result (2026-11-18): both panels work

- The two earlier "hangs" were not hangs. With `splash_fb` kept the
  console stayed on screen and showed it: the kernel reached the initramfs,
  but UFS, the USB controller, PCIe and the touch SPI never probed (only
  `sync_state() pending due to` lines), then `no USB device controller
  found` and `no userdata partition`. Cause: L11B (an `nldo515` LDO, 320 mV
  plus 8 mV steps) was set to exactly 1.25 V, which it cannot make; the
  regulator core rejected the constraints and the whole PMIC B regulator
  device failed, taking every rail on it down. 1.256 V fixed it (kernel
  `6a7b5a669`, which also keeps `splash_fb` beside MDSS for the console and
  the early SMMU identity map; msm removes it on takeover).
- With that, msm binds: simpledrm goes, `card1` is display plus GPU
  (`separate_gpu_kms=0` from 0.1.10's helper), `card1-DSI-1` 1224x2992 and
  `card1-DSI-2` 1080x1272 both connected, two backlights
  (`ae94000.dsi.0`, `ae96000.dsi.0`). Logged at probe and not yet looked
  into: `DSI PLL(0/1) lock failed` with WARN traces from the PHY probe, and
  SMMU context faults on stream 0x800 in the splash range.
- At 10 bpc DSC both panels showed noise (the two slices visible, the lock
  screen's structure faintly through it). At 8 bpc, with the panel's own
  DSC register's first byte set to 0x89 (stock 0xab is 10 bpc), both show a
  clean picture: the lock screen on the inner panel and a lock screen on
  the cover panel. Kernel `c5b0faa2d` fixes 8 bpc in the driver. The PPS
  we send agrees with the panel's register on slice height, decode delay,
  scale increments, line offsets and final offset.
- The image: `~/omamobile-kernel/out-leap-display-fb/chain-display-fb2/images/boot-chain.img`
  with the release's modules; the panel module on the phone is the 8 bpc
  build (same release string, built with `KERNELRELEASE`).

### Cover touch and session problems (2026-11-18, open)

- Cover touch: a FocalTech controller on SPI15 (stock `focaltech,fts`,
  Motorola's `focaltech_v3_5.ko`, which is in `vendor_dlkm`, not in the
  factory image's vendor ramdisk). It answers the FT3658's SPI protocol
  with chip ID 0x55, firmware 0x29. Kernel `675a920f2` (driver variant) and
  `dccbc5503` (DT, falling edge as stock: level-low left the line low and
  one report was read in a loop). Report layout, from raw dumps
  (`logs/leap-display-20261118/cover-touch-raw*.txt`, local): byte 1 low
  nibble is the touch count; points are 8 bytes from offset 4 (event and
  X high, X low, ID and Y high, Y low, pressure, area, area, 0x21), in
  display pixels (x 5-1070, y 2-1258 measured).
- In Hyprland (Lua config) `hl.device({ name = "focaltech-cover-touchscreen",
  output = "DSI-2" })` and the Goodix on `DSI-1`; added by hand to the
  owner's `~/.config/hypr/input.lua`, not yet in a package.
- It worked for some minutes after a fresh session (the shell's quick
  settings reacted, though not obviously at the right spots), then
  reported nothing at all: 0 interrupts over 90 s of tapping, panel on or
  off, the line idling high, also after rebinding the driver (which
  power-cycles its rails and pulses reset; the chip still answers its ID).
  Not understood. Candidates: the controller depends on the cover panel's
  power or sync and loses state when the panel is powered off (DPMS off
  powers the panel down now), or it is a flashless part whose firmware
  was still loaded from the last stock boot and is lost at the first power
  cycle (Motorola's module would then carry the firmware).
- Session: about 9 s into a boot, `sddm-helper exited with 9`, session 1
  goes to `closing`, and Hyprland keeps drawing until the first DPMS off,
  after which it cannot light the screens again (`Session inactive`, and
  before that `Cannot commit when a page-flip is awaiting`). The phone's
  clock was set from the computer (1970 to 2026) at about that moment;
  that is the leading suspect, unproven. Recovery: `systemctl stop sddm`,
  `loginctl terminate-user <user>`, `systemctl start sddm`.

### Cover touch survives panel power cycles (2026-11-19)

Motorola publishes the leap module sources (GitHub
`MotorolaMobilityLLC/motorola-kernel-modules`, branches
`android-15-release-v2vl35.42-35-2` and
`android-16-release-w1vls36h.59-55-5-11`); the cover touch driver is
`drivers/input/touchscreen/focaltech_touch_v3_5` (GPL). It is not a
flashless part (`FTS_AUTO_UPGRADE_EN 0`), triggers on the falling edge,
and follows the cover panel through a DRM panel notifier: before blank it
disables the interrupt and sends a sleep command, after unblank it pulses
reset and waits for the controller.

Kernel `5ecb3b432` makes `focaltech_ft3658` a DRM panel follower when the
node has a `panel` link (`2fe255bce` adds `panel = <&cover_panel>`): it
holds the controller in reset with the interrupt off while the panel is
off, and pulses reset and waits for it after the panel is back. Image:
`~/omamobile-kernel/out-leap-display-fb/chain-display-fb5/`. Measured on
2026-11-19 with a fresh session: 6-157 interrupts per second while
swiping, the panels blanked by the idle timer at 03:51:43, woken with the
power key at 03:51:56, and touches reported again from the first second.
The session stayed active through the blank and wake.

Taps landed mirrored in both axes (top left at the bottom right); Hyprland's
per-device `flip_x`/`flip_y` had no effect on a touchscreen, so kernel
`758985b29` sets `touchscreen-inverted-x` and `-y` on the cover touchscreen.
With that, a test overlay (quickshell, one dot per tap, on DSI-2) put the
dot under the finger at the corners and the center (2026-11-19). Hyprland
needs each touchscreen bound to its own panel, in the Lua config:
`hl.device({ name = "goodix-berlin-capacitive-touchscreen", output = "DSI-1" })`
and `hl.device({ name = "focaltech-cover-touchscreen", output = "DSI-2" })`;
with `Auto` both spanned the two-panel layout and inner taps missed too.
That is in the owner's `~/.config/hypr/input.lua` for now and belongs in
the device package. Image: `chain-display-fb6`.

### Session loss at boot: sddm stops its own session (2026-11-19)

With audit rules on `kill`, `tkill`, `tgkill`, `pidfd_send_signal` and
`vhangup` loaded before sddm (a temporary unit,
`/etc/systemd/system/leap-audit-signals.service` on the phone), a failing
boot showed `sddm` itself sending its `sddm-helper` SIGTERM and then
SIGKILL at 9.39 s; nothing else signalled it. Of five boots of the same
display image, two kept their session (one with the audit unit, one with
sddm's Qt debug logging on), so it depends on timing. sddm stops a display
when logind reports its seat unable to do graphics; during the simpledrm
to msm handover udev may process the simpledrm card's removal before
msm's card is tagged for the seat. Clock setting was ruled out.

`omamobile-device-leap` 0.1.12 adds an `ExecStartPre` to sddm
(`/usr/lib/omamobile/leap-wait-display`) that waits for a DSI connector,
no simpledrm card, an idle udev and `CanGraphical=yes` on seat0, for 30 s
at most; on images without the display subsystem it returns at once. It
also ships `/usr/share/omamobile/hypr/device.lua` (each touchscreen bound to
its own panel), loaded by `omamobile-shell` 0.2.127.1's `phone.lua`; the
owner's `input.lua` is back to its original. Both installed on
2026-11-19. Verified the same day: four boots of `chain-display-fb6` in a
row, each with no `sddm-helper exited`, the seat0 session `active` at
about 42 s, and sddm starting at 9.4-10.1 s (after the handover) instead
of about 4 s; before the wait most boots lost their session. The audit
unit is removed.

**Default since 2026-11-19:** `bringup/boot` and `bringup/provision` use
`~/omamobile-kernel/out-leap-display` (release
`7.3.0-rc6-omamobile-push1-g74adcc83924d`): its `chain-leap` image is the
verified `chain-display-fb6` (DTB at kernel `758985b29`), and its modules
tarball was rebuilt with `KERNELRELEASE` pinned so it carries the final
panel and touch modules (the earlier tarball is kept beside it with the
suffix `.20261117`). A later `bin/omamobile kernel` there will take the
kernel tree's newer commit IDs as its release. The simpledrm builds stay
in `~/omamobile-kernel/out`.

With no compositor running, msm's fbdev console drives the inner panel
(photo by the owner, 2026-11-19: the kernel log in full brightness on the
inner panel, cover dark). Blanking the framebuffer powers the panel down,
but console messages (here the firewall's `[UFW BLOCK]` lines at the
default console log level) unblanked it again: an unattended phone with
no session lights its inner panel. Lowered by hand with `dmesg -n 1`; a
quiet console log level (and blanking) belongs in the device package.

`omamobile-device-leap` 0.1.13 does that (2026-12-01, roadmap item 4).
`60-omamobile-leap-console.conf` sets `kernel.printk = 3 4 1 3`, so only
crit, alert and emerg reach the console, and the journal and `dmesg` keep
everything. `omamobile-leap-console-blank.service` sets tty1's blank
timeout to one minute (`CSI 9;1 ]`) before the display manager starts.
Tested on `7.3.0-rc6-omamobile-push1-g74adcc83924d` with the session
stopped (`systemctl stop sddm`, with a 180 s dead-man that starts it
again). The console took the inner panel, and its CRTC went inactive
between 50 and 75 s. Two firewall blocks from the laptop then logged
`[UFW BLOCK]` lines while it was dark, and the CRTC stayed inactive. With
sddm started again, the autologin brought Hyprland back on both panels.
Boot-time text before systemd applies the sysctl is still shown: that needs
`quiet` on stage 2's command line in `chainload/pack`.

Known and left alone: at DSI PHY probe, re-parenting the display clocks
onto the not yet powered DSI PLLs logs `DSI PLL(n) lock failed` with
clock-framework WARNs; the modeset reprograms the PLLs and both panels
work. About ten SMMU context faults on stream 0x800 in the splash range
at boot appear on every image, the simpledrm ones included.

Before 0.1.12 (kept for the record): `sddm-helper` died about 9 s into
most boots of the display images (`crashed (exit code 1)`, then `exited
with 9`), leaving session 1 `closing`, and Hyprland could not light the
panels after the first blank. The audit result above explains it, and the
display wait removes it. If it comes back: `systemctl stop sddm`,
`loginctl terminate-user <user>`, `systemctl start sddm`.

### Next: one panel at a time, by fold state (owner, 2026-11-19)

With both panels lit and both touchscreens live, the cover is sluggish
and touching both at once disrupts input on the inner panel. The owner's
requirement: only one panel on and taking touch at a time. Folded: the
cover panel and its touchscreen, the inner panel off. Unfolded: the inner
panel and its touchscreen, the cover off. Needs the fold (hall) sensor
found in the stock tree and exposed (probably as a lid switch), then the
compositor side: turn the other output off and disable its touchscreen on
each change.

### Fold state: where it lives (2026-11-19)

- `hall_phone_case_detect` (stock DT: interrupt on tlmm 54, supply L1B
  1.8 V, `hall_phone_case.ko` on stock) is a case sensor, not the fold:
  tlmm 54 stayed high through repeated folding, also with L1B held on.
- A snapshot of every GPIO (216 TLMM, 23 LPI TLMM, the PMIC GPIOs) open
  and folded showed no difference.
- Stock's sensor configs (`vendor` partition, `etc/sensors/config/`)
  explain it: the hinge angle (`android.hardware.sensor.hinge_angle`,
  `com.motorola.hardware.sensor.hinge_angle`) comes from Motorola's
  `mot_hinge` algorithm on the sensor DSP, fusing two LSM6DSO IMUs
  (`lsm6dso_0`/`_1`: I3C, bus instance 1, static addresses 0x6a and
  0x6b), one per half; states switch near 30, 70, 90, 110 and 135-140
  degrees. `mot_gpio_flip` has `flip_state_gpio = -1`: no flip GPIO.
  The same directory has `mmc56x3x` (magnetometer), `bmp5` (pressure) and
  Motorola's other DSP sensors.
- So fold state needs the sensor DSP: talk to the ADSP's sensor service
  (QMI, SSC) from Linux, then either request `mot_hinge` or stream both
  accelerometers and compute the angle between their gravity vectors. The
  apps processor cannot drive that I3C bus while the ADSP owns it, and the
  ADSP must keep running for charging. The owner chose this route over a
  manual screen switch (daily use is not the priority).

## Wi-Fi

The chip enumerates as `17cb:110e`, "wcn7860 hw2.0". Three things differ
from the OnePlus 13:

- It refuses linux-firmware's `ath12k/WCN7850/hw2.0/amss.bin` ("Image
  transfer failed", `ERROR_CODE 0xef0e0002`). The phone's own `amss20.bin`
  from `modem_a` (`image/peach/`) loads. `bringup/install-firmware` lays the
  phone's files out under `ath12k/WCN7860/hw2.0/` with the names ath12k
  asks for.
- The TME-Lite request is answered with error 83 using the phone's
  `tmel_peach_20.elf`. ath12k carries on, and the interface came up anyway.
- With `qdss_trace_config_v2.cfg` missing the driver logged "qdss config
  missing" and no interface ever appeared; with the file present `wlp1s0`
  is there about 0.3 s later.

The chip reports board id 0xff, so `board.bin` is the phone's generic
`bdwlan.elf`. The image also holds `bdwlan.elf.leap.epa` and
`regdb.bin.leap`; which of the two the stock software uses on this unit is
not known, and the wrong board data would mean wrong transmit calibration.

Reloading ath12k after a failed start leaves stale MHI devices
(`cannot create duplicate filename .../mhi0_IPCR`): test changes with a
reboot. Motorola's `vdd-wlan-ant-share` LDO (L6K) is kept on in the DTS.

## GPU

Working since 2026-11-15. The cause of the faults described below was
`CONFIG_DMABUF_DEBUG` (default y with `DEBUG_KERNEL`): it hands dma-buf
importers an sg table without pages, and msm maps imported buffers by their
pages. A simpledrm dumb buffer imported for scanout therefore got no GPU
mapping (`mapped=0` of 0xe10000 in a debug build, with the call returning
success). `device/leap/kernel.config` turns the option off. After that the
buffer tests pass through `card0` and `renderD128` with no faults, and
Hyprland runs on the GPU.

What follows is the record of how it failed before that.


With `separate_gpu_kms=1` and the display subsystem disabled, msm binds the
Adreno 830 as a DRM device of its own (`card1`, `renderD128`), loads
`gen80000_sqe.fw`, `gen80000_gmu.bin` and `gen80000_aqe.fw` and reports GMU
firmware v5.1.25. The four firmware files, the Motorola-signed
`gen80000_zap.mbn` among them, are in the phone's `modem_a` partition under
`image/`, not in `vendor`.

The splash buffer's identity map hangs off the simple-framebuffer node
(`iommus` and `memory-region`), since `arm-smmu` preserves no boot mappings
after the kexec and the display stream faults without one.

Two things are still wrong:

- The `[omamobile]` Mesa is built with `gallium-drivers=panfrost,llvmpipe,
  softpipe,zink`: no Freedreno. Hyprland aborted in `initEGL`. Arch Linux
  ARM's `extra/mesa` 26.2.7 (with `vulkan-freedreno`) was installed on the
  phone by hand over a SOCKS tunnel through the laptop.
- With that Mesa, Hyprland started on the GPU and the kernel then logged
  thousands of `WARNING: drivers/iommu/io-pgtable-arm.c:673` from
  `msm_gem_close -> put_iova_spaces -> msm_gem_vma_unmap ->
  msm_iommu_pagetable_unmap` (unmapping an IOVA with no PTE in a
  kernel-managed VM); Hyprland hung in the kernel with a kworker at 100%.
  No frame was confirmed on the panel.

Narrowed since, with two small EGL programs on the phone: rendering into
textures and into GBM buffers the GPU allocated itself works (correct pixels
at 1224x2992, no faults). Rendering into a buffer allocated through the
display device (`gbm` on `card0`, a simpledrm dumb buffer imported into msm,
which is what the compositor's output swapchain is) faults on every write,
and closing that buffer produces the unmap warnings, one backtrace per page:
that flood is what hangs the phone. Why the imported buffer has no PTEs is
not known yet. Next: an msm build with prints in the page-table map path,
and Aquamarine with the GPU as its primary device so the GPU allocates and
simpledrm imports.

The device package no longer blacklists `msm`; the session uses the GPU when
`renderD128` and Mesa's `msm_dri.so` exist, and llvmpipe otherwise
(`/etc/omamobile/leap-gpu.disable` forces llvmpipe).

## Known gaps and open questions

- DPMS off now powers a panel down through msm, but the screen-off current
  with both panels off has not been measured against the 266 mA floor
  (roadmap item 2).
- `bringup/build-aquamarine` records the steps that produced the library on
  the phone on 2026-11-14 (a full container build for the generated sources,
  then the compile on the phone). The script itself has not been run end to
  end.
- After a power cycle the phone starts stock Android, which finds a foreign
  `userdata`. Tried on 2026-12-01 after a plain `systemctl reboot` from
  Linux, unplugged. The unlocked-bootloader warning and the Moto logo
  showed, then the recovery screen offering "Try again" or "Factory data
  reset". It waited there and wiped nothing on its own. Neither option was
  picked. Vol Down + Power reached fastboot, and the default image booted
  Linux with ext4 clean. All six NV partitions, `persist` included, still
  matched `leap-backup-20261130b-nv`: this stock attempt stopped before it
  wrote any of them. So on this phone stock can be used only after `userdata`
  and `metadata` are erased, which loses the Linux root.
- The USB link through a hub was lossy (about 4.5 MB/s, dropped SSH
  sessions). Fastboot transfers were unaffected.
- No `CONTRIBUTING.md` §3.1 entry exists for this phone: no boot partition
  may be written until one is agreed.

## Backups

A read-only copy of every partition except `userdata` and `super`, checked
against SHA-256 sums taken on the phone, is kept outside the repository. It
holds this phone's identity and calibration data and is never committed.

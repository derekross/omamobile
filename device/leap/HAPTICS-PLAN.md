<!-- SPDX-License-Identifier: MIT -->
# leap: haptics through the PMIC's HV haptics block

Status (2026-12-02): **working in the UI** on the haptics test image
(`out-leap-haptics`, Qualcomm's driver plus the DT node), through
`omamobile-device-leap` 0.1.15. Open: the boot-order check, making the
image the default, and the battery-current check. The kernel work will use its own branch,
`omamobile-leap-haptics`, worktree `~/omamobile-kernel/wt-leap-haptics` and
output `~/omamobile-kernel/out-leap-haptics`, on top of `leap` (`758985b29`).
They exist since 2026-12-01; the branch is published on
`lutzlstein/linux-omarchy-mobile`.

## Goalpost (approved 2026-12-01)

A minimal force-feedback input driver for the haptics block of PMIH0108
(stock names it PMIH010x) that plays a constant vibration in direct mode
for a requested time and stops on request. There is no FIFO or pattern
play, no calibration, no SDAM use and no impedance detection. vmax and the
LRA period come from the device tree. The driver never drives above stock's
1900 mV.

Pass:

- `fftest` (or an equivalent `FF_RUMBLE`/`FF_CONSTANT` upload and play)
  buzzes for the requested time and stops when told to, and when the effect
  is erased;
- no PMIC fault, short-circuit or SPMI error appears in the kernel log;
- the programmed vmax reads back at or below 1900 mV;
- the battery current returns to its idle baseline after the buzz.

Shell feedback (button and keyboard taps) is a separate, later task.

## Sources and checked facts

- **Register source.** By the owner's decision (2026-12-01), the register
  map comes from Motorola's GPL kernel release for leap:
  `MotorolaMobilityLLC/kernel-msm`, tags `MMI-W1VLS36H.59-55-5-1` and
  `MMI-W1VLS36H.59-55-5-11`, which bracket the phone's stock build
  `W1VLS36H.59-55-5-10-6`. `drivers/input/misc/qcom-hv-haptics.c`
  (GPL-2.0-only, Qualcomm's downstream driver) is byte-identical in both
  tags (7,340 lines). A private copy is kept under `logs/leap-haptics/`.
  [kernel-msm](https://github.com/MotorolaMobilityLLC/kernel-msm/blob/MMI-W1VLS36H.59-55-5-11/drivers/input/misc/qcom-hv-haptics.c)
- **Stock's node** (stock DTBO overlay `00.dtbo`, under `qcom,pmih010x@7`):
  `qcom,hv-haptics@f000` with `reg = <0xf000 0xf100 0xf200>`, one interrupt
  named `fifo-empty`, `qcom,vmax-mv = <1900>`, `qcom,lra-period-us = <5714>`
  (about 175 Hz), brake mode 1 with pattern `ff 3f 1f`, and drive and brake
  signal shape 1. It also has `qcom,rt-imp-detect`, an SDAM cell
  (`hap_cfg_sdam`) and FIFO effects. Its effects use `wf-vmax-mv` 9000, and
  Motorola's `moto,wf-vmax-mv` is 10000. Our driver uses only the node's
  1900 mV.
- **Linux side.** PMIH0108 is already on Linux's SPMI bus as `0-07`
  (`pmih0108.dtsi`), and its eUSB2 repeater works. Mainline has no driver
  for this block. `pm8xxx-vibrator` covers the older vibrator module only.

## Register map and play sequence (offline)

This is read from the source above. Line numbers refer to it, and the full
table is in the private `logs/leap-haptics/hv-haptics-direct-play.md`.
Offsets are relative to the region named.

- **Regions.** CFG at `0xf000`, PTN at `0xf100`, HBOOST at `0xf200`. Each
  keeps a minor revision at `0x00` and a major at `0x01`, and the CFG and PTN
  majors must match (L781-801). Major 4 is HAP525_HV and major 5 is
  HAP530_HV, which the source notes as PMIH010X (L585). **Expected:
  HAP530_HV.** Runbook step 1 confirms it.
- **vmax.** CFG `0x0d` bit 1 tells HV from MV drivers. The steps are
  50 mV (HV) and 32 mV (MV), and CFG `0x48` takes vmax divided by the step:
  1900 mV is `0x26` on HV (L1572-1590). HAP530 brackets that write. It
  sets headroom `0x67` = `0x0a` (500 mV), sets ZX sync (`0x6f` bit 2),
  clears PTN `0x4a` bit 7 and clears the faults, writes vmax, waits for the
  play status (`0x0b[1:0]`) to settle, then reverses the two bits
  (L1616-1695). The source defaults to 5000 mV when the DT has no value
  (L112). Our driver refuses anything above 1900 mV instead.
- **LRA period.** Open-loop `TLRA` CFG `0x5c`/`0x5d` is the period / 5 µs:
  5714 µs is `0x0476` (L3500-3516). RC clock calibration is set to automatic
  in `0x72[3:2]` (L3853). Stock prefers the bootloader's calibrated period
  when it is within 20% of the DT's. We start with the DT value.
- **Shape and brake.** Sine drive (`0x49` = `0x01`). Closed-loop brake,
  sine (`0x50` = `0x41`). Brake pattern PTN `0x70`-`0x77` =
  `ff 3f 1f 00 00 00 00 00` (L3906-3927).
- **Play (direct).**
  1. Module enable `0x46` = `0x80`.
  2. Set SWR-ignore in `0x4b` bit 4.
  3. The vmax sequence.
  4. Amplitude in PTN `0x26`, 0-255.
  5. Auto-resonance on (`0x63` bit 7).
  6. Clear the faults (`0x66` = `0x17`).
  7. `SPMI_PLAY` `0x4c` = `0x89` (direct source, brake enable, play)
     (L2079-2110).
- **Stop.** `0x4c` = `0x09`, so the hardware plays the brake. Poll `0x0b`
  until idle (about 14 ms), then clear SWR-ignore (L2017-2131). Stock turns
  the module off (`0x46` = 0) after 1 s idle through runtime PM.
- **Left out.** The FIFO and its `fifo-empty` interrupt (direct mode needs
  no interrupt), pattern memory, SDAM and PBS writes, impedance detection
  (it drives a 10 V square wave, L5492) and the ISC thresholds, which
  firmware owns. `FORCE_VREG_RDY` (`0x68`) stays 0. The source has no
  secure-access unlock writes.
- **Open.** Whether Motorola built the RichTap variant, which changes the
  `0x68` handling. What `DRV_WF_FMT` bit 4 means in direct mode. The reset
  values of registers stock never writes (the bootloader may set them). The
  closed-loop brake uses values the bootloader leaves behind; open-loop
  brake (mode 0) is the fallback.

## Step 1: revision read (read-only, low risk, waits for approval)

[`bringup/haptics-probe/`](bringup/haptics-probe) is a module that finds
PMIH0108 by its `qcom,pmih0108` node, checks that it is at SPMI sid 7, and
reads seven bytes through the PMIC's own regmap: the CFG, PTN and HBOOST
revisions and CFG `0x0d`. It prints them and returns `-ENODEV`, so nothing
stays loaded. It writes no register. It was built on holodeck as an external
module against `out-leap-display` with clang r596125 at `W=1`, without
warnings. `checkpatch --strict` is clean, its vermagic is
`7.3.0-rc6-omamobile-push1-g74adcc83924d`, and all eight imported symbols
are in the running kernel's `kallsyms`. The private build is in
`logs/leap-haptics/probe/` (sha256 prefix `79558f84eefa193e`).

On the running default boot, no reboot:

1. Start the kernel log stream to the laptop.
2. Copy the module to tmpfs (`/run/omamobile-leap-hap-probe/`) and check
   its sha256 there.
3. `insmod` it once. It is expected to fail with "No such device".

- **Expect:** seven `leap_hap_probe:` lines, with `cfg rev2` and
  `ptn rev2` equal (5 for HAP530_HV, 4 for HAP525_HV).
- **Pass:** both majors read, equal, and 4 or 5; no SPMI or arbiter error;
  the ADSP, charging and the display unchanged.
- **Stop condition:** any read error or SPMI fault. Write down the address
  and do not retry in this boot.
- **Rollback:** none needed. Nothing stays loaded and no register is
  written. The module taints the kernel, as the watchdog module already
  does on these boots.

### Step 1 result (2026-12-01)

**Passed** on `7.3.0-rc6-omamobile-push1-g74adcc83924d`, boot `c32d3e67`.
CFG and PTN both read minor `0x01` and major `0x05`, so the block is
**HAP530_HV**. CFG `0x0d` reads `0x03`: bit 1 is set, so it is the HV driver
with 50 mV steps, and 1900 mV is `0x26`. HBOOST reads 1.1. There was no SPMI
error, nothing stayed loaded, and the ADSP, charging and Hyprland were
unchanged.

## Step 2: the driver, one buzz at 1000 mV (high risk, waits for approval)

The driver is `drivers/input/misc/qcom-pmih0108-haptics.c` on kernel
branch `omamobile-leap-haptics` (commit `d30bb0d24`, worktree
`~/omamobile-kernel/wt-leap-haptics`), following the register path above.

- **Probe.** It refuses a missing vmax or one above 1900 mV, and any
  revision other than major 5. It writes the RC clock calibration mode, the
  open-loop LRA period, sine drive, the closed-loop brake and FIFO hold off.
  It does not write the enable bit or play.
- **Play.** The play sequence (enable, vmax, brake samples, amplitude,
  auto-resonance, `0x89`) runs from a work item for each `FF_RUMBLE`
  effect.
- **Stop.** `0x09` plays the brake. It then waits for the power interface,
  reads the fault status, and clears the enable bit.

[`bringup/haptics-dev/`](bringup/haptics-dev) creates the platform device
under the PMIC's SPMI device, with the DT node's properties (`vmax_mv`
defaults to 1000), so no DT change or new image is needed. Both modules
were built on holodeck against `out-leap-display` at `W=1` without
warnings. `checkpatch --strict` is clean and the vermagic matches. Every
imported symbol is in the running kernel except `input_ff_create_memless`,
which is the stock module `ff-memless.ko`. Private builds are in
`logs/leap-haptics/drv/`.

On the running default boot:

1. Start the kernel log stream. Copy both modules to tmpfs and check their
   sha256.
2. Run `modprobe ff-memless`, then `insmod qcom-pmih0108-haptics.ko`, then
   `insmod leap_hap_dev.ko vmax_mv=1000`.
   - **Expect:** `HAP530 rev 5, vmax 1000 mV (code 0x14, 50 mV steps),
     LRA 5714 us` and a new input device `pmih0108-haptics`.
3. Check that udev gave it no `FEEDBACKD_TYPE`, so feedbackd will not play
   on it.
4. **Announce, then buzz once:** `ff-rumble --name pmih0108-haptics --ms
   150 --strength 50`.
   - **Pass:** one short buzz felt, then silence. No fault-status warning,
     no "stuck" warning, no SPMI error. The ADSP, charging and the display
     are unchanged.
5. Run `rmmod leap_hap_dev`, then `rmmod qcom_pmih0108_haptics`.

- **Stop condition:** a buzz that doesn't stop, a fault-status or stuck
  warning, an SPMI error, or a lost gauge or SSH.
- **Rollback for a buzz that doesn't stop:** `rmmod leap_hap_dev`. Its
  unbind clears play and the enable bit. If that fails, write `0x00` to
  CFG `0x4c` and `0x46` with a one-off module, or reboot.

### Step 2 result (2026-12-01)

On `7.3.0-rc6-omamobile-push1-g74adcc83924d`, boot `c32d3e67`. The
modules loaded, and the driver reported `HAP530 rev 5, vmax 1000 mV (code
0x14, 50 mV steps), LRA 5714 us`. The input device came up as `event4`, and
udev gave it no `FEEDBACKD_TYPE`. **One 150 ms buzz at 50% strength was
felt by the owner, and it stopped by itself.** There was no SPMI error and no
stuck power interface, and both modules unloaded cleanly. The ADSP, charging
and Hyprland were unchanged.

After the play the fault status read `0x02`: **auto-resonance error**, with
no short circuit and no power-ready fault. That is a stop condition of the
runbook, so the step ended there. Our reading, unproven: auto-resonance did
not lock during a short low-voltage drive, and the drive stayed at the
open-loop period. Stock never reads this register during play, and clears
all faults before each one. Every effect in stock's DT sets
`qcom,wf-auto-res-disable`, although stock's direct play turns
auto-resonance on.

**Next (one change):** the same buzz with auto-resonance off (`0x63` bit 7
cleared) to see whether the fault goes away. If it does, keep it off for
direct play. Either way, count only a short circuit or a power-ready fault
as a stop condition. An auto-resonance error is logged, not fatal.

### Auto-resonance off (2026-12-01)

The driver gained an optional `qcom,auto-res-disable` property, and the
bring-up module a matching `autores_off` parameter. On the same boot,
with `vmax_mv=1000 autores_off=1`, the same 150 ms buzz at 50% left the
fault register clear. There was no SPMI error, the modules unloaded
cleanly, and the ADSP and Hyprland were unchanged. **But the owner felt no
buzz.** With auto-resonance off the drive stays at the open-loop period
from the DT. Stock prefers the bootloader's calibrated period, so ours is
probably off resonance, too weak to feel at 1000 mV. So auto-resonance
stays **on** by default (the driver's default; `qcom,auto-res-disable` only
remains for tests). The error bit of the first test most likely means it
did not fully lock within 150 ms. Only a short circuit or a power-ready
fault counts as a stop condition, and an auto-resonance error is logged.

### USB lost after the tests (2026-12-01)

Some minutes after the auto-resonance-off test, with both modules
unloaded, SSH stopped answering. The gadget had re-enumerated and the phone
no longer answered ARP. After a replug, the laptop could not enumerate it
on either of two ports. The host logged `device descriptor read/64,
error -71` and "not accepting address", while the phone's UDC sat in state
`default`. Linux and the display kept working. A button route to fastboot
(which enumerated fine) and a RAM boot of the default image brought SSH
back at 27 s (boot `71a47503`), with ext4 clean.

The cause is not known. The high-speed link runs through the eUSB2
repeater, which is part of the same PMIC as the haptics block (PMIH0108,
`0xfd00`). The driver writes only the haptics registers (`0xf000`-`0xf1ff`),
and the link failed minutes after the last play. Until it is ruled out,
every later buzz runs under a USB dead-man. The phone also gets a read of
the repeater's registers through the probe path, before and after the play,
and a fresh-SSH check after it.

## Step 3: calibrated period, repeater snapshot, one guarded buzz (waits for approval)

[`bringup/haptics-probe/leap_hap_status.c`](bringup/haptics-probe/leap_hap_status.c)
does two things and then refuses to stay loaded. The private build is in
`logs/leap-haptics/status/` (sha256 prefix `c34ec9e038264121`); `W=1` and
`checkpatch --strict` are clean, and all imported symbols are in the
running kernel.

- **Repeater snapshot (reads only).** The eUSB2 repeater at `0xfd00`:
  status `0x08` (bit 7 `RPTR_OK`), enable `0x46`, the 19.2 MHz clock force
  `0xe8`/`0xed`, and tuning `0x50`-`0x5b`. The offsets are those of
  mainline's `phy-qcom-eusb2-repeater.c`, which drives it as
  `qcom,pm8550b-eusb2-repeater`. Each line carries a `tag=` label.
- **Closed-loop LRA period (`tlra=1`).** As stock does at probe
  (L1281-1430): read the RC clock mode in `0x72[3:2]`, then
  `CAL_TLRA_CL_STS`, `TLRA_CL_ERR_STS` and `LAST_GOOD_TLRA_CL_STS` through
  the status selector (write `0x71`/`0x70`, read `0x09`/`0x0a`). The
  selector is the only register written, and its old value is put back. The
  period is computed with stock's formulas. With auto RC clock calibration
  and auto-resonance done, that is last_good² × 833.333 ps / cal.

On the running boot, with the kernel log streaming:

1. **Status probe:** `insmod leap_hap_status.ko tlra=1 tag=before`.
   - **Expect:** one repeater line with `08=` bit 7 set, then the raw
     calibration values and a period.
   - **Pass:** the values read, and the period is within 20% of 5714 µs
     (stock's rule) or plainly reported.
2. **USB dead-man:** `systemd-run --on-active=120
   /usr/local/bin/reboot-to bootloader`. If fresh SSH fails after the
   buzz, the phone goes to fastboot on its own and is RAM-booted again.
3. **One buzz:** load the driver as in step 2 (`vmax_mv=1000`,
   auto-resonance on), then `ff-rumble --ms 150 --strength 50`. Announce it
   first.
4. **Snapshot after:** unload the modules, then `insmod leap_hap_status.ko
   tag=after`. Check fresh SSH a few times over two minutes, then stop the
   dead-man.

- **Pass:** felt, no short-circuit or power fault, the repeater lines equal
  before and after, and fresh SSH all through.
- **Stop condition:** a changed repeater status, lost SSH (the dead-man
  takes over), or a short-circuit or power fault.

If the period differs from 5714 µs, the driver change (write the
calibrated period, as stock does) is a separate step.

### Step 3 result (2026-12-01)

**Passed** on `7.3.0-rc6-omamobile-push1-g74adcc83924d`, boot `71a47503`.

- **Before.** The repeater read `08=80` (`RPTR_OK`), `46=80`, `e8=00`,
  `ed=00`, and tuning `50`-`5b` = `00 08 01 04 03 02 00 05 02 03 01 02`.
  The calibration status showed RC clock mode 1 (auto) with auto-resonance
  calibration done: `CAL_TLRA_CL` `0x6bf`, `TLRA_CL_ERR` `0x6a0`,
  `LAST_GOOD` `0xd6e`, `TLRA_OL` `0x476` (5710 µs). That gives a
  **closed-loop period of 5703 µs**, 0.2% from the DT's 5714 µs, so the
  DT period is right. A wrong period does not explain the unfelt buzz with
  auto-resonance off.
- **The buzz.** Under a USB dead-man (150 s, to fastboot): the driver at
  1000 mV with auto-resonance on, then one 150 ms buzz at 50%. **The
  owner felt it.** The fault status was `0x02` (auto-resonance error only),
  as in the first test. There was no SPMI error or kernel fault.
- **After.** The repeater registers were identical to before. Fresh SSH
  answered at 30, 60 and 90 s, then the dead-man was stopped. The ADSP and
  Hyprland were unchanged.

So the play does not disturb the repeater, and the USB loss earlier that
evening stays unexplained. It came minutes after the last play, with
several replugs and re-enumerations that day. The dead-man and the
repeater snapshot stay in every haptics step until a few more plays have
passed cleanly.

### Step 4: stock's 1900 mV (2026-12-01)

**Passed**, on the same boot under the same guards. The driver reported
`vmax 1900 mV (code 0x26, 50 mV steps)`, and one 150 ms buzz at 50% was
**felt by the owner ("good")**. The fault status was `0x02` (auto-resonance
only). The repeater registers were identical before and after, and fresh SSH
answered at 30, 60 and 90 s. There was no SPMI error or kernel fault, and
the ADSP and Hyprland were unchanged.

**Goalpost:** a requested buzz plays for its time and stops (felt twice),
with no short-circuit, power or SPMI fault, and vmax at stock's 1900 mV.
That is met for the bring-up path. Not yet measured: the battery current
back to its idle baseline after a buzz.

**Next:** the DT binding (`qcom,pmih0108-haptics`) and a disabled node in
`pmih0108.dtsi`, enabled with stock's values on leap. Then the module in the
device package's image, and a udev tag (`FEEDBACKD_TYPE=vibra`) so
feedbackd plays the shell's haptic feedback through it. The auto-resonance
error bit after short plays is to be watched: logged, not fatal.

## Switch to Qualcomm's driver (2026-12-01)

The kernel tree already carries Qualcomm's binding for this block,
`input/qcom,spmi-haptics.yaml` (Fenglin Wu, `oss.qualcomm.com`). Its driver
was posted as "input: misc: Add an initial driver for haptics inside Qcom
PMIH010x PMIC", v1 in June 2026 to v7 on 2026-08-28, and is not merged
yet. The driver is `qcom-spmi-haptics.c`, 1,251 lines. It does direct play
for `FF_CONSTANT` and FIFO playback for `FF_PERIODIC` (`FF_CUSTOM`,
`FF_SINE`); `FF_RUMBLE` reaches it as a periodic sine through the input
core. [v7](https://ratatoskr.run/lkml/2026/08/17474171/t) The owner chose
it over ours (2026-12-01).

Kernel branch `omamobile-leap-haptics` (worktree `wt-leap-haptics`), on
`leap` `758985b29`:

- `218c0081b` is v7's driver patch, authored by Fenglin Wu. The mirror
  redacts addresses, so his address comes from the binding's maintainer
  entry. v5's PMIC-binding patch, applied by then, was already in the tree,
  and v7's binding schema equals the tree's.
- `7f1f1ecda` adds the node to `pmih0108.dtsi`, per the binding and
  disabled. Leap enables it with 1900000 µV and 5710 µs. The binding takes
  only multiples of 5, and 5710 is what the bootloader leaves in
  `TLRA_OL`, within 0.2% of the calibrated 5703 µs.
- `dtbs_check` raises nothing new, `W=1` is clean for the driver, and
  checkpatch is clean for the DT diff. dtschema 2026.9 runs in a throwaway
  copy of the build container.
- Our own driver stays on `omamobile-leap-haptics-own` (`fbc313b32`) for
  reference. The bring-up probes in `bringup/haptics-probe/` stay useful
  with either driver.

**Next:**

1. Build the kernel and modules into `out-leap-haptics`, and pack a chain
   image.
2. Blacklist `qcom-spmi-haptics` for the first boot, so the new DT is the
   only change.
3. RAM boot, then load the driver by hand under the same guards as step 3,
   and play `FF_CONSTANT` and `FF_RUMBLE`.
4. Add the udev tag for feedbackd.

## Step 5: the new image, then Qualcomm's driver by hand (waits for approval)

Built on holodeck from `wt-leap-haptics` (`7f1f1ecda`) into
`out-leap-haptics`, release `7.3.0-rc6-omamobile-push1-g7f1f1ecdad64`,
with `CONFIG_INPUT_QCOM_SPMI_HAPTICS=m` from `device/leap/kernel.config`.
The DTB has `haptics@f000` set `okay`, with 1900000 µV and 5710 µs.

- **Initramfs.** The initramfs built that night from the current tree came
  with `etc/omamobile-ufs-rw-slot` (`running`). With it, the guard maps the
  allowlist's `boot_b` to the slot the phone runs from. Leap runs stock's
  bootloader on slot A, so that would make **stock's `boot_a` writable**.
  The image was repacked with the initramfs the phone already runs, from
  `out-leap-display`, byte-identical and without kernel modules. The new
  one is kept aside as `initramfs-activeslot-NOT-FOR-LEAP.cpio.lz4`. See
  NOTES for the fix.
- **Artifacts** (on the laptop and on holodeck):
  `out-leap-haptics/chain-leap/images/boot-chain.img` (sha256 prefix
  `d065e0b933e09478`) and
  `modules-7.3.0-rc6-omamobile-push1-g7f1f1ecdad64.tar.zst`
  (`ab8f2665a29f6b17`).

Runbook:

1. **Modules.** Install the tarball into its own new release folder on the
   phone. The running kernel's folder is untouched.
2. **Blacklist for the first boot.** Write
   `/etc/modprobe.d/omamobile-leap-haptics-bringup.conf` with `blacklist
   qcom_spmi_haptics`, so the DT node is the only new thing at boot.
3. **Trial boot.** Run `bringup/trial-boot.sh` with the new image, then
   `trial-check.sh`.
   - **Expect:** SSH within 150 s, and `/proc/device-tree/.../haptics@f000`
     present with status `okay`. The driver is not loaded, and there is no
     new kernel error.
   - **Stop condition:** the phone returns to fastboot or loses SSH. Then
     RAM-boot the default image again.
4. **Guarded play.** Take a status-probe snapshot (rebuilt for the new
   release) and arm the USB dead-man. Then `modprobe qcom_spmi_haptics` by
   hand, check the input device, and play one `ff-rumble` buzz (150 ms,
   50%), announced first. Take the after snapshot and check fresh SSH for
   90 s.
   - **Pass:** felt, no fault, the repeater unchanged.
5. **Afterwards.** Remove the bringup blacklist once the driver is in the
   device package together with the feedbackd tag.

### Step 5, items 1-3 (2026-12-02)

- **Modules.** They went to `/usr/lib/modules/7.3.0-rc6-omamobile-push1-g7f1f1ecdad64`
  through `bin/omamobile modules-push`, and the running kernel's folder was
  untouched. The bring-up blacklist file is in place.
- **First trial boot.** SSH came up at 25 s. The health check that stops
  the trial dead-man was interrupted, so the dead-man returned the phone to
  fastboot after about 90 s, as designed.
- **Second boot** (boot `9e3caf28`, no trial marker left).
  `7.3.0-rc6-omamobile-push1-g7f1f1ecdad64` is up, with the ADSP, Hyprland
  and the guard. Only `userdata` is writable, and there is no oops. The
  node reads `pmic@7/haptics@f000`, status `okay`, compatible
  `qcom,pmih0108-haptics qcom,spmi-haptics`, 1900000 µV and 5710 µs. The
  platform device exists and no driver is bound, as the blacklist intends.
  The leftover trial marker was cleared.

### Step 5, item 4: Qualcomm's driver plays (2026-12-02)

**Passed** on `7.3.0-rc6-omamobile-push1-g7f1f1ecdad64`, boot `9e3caf28`.

- **Before.** The repeater was unchanged from earlier boots. The
  bootloader's calibration was not done this boot (`auto_res_done 0`;
  stock's formula then gives 2976 µs from `TLRA_CL_ERR`), against `done`
  and 5703 µs on boot `71a47503`. `LAST_GOOD` (`0xd6e`) and `TLRA_OL`
  (5710 µs) are the same on both boots. So the calibration result varies
  from boot to boot, and the DT's 5710 µs is the steady value.
- **The play.** Under the USB dead-man: `modprobe qcom_spmi_haptics` gave
  input `qcom-spmi-haptics` (event4) with no feedbackd tag. One `ff-rumble`
  150 ms at 50% (`FF_RUMBLE`, which reaches the driver as a periodic sine)
  was **felt as one buzz, "more like the stock razr buzz" than our own
  driver's**. There was no driver error or SPMI error. The driver unloaded
  cleanly.
- **After.** The repeater was identical. Fresh SSH answered at 30, 60 and
  90 s, then the dead-man was stopped. The ADSP and Hyprland were
  unchanged. The 3.5 s boot warnings are the known clock-framework ones at
  DSI PLL probe.

**Next:** the driver autoloads (remove the bring-up blacklist), the device
package gets a udev rule with `FEEDBACKD_TYPE=vibra` for
`qcom-spmi-haptics`, and the haptics image becomes the default RAM image
once a normal day on it has passed. A battery-current check after a buzz is
still open.

### feedbackd (2026-12-02)

- **0.1.14.** A udev rule tags `qcom-spmi-haptics` with
  `FEEDBACKD_TYPE=vibra` and `uaccess`, and starts the rescan service
  (raven's), which stops a running feedbackd when the motor appears. The
  bring-up blacklist was removed, so the driver autoloads from the DT. With
  the driver loaded by hand, udev tagged the device, the rescan ran, and
  feedbackd restarted on the next event.
- **The default theme's taps** (`button-pressed`, `key-pressed`: a 0.2
  pattern for 7 ms, about one LRA period) were not felt. Its 150 ms
  `message-new-instant` was.
- **0.1.15.** It adds `/usr/share/feedbackd/themes/motorola,leap.json`,
  which feedbackd picks by the DT compatible and which inherits `default`.
  Presses are 0.8 for 25 ms, releases a 20 ms rumble. The owner: "feels
  good for now".

**Roadmap item 3 is done on the test image.** Left:

1. On the next reboot, check that the driver autoloads, the rescan runs
   and the UI taps work without manual steps.
2. Make `out-leap-haptics` the default RAM image after a normal day on it.
   Its initramfs is the old one. The current tree's initramfs is fine for
   leap now that `UFS_RW="userdata"`.
3. The battery current after a buzz.
4. Pushed on 2026-12-02: `leap` and `omamobile-leap-haptics` are on
   [lutzlstein/linux-omarchy-mobile](https://github.com/lutzlstein/linux-omarchy-mobile/tree/omamobile-leap-haptics).

### Battery current and boot order (2026-12-02)

- **Battery current.** On the charger at 100%, `current_now` read the same
  range in 5 s before one 150 ms buzz (felt) and in 10 s after it, about
  −100 to −220 mA as it usually wanders. There was no lasting step, so no
  sign that the block keeps drawing after play. A precise idle figure needs
  a cable-out run, as `power-ab` does.
- **Boot order.** A trial boot of `out-leap-haptics` (SSH at 27 s, healthy,
  dead-man stopped) needed no manual step:
  1. The driver autoloaded from the DT at 3.6 s (`event0`), tagged
     `FEEDBACKD_TYPE=vibra`.
  2. The rescan ran at 9.6 s.
  3. feedbackd started with the session at about 10.9 s and found the
     motor.

  `fbcli -E key-pressed` was felt, and the on-screen keyboard's taps "feel
  good" (owner).

`out-leap-haptics` became the default RAM image on 2026-12-02 (owner's
go): `bringup/boot` and `bringup/provision` default to it.

## Runbook (later steps, not written yet)

Planned order, one step per boot where a step loads something new:

1. **Read-only.** Read the block's revision registers through a
   kernel-side path, not a whole-map debugfs dump, and confirm the hardware
   version.
2. **One short buzz at about 1000 mV** with the module loaded by hand. The
   node stays `disabled` in the base DT and is enabled by an overlay in
   `device/leap/overlays/`, and the module is not autoloaded. Announce the
   buzz first: it is felt in the hand.
3. **The same buzz at stock's 1900 mV.**

Each step gets Expect/Pass, a stop condition, a rollback and a risk level
before it runs.

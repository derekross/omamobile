<!-- SPDX-License-Identifier: MIT -->
# Motorola razr ultra 2025 / razr 60 ultra (leap, XT2551)

Status (2026-11-14): Arch Linux ARM / Omarchy Mobile runs on one XT2551-1
(`retus`, SM8750) from the `userdata` partition, with the kernel started from
RAM by `fastboot boot` on every boot. Nothing is written to a boot partition.
The inner display (through the bootloader's buffer), touch, UFS, USB
networking and SSH work. There is no GPU, Wi-Fi, sound, modem, cover screen,
camera or suspend support, and no untethered boot.

Kernel: [`mrlund/linux-omarchy-mobile` tag `dodge-v3-20261101`][dodge] (the
OnePlus 13 SM8750 series) plus `arch/arm64/boot/dts/qcom/sm8750-motorola-leap.dts`
on a local branch. Userspace: `device/leap/` and `packages/omamobile-device-leap`.

[dodge]: https://github.com/mrlund/linux-omarchy-mobile/tree/dodge-v3-20261101

## Feature matrix (phone-verified 2026-11-14)

| Block | Status | Notes |
| --- | --- | --- |
| Boot | WIP | RAM-only `fastboot boot` of the kexec chain image (`chainload/pack`); no slot-B install |
| Storage | testing | UFS, 6 LUNs, 121 partitions; guard leaves only `userdata` (sde36) writable |
| Display | WIP | simpledrm on the bootloader's buffer, 1224x2992, inner panel only; no DPMS, brightness or cover screen |
| GPU | testing | Adreno 830 (Freedreno, GLES 3.2) as a separate DRM device beside simpledrm; Hyprland renders on it; needs a Mesa with Freedreno; Vulkan untested |
| Touch | testing | Goodix GT9916P on SPI4, mainline `goodix,gt9916`; lock-screen PIN pad and home screen used by hand |
| Buttons | testing | power and volume-down through the PMK8550 PON; volume-up not wired |
| USB net | testing | CDC NCM + ACM, USB 2.0 device mode only; SSH at 172.16.42.1 |
| Reboot to bootloader | testing | `reboot-to bootloader` through the PMK8550 SDAM reboot reason |
| Wi-Fi | testing | WCN7860 ("peach") on PCIe 0, ath12k; `wlp1s0` scans 2.4 and 5 GHz; association not tried yet |
| Battery | testing | gauge and charging through the ADSP (`qcom_battmgr`); 3.2 A on a wall charger |
| Thermal | testing | passive trips at 70 and 90 C on every CPU and GPU sensor; an 8-thread load holds at 68-71 C |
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

- Idle turns the display off in the compositor only; the panel stays lit
  with a black frame.
- `bringup/build-aquamarine` records the steps that produced the library on
  the phone on 2026-11-14 (a full container build for the generated sources,
  then the compile on the phone). The script itself has not been run end to
  end.
- After a power cycle the phone starts stock Android, which finds a foreign
  `userdata`. What it does then (prompt or silent factory reset) has not been
  tried.
- The USB link through a hub was lossy (about 4.5 MB/s, dropped SSH
  sessions). Fastboot transfers were unaffected.
- No `CONTRIBUTING.md` §3.1 entry exists for this phone: no boot partition
  may be written until one is agreed.

## Backups

A read-only copy of every partition except `userdata` and `super`, checked
against SHA-256 sums taken on the phone, is kept outside the repository. It
holds this phone's identity and calibration data and is never committed.

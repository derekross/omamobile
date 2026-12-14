# VIDEO-DECODE-PLAN.md — gs201 MFC hardware video decode

Status: working, enabled opt-in (off by default). Kernel `linux-omamobile` (`$KERNEL_DIR`), built into
`$KERNEL_OUT`. Goal: hardware H.264/HEVC/VP9 decode through the gs201 MFC so
the browser stops falling back to software decode (`vaInitialize failed` in
Brave/Chromium is the symptom of no HW decode path).

## Facts

- The SoC has a Samsung MFC **v15.6** video codec at `0x1c8d0000`
  (`google,gs201-mfc`). Node is in `gs201.dtsi` as `video-codec@1c8d0000`,
  `status = "disabled"`.
- The in-tree `s5p-mfc` driver already matches `google,gs201-mfc`
  (`mfc_drvdata_v15`, `drivers/media/platform/samsung/s5p-mfc/s5p_mfc.c`) and
  loads firmware `s5p-mfc-v15.fw`. Decode format tables carry `MFC_V15_BIT`.
  Built as a module (`CONFIG_VIDEO_SAMSUNG_S5P_MFC=m`).
- Firmware: Google's `vendor/firmware/mfc_fw.bin` (v0x44250122, 720072 B) is
  staged as `/lib/firmware/s5p-mfc-v15.fw` (extract-vendor-firmware maps it).
  **Vendor blob — never commit it.**
- `/dev/video0..3` are the camera (`gs201-csis-wdma0`), not a decoder; there
  is no decoder node until the MFC is enabled.
- The sibling **panther** (Pixel 7, same gs201) already carries the proven
  `mfc_pool` + `&mfc { memory-region }`. This plan mirrors it for cheetah.

## Why enabling it is memory-safe (bypassed SysMMU)

The MFC's two System MMUs (`0x1c870000`, `0x1c8a0000`) are left in bypass, so
the block sees **physical** addresses. For v15 the driver calls
`dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32))` and
`vb2_dma_contig_set_max_seg_size(dev, DMA_BIT_MASK(32))` — the DMA API itself
forces the firmware and every buffer **below 4 GiB**. So the worst case of a
bad bring-up is a graceful `-ENOMEM`/probe failure (no `/dev/video`, software
decode continues), not a stray DMA into the kernel. A dedicated reserved pool
below 4 GiB (`mfc_pool`, 256 MiB) guarantees the one 64 MiB contiguous
preallocation (`MFC_MEM_SIZE_V15`) plus 4K frame buffers succeed.

## Changes (done, offline)

- `gs201-cheetah.dts`: add `mfc_pool` (`shared-dma-pool`, reusable, 256 MiB,
  `alloc-ranges <0x0 0x80000000 0x80000000>`, two-cell alignment) and
  `&mfc { memory-region = <&mfc_pool>; }`. Node stays disabled → inert until
  the overlay.
- `device/cheetah/overlays/mfc-test.dtso`: flips the node `status = "okay"`.
- `device/cheetah/device.conf`: unchanged — `mfc-test` is **not** in the
  default `DTB_OVERLAYS`. An owner who accepts the bypassed-SysMMU exposure
  (see NOTES.md) adds `mfc-test` to their own `DTB_OVERLAYS` to enable it.
- Phone: `/lib/firmware/s5p-mfc-v15.fw` staged; `s5p_mfc` blacklisted
  (`/etc/modprobe.d/omamobile-mfc-bringup.conf`) so it can't auto-probe at
  boot — loaded by hand under a log stream.

## Gated runbook (human approves each step)

0. (read-only) Build images: `bin/omamobile images`. Pass: a
   `cheetah-overlaid.dtb` is produced and `fdtoverlay` reports no error.
1. **FLASH + REBOOT (risk: medium).** `systemctl stop omamobile-modem` on the
   phone, then `bin/omamobile push`. Expect: phone reboots into slot B and
   answers SSH. Stop condition: no SSH in ~90 s → fastboot by buttons, revert
   (below). This is the gated step; the maintainer runs/approves it.
2. (read-only) Confirm the node is enabled and nothing bound at boot:
   `tr -d '\0' < /proc/device-tree/soc@0/video-codec@1c8d0000/status` → `okay`;
   `dmesg | grep -i mfc` quiet; `lsmod | grep s5p_mfc` empty (blacklisted).
   Confirm the pool: `dmesg | grep -i 'mfc-pool\|reserved'`.
3. **Load the driver under a log stream (risk: low-medium).** Stream kmsg to
   the laptop first, then `modprobe s5p_mfc`. Pass: `dmesg` shows
   `preallocated 64 MiB`, the firmware loads, and a decoder appears
   (`/dev/videoN` whose `v4l2-ctl -d N --info` shows codec M2M + `V4L2_CAP`).
   Stop: an abort/hang or `failed to preallocate` → `rmmod s5p_mfc`, record.
4. (read-only) Decode smoke test: `v4l2-ctl -d <dec> --list-formats-out`
   lists H264/HEVC/VP9; decode a short clip via GStreamer `v4l2slh264dec` or
   ffmpeg `h264_v4l2m2m` to raw and check frames.
5. **Userspace wiring (risk: low).** Point Chromium/Brave at the V4L2
   stateful decoder (`--enable-features=V4L2FlatStatefulVideoDecoder` or the
   V4L2 VDA; or a `v4l2_request`/libva path), verify `chrome://gpu` shows
   hardware video decode and YouTube decodes in HW (no `vaInitialize failed`).

## Rollback

- Drop `mfc-test` from `DTB_OVERLAYS`, rebuild, re-`push` (node disabled again).
- Or leave it: with `s5p_mfc` blacklisted the enabled node is inert.
- `rmmod s5p_mfc` unbinds live. Remove `/etc/modprobe.d/omamobile-mfc-bringup.conf`
  and the staged firmware to fully revert.

## Promotion

When proven: enable the node in `gs201-cheetah.dts` (drop the overlay from the
list), move `s5p_mfc` loading into a start script / drop the blacklist, and
record results here with the date and `uname -r`.

<!-- SPDX-License-Identifier: MIT -->
# Samsung Galaxy A52 4G (`a52q`, `SM-A525F/DS`) Bring-Up Notes

> **Warning for the next owner:** Unlocking the bootloader and flashing a custom `BOOT` image on Samsung Galaxy A52 (`SM-A525F`) **permanently blows Samsung's Knox e-fuse** (`0x1`). Samsung Pay, Secure Folder, and Knox-dependent features cannot be restored even if stock firmware is flashed back later. Always take a full read-only backup of all non-`userdata` / non-`super` UFS partitions off-device before writing anything.

Newest first. All `[V]` entries were observed on real `SM-A525F/DS` (`a52qnseea`, stock Android 14 / One UI 6 bootloader) hardware running mainline kernel `6.14.7-sm7125+` (`sm7125-mainline/linux` tag `sm7125-6.14.7-r2`) and Arch Linux ARM (`aarch64`).

---

## 2026-12-17 (Update 3) — Whole-Disk `sda` Lockdown, Hardware QMI-LOC GNSS, and 12 MP Camera (`s5k3l6xx`)

*All work below stayed strictly inside `userdata` (nested `/boot` + `/`) — no Android/UFS partitions were written.*

### 1. Whole-Disk LUN 0 (`/dev/sda`) Lockdown `[V]`

- Updated `/etc/initcpio/hooks/a52-subparts` to remove the main LUN whole-disk node (`rm -f /dev/sda`) immediately after `losetup` attaches `userdata`, and rebuilt `/boot/initramfs-sm7125.img`.
- Installed `/etc/udev/rules.d/10-omamobile-storage.rules` (matching `omamobile-device-r8q` / `cheetah`):
  - `SUBSYSTEM=="block", KERNEL=="sda", MODE="0000", ENV{UDISKS_IGNORE}="1"`
  - `SUBSYSTEM=="block", KERNEL=="sd[a-f][0-9]*", ENV{ID_PART_ENTRY_NAME}!="userdata", ENV{UDISKS_IGNORE}="1"`
- Verified `/dev/sda` has permissions `b---------` (`0000`) and `UDISKS_IGNORE=1`.

### 2. Rear 12 MP Ultrawide Camera (`s2mpb03` + `s5k3l6xx`) `[V]`

- Mainline `6.14.7-sm7125+` already builds `camcc-sc7180`, `qcom-camss` (`qcom,sc7180-camss`), and `i2c-qcom-cci`. Added a clean `regmap` regulator module (`s2mpb03.ko`) for Samsung's 7-LDO camera sub-PMIC on `i2c-gpio` (`tlmm` GPIO 25 SDA / GPIO 26 SCL, addr `0x56`, detected `id=0x02`), ported `s5k3l6xx.ko` from `derekross/linux-omamobile` (with `devm_clk_get` for 6.14) + `v4l2-cci.ko`, and wired `&camss` `port@3` + `&cci0_i2c1` (`camera@2d`) in `sm7125-samsung-a52q.dts` (`CAM_CC_MCLK2_CLK` 19.2 MHz on GPIO 15, `TITAN_TOP_GDSC`, reset GPIO 29, AVDD GPIO 65, VIO `s2mpb03-ldo3`).
- **`MIPI_SEL` finding (GPIO 66):** Rear Ultrawide and Rear Macro share `csiphy3` via a MIPI switch on `tlmm` GPIO 66. Driving GPIO 66 **LOW** routes `s5k3l6xx` to `csiphy3` (HIGH yields 0 frames).
- **Orientation & SoftISP:** `rotation = <270>` + `orientation = <1>` confirmed upright in `omacam` (`rotation = <90>` was upside down, matching `r8q`). Installed `/etc/udev/rules.d/70-omamobile-dma-heap.rules`, `LIBCAMERA_SOFTISP_MODE=cpu`, and `~/.config/omacam/lenses.toml` (`4200×3120` preview & still).
- Verified `s5k3l6xx 21-002d: identified Samsung S5K3L6 (id 0x30c6 rev 0xb0)`, `cam -l` lists `/base/soc@0/cci@ac4a000/i2c-bus@1/camera@2d`, `cam -c 1 -s width=4200,height=3120 --capture=5` streams debayered frames at **~20 fps**, and live viewfinder confirmed upright in `omacam`.

### 3. Hardware GNSS (Qualcomm QMI-LOC over QRTR) & GeoClue `[V]`

- `qrtr-lookup` exposed the modem's QMI Location service (`Service 16`, version 2, node 0) with no vendor chroot needed.
- **Unlock finding:** `QMI_LOC_START_REQ` initially failed with `QMI protocol error (46): GeneralError` until `engine-lock` was set to `none` (`--loc-set-engine-lock=none`, `standalone` operation mode, UTC time injection, NMEA types `gga|rmc|gsa|gsv`). Once unlocked, `qmicli` / native `libqmi`+`libqrtr` GI reported **34 GNSS satellites** and streamed live `$GPGGA`/`$GPRMC`/`$GPGSA`/`$GPGSV` NMEA sentences.
- **RAM-only NV note:** Although the modem normally stores `engine-lock` in its own NV, `rmtfs -r` keeps all modem EFS writes in RAM and the UFS storage guard keeps `modemst1`, `modemst2`, `fsc`, and `fsg` read-only — so nothing is written to flash and the lock resets on every reboot. The on-demand bridge re-applies `set_engine_lock(NONE)` at every start, which keeps the zero-flash-write record exact (and means `rmtfs` must stay on `-r`).
- Wired an on-demand socket-activated `libqmi`+`libqrtr` Python bridge (`omamobile-gnss-nmea.socket` → `/run/omamobile-gnss/nmea.sock`, stopping QMI-LOC cleanly 5 s after idle), installed `libnotify` (which fixed the previously failing GeoClue demo agent), configured GeoClue BeaconDB + allow-list, and exposed an `omamobile-gnss` CLI + polkit rule for the Quick Settings Location tile.

### 4. Wallpaper Probe & Memory Stability (`imagemagick` + `zram`) `[V]`

- `omarchy-shell`'s `Background.qml` invokes `magick identify` on boot to probe wallpaper dimensions; installing `imagemagick` fixed missing wallpapers after reboot.
- Enabled `zram-generator` (`zram-size = ram / 2`, `compression-algorithm = zstd`, `2.7 GiB` compressed swap) matching `omamobile-device-r8q`.

---

## 2026-12-15 (Update 2) — UFS Storage Guard, Full Partition Backup, Way Back, and `omamobile-shell`

### 1. UFS Storage Guard (`blockdev --setro`) and Unmounted `persist` `[V]`

- Updated the `a52-subparts` `mkinitcpio` hook (`/etc/initcpio/hooks/a52-subparts`, installed with `add_binary blockdev` and `/etc/mkinitcpio.conf.d/zzz-a52q.conf` so `omarchy-settings` drop-ins do not override `HOOKS`) to run `blockdev --setro` on **every UFS partition except `userdata`** (75 partitions across LUNs `sda`–`sdf`, including `efs`, `sec_efs`, `persist`, `modemst1`, `modemst2`, `fsc`, `fsg`, `param`, `steady`, `super`, `boot`, `dtbo`, `vbmeta`) and on every non-`userdata` whole LUN (`sdb`–`sdf`), **before** attaching the `userdata` loop device or mounting any filesystem.
- Removed `persist` from `FW_PARTITIONS` in `/usr/bin/msm-firmware-loader.sh` so `persist` is never mounted (avoiding any ext4 journal replay). Verified `/run/msm-firmware-loader/mnt/` contains only `apnhlos`, `bluetooth`, `dsp`, `modem`, and `vendor` (none writable).
- Rebuilt `/boot/initramfs-sm7125.img`, rebooted cleanly, and verified with `tools/phone-smoke --here`:
  - `storage guard (required)`: **`ok` (`76 partitions; only userdata writable`)**
  - `session (required)`: **`ok` (`Hyprland and the Omarchy shell running`)**
  - `lock`: **`ok` (`PAM file present`)**
  - `Wi-Fi`: **`ok` (`wld0 on ath10k_snoc, link up`)**
  - `Bluetooth`: **`ok` (`hci0, powered true`)**
  - `display` / `GPU` / `touch` / `buttons` / `battery` / `sound cards` / `USB gadget` / `thermal`: all **`ok`**.

### 2. Full `omamobile-shell` Phone UI (`0.2.180-1`) and `omarchy` (`4.5.0-3`) `[V]`

- Installed `omamobile/omarchy` (`4.5.0-3`), `omamobile/omarchy-settings` (`4.5.0-3`), `omamobile/hyprland` (`0.57.0-3.7`), `omamobile-omarchy` (`0.1.62-1`, all 38 touch patches applied cleanly + `/etc/pam.d/omarchy-lock-password`), `omamobile-shell` (`0.2.180-1`), `omamobile-owl-widgets` (`0.1.3-1`), `omamobile-apps` (`0.2.4-1`), `uwsm`, and `sddm` (autologin to `/usr/local/share/wayland-sessions/omarchy.desktop`).
- Installed `qt6-imageformats` (`6.12.1-1`) so Quickshell decodes `.webp` Omarchy wallpapers cleanly (without it, `omarchy-background` renders black on `.webp` wallpapers).
- Raising the Adreno 618 `devfreq` floor (`5000000.gpu/min_freq` from `180 MHz` to `430 MHz`) noticeably reduced gesture jitter at `90 Hz`; both `1080×2400 @ 90 Hz` and `1080×2400 @ 60 Hz` modes switch cleanly via `~/.config/hypr/monitors.lua`.

### 3. Read-Only Partition Backup (Off-GitHub) `[V]`

- Backed up all **74 UFS partitions** across all 6 LUNs (`sda`–`sdf`) excluding `userdata` (`sda31`) and `super` (`sda25`) — including `efs`, `sec_efs`, `persist`, `modemst1`, `modemst2`, `fsc`, `fsg`, `param`, `steady`, `xbl`, `abl`, `tz`, `modem`, `dsp`, `apnhlos`, `recovery`, `vbmeta`, `boot`, `dtbo` — to local private storage (`3.1 GiB`, mode `0700` dir / `0400` files, kept off GitHub).
- Every partition was set read-only (`blockdev --setro`) prior to reading and verified 100% by comparing `sha256sum` computed on the phone against `sha256sum` computed on the host (`diff -u SHA256SUMS.phone SHA256SUMS.local` empty across all 74 files).

### 4. Write Ledger (All Partitions Written So Far) `[V]`

Every write performed on this `SM-A525F/DS` (`<serial>`) on `2026-12-15`:

| Date (UTC) | Partition | Tool & Command | Image Source / Provenance |
| --- | --- | --- | --- |
| 2026-12-15 | `VBMETA` (`sde20`) | `heimdall flash --resume --VBMETA vbmeta-lineage.img --DTBO emptyDTBO.img --BOOT u-boot-a52q.img` (Heimdall `v2.2.2`, Download Mode) | Official LineageOS 24.0 `a52q` build `20261214` `vbmeta.img` (`8,192` B, AVB `flags=3`) |
| 2026-12-15 | `DTBO` (`sda21`) | Same `heimdall flash` invocation above | `map220v/postmarket_samsung_a72q` release `dtbo` `emptyDTBO.img` (`25,165,824` B = `6144` × `4096` B, verified against device PIT `DTBO` block count `6144`) |
| 2026-12-15 | `BOOT` (`sda19`) | Same `heimdall flash` invocation above | Locally built from `sm7125-mainline/u-boot` branch `next` (commit `ebde829c`, `qcom_defconfig qcom-phone.config`, `DEVICE_TREE=qcom/sm7125-samsung-a52q`, packed via `mkbootimg`, `663,552` B) |
| 2026-12-15 | `userdata` (`sda31`) | U-Boot `ums 0 scsi 0` on phone; host `dd if=a52-omarchy-raw.img of=/dev/disk/by-partlabel/userdata bs=4M conv=fsync` (guarded script verified `MODEL="UMS disk 0"` and `LOG-SEC=4096`); followed by two read-write mounts of nested subpartitions (`p1` EFI to swap `vmlinuz-sm7125` to uncompressed PE-COFF `Image`, `p2` root to fix `monitors.lua` and `10-usb0-a52.network`) via `losetup --sector-size 4096 --partscan /dev/disk/by-partlabel/userdata` | Locally built 4096-byte-sector GPT image containing Arch Linux ARM `aarch64` + locally compiled `sm7125-mainline/linux` (`sm7125-6.14.7-r2`) |

**U-Boot UMS confirmation:** Although U-Boot's `ums 0 scsi 0` exposes all of UFS LUN 0 (`sda`) to the host, **only `/dev/disk/by-partlabel/userdata` (`sda31`) was opened for writing or written through UMS** — every host script explicitly resolved `/dev/disk/by-partlabel/userdata` and refused any other device. No other partition (`efs`, `sec_efs`, `persist`, `modemst1/2`, `fsc`, `fsg`, `super`, `recovery`, `xbl`, `abl`, `tz`, etc.) was written.

### 5. Way Back to Stock Android (Restore Procedure) `[I]`

*Status: documented below, **not yet tested** on this phone.*

1. Obtain the matching stock Samsung `SM-A525F` (`a52qnseea`, Android 14 / One UI 6, matching or newer bootloader revision) firmware package (4-file `AP`/`BL`/`CP`/`CSC` tarballs).
2. Extract `boot.img.lz4`, `dtbo.img.lz4`, and `vbmeta.img.lz4` from the stock `AP_*.tar.md5` archive and decompress them with `lz4 -d` to raw `boot.img`, `dtbo.img`, and `vbmeta.img`. *(Alternatively, for a full stock restore, extract `super.img` and `userdata.img` as well, or let stock recovery format `userdata` after restoring `BOOT`/`DTBO`/`VBMETA`.)*
3. Enter **Samsung Download Mode**: power off completely, unplug USB, hold **Volume Up + Volume Down**, plug in USB while holding both volume keys, then short-press **Volume Up** on the blue warning screen.
4. Verify connection and PIT names (`heimdall detect`), then flash stock `VBMETA`, `DTBO`, and `BOOT` back in one session:
   ```sh
   heimdall flash \
     --VBMETA vbmeta.img \
     --DTBO dtbo.img \
     --BOOT boot.img
   ```
5. On reboot, enter Samsung stock recovery (**Volume Up + Power** with USB connected) and select **Wipe data / factory reset** so stock Android recreates encrypted `userdata` cleanly.
6. Note that `efs`, `sec_efs`, `persist`, `modemst1/2`, `fsc`, `fsg`, and `super` were never written by hand (only `persist` was mounted `ro` by `msm-firmware-loader` before the storage guard removed it), and the offline SHA256-verified backup holds raw copies of all 74 non-`userdata`/non-`super` partitions.

---

## 2026-12-15 (Initial Bring-Up) — Mainline Boot, 90 Hz OLED + Adreno 618, Wi-Fi, Bluetooth, and Full UFS Root

### 1. Boot Chain (U-Boot UEFI + `systemd-boot`) `[V]`

- **Secondary U-Boot (`sm7125-mainline/u-boot`, branch `next`):** Built with `qcom_defconfig qcom-phone.config` and `DEVICE_TREE=qcom/sm7125-samsung-a52q`, gzipped `u-boot-nodtb.bin` + concatenated `sm7125-samsung-a52q.dtb`, packed via `mkbootimg --base 0x0 --kernel_offset 0x00008000 --pagesize 4096`.
- **Required Samsung partitions via Heimdall (`v2.2.2`):**
  - `VBMETA`: AVB-disabled `vbmeta.img` (`flags=3`, 8192 B, tested with LineageOS `a52q` `vbmeta.img`).
  - `DTBO`: `emptyDTBO.img` — exact size `25,165,824` bytes (`6144` × `4096` B sectors matching `a52q` PIT `DTBO` block count `6144`). Required to clear stock Samsung DTBO overlays that otherwise break mainline boot.
  - `BOOT`: `u-boot-a52q.img` (`663,552` B).
- **Booting Linux from `userdata`:**
  - U-Boot detects Samsung UFS (`scsi 0`, 118.5 GB, `4096`-byte logical sectors) and creates `blkmap 0` over `userdata` (`sda31`, 106.5 GB).
  - U-Boot's `fastboot` targets `mmc`, not `scsi` (UFS), so writing `userdata` used U-Boot's **USB Mass Storage** menu item (`ums 0 scsi 0`), which exposes UFS over USB at 4096-byte sectors.
  - `systemd-boot` (`BOOTAA64.EFI`) **requires the uncompressed PE-COFF EFI-stub `Image`** (`CONFIG_EFI_STUB=y`); `Image.gz` fails with `Not a PE-COFF file`.
  - Because `userdata` holds a nested 4096-byte-sector GPT disk (`OMARCHY_EFI` FAT32 + `OMARCHY_ROOT` ext4), the initramfs needs a hook (`losetup -Pf --direct-io=on --sector-size 4096` on `/dev/disk/by-partlabel/userdata`) after setting all other UFS partitions read-only.
  - Expanding partition 2 online with `sfdisk -N 2 /dev/loop0` + `partx -u /dev/loop0` + `resize2fs /dev/loop0p2` cleanly grew `/` to `105 GiB` (`97 GiB` free).

### 2. Firmware Loading (`msm-firmware-loader` + `make-dynpart-mappings`) `[V]`

- `msm-firmware-loader` `1.10.0` (with `make-dynpart-mappings` `10.2.4` built for `aarch64` so `vendor` inside `super` mounts) ran cleanly before `systemd-udevd`, mounting `apnhlos`, `dsp`, `modem`, and `vendor` read-only and exposing `/run/msm-firmware-loader/target` (`persist` excluded after the storage-guard update above).
- Both `cdsp` (`remoteproc1`) and `adsp` (`remoteproc2`) booted cleanly at early boot.
- `remoteproc0` (`modem`) stayed `offline` until Qualcomm userspace daemons (`libqrtr`, `rmtfs -r -P -s`, `pd-mapper`, `tqftpserv`) were installed and started; `rmtfs -r` keeps modem EFS writes in RAM and boots `modem.mbn` using read-only `modemst1` (`sda1`), `modemst2` (`sda2`), `fsc` (`sda3`), and `fsg` (`sdf1`).

### 3. Display, Touch, and 3D GPU `[V]`

- Panel `samsung,s6e3fc3-ams646yd04` came up cleanly as `DSI-1` at **`1080×2400 @ 90.00 Hz`** (60 Hz mode also enumerated and tested).
- Touchscreen `stmfts` (`i2c-7/7-0049`, `CONFIG_TOUCHSCREEN_STMFTS_FTS5CU56A=y`) worked out of the box in Wayland/Hyprland.
- Adreno 618 loaded `qcom/a630_sqe.fw` and `qcom/a630_gmu.bin` via `msm_dpu` DRM (`msm 1.12.0`). Hyprland + `mesa` + `vulkan-freedreno` (`Qualcomm Turnip Adreno (TM) 618`) rendered smoothly.
- Note from postmarketOS wiki (not yet re-tested): changing OLED brightness may trigger artifacts; avoid enabling automatic brightness until tested.

### 4. Wi-Fi (`ath10k_snoc` / WCN3990) `[V]`

- Once `rmtfs`, `pd-mapper`, and `tqftpserv` booted `modem`, `ath10k_snoc` initialized QMI (`chip_id 0x150`, `board_id 0xff`, `WLAN.HL.3.2.2-00715-QCAHLSWMTPLZ-1`).
- **Critical `board-2.bin` finding:** Upstream `linux-firmware-atheros` does not contain the `a52q` board entry, and `sm7125-mainline/firmware-qcom-sm7125-ath10k`'s `board-2.json` only lists `bus=snoc,qmi-board-id=ff,qmi-chip-id=150,variant=samsung_a52q` — whereas `ath10k_snoc` on `6.14.7-sm7125+` requests **`bus=snoc,qmi-board-id=ff,qmi-chip-id=150`** (without `,variant=samsung_a52q`).
- Encoding `bdwlan-a52q-a72q.bin` with both names in `/usr/lib/firmware/ath10k/WCN3990/hw1.0/board-2.bin` (and copying raw `bdwlan-a52q-a72q.bin` as `board.bin`) brought up **`wld0`** cleanly on reboot, connecting to WPA2 Wi-Fi on 2.4 GHz and 5 GHz.
- Note: retrying `modprobe -r ath10k_snoc && modprobe ath10k_snoc` without rebooting after an initial failed board fetch fails with `host capability request rejected: 90`; always test after a clean reboot.

### 5. Bluetooth (`hci0` / WCN399x) `[V]`

- `hci_qca` downloaded `qca/apbtfw11.tlv` and `qca/apnv11.bin` and completed UART setup, but `hci0` remained unconfigured (`No default controller available` in `bluetoothctl`) because no BD_ADDR was programmed.
- Setting a locally-administered static public address with `btmgmt --index 0 public-addr <MAC>` immediately brought `hci0` (`Manufacturer: 0x001d`) online and powered on. Persisted via a boot-time oneshot unit after `bluetooth.service`.

### 6. Audio, Battery, and USB `[V]`

- **Audio:** SoundWire controllers + `wcd938x` codec bound and registered `/dev/snd/pcmC0D{0,1,2}{p,c}` and `Galaxy A52 Headset Jack` (`input5`). Galaxy A52 ALSA UCM2 profiles installed from `sm7125-mainline/alsa-ucm-conf`; end-to-end speaker playback verification pending.
- **Power:** `sm5714_fg` fuel gauge and `sm5714_charger` reported accurate battery percentage and charging state.
- **USB:** ConfigFS ECM Ethernet gadget (`usb0`, `172.16.42.1/24`) came up reliably on every boot for SSH access.
- **Pacman note:** `sm7125-mainline` config leaves `CONFIG_SECURITY_LANDLOCK` unset, so `pacman 7` requires `DisableSandbox` in `/etc/pacman.conf` unless `CONFIG_SECURITY_LANDLOCK=y` is enabled in the kernel config.

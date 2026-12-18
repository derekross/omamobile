<!-- SPDX-License-Identifier: MIT -->
# Port Plan — Samsung Galaxy A52 4G (`a52q`, `SM-A525F`)

## Goal

Bring Samsung Galaxy A52 4G (`SM-A525F`, Qualcomm Snapdragon 720G / `SM7125`) from working standalone Arch Linux ARM + Hyprland bring-up into a full, clean `omamobile` device package (`omamobile-device-a52q`) running `omamobile-shell` on a mainline kernel.

## Current Milestone Status

- [x] **M0 — Bootloader & Storage:** U-Boot (`sm7125-samsung-a52q`) + `emptyDTBO.img` + disabled `vbmeta` + UEFI `systemd-boot` booting 4K-sector GPT rootfs inside UFS `userdata` (expanded to full 105 GiB).
- [x] **M1 — Display, Touch, GPU, USB SSH:** 90 Hz `s6e3fc3` OLED, `stmfts` touch, Adreno 618 Turnip/Freedreno, Hyprland 0.57.2, Firefox/Chromium, USB ConfigFS ECM (`172.16.42.1`).
- [x] **M2 — Wireless, Storage Guard, and `omamobile-shell`:** `msm-firmware-loader` (`persist` excluded) + `make-dynpart-mappings`, `blockdev --setro` initramfs guard (`76 partitions; only userdata writable`) + whole-disk `/dev/sda` closed (`rm -f /dev/sda` in initramfs + udev `MODE="0000"` & `UDISKS_IGNORE=1`), `qrtr` + `rmtfs -r -P -s` + `pd-mapper` + `tqftpserv`, `ath10k_snoc` Wi-Fi (`wld0`, connected), Bluetooth `hci0`, `zstd` zram, and full `omamobile-shell` (`0.2.180-1`) + `omarchy` (`4.5.0-3`) + `qt6-imageformats` + `imagemagick` verified live.
- [x] **M2.5 — Camera (`s5k3l6xx`) & Hardware GNSS (QMI-LOC):** 12 MP rear ultrawide camera (`s2mpb03` sub-PMIC + `s5k3l6xx` on `cci0_i2c1` / `csiphy3`, `MIPI_SEL` GPIO 66 LOW, `rotation = <270>`, `4200×3120` @ 20 fps upright in `omacam`) and on-demand native `libqmi`/`libqrtr` QMI-LOC GNSS → GeoClue NMEA bridge (34 satellites visible, zero vendor chroot) verified live strictly inside `userdata`.
- [ ] **M3 — Kernel Alignment (`linux-omamobile`):** Enable `CONFIG_SECURITY_LANDLOCK=y` (so `pacman` sandboxing works natively) and evaluate rebasing `sm7125-samsung-a52q` patches onto `derekross/linux-omamobile` (`v7.3+`).
- [ ] **M4 — Device Package (`omamobile-device-a52q`):** Package the `a52q` initramfs storage-guard + subpartition hook (including `rm -f /dev/sda`), `10-omamobile-storage.rules`, `zram` config, `ath10k` `board-2.bin` helper, `a52-bt-addr.service`, Galaxy A52 ALSA UCM2 configs, a systemd drop-in on the shared `rmtfs` package for `-r -P -s`, and the QMI-LOC GNSS bridge (reusing `omamobile-gnss`'s existing socket and GeoClue agent units rather than shipping a second set).
- [ ] **M5 — Audio & Brightness Verification:** Test stereo speaker & headset jack audio via PipeWire + `omamobile-audio`; investigate OLED brightness artifact report.
- [ ] **M6 — Suspend & Power Baseline:** Measure `s2idle` standby drain, wake sources (Power button / touch), and Wi-Fi reconnect after resume.
- [ ] **M7 — Modem & Sensors:** Test ModemManager over QRTR/QMI for SMS and mobile data; evaluate `hexagonrpcd` + `libssc` sensor bring-up.

## Safety Rules for `a52q`

- Single-slot Samsung device: never write `xbl`, `abl`, `tz`, `efs`, `sec_efs`, `persist`, `modemst1`, `modemst2`, `fsc`, `fsg`, `param`, or `steady`.
- Always keep `BOOT_METHOD=ram-only` in `device/a52q/device.conf` until `omamobile` tooling gains explicit single-slot U-Boot/UMS or Heimdall support.
- Back up NV partitions (`efs`, `sec_efs`, `persist`, `modemst1`, `modemst2`, `fsc`, `fsg`) locally offline before experimenting with modem write paths; never commit backups, IMEIs, or serial numbers.

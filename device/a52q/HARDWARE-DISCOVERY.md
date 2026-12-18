<!-- SPDX-License-Identifier: MIT -->
# Hardware Discovery — Samsung Galaxy A52 4G (`a52q`, `SM-A525F/DS`)

Evidence markers: `[V]` verified on real `SM-A525F/DS` hardware (`6.14.7-sm7125+`), `[I]` inferred / not yet tested on device.

| Subsystem | Hardware / Driver | Status | Notes |
| --- | --- | --- | --- |
| SoC | Qualcomm Snapdragon 720G (`SM7125`, 2+6 Kryo 465 @ 2.32 GHz) | `[V]` works | 6 GB RAM variant tested (`5.34 GiB` visible) |
| Bootloader | Secondary mainline U-Boot (`sm7125-mainline/u-boot`) + UEFI `systemd-boot` | `[V]` works | Requires `emptyDTBO.img` (24 MiB) + disabled `vbmeta` (`flags=3`) |
| Storage | Samsung 128 GB UFS (`scsi 0`, 4096-byte logical sectors) | `[V]` works | Nested 4K-sector GPT in `userdata` (`sda31`, 106.5 GB) via `losetup` initramfs hook |
| Display | `samsung,s6e3fc3-ams646yd04` (`DSI-1`) | `[V]` works | `1080×2400 @ 90 Hz` (and 60 Hz); brightness artifact behavior `[I]` |
| GPU | Qualcomm Adreno 618 (`msm` DRM + Mesa Freedreno / Turnip) | `[V]` works | `a630_sqe.fw` + `a630_gmu.bin` loaded; Hyprland 0.57.2 + Firefox + Chromium hardware-accelerated |
| Touchscreen | STMicro `stmfts` (`fts5cu56a`, `i2c-7/7-0049`) | `[V]` works | Multi-touch works in Hyprland and `wvkbd` |
| USB Gadget | `dwc3` + ConfigFS ECM Ethernet (`usb0`) | `[V]` works | Static `172.16.42.1/24` + IPv6 link-local SSH |
| Wi-Fi | Qualcomm WCN3990 (`ath10k_snoc`) | `[V]` works | Needs `qrtr` + `rmtfs` + `pd-mapper` + `tqftpserv` + `board-2.bin` with `bus=snoc,qmi-board-id=ff,qmi-chip-id=150` |
| Bluetooth | Qualcomm WCN399x (`hci_qca`, `hci0`) | `[V]` works | Needs `btmgmt --index 0 public-addr <MAC>` before `bluetoothctl power on` |
| Battery / Charging | `sm5714_fg` + `sm5714_charger` | `[V]` works | Accurate percentage & charging status |
| Remoteprocs | `modem` (`remoteproc0`), `cdsp` (`remoteproc1`), `adsp` (`remoteproc2`) | `[V]` all running | `modem` started by `rmtfs -r -P -s` |
| Audio | SoundWire + `wcd938x` + `q6asm-dai` + headset jack | `[V]` probed / `[I]` playback | ALSA PCM devices & jack detected; speaker/mic routing test pending |
| Cellular (SMS / Data / Calls) | `rmnet_ipa0` + QMI modem | `[I]` untested | `rmnet_ipa0` created; ModemManager / calls not yet tested |
| Suspend (`s2idle`) | `sm7125` PM | `[I]` untested | Baseline power & wake testing pending |
| Camera / Sensors / Fingerprint | `camss` / `libssc` / optical FP | `[I]` not yet enabled | Planned after core shell + audio + suspend |

<!-- SPDX-License-Identifier: MIT -->
# Samsung Galaxy Tab A7 Lite Wi-Fi (SM-T220 / `gta7litewifi`) - Bring-up Notes

Hardware: MediaTek MT8768T (`MT6765` family, 8x Cortex-A53) with an `MT6357` PMIC and an `MT6370` sub-PMIC (charger, backlight, LCD bias, Type-C), 3 GB of RAM, 32 GB eMMC. Display: 800x1340 four-lane DSI video-mode panel (`hx83102e_liansi_mdt_incell_vdo`, Himax HX83102E) with the backlight on the MT6370. Touch: the HX83102E's touch half on SPI1 (zero flash: the host downloads the firmware at every panel-on). Audio: `MT6357` codec into two Awinic `AW87359` speaker amplifiers (I2C3, `0x58` and `0x59`, chip id `0x59`) and an analog microphone. Sensors: mCube `MC3419` accelerometer on SPI4 and ams `TSL2540` light sensor on I2C1 (`0x39`); no proximity, hall or gyroscope sensor; an AF6133E compass on I2C1 (`0x0c`) has no driver. Connectivity: `MT6765` CONSYS Wi-Fi 5 (`gen4m`) and Bluetooth (`btmtk`). No modem, NFC or fingerprint reader.

Kernel tree (external fork): [`TMartinPPC/android-kernel-mt6765-rabbitr1`, `achilles6` branch](https://github.com/TMartinPPC/android-kernel-mt6765-rabbitr1/tree/achilles6) (Linux `7.3.5-android17-0-r1`), which already carries the MT6765 CONSYS, PowerVR and display drivers and the Lenovo TB-X606F board file this tablet's DTS started from. The tablet's patches (board DTS, touch, sensors, speaker amplifier, regulator, charger, MUSB and connectivity fixes) are separate topic branches, `gta7litewifi-<subsystem>`, against that branch. Built out-of-tree by merging `device/gta7litewifi/kernel.config` onto `rabbit_r1_defconfig` (the commands are at the top of that file).

## Boot chain

- **Samsung LK, one set of partitions.** The tablet has `boot`, `recovery` and `userdata` and no A/B slots, and no fastboot: images go in with Heimdall (or Odin) in Download mode (power off, hold Vol Up and Vol Down, plug in the USB cable). The bootloader was unlocked first, which wipes the tablet and trips Knox for good.
- **Image format:** Android boot image header v2 (page size 2048) with the kernel and a device tree wrapped in a MediaTek DT table (`dttable`), plus an **empty** `recovery_dtbo`. Samsung's stock `recovery_dtbo` is merged over the device tree by LK and breaks the MT6370 bus: it sets the I2C5 clock to 3.4 MHz, adds a second touch node and a fake framebuffer entry. Always pass an empty one.
- **Command line:** `bootopt=64S3,32N2,64N2 console=tty0` and `clk_ignore_unused` (without it the kernel hangs at "clk: Disabling unused clocks" at 1.1 s; `pd_ignore_unused` and `regulator_ignore_unused` are not needed), `mem_sleep_default=s2idle`.
- **Which partition boots:** LK repeats the last boot mode it was given (kept in the `para` partition) until a magic word `0x1234567N` is left in on-chip SRAM before a warm reset (`0` boot, `1` Download mode, `4` recovery). A kernel that wants to reboot into another mode writes it there first. The bring-up used a small out-of-tree reboot hook for this; it is not part of these patches.
- **Never flash** a modified `up_param`: LK checks its signature (`Secure check fail`) and the tablet does not boot.
- **What the tablet runs:** the Omamobile initramfs (USB networking, SSH, the storage guard) and then an Arch Linux ARM and Omarchy root on `userdata`, ext4, label `omamobile-root`. Nothing here is written by Omamobile's own tools yet, which is why `device.conf` is `ram-only`.

### CONTRIBUTING.md section 3.1 (single-slot phones)

- **Written by hand:** `boot` and `recovery` (kernel images, with Heimdall; early in bring-up a temporary on-tablet flasher also wrote `recovery`, and is gone; the stock images are kept off GitHub) and `userdata` (the Arch root, written from the running kernel with the guard's allowlist opened for `userdata` only). The stock firmware this was started from is `T220XXSAEYE4`.
- **Not yet done:** the full read-only partition backup that section 3.1 asks for before a device's installer may write, and the section 3.1 table entry. Both come before `device.conf` stops being `ram-only`.
- **Way back by the buttons:** Download mode as above, then Heimdall with the stock `boot` and `recovery` images (or the whole stock firmware with Odin).
- **Storage guard:** the initramfs removes the whole-disk node and every partition but `userdata` is read-only; the shared guard's eMMC support is #1072. The device package's udev rules keep the guard going in Arch.

## Verification (2026-12-04)

Kernel `7.3.5-android17-0-r1-itskenny0+`, Omamobile release `2026.11.24` root, on one SM-T220.

- **Storage:** eMMC in HS400, 8-bit, about 74 MB/s. The board routes MSDC0 on the SoC's alternate pin layout (mode 2: GPIO129 DAT0, 127 DAT1, 126 DAT2, 132 DAT3, 123 DAT4, 125 DAT5, 128 DAT6, 130 DAT7); the Lenovo uses mode 1.
- **Display and backlight:** `mediatek-drm` at 800x1340, 60 Hz, the Himax init sequence from Samsung's GPL source, MT6370 backlight, DPMS and the power key. Monitor scale 1.25.
- **Touch:** multi-touch in Hyprland and on the lock screen. The controller is powered down with the panel and the firmware is reloaded at each panel-on; there is no double-tap-to-wake.
- **Buttons:** volume up is keypad row 0, column 1, and volume down is the MT6357 PMIC "homekey", as in the stock device tree (the Lenovo's map has them the other way round). Power is `mtk-pmic-keys`.
- **USB:** CDC NCM gadget plus SSH on 172.16.42.1, `CONFIG_MUSB_PIO_ONLY=y`. The USB-C controller is the MT6370's TCPC.
- **Wi-Fi:** `gen4m` scans and connects on 5 GHz. The drivers are built in, so the kernel's first WMT bring-up runs before the root filesystem (with the firmware) is mounted and fails; `omamobile-wifi-start` retries it through `/sys/module/wmt_drv/parameters/launch` and then sets the regulatory country. Firmware comes from the owner's own `vendor` partition and is never committed.
- **Bluetooth:** `hci0` powers on at boot and scans. The address is derived from the machine id by `omamobile-bt-addr`. Audio pairing and hands-free are not checked.
- **Charging and battery:** the MT6370 charger charges, the MT6357 gauge reads capacity, and `omamobile-gta7litewifi-charge` keeps charging between 0 and 45 C. The 1.5 A limit on a dedicated port has not been measured.
- **Speakers and microphone:** a quiet 1 kHz tone through the two speakers was recorded by the microphone (level 108 during the tone, 0.0 before and after, 0.0 with the amplifiers off). Loudness, left/right balance and headphone-jack detection are not checked.
- **Sensors:** lying flat the accelerometer reads +9.4 m/s2 on z and `iio-sensor-proxy`'s API says "face-up"; a simulated left-edge-up reading rotated Hyprland and reverted. The direction for the other edges, and whether the tablet turns the right way when held, are not checked (`/etc/omamobile/accel-rotation` turns the axes if it is wrong). The light sensor reads 1.3 lux in a dark room; its response to a lamp is not checked.
- **Suspend:** `s2idle` works: five 20 s and one 120 s `rtcwake` cycles and two `systemctl suspend` runs, with USB, Wi-Fi, Bluetooth and touch back afterwards. It needs `MUSB_PRESERVE_SESSION` (the gadget session is otherwise lost). A resume sometimes leaves the NCM link configured but dead, which the device package's sleep hook repairs by rebinding the UDC. A `Transfer while suspended` warning from the gauge poll appears once per cycle.
- **Idle power:** with core power-down in idle on (`mt6765_mcdi enable=1`), real-time tasks no longer clamping the CPU speed, a 4 ms `schedutil` rate limit and the phone-only services masked, idle interrupts fell from about 2800/s to about 770/s and CPU busy from 3.5 % to 1.75 % (screen off). The DSV boost over-current interrupt, about 350/s with the panel on, is rate limited in the kernel. Not measured off the cable.

## Known issues / TODO

- **No GPU acceleration:** the desktop runs on `llvmpipe` (the PowerVR kernel driver is in the tree, but there is no userspace driver for the GE8320).
- **Cameras, GNSS:** not started. Location comes from nearby Wi-Fi access points through GeoClue. It is not known whether the Wi-Fi model has a GNSS antenna at all.
- **Headphone jack detection and Bluetooth hands-free audio** are not done.
- **Wake-on-Wi-Fi:** the chip reports WoWLAN support, but in `s2idle` incoming traffic does not wake the tablet (tested with `wowlan enable any`), so it is unreachable over the network while asleep. The device package can keep Wi-Fi associated through sleep for an instant reconnect on wake.
- **Wi-Fi driver recovery:** `gen4m` sometimes stays "connected" but passes no traffic after a reconnect, a 4-way-handshake timeout or a mesh roam to 2.4 GHz; locking the band to 5 GHz in NetworkManager makes it fail to connect. The device package's watchdog power-cycles WMT Wi-Fi when the gateway stops answering.
- **USB gadget after wake:** an intermittent stall (link "configured" but dead) after `s2idle`; the sleep hook detects it with a ping and reconnects the gadget.
- **On-screen keyboard:** it does not stay open in some terminal password prompts.
- **`omamobile-doubletap`, `omamobile-mmd`, `neard`, `omamobile-nfc-open`, `omamobile-boot-success`, `voxtype`:** masked by the device package (no touch while the panel is off; no modem, NFC or A/B slot; `voxtype` needs instructions the Cortex-A53 lacks).
- **A modified `up_param` does not boot** (see above), so there is no custom boot logo.

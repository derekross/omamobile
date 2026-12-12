<!-- SPDX-License-Identifier: MIT -->
# `device/andy` — Running `omamobile` on the `andy` Android-Host Substrate

This directory provides a device-agnostic profile and rootfs adapter that runs unmodified `omamobile` (`omamobile-shell`, `omacam`, `omaphone`, `omamessages`, `omamobile-settings`, `omamobile-voice`, Hyprland, and Omarchy) on top of [fbalazsy/andy](https://github.com/fbalazsy/andy) instead of a mainline Linux kernel.

`andy` keeps the phone's stock Android kernel and vendor HALs underneath and bridges display, GPU, touch, telephony, cameras, audio, sensors, and power to standard Linux/Freedesktop interfaces (Wayland DMA-BUF, `libcamera`, PipeWire, D-Bus `ModemManager1` / `net.hadess.SensorProxy` / `UPower`, and PAM). None of the mainline device descriptors, kernel configs, or slot B installer paths in this repository are modified.

## Files

| File | Target path in Arch ARM rootfs | Purpose |
| --- | --- | --- |
| `profile.sh` | `/etc/andy/profiles/omamobile/profile.sh` | Session hook sourced by `andy-session` when `ANDY_PROFILE=omamobile`: exports Omarchy environment, enables touch lockscreen toggles, and guards desktop DPMS blanking when Android PowerManager owns the panel. |
| `device.lua` | `/usr/share/omamobile/hypr/device.lua` | Device-agnostic Hyprland hook: configures nested Wayland output (`$ANDY_MONITOR_RULE` or optional `/etc/andy/display.lua`, defaulting to `", preferred, 0x0, auto"`), selects GPU backend (`/dev/dri/renderD128` vs `/dev/kgsl-3d0` Turnip+Zink vs software fallback), and starts `squeekboard`, `omatel-agent`, and `andy-autorotate`. |
| `lenses.example.toml` | *(example template)* | Example `omacam` lens table mapping Android Camera2 sensors exposed via `libcamera` (`/andy/camera/<id>`). |
| `screen-hook.sh` | `/etc/andy/screen-hook.sh` | Screen `lock` / `wake` hook invoked by `andy-linuxd` around container freeze/thaw. |
| `andy-autorotate.py` | `/usr/local/bin/andy-autorotate` | Event-driven orientation arbiter unifying `net.hadess.SensorProxy`, `omamobile/rotation-lock`, lockscreen portrait policy, and `org.andy.Display` window orientation hints. |
| `test_andy_autorotate.py` | *(host unit test)* | Unit tests for `andy-autorotate.py` (`python3 device/andy/test_andy_autorotate.py`). |
| `rootfs-sync.sh` | `/etc/andy/profiles/omamobile/rootfs-sync.sh` | Idempotent rootfs adapter sync (`ANDY_PROFILE=omamobile`); automatically installs optional per-device `display.lua`, `bar-cutout.json`, `shell.toml`, and `lenses.toml` when present. |

## Per-Device Geometry & Camera Overrides

No phone-specific screen resolution, corner radius, punch-hole cutout, or camera lens table is hardcoded here. When bringing up a specific phone, place any of these optional files beside `rootfs-sync.sh` in `/etc/andy/profiles/omamobile/` (measured from `dumpsys display` and `dumpsys media.camera`):

- **`display.lua`** — e.g. `hl.config({ monitor = { ", <W>x<H>@<Hz>, 0x0, <scale>" } })` where `<scale> = <W> / 480`
- **`shell.toml`** — `[bar]` `scale-with-font = false` and `size-horizontal` centered on the front camera cutout
- **`bar-cutout.json`** — `{"left": <L>, "right": <R>}` horizontal insets clearing rounded OLED corners
- **`lenses.toml`** — physical `/andy/camera/<id>` entries for `omacam` (starting from `lenses.example.toml`)

<!-- SPDX-License-Identifier: MIT -->
# akita M6: the display driver

**Status (2026-12-01): done.** The session scans out on gs-decon at boot, at up to 120 Hz, with brightness, on the 8a's AK3B (gate j, tests 62 to 82). The kernel side is the AK3B binding and panel driver, the 8a's link timers in gs-dsim-cmd, gs-decon's mode sets, and `zuma-akita.dts`'s display nodes; the package side is akita's display start. The design questions went to the maintainer on #1 (2026-11-15, nudged 2026-11-21) without an answer, so M6 takes the routes that leave the 8 Pro's code path unchanged (see "Decisions").

M5 left the session "definitely better but not perfectly responsive". The GPU renders each frame, then Hyprland copies it into simpledrm, the bootloader's framebuffer:
- about 10 MB a frame, by the CPU;
- no vsync;
- every commit blocks.

The 8 Pro got past this with kernel #160 (merged 2026-11-10): gs-decon, DSIM0 and its HK3 panel driver, at 120 Hz.

## Goal

1. **Frames from the GPU go straight to the screen:** a DRM driver that takes the display over from simpledrm, with vsync and no CPU copy.
2. **Brightness:** today there's no way to change it.
3. **120 Hz:** the 8a's panel runs at 60 and 120 Hz on stock.
4. **Measured:** the M5.5 sampler and the hand test again, before and after.

Out of scope:
- turning the panel off and on (a full panel init), so also suspend with the screen off;
- always-on display;
- the fingerprint's local high-brightness mode and high-brightness mode;
- the 8a's other panel (`google,ak3a`), except that the driver must recognise it and leave it alone;
- DisplayPort.

Slot A stays stock. Only slot B's boot images and `userdata` are written.

## What akita inherits

- **Kernel, merged on `omamobile` (#160):**
  - **`gs-decon`** (`DRM_GS_DECON=m`): a flip-only KMS driver for DECON0 on a display **the bootloader left running**. It keeps the bootloader's whole configuration (command mode, DSC, DPP0) and only:
    - points DPP0 at new buffers;
    - turns the frame-start interrupts (one per panel TE) into vblanks;
    - switches between 60 and 120 Hz through the DSIM driver.

    It never stops DECON or touches the display's clocks or power domains. A `stage` parameter lets it go step by step:
    - 0: log only;
    - 1: also count interrupts;
    - 2: also register the DRM device.
  - **`gs-dsim-cmd`** (`DRM_GS_DSIM_CMD=m`): sends DSI commands to the panel, only once `allow_tx` is set. It switches the link's timers for 120 Hz, but only for a link it has timer values for (`gs_dsim_rates[]`), which it recognises from what the bootloader left. Today it knows the 8 Pro's HK3 (and the 9a's).
  - **`zuma.dtsi`'s `decon0` and DSIM0 nodes,** disabled. `zuma-husky.dts` enables them, with a 64 MiB display pool below 4 GiB, and puts the panel on DSIM0.
  - **Panel drivers** for the HK3 (8 Pro) and the TG4C (9a), with the same pattern: take the panel over as it is, never reset it or touch its supplies, sleep in/out, 60/120 Hz, brightness, and read the panel's ID before the first command. Each has its own binding (`google,hk3.yaml`, `google,tg4c.yaml`).
- **omarchy-mobile (#228):** husky's `omamobile-husky-display-start` loads gs_decon at boot, hang-safe:
  - gs_decon is blacklisted for autoload;
  - a marker is synced before the load;
  - a load that never returns leaves the marker, and the next boot skips the display driver;
  - it sets `allow_tx` only when the bootloader names the HK3 on the command line.

## Facts

| Item | akita | husky | Source |
| --- | --- | --- | --- |
| Panel | `google-ak3b`, id `80801e` (the bootloader's `exynos_drm.panel_name`); the 8a also ships with the `google,ak3a` | `google-hk3` | [V] R/ `cmdline.txt`; G/ `zuma-akita-display.dtsi` |
| Resolution | 1080×2400 | 1344×2992 | [V] G/ panel driver; M6.1 test 65 |
| Modes | 60 Hz (pixel clock 168.498 MHz) and 120 Hz (336.996 MHz), command mode, DSC with 2 slices of 540×48 (DSC 1.1), 8 bpc; plus a low-power AOD mode | 60/120 Hz | [V] G/ `panel-google-ak3b.c` (GPL-2.0) |
| The DSI link | `pmsk` 0x2 0xB3 0x2 0x5CAB, `hs-clk` 1102 Mbit/s, `esc-clk` 20 MHz | 1368 Mbit/s, 4 lanes | [V] G/ `zuma-akita-display.dtsi`; #160 |
| Display controller | DECON0 at 0x19470000 (`decon,id = 0`, 14 windows) drives DSIM0 | the same | [V] R/ live tree; M6.1 |
| Panel lines | reset `gpa6-0`; supplies VCI (`m_ldo14`), VDDI (`s_bucka`), VDDD (`m_ldo22`) | — | [V] G/. **Never touched in M6:** the bootloader powers and initialises the panel |
| Boot framebuffer | 1080×2400×4 at 0xfac00000 (`cont_splash_mem`, already in `zuma-akita.dts`) | the same address | [V] `zuma-akita.dts`; M6.1 |
| Brightness | DCS 0x51 (`exynos_dcs_set_brightness`), with a cap above the normal range (HBM) | the same command | [V] G/ panel driver |
| The link's 60 Hz timers | `UNDERRUN_CTRL` 0x1cf8, `CMD_TE_CTRL1` 0x2a82306d | 0x2235, — | [V] M6.1 test 64 |

## Decisions

The maintainer was asked on #1 (2026-11-15, nudged 2026-11-21). Without an answer after two weeks, M6 takes, for each question, **the route that leaves the 8 Pro's (and the 9a's) code path exactly as it is**, so nothing in the PR can break a phone that already works. The PR says so and offers the other route.

| Question | Chosen | The other route |
| --- | --- | --- |
| How gs-decon gets the 8a's modes | **The mode set that matches the bootloader's scanout size.** `gs_decon_soc_data` gets a list of mode sets instead of one (zuma: the HK3's, then the ak3b's). Probe already reads the scanout size; it picks the set whose first mode has that size, and refuses as today when none does. Every other SoC keeps a list of one, so its probe is unchanged | Modes from the panel driver, through the DRM bridge/panel chain. Bigger: gs-decon would depend on the panel probing first |
| The 8a's panel driver | **A new `panel-google-ak3b.c`** with its own `google,ak3b.yaml` binding, like the TG4C's next to the HK3's | The HK3 driver generalised to both panels: touches the 8 Pro's panel code |
| akita's display start | **A copy of husky's script** in `omamobile-device-akita`, matching `google-ak3b` | One board-neutral script for both: touches husky's package |

The PRs name the other routes and offer to rework to them.

## Design

1. **Follow #160's stages exactly,** one per boot. gs_decon is held back from autoloading and loaded by hand until the last step.
2. **The DECON node** in `zuma-akita.dts`: `&decon0` with the display pool and the boot framebuffer, as husky's (M6.1: the pool lands in the checked gap).
3. **gs-decon's mode sets** (see "Decisions"):
   - `struct gs_decon_mode_set { modes, num_modes }`, and `gs_decon_soc_data` gets `mode_sets` and `num_mode_sets`;
   - `AK3B_DECON_MODE(hz)`: 1080×2400, porches 32/12/26 and 12/4/26, 64×141 mm (the board file's `panel0`);
   - probe sets `dc->modes`/`dc->num_modes` from the set matching the scanout size, and the rest of the driver (`get_modes`, the rate lookup, the mm size) reads those instead of `dc->soc->modes`;
   - with no matching set, probe refuses with the same "unexpected scanout size" as before.
4. **The panel driver: `panel-google-ak3b.c`,** following `panel-google-hk3.c` and `-tg4c.c`:
   - it takes the panel over as the bootloader left it;
   - it reads the panel's ID first (DCS 0xda, 0xdb, 0xdc: `1e 80 80` on this phone, Google's module ID 0x0080801e with ID1 lowest), and sends nothing to a panel whose ID1 and ID3 aren't the AK3B's (0x1e, 0x80), or whose ID can't be read;
   - it does sleep in/out, 60/120 Hz and brightness, with the command sequences from Google's GPL `panel-google-ak3b.c`;
   - it never resets the panel, touches its supplies, or writes its gamma, OTP or any non-volatile register;
   - brightness stays in the normal range (209–3175); HBM is never used.
5. **The DSIM's 120 Hz timers for akita's link** in `gs_dsim_rates[]`, recognised by the 60 Hz pair from M6.1: 0x1cf8/0x2a82306d at 60 Hz, **0x06c5/0x15411836** at 120 Hz (derived by #160's method).
6. **The device package:** `omamobile-akita-display-start`, a copy of husky's: the gs_decon blacklist, the hang-safe marker, and `allow_tx` only for `exynos_drm.panel_name=google-ak3b`. The M6.1 hold file goes when the package's own blacklist is in. Two drop-ins (M6.5): Plymouth quits, keeping its frame, before the start loads gs-decon, and husky's `plymouth-quit` retain-splash drop-in.

## Runbook

Each boot needs the human's go and changes one thing. **Each step's results end with slot B's tries left.** USB and SSH don't depend on the display, so a black screen doesn't lock us out. gs_decon stays blacklisted until M6.5, so a bad load means one reboot, not a boot loop.

### M6.0 Laptop only (done)
- Read #160, the panel drivers, husky's display start, Google's ak3b sources and R/'s display nodes.
- The display pool's range checked against R/'s reserved memory.
- The ak3b's command sequences picked.

### M6.1 DECON and DSIM, read only (done)
- `&decon0` and `&dsi0`, no panel; both drivers loaded by hand, gs_decon at `stage=0`, `allow_tx` off.
- Results: tests 63 to 65.

### M6.2 The 8a's modes, and the refresh rate (stage 1)
- **Laptop:** the mode-set change in gs-decon (Design 3) and the akita entry in `gs_dsim_rates[]` (Design 5). W=1, checkpatch, and `tools/kernel-pr-check`. **The 8 Pro's path is checked by reading:** zuma's first set is the HK3's, unchanged, so its probe picks the same modes.
- **Change on the phone:** one flash (the M6.1 `[test]` DTS plus the two driver commits). The hold file stays.
- **Load by hand:** `gs_dsim_cmd` (`allow_tx` N), then `gs_decon stage=0`, then reload with `stage=1`.
- **Pass:**
  - stage 0 now passes the size check and names the ak3b's set;
  - gs-dsim-cmd recognises akita's link timers (no "unknown link timers");
  - stage 1: frame-start interrupts at about 60 per second (`stats`), and nothing else changes; the screen is as before.

### M6.3 The panel driver, then the DRM device (stage 2, gate j part 1)
Stage 2 needs the panel: gs-decon asks the DSIM for the link and its panel, and with DECON's output wired to DSIM0 and no panel node it waits for one forever (`-EPROBE_DEFER`). So the panel driver comes before the DRM device, still with `allow_tx` off.
- **Laptop:** `google,ak3b.yaml`, `panel-google-ak3b.c` (Design 4), `CONFIG_DRM_PANEL_GOOGLE_AK3B=m`, and a `[test]` commit with the panel node under `&dsi0` (no reset line, no supplies).
- **Change on the phone:** one flash. The hold file stays, so gs_dsim_cmd, and with it the panel's DSI device, only appear when loaded by hand.
- **Load by hand:** `gs_dsim_cmd` (`allow_tx` N), the panel driver binds (its ID read gets `-EPERM`, so it stays unread and sends nothing), then `gs_decon stage=2`, then restart the session so Hyprland picks the new card.
- **Pass:**
  - the panel driver binds and registers a backlight; no DSI packet leaves the host ("not sending packet" lines only, if any);
  - gs-decon registers the DRM device at 60 Hz ("120 Hz needs … allow_tx"), and simpledrm is gone;
  - Hyprland scans out on gs-decon's card, with no dumb buffer and no copy;
  - vblanks at 60 Hz;
  - with the M5.5 sampler running, the `events_unbound` worker is gone while swiping;
  - **the owner's hand test.**
- **Back out:** `rmmod` isn't safe on a scanning display; a reboot brings simpledrm back (the hold file is still there).

### M6.4 The panel: ID, then brightness, then 120 Hz (the first writes to the panel)
- **Change:** none to the image. `allow_tx` is set by hand, one step at a time, with the owner watching the screen:
  1. read the panel's ID only (three DCS reads, no write);
  2. set brightness (0x51) to three levels in the normal range, then back to Google's default (1023);
  3. switch to 120 Hz and back (a session restart, or a mode change, picks 120 Hz once gs-decon offers it).
- **Pass:**
  - the ID is `1e 80 80` (ID2 is the build and isn't checked);
  - brightness follows the slider;
  - 120 Hz measures about 120 vblanks per second, with no tearing or flicker by eye;
  - back at 60 Hz, it's as before.
- **Stop:** any flicker, colour shift or a black panel means `allow_tx` off and a reboot. The bootloader re-initialises the panel on every boot, and nothing M6.4 sends is stored in the panel.

### M6.5 At boot (gate j)
- **Change:** `omamobile-akita-display-start` in the device package; gs_decon loaded by it at boot; `allow_tx` for the ak3b only. The hold file is removed.
- **Pass:**
  - two boots come up on gs-decon at 120 Hz;
  - brightness persists;
  - `tools/phone-smoke` reads display on gs-decon, with no new error lines;
  - the owner's hand test: smooth.

### M6.6 The PRs
- **Kernel (linux-omamobile):** the gs-decon mode sets, the akita DSIM timers, the `google,ak3b` binding, `panel-google-ak3b.c`, and `zuma-akita.dts`'s display nodes. Each commit "Assisted-by: LLM" and "Tested on the Pixel 8a: …"; the owner signs off.
- **omarchy-mobile:** the device package's display start, its tests, `BRINGUP-M6.md` and NOTES.
- **Both PR bodies say:** the routes were picked to leave the 8 Pro's path unchanged, because #1's questions are still open; the other routes are named, with the modes branch linked, and either can be switched to.

## Risks

- **The panel.** Commands come only from Google's own driver for this panel, and only sleep, rate and brightness. Nothing writes gamma, OTP or any non-volatile register. There's no reset or supply control, and the HBM range is never used.
- **The 8 Pro.** The mode-set change runs on it too. Its first set is its own, unchanged, so its probe takes the same path; the PR asks for a test on an 8 Pro before merging.
- **A hung display driver.** That's what the hand loading, the stages and the hang-safe marker are for. SSH stays up through a black screen.
- **Memory.** The display pool doesn't overlap anything stock uses (M6.0, M6.1).
- **The other panel:** an 8a with the ak3a must get no commands. That's the ID check, and the package's panel-name check.
- **The maintainer picks the other route.** Then the panel driver's commands and the timers stay, and only the mode plumbing (or the package script) changes.
- **Slot B's tries:** each image change is a boot (M6.2 and M6.3 flash; M6.4 needs none; M6.5 is a package).

## Open questions

- The ak3b's TE select and frequency update for 120 Hz: confirmed by measurement in M6.4.
- Does Hyprland pick gs-decon's card over simpledrm's without a config change, as on the 8 Pro? (M6.3)
- The maintainer's answers on #1, which can still change the routes (see "Decisions").

## Results

### 2026-11-15: the laptop (M6.0)

- **The display pool:** husky's range (`alloc-ranges` 0xc4000000, 256 MiB, for a 64 MiB pool) is free on the 8a. Stock's fixed reservations leave 0xc3090000 to 0xd8100000 empty (`seclog_mem` ends at 0xc3090000, the `log_*` regions start at 0xd8100000). The only overlaps are Android's dynamic pools (camera, face unlock, video, TUI), whose `alloc-ranges` span all of 2 to 4 GiB; they don't exist under our kernel.
- **gs-decon's modes are per SoC, not per phone.** `zuma_decon_data` carries the HK3's 1344×2992 modes. At probe, gs-decon compares the bootloader's scanout size with `modes[0]` and **refuses with "unexpected scanout size"** (`-ENODEV`) when they differ. So on the 8a it would stop safely at probe, and it needs a change before it can run (see "Decisions").
- **The ak3b's modes** (Google's `panel-google-ak3b.c`): 1080×2400, porches 32/12/26 (horizontal) and 12/4/26 (vertical), 168.498 MHz at 60 Hz and 336.996 MHz at 120 Hz. The arithmetic checks: 1150 × 2442 × 60 = 168 498 000. Google's size is 70×149 mm; the board file's `panel0` has the measured 64×141, and gs-decon's mode should match it.
- **This phone's panel is the production ak3b** (module ID `0x0080801E`, "PVT/MP" in Google's table, matching the bootloader's `panel_name` suffix `80801e`).
- **The ak3b's commands** for the driver:
  - refresh rate: test key on (`F0 5A 5A`), `60` 08/00 (HS60/HS120), TE select `B9` 30/31, the frequency update, test key off;
  - brightness: DCS `51`, normal range 209–3175 (2 to 800 nits); above it is high-brightness mode, which stays off;
  - sleep in and out.

  Nothing else: no gamma, no local HBM, no OTP.
- **The DSIM's 120 Hz timers:** #160's method needs the bootloader's 60 Hz values (`UNDERRUN_CTRL`, `CMD_TE_CTRL1`), read at probe. For 120 Hz, the TE pair is halved, and the underrun is reduced by the frame time saved (1e9/101 × (1/60 − 1/120) ns ≈ 82.5 µs) at the word clock. For akita's 1102 Mbit/s lanes that's 68.875 MHz, about 0x1633 word clocks. (Check: the same arithmetic gives the HK3's 0x2235 − 0x06a7.)

**What changes in the runbook:**
- **M6.1** enables `&decon0` and `&dsi0` (no panel yet), and loads gs_decon at stage 0 and gs_dsim_cmd with `allow_tx` off. Both only read: gs-decon logs the DECON and DPP0 state and then stops at the size check; gs-dsim-cmd's probe gives the bootloader's 60 Hz timers.
- **The kernel change for the modes** comes before stage 1 and stage 2.

### 2026-11-15: DECON and DSIM, read only (M6.1)

The kernel: `…g41d8a119be97`, M5's tree plus a `[test]` commit: the 64 MiB display pool, `&decon0` with the pool and the boot framebuffer, and `&dsi0` linked to it, with no panel node. A hand-placed `/etc/modprobe.d/omamobile-m61-hold.conf` blacklists `gs_decon` and `gs_dsim_cmd`.

| # | Test | Seen | Meaning |
| --- | --- | --- | --- |
| 63 | The boot | "reserved mem: 0x00000000d0000000..0x00000000d3ffffff (65536 KiB) map reusable display-pool"; neither display driver loaded; no new error lines; the screen on simpledrm as before | The pool lands in the checked gap |
| 64 | `modprobe gs_dsim_cmd` (`allow_tx` N) | DSIM version 0x02090100; the link's 60 Hz timers: **`UNDERRUN_CTRL` 0x1cf8, `CMD_TE_CTRL1` 0x2a82306d**; "unknown link timers … no rate switching" | The bootloader's 60 Hz values. The TE pair is the same as the 9a's (also a ~1100 Mbit/s link); the underrun differs |
| 65 | `modprobe gs_decon stage=0` | DECON version 0x07060000 (as the 8 Pro's G3 CAL), the frame counter running (0x472), `TRIG_CON` 0x3061, `HW_TE_CNT` 0x07080708; **DPP0 scanning 1080×2400** (`RDMA_IMG_SIZE`/`BLD_BG_SIZE` 0x09600438, source width 1080, height 2400) **from 0xfac00000**, the boot framebuffer. Stage 0 logs and stops; no errors | The bootloader leaves the 8a's display as gs-decon expects, at the 8a's size |

**The 8a's 120 Hz timers,** by #160's method from test 64: `CMD_TE_CTRL1` halved, 0x15411836; `UNDERRUN_CTRL` 0x1cf8 less 82.5 µs at the 68.875 MHz word clock (0x1633), **0x06c5**. The same arithmetic gives the 8 Pro's 0x06a7 from its 0x2235 exactly.

Slot B: 2 tries left.

### 2026-11-30: the 8a's modes and the refresh rate (M6.2)

The kernel: `…g9b4192b0023c`, `omamobile` at `ddf85b30d` plus M6.1's `[test]` DTS (moved onto the Wi-Fi pool; both pools kept) and two commits: "gs-dsim-cmd: Add the Pixel 8a's link timers" and "gs-decon: Pick the panel's modes by the scanout size". Built by `akita-build`, flashed to slot B by `bin/omamobile flash`. The M6.1 hold file stays.

| # | Test | Seen | Meaning |
| --- | --- | --- | --- |
| 66 | The boot | 2.075 s kernel + 3.398 s userspace; sshd at 4.6 s; Wi-Fi up; both pools placed (Wi-Fi 0xff000000, 16 MiB; display 0xd0000000, 64 MiB); neither display driver loaded; no new warnings | The two pools coexist |
| 67 | `modprobe gs_dsim_cmd` (`allow_tx` N) | The same registers as test 64, then **"link timers for 60 Hz"** instead of "unknown link timers" | gs-dsim-cmd recognises the 8a's link |
| 68 | `modprobe gs_decon stage=1` | The bootloader state as test 65, then "enabling frame start/done interrupts"; **no "unexpected scanout size"**. `stats`: `frame_start_mhz` 59805, `refresh_hz` 60, 300 frames in 5.005 s (59.9 Hz), frame done keeping pace, no flips or timeouts; no error or warning lines | The 8a's mode set is picked, and DECON's interrupts count the panel's 60 Hz |

(The first SSH after the flash failed for a laptop-side reason: the flash ran without the SSH agent, so its logins were refused and sshd's failed-login penalty dropped the next few connections. The phone was up at 5 s.)

Slot B: 2 tries left.

### 2026-11-30: the panel driver and the DRM device (M6.3)

The kernel: `…gb1fa06f4dba3`, M6.2's plus "dt-bindings: display: panel: Add the Google AK3B", "drm/panel: Add the Google AK3B panel" and a `[test]` commit with the panel node under `&dsi0`; `CONFIG_DRM_PANEL_GOOGLE_AK3B=m` added to `omamobile.config` (uncommitted). The M6.1 hold file stays.

| # | Test | Seen | Meaning |
| --- | --- | --- | --- |
| 69 | The boot | SSH at 6 s, system running, Wi-Fi up; the screen on simpledrm (`card0`); neither display driver loaded | As M6.2 |
| 70 | `modprobe gs_dsim_cmd` (`allow_tx` N) | "link timers for 60 Hz"; `panel_google_ak3b` autoloads and binds, "19440000.dsi.0 attached: 4 lanes, mode flags 0x400"; a backlight `19440000.dsi.0` at 1023 of 3175; no packet sent | The panel driver binds and stays silent until `allow_tx` |
| 71 | `sddm` stopped, `modprobe gs_decon stage=2 fbdev=0`, `sddm` started | "120 Hz needs the mif clock, gs_dsim_cmd.allow_tx and the panel" (expected: `allow_tx` off); "Initialized gs-decon 0.1.0 … on minor 2"; "flip-only KMS on DECON0, 1080x2400, up to 60 Hz (at 60 Hz)"; simpledrm's `card0` gone; Hyprland restarted and holds only `card2` (gs-decon) and `renderD128`. The owner: **the screen looks normal**. One new line, from the shared driver: "gs_decon_flip_timeout enqueued on deprecated workqueue" | **Gate (j) part 1:** the session scans out on gs-decon, no dumb buffer, no CPU copy |
| 72 | By hand, with a 1 s sampler for 90 s (`/root/m63-sampler.sh`) | **The owner: "it feels smoother … the animations are definitely a lot smoother", but the app switcher "doesn't feel like 60".** 4289 flips at the end, **no flip timeouts, no late flips**, flip latency 10.6 ms on average, 16.7 ms at most. While swiping, about 60 flips a second (65 to 68 per sample of about 1.1 s), the panel's rate; other stretches 30 to 55 a second, with the GPU at 150 to 302 MHz. **`events_unbound` never in the top five** (M5: 30 to 50 % of a core); panthor's workers once, at 2 %. The busiest: Hyprland (about 20 % while swiping), quickshell and its render thread | The CPU copy is gone and swiping runs at the panel's 60 Hz. The slower stretches are frames not drawn, not frames held back by the display: a GPU or shell question, not gs-decon's |

Slot B: 2 tries left.

### 2026-11-30: the panel, first try (M6.4)

| # | Test | Seen | Meaning |
| --- | --- | --- | --- |
| 73 | `allow_tx` on, then brightness 1023 (the driver reads the ID before its first command; there's no read-only trigger) | "panel ID 1e 80 80 is not an AK3B's: sending it no commands"; the write failed with `ENODEV`; **nothing was sent**; `allow_tx` off again. systemd-backlight had restored 603 at boot, also unsent | **The ID check works, but its bytes were the wrong way round:** ID1 (0xda) is 0x1e and ID3 (0xdc) 0x80. Google's module ID 0x0080801e has ID1 as its lowest byte, and the bootloader's suffix "80801e" prints ID3 first. Fixed in the driver commit (kernel `…g7417480b805c`) |

Slot B: 2 tries left.

### 2026-11-30: the panel, with the ID fixed (M6.4)

The kernel: `…g7417480b805c` (the driver commit with ID1 0x1e and ID3 0x80), flashed to slot B.

| # | Test | Seen | Meaning |
| --- | --- | --- | --- |
| 74 | `modprobe gs_dsim_cmd`, `allow_tx` on, brightness 603 (the level systemd-backlight saved) | "panel ID 1e 80 80"; the write returns 0. The owner: **the screen got darker** | The ID check passes, and the first command reaches the panel |
| 75 | Brightness 300, 1500, 2500, then 603, 4 s apart | Every write returns 0; no error lines. The owner: **"brightness followed fine"**, no flicker | Brightness works across the normal range |
| 76 | `sddm` stopped, `modprobe gs_decon stage=2 fbdev=0` with `allow_tx` on, `sddm` started | "flip-only KMS on DECON0, 1080x2400, up to 120 Hz (at 60 Hz)", then "120 Hz" 5.6 s later as Hyprland's first commit picks it; **599 frame starts in 5.007 s (119.6 Hz)**; no flip timeouts or late flips; flip latency 5.0 ms on average. The owner: **no flicker** | 120 Hz works: the AK3B's HS 120 and TE select, with the link timers from test 64 |
| 77 | By hand at 120 Hz, the 1 s sampler | While swiping, 125 to 137 flips per sample of about 1.1 s, so **the full 120 Hz**; other stretches 25 to 100 a second, as at 60 Hz. At the end: 9097 flips, **no timeouts, none late**, latency 4.4 ms on average and 11.8 ms at most. `events_unbound` once, at 1.2 %. Big cluster 50 to 58 °C. The busiest: Hyprland (about 13 %), quickshell's render thread (11 %) and quickshell (8 %). The owner: no flicker, "can't tell if it's smoother … the 60 fps was already smooth" | **Gate (j) by hand:** smooth at 60 and 120 Hz |

**Open, outside M6:**
- **Some stretches draw fewer frames than the panel's rate** (the app switcher, mostly), at 60 and 120 Hz alike, and with the GPU held at 723 MHz too (M6.3). Hyprland's log on gs-decon says "Explicit sync unsupported" and `supportsAsyncCommit: false`, as on the 8 Pro: Hyprland waits for each frame before it commits it. A driver improvement for gs-decon (all phones), or the shell's own frame rate; not M6's.
- **"gs_decon_flip_timeout enqueued on deprecated workqueue"**, once per boot, from the shared driver: a style warning (it should use `system_dfl_wq` or `system_percpu_wq`), for the maintainer.

Slot B: 2 tries left.

### 2026-11-30: the display at boot (M6.5)

omamobile-device-akita 0.1.9 (local; the number is set before the PR) on `…g7417480b805c`, installed by `tools/phone-install-package`. The M6.1 hold file moved to `/root/m6-held/`. Both boots through fastboot (`set-active=b`, so slot B's tries stay at 2).

| # | Test | Seen | Meaning |
| --- | --- | --- | --- |
| 78 | Boot 1 | SSH at 7.8 s. `omamobile-akita-display`: "panel google-ak3b.80801e: DSI commands allowed", "brightness of 19440000.dsi.0: level 1023 sent", "up: display"; "panel ID 1e 80 80"; gs-decon at 4.69 s "up to 120 Hz (at 60 Hz)", "120 Hz" at 12.0 s with Hyprland's first commit; Hyprland on `card2`; `sddm` at 3.06 s waits for the start. **`plymouth-start.service` failed: plymouthd SIGSEGV at 5.17 s**, in `ply_boot_splash_hide` → the script plugin → `ply_keyboard_remove_input_handler`, half a second after gs-decon took simpledrm's device | The display start works at boot. Plymouth (26.134) crashes when its simpledrm device goes away under it |
| 79 | Boot 2 | The same: "up: display", gs-decon at 4.44 s, "120 Hz" at 12.3 s, then "60 Hz" at 24.9 s when the screen blanked (DPMS off: black frames at 60 Hz, panel awake, as configured); plymouthd SIGSEGV again at 4.76 s | Repeatable, both the display and Plymouth's crash |
| 80 | `tools/phone-smoke` at 33 s | Every required row ok; **display ok: "card2-DSI-1 connected, 1080x2400"**; GPU, session, lock, touch, buttons, Wi-Fi, battery, thermal ok. Not ok: `plymouth-start.service` failed (test 78); the known `systemd-firstboot` first-boot row; one new dmesg line, brcmfmac's "TxCap blob found, loading" (an info line at error level, Wi-Fi's) | Gate (j) at boot, with Plymouth open |

| 81 | Boot 3, watched, with two drop-ins: `omamobile-akita-display.service.d/10-omamobile-plymouth.conf` (after `plymouth-start`, `ExecStartPre=-plymouth quit --retain-splash`) and husky's `plymouth-quit` retain-splash drop-in | **No failed units, no Plymouth crash.** Plymouth at 3.35 s; the start at 4.95 s (brightness 1023 sent, gs-decon "up to 120 Hz" at 5.00 s); `sddm` at 5.11 s, autologin, "Jumping to VT 1" at 6.51 s; **Hyprland starts at about 12.4 s** and its first commit switches to 120 Hz at 12.52 s; quickshell about 1 s later. Hyprland logged "Cannot commit when a page-flip is awaiting" twice at start. The owner: **the logo dimmed a little, about a second later a flicker across the screen, then a black gap of about 2 s before the lock screen** | The crash is fixed. The dim is the brightness reset (test 78). The black gap matches Hyprland's first frames before the shell's lock screen, at 12.5 s, the session's own start, not the handover at 5 s. The flicker's cause isn't in the logs; it's near the VT switch at 6.5 s |

| 82 | A comparison boot on simpledrm, as before M6: the display start masked and the `plymouth-quit` drop-in shadowed for one boot (both undone after) | 0 failed units; Plymouth at 3.25 s, `sddm` at 4.80 s, "Jumping to VT 1" at 6.30 s, Hyprland and quickshell at about 12 s (10 s on an unwatched run before it). The owner: **no dim; a slight split-second flicker on the Omarchy logo just before it goes black for a few seconds, then the lock screen** | **The flicker and the black gap were there before M6:** the session's own start. M6 adds only the dim (the brightness reset when nothing was saved). Hyprland starts at the same time on either card |

Open from M6.5:
- **Plymouth's crash at the handover: fixed** (test 81). Plymouth quits, keeping its frame, before gs-decon takes simpledrm away.
- **The brightness after boot is Google's default (1023)** when nothing was saved. systemd-backlight saves the level at shutdown, and every reboot here went through `reboot-to` (a direct `reboot(2)`, no shutdown), so `/var/lib/systemd/backlight/` stayed empty. A normal restart saves it.
- **A flicker, then a black gap of a few seconds before the lock screen** (tests 81, 82): the same on simpledrm, so the session's own start, not M6's.

Slot B: 2 tries left.


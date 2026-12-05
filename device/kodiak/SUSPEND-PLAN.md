<!-- SPDX-License-Identifier: MIT -->
# Suspend plan: s2idle first, then CPM SYS_SLEEP (kodiak / malibu)

Status (2026-12-05): **Read-only Stock D1 power, cpuidle, thermal (`19` zones), `da9188-rtc`, and `/sys/power/mem_sleep` (`deep` default!) facts hardware-verified; mainline Tier 1–8 CPM/MBA/SGIA/AOSS/SPMI/MAX77779/thermal/pinctrl work compiled and schema-verified offline (`status = "disabled"`).** On the Pixel 11 Pro XL (`kodiak`) running Stock `CP4A.261105.040.D1` (`6.12.81-android16-6-gf5369e7496cb-ab16467452-4k`) in RAM-only rescue on Slot B with all `108` UFS nodes `ro=1`, read-only sysfs checks confirm `da9188-rtc` is ready (`rtc0`), `wakeup_reasons` / `wakeup_count` / `suspend_stats` (`0/0`) are present, and `/sys/power/mem_sleep` defaults to `s2idle [deep]`, making `mem_sleep_default=s2idle` mandatory in bootargs (including `device/kodiak/device.conf` `VENDOR_CMDLINE`) on mainline until full CPM `SYS_SLEEP` support is implemented. Tensor G6 (`malibu`) replaces `cheetah`'s Samsung `FlexPMU`/`ACPM`/`S2MPG12` with Google's Central Power Manager (CPM) over MBA v3 queues (`0xea60000`/`0xea61000`), `DA9188`/`DA9189` PMICs, and `MAX77779` over `spmi_cpm`. Offline on `linux-omamobile` local staging branch `malibu-tier8-defconfig-hardening` (not yet published on GitHub), all Tier 1–8 drivers and DTBs compile `ARCH=arm64 LLVM=1 W=1` clean (pending human DCO `Signed-off-by:`).

Goal, in order of value:

1. **Prevent premature `PSCI SYSTEM_SUSPEND` (`mem`) crashes**: enforce `mem_sleep_default=s2idle` and `MemorySleepMode=s2idle` on mainline `kodiak` until CPM `SYS_SLEEP` wake masks and rail opmodes are implemented.
2. **Safe `s2idle` (`freeze`) with `da9188-rtc` and `gpio-keys` wakes**: validate PSCI `C2` (`idle-states` + tick broadcast timer), driver `.suspend`/`.resume` across UFS/USB/display/Wi-Fi/BT/AoC, `omamobile-sleepd`, and `PSCI SYSTEM_OFF`.
3. **Cable-out power telemetry (`tools/power-ab`)**: bring up `spmi_cpm` + `max77779-fg-spmi` / `max77779-charger-spmi` + `malibu_cpm_thermal` so awake, `s2idle`, and `SYS_SLEEP` current (`mA` / `mW`) are measured on `kodiak` directly.
4. **True standby (`CPM SYS_SLEEP`)**: implement full MBFS domain collapse (`google,mbu-power-controller`), `DA9188`/`DA9189` sleep opmodes, `aoss_alert_gpio`/SGIA wake routing, and CPM `syspm` suspend handshake to target Stock Android's `32–50 mA` standby regime.

Path abbreviations:

- `D1/` = Stock `CP4A.261105.040.D1` (`6.12.81-android16-6-gf5369e7496cb-ab16467452-4k`) RAM-rescue measurements (`kodiak` Slot B, UFS `ro=1`)
- `B1/` = Stock `CD1A.260905.001.B1` baseline (`device/kodiak/NOTES.md`)
- `L/` = `linux-omamobile` local staging branches (`malibu-tier1-core` through `malibu-tier8-defconfig-hardening` — not yet published on GitHub)

---

## 1. Facts with evidence

### 1.1 `mem_sleep` trap, RTC, and wake/cpuidle baseline (`D1/`, `L/`)

| What | Value | Evidence |
| --- | --- | --- |
| Active `mem_sleep` mode in rescue | `/sys/power/mem_sleep` reads `s2idle [deep]` (`deep` selected by default), `0/8` MBFS debugfs domains visible in rescue | `D1/live sysfs` (`/sys/power/mem_sleep`) [V] |
| Mandatory `s2idle` bootarg check | Stock DTB and `malibu.dtsi` declare `psci { compatible = "arm,psci-1.0"; method = "smc"; }`; `device/kodiak/device.conf` `VENDOR_CMDLINE` does not yet include `mem_sleep_default=s2idle`, so bootargs must add `mem_sleep_default=s2idle` before any mainline PSCI/suspend test until Gate S5 | `D1/live DT`, `device/kodiak/device.conf` [V] |
| RTC & suspend sysfs | `da9188-rtc` bound at `/sys/class/rtc/rtc0` (`da9188-rtc`), `/sys/power/wakeup_count` and `wakeup_reasons` present, `/sys/kernel/debug/wakeup_sources` / `suspend_stats` (`success=0`, `fail=0`) | `D1/live sysfs` [V] |
| `cpuidle` & `cpufreq` policies | Idle-vs-load read-only `cpuidle` sysfs deltas: `cpuidle` usage `+1793`, time `+22576118 us`; 3 clusters (`policy0` CPUs 0–1 `394..2649 MHz`, `policy2` CPUs 2–5 `394..3379 MHz`, `policy6` CPU 6 `788..4109 MHz`, governor `schedutil`, `sched_pixel` available); stock DT defines PSCI CPU `C2` (`0x40000003`, `local-timer-stop`) and `CLUSTER*_C3` `domain-idle-states` | `D1/live sysfs`, `D1/stock DTB` [V] |
| Thermal & regulator rescue state | `19` live thermal zones (`13` valid, `6` idle `-ENODATA`, hottest `DSU` `28 °C` idle -> `30 °C`, `MID` `26 °C -> 35 °C` under load); `104` regulators total (`13` enabled in rescue); `/sys/class/power_supply` absent (`spmi@ebf1000` `8` entries unbound) | `D1/live sysfs` [V] |

### 1.2 Tensor G6 (`malibu`) CPM architecture vs `cheetah` (`gs201`) (`D1/`, `L/`)

| Subsystem | `cheetah` (`gs201`) | `kodiak` (`malibu`) | Evidence |
| --- | --- | --- | --- |
| SoC power manager | Exynos `FlexPMU` + `ACPM` (`S2MPG12`/`S2MPG13`) | Google CPM over MBA v3 queues (`cpm_tx @ 0xea60000`, `cpm_rx @ 0xea61000`): LPCM (`0x08`), Regulator (`0x0a`), MBFS (`0x14`), Thermal (`0x0c`), `cpm_irq` | `L/malibu.dtsi`, `D1/stock DTB` [V] |
| Main / sub PMIC | `S2MPG12` / `S2MPG13` | `DA9188` (`pmic-id-main = [0f]`) + `DA9189` (`pmic-id-sub = [0e]`) behind CPM (`da9188-regulator`, `da9188-rtc`, `da9188-gpio`, `da9188-vgpio`) | `D1/live sysfs`, `L/malibu.dtsi` [V] |
| Fuel gauge / charger | `MAX77759` on I2C | `MAX77779` on `spmi_cpm` (`spmi@ebf1000`: `@3` charger, `@4` TCPC, `@6` fuel gauge, `@f` PMIC/IRQ -> `aoss_alert_gpio 0x60`) | `D1/live DT`, `L/malibu-kodiak.dts` [V] |
| Wake / interrupt routing | Exynos ALIVE EINT + PMU `WAKEUP_INT_EN` | `aoss_sgia` (`0xe6020c0`) -> `aoss_alert_sgia` (`0xe602060`) -> `aoss_alert_gpio` (`0xe500000`), subsystem SGIAs (`hsion`, `hsios_ufs`, `lsioe`, `fabstby`), `cpm_irq` | `L/malibu.dtsi` [V] |
| Reference standby floor | `cheetah`: `434 mA` awake screen-off -> `312 mA` `s2idle` (`228 mA` modem-off night) vs `32–50 mA` Stock `SYS_SLEEP` | `kodiak` battery `~5265 mAh`; Stock `SYS_SLEEP` and Linux `s2idle` `mA` not yet measured (`/sys/class/power_supply` empty in rescue) | `device/cheetah/SUSPEND-PLAN.md` [V], `kodiak` [U] |

### 1.3 Open unknowns (`[U]`)

1. Exact CPM `syspm` destination/payload format and wake-source mask handshake sent immediately before `PSCI SYSTEM_SUSPEND` (`[U]`).
2. Hardware tick broadcast timer feeding `CPU_*_C2` (`local-timer-stop`) since `malibu.dtsi` has no `exynos-mct` (`[U]`).
3. Whether `PSCI SYSTEM_OFF` powers off `kodiak` cleanly or reboots (must be verified before `upower` `CriticalPowerAction=PowerOff`) (`[U]`).
4. Live cable-out `kodiak` Stock Android and Linux `s2idle` / `SYS_SLEEP` discharge currents (`mA`/`mW`) (`[U]`).

---

## 2. Design and options

1. **Mandatory `s2idle`-first safety lock (`mem_sleep_default=s2idle` + `MemorySleepMode=s2idle`):**
   - Just like `gs201` (`device/cheetah/SUSPEND-PLAN.md` §1), `malibu` inherits `arm,psci-1.0`. Calling `mem` (`PSCI SYSTEM_SUSPEND`) before CPM `syspm` wake masks, `DA9188` sleep opmodes, and pad PDN states are wired will fail to wake or trigger a watchdog reset (`[I]`). Enforcing `mem_sleep_default=s2idle` in `/chosen/bootargs` and systemd `sleep.conf.d` eliminates accidental `deep` sleep while `s2idle` is brought up.
2. **Use `spmi_cpm` + `max77779fg-spmi` for cable-out `power-ab` baselines before tuning `s2idle`:**
   - Do not extrapolate `cheetah` `mA` figures to `kodiak`. Bring up `spmi-google-malibu` + `max77779_battery` SPMI (with `max77779_charger` SPMI and `tcpci_maxim_spmi` gated cleanly) so `current_now`/`current_avg`/`charge_now` can be logged cable-out by detached `systemd-run` scripts (`[I]`).
3. **Stage `s2idle` before `SYS_SLEEP` (`S2`–`S4` -> `S5`):**
   - `s2idle` validates `da9188-rtc`, `gpio-keys`, `C2` idle, UFS Hibern8 (`spm_lvl` equivalent / `HsioSUfsPrep.v`), display DPMS, Wi-Fi D3, BT, AoC, and `omamobile-sleepd` without depending on EL3/CPM `SYS_SLEEP` tables (`[I]`).
   - Only after `s2idle` soaks pass should Gate S5 add full `google,mbu-power-controller` MBFS domains, `DA9188`/`DA9189` `PWREN` sleep opmodes, and `cpm` `syspm` suspend RPCs (`[I]`).

---

## 3. What was built (local staging branches on `linux-omamobile`, not yet published on GitHub)

### Kernel (`linux-omamobile`)

| Local staging branch | Subject | Scope |
| --- | --- | --- |
| `malibu-tier1-core` (not yet published) | MBA v3, CPM I/O, SGIA, AOSS alert GPIO, WDT, base DTS | `google-malibu-mba.c`, `clk-google-malibu-cpm.c`, `irq-google-malibu-sgia.c`, `gpio-google-malibu-aoss-alert.c`, `google-malibu-wdt.c` |
| `malibu-tier3-ufs` (not yet published) | CPM UFS domains/clocks/rails & `ufs-malibu` Hibern8 | `clk-google-malibu-cpm.c`, `ufs-malibu*.c`, `ro=1` guard |
| `malibu-tier6-soc-complete` (not yet published) | Tier 6 thermal, RTC, ramoops, and watchdog DTS nodes | `da9188-rtc`, `tmu-thermal` / `ntc-thermal` + 19 `thermal-zones`, `ramoops@95200000`, `watchdog_cl0/cl1` (`status = "disabled"`) |
| `malibu-tier7-spmi-drivers` (not yet published) | MAX77779 MFD/charger/battery SPMI split | `max77779{,-spmi}.c`, `max77779_charger{_spmi}.c`, `max77779_battery{_spmi}.c` |
| `malibu-tier8-defconfig-hardening` (not yet published) | Full `defconfig` + `=m`/`=y` + `CONFIG_PM=n` build hardening | `0` warnings/errors across Tier 1–8 targets |

Not built yet on `linux-omamobile`: `da9188-rtc` driver, `irq-google-cpm`, full `google,mbu-power-controller` MBFS / `DA9188` sleep opmodes, `PSCI` `idle-states` + verified broadcast timer, and `cpm` `syspm` `SYS_SLEEP` RPCs.

---

## 4. Risks

- **Accidental `PSCI SYSTEM_SUSPEND` (`mem`) reset:** Triggering `deep` sleep without CPM `syspm` wake masks and pad PDN retention hangs or resets the phone via watchdog. Keep `mem_sleep_default=s2idle` locked until Gate S5 (`[V]`/`[I]`).
- **Unclean `C2` broadcast timer:** Enabling `local-timer-stop` `idle-states` without a working hardware broadcast timer either forces `bc_hrtimer` (keeping one core awake) or misses timer wakes (`[I]`).
- **Premature domain gating (`pd_ignore_unused` removal):** Dropping `pd_ignore_unused` before all bootloader-active consumers (`dpu.v`, `hsio_*`, `lsio_e`) hold proper `genpd` references can cut power under live DMA or crash the SoC (`[I]`).
- **`upower` premature shutdown vs reboot:** `upower` `CriticalPowerAction=PowerOff` must stay disabled on `kodiak` until `PSCI SYSTEM_OFF` is verified to power off rather than reboot (`[I]`).

---

## 5. Gated runbook

Ask the human before any flash, reboot, sleep test, or cable-out power test (`AGENTS.md` §1). Hardware gates below are deferred until an attended Slot-B boot window with human sign-off and verified read-only Slot-A / calibration protections.

### Gate S0 — Read-only Stock D1 sysfs, thermal, cpuidle, and `mem_sleep` baseline (completed on D1)

- **Commands:** Read-only sysfs inspection (writes nothing and triggers no suspend): `cat /sys/power/mem_sleep`, `cat /sys/class/rtc/rtc0/name`, `grep . /sys/power/suspend_stats/* /sys/power/wakeup_count`, `grep . /sys/class/thermal/thermal_zone*/type`, `cat /sys/class/thermal/thermal_zone*/temp`, `cat /sys/devices/system/cpu/cpuidle/state*/{usage,time}`, `grep -l enabled /sys/class/regulator/*/state`, `ls -l /sys/class/power_supply/`, and `cat /sys/block/sd*/ro`.
- **Expect/Pass:** `da9188-rtc` present (`rtc0`), `19` thermal zones and `cpuidle` counters active, `/sys/power/mem_sleep` reports `s2idle [deep]` (confirming `mem_sleep_default=s2idle` is required on mainline), `sda..sde/ro == 1`.
- **Stop if:** Any UFS disk/partition has `ro != 1`.
- **Rollback:** None (read-only).
- **Risk:** None.

### Gate S1 — Offline compile, `s2idle` guard audit, and schema check (completed)

- **Commands:** Verify local staging branch `malibu-tier8-defconfig-hardening` (not yet published on GitHub) with `ARCH=arm64 LLVM=1 W=1`, `dt_binding_check`, `CHECK_DTBS=y W=1 google/malibu-kodiak.dtb`, and inspect `/chosen/bootargs` via `dtc -I dtb -O dts` (plus `device/kodiak/device.conf` `VENDOR_CMDLINE`) to verify `mem_sleep_default=s2idle` is set for bring-up.
- **Expect/Pass:** `0` compiler/schema warnings; `mem_sleep_default=s2idle` enforced in bootargs for bring-up.
- **Stop if:** Any `W=1` warning or DT schema failure.
- **Rollback:** Fix branch commit before hardware testing.
- **Risk:** None.

### Gate S2 — Mainline telemetry (`max77779fg-spmi`), `C2` broadcast check, and `s2idle` smoke (`rtcwake -m freeze`)

- **Commands:** On Slot B (`mem_sleep_default=s2idle`, `--watchdog`, `/dev/kmsg` streaming): enable `spmi_cpm` + `max77779-pmic-spmi` + `max77779-fg-spmi` + `da9188-rtc` + `gpio-keys`; verify `/sys/power/mem_sleep` shows `[s2idle]`, verify broadcast clockevents device and `PSCI SYSTEM_OFF` behavior, and run `rtcwake -m freeze -s 15` (`5` cycles, then `20` cycles).
- **Expect/Pass:** `suspend_stats/fail == 0`, `pm_wakeup_irq` reports `da9188-rtc`, `/sys/class/power_supply/*` reports valid `current_now`/`voltage_now`, zero UFS errors.
- **Stop if:** Wake fails, watchdog resets, or `mem_sleep` shows `[deep]`.
- **Rollback:** Reboot without overlay; restore `mem_sleep_default=s2idle`.
- **Risk:** Medium.

### Gate S3 — Detached cable-out `s2idle` floor (`omamobile-sleepd` + `power-ab`)

- **Commands:** Unplug USB cable under detached `systemd-run` logging to local storage: measure Stock Slot A overnight `mA` baseline and Slot B mainline `s2idle` (`omamobile-sleepd`, screen-off lock, Power wake, dark resume) across `power-ab --phase 600 s2idle`.
- **Expect/Pass:** Reproducible cable-out `mA`/`mW` measurements for both Stock Android and mainline `s2idle`, 0 missed Power wakes, 0 lock flashes.
- **Stop if:** Auto-sleep hangs or battery guard trips (`malibu_cpm_thermal` > safe threshold).
- **Rollback:** Toggle `omamobile-sleep` off in Quick Settings (`omamobile-device-kodiak` keeps `auto-sleep-default` unset until verified).
- **Risk:** Medium (requires cable-out recovery path).

### Gate S4 — Subsystem `s2idle` (Wi-Fi D3, BT, AoC, modem) & Gate S5 (`CPM SYS_SLEEP`)

- **Commands:** Add Wi-Fi `BCM4390` D3, BT `da24000.uart`, AoC, and modem `a900a` (behind its suspend inhibitor until proven) one subsystem per boot; once CPM `syspm` handshake, `DA9188` sleep opmodes, and SGIA/AOSS wake masks are ready, run single-shot `rtcwake -m mem` with `cpm_tracepoint_buff` / `bl31-log` inspection and cable-out `power-ab`.
- **Expect/Pass:** Clean `mem` wake with `0` failures and cable-out standby approaching Stock Android's `32–50 mA` regime.
- **Stop if:** Any `mem` wake hang, watchdog reset, or radio data loss.
- **Rollback:** Keep `mem_sleep_default=s2idle` and modem suspend inhibitor active.
- **Risk:** High (Gate S5 touches EL3/CPM system-wide power collapse).

---

## 6. Results and open questions

### 6.1 Results

- **2026-12-05 (`6.12.81-android16-6-gf5369e7496cb-ab16467452-4k`, Stock D1 RAM-rescue on Kodiak Slot B, `ro=1`):**
  - Read-only sysfs checks (`/sys/power/mem_sleep`, `/sys/class/rtc/rtc0/name`, `/sys/power/suspend_stats/*`, `/sys/class/thermal/thermal_zone*`, `/sys/devices/system/cpu/cpuidle/state*`, `/sys/class/regulator/`, `/sys/class/power_supply/` — writes nothing): `da9188-rtc` (`rtc0`) and `wakeup_reasons`/`wakeup_count`/`suspend_stats` (`0/0`) present; `/sys/power/mem_sleep` defaults to `s2idle [deep]`; `19` thermal zones (`13` valid, `DSU` `28->30 °C`, `MID` `26->35 °C`), `cpuidle` usage delta `+1793` (`+22576118 us`), `104` regulators (`13` enabled), and `/sys/class/power_supply` empty in rescue.
- **2026-12-05 (Offline compile & schema check on local staging branch `malibu-tier8-defconfig-hardening`, not yet published on GitHub):**
  - Full `defconfig` + modular (`=m`) + built-in (`=y`) + `CONFIG_PM=n` builds, `dt_binding_check`, `CHECK_DTBS=y W=1 google/malibu-kodiak.dtb`, and `checkpatch.pl --strict --no-tree` passed with `0` code warnings/errors (human DCO `Signed-off-by:` pending).

### 6.2 Open questions

1. What exact CPM mailbox destination and payload format trigger `SYS_SLEEP` / wake-source arming prior to `PSCI SYSTEM_SUSPEND`?
2. Which hardware clocksource/timer provides tick broadcast during `CPU_*_C2` (`local-timer-stop`) on `malibu`?
3. What is `kodiak`'s actual measured cable-out Stock Slot A `SYS_SLEEP` current (`mA`) vs mainline `s2idle` (`mA`)?

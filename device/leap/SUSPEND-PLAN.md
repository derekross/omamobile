<!-- SPDX-License-Identifier: MIT -->
# leap: suspend (s2idle)

Status (2026-12-02): the first s2idle attempt reset the phone into stock
with no record ([NOTES](NOTES.md)). The shell's auto-sleep toggle is off;
keep it off until this plan passes.

Kernel branch `omamobile-leap-pstore` (on `omamobile-leap-haptics`,
worktree `wt-leap-haptics`, output `out-leap-haptics`): `0695b1dbf` makes
the reserved ramoops region (`0xae000000`, 384 KiB, stock's) a pstore with
a 256 KiB console. Image `out-leap-haptics/chain-leap/images/boot-chain.img`
(sha256 prefix `63dc6133c5fbfc56`), same kernel and modules as the haptics
image, `mem_sleep_default=s2idle`.

## Recovery after a hang (read first)

Stock uses the same ramoops region, so a reset that boots stock overwrites
the record. If the phone stops answering: **hold Volume Down + Power and
keep both held** through the reset until the fastboot screen, so stock
never starts. Then RAM boot the image and read `/sys/fs/pstore/` before
anything else. If stock starts anyway, choose nothing in its recovery.

## Step 1: pstore works (read-only, after the boot)

Boot the image with the trial guard. Expect `ramoops: using 0x60000@0xae000000`
in the kernel log and `/sys/fs/pstore` mounted. Optional proof: `echo c >
/proc/sysrq-trigger` crashes the kernel on purpose; after the button route
to fastboot and a RAM boot, `/sys/fs/pstore/console-ramoops-0` (or
`dmesg-ramoops-0`) holds the crash. Risk: the same as the hang itself;
only with the owner's yes.

## Step 1 results (2026-12-02)

The pstore image booted (boot `b8dabdbd`): `ramoops: using
0x60000@0xae000000`, console `ramoops-1` registered, `/sys/fs/pstore`
mounted, `mem_sleep` `[s2idle]`. Three deliberate crashes (`sysrq c`):

1. With `kernel.panic=0`, then Vol Down + Power held into fastboot, pstore
   was empty. A button reset does not keep the region.
2. With `panic=10`, the phone reached stock recovery: there was no
   bootloader request. The owner then forced fastboot by buttons, and
   pstore was empty.
3. With `panic=10` and the bootloader request written ahead into the PMIC
   SDAM (`spmi_sdam0` offset `0x48`, value `0x04`, mode-bootloader 2 in bits
   1-7, the same byte `reboot-to bootloader` writes), the kernel froze
   instead of restarting after 10 s. SSH and ping were gone, the gadget
   stayed enumerated, and there was no fastboot for more than 3 minutes.
   Some minutes later the phone buzzed (the PMIC's power-on vibration) and
   came up **in fastboot by itself**, the request consumed. pstore was
   empty: that restart was a cold power cycle.

Findings:

- **A kernel panic does not restart leap.** The restart call hangs, and
  some minutes later a cold reset follows (a PMIC or watchdog timeout).
  `panic=10` is no use here.
- **ramoops cannot catch these failures.** A button reset and the late
  cold reset both lose RAM. The region stays enabled; it costs nothing.
- **A bootloader request written ahead of a risky test makes any later
  reset land in fastboot instead of stock.** That keeps stock off
  `userdata`, keeps `persist` unchanged, and needs no buttons. Use it
  before every suspend test. A reboot through `reboot-to` consumes it
  anyway.

## Step 2: find the failing stage with pm_test (one level per boot)

`/sys/power/pm_test` makes a suspend stop at a level, wait 5 s and resume:
`freezer`, `devices`, `platform`, `processors`, `core`. Each level runs
once, attended, on the cable, from a detached unit so SSH can drop:
`echo LEVEL > /sys/power/pm_test; echo freeze > /sys/power/state`, then
`echo none > /sys/power/pm_test`.

- Pass: SSH back within 60 s, `PM: suspend exit` in the log, no oops.
- Stop: a hang; follow the recovery above, read pstore, record it.
- Order: freezer, devices, platform, processors (core does not apply to
  s2idle). The first level that hangs names the stage; the devices level
  usually names a driver's suspend callback in the console.

Only after every level passes: one real s2idle with an RTC wake.

Before each level, write the bootloader request (`0x04` at `spmi_sdam0`
`0x48`), so a hang ends in fastboot on its own, after some minutes and a
buzz. Without pstore the level itself is the evidence. For more detail,
`pm_debug_messages` and `pm_print_times` go into the journal as long as a
level resumes.

## Step 2 results (2026-12-02, boot `91c87d4d`, one boot)

The bootloader request was written first. `pm_debug_messages` and
`pm_print_times` were on. Each level ran from a detached unit:

| Level | Result |
| --- | --- |
| `freezer` | Pass. Tasks froze in 1 ms, the 5 s wait ran, `PM: suspend exit`, SSH back at 13 s. |
| `devices` | Pass. Every driver's suspend and resume returned 0, and resume took 184 ms (slowest: goodix touch 129 ms, cfg80211 68-198 ms, dwc3 resume 49 ms). `PM: suspend exit`, SSH back at 22 s, no oops or warning. |
| `platform` | **Reset.** The phone was in fastboot 27 s after the start, by itself (the request held). pstore was empty again, so even this fast reset loses the region. |

So the failure is in what `platform` adds over `devices`: the drivers'
`suspend_late` and `suspend_noirq` callbacks (interrupts off), and the
s2idle platform hooks. Every driver's normal suspend is fine.

Open: why pstore never keeps anything. The chain loader's stage-1 kernel
runs first; if it initialises ramoops it may clear the region before
stage 2 starts. An orderly `reboot-to bootloader` followed by a RAM boot
would show whether the region survives even a clean reboot.

### The stage-1 fix did not bring pstore back (2026-12-02)

With stage 1 built without `PSTORE_RAM` (`ad1e9f05`, image `2ef5a7d7`), the
region still came back empty. A marker line went into the running boot's
log, then `reboot-to bootloader`. The reboot hung in
`msm_kms_shutdown` (`drm_atomic_helper_swap_state`, as before), so the
restart was a sysrq `b`: a warm reset with no shutdown, back in fastboot
within 3 s (the request held). After the RAM boot stage 2 registered
ramoops (`0x60000@0xae000000`, deflate, `ramoops-1` console) and found
nothing, so no record held the marker.

Stage 1 no longer touches the region, so what clears it sits between the
reset and stage 2: the bootloader on a warm reset, its `fastboot boot`
download buffer (64 MB per boot, address unknown), or the kexec segments.
Two cheap tests tell them apart without a kernel build:

1. Boot with `dyndbg="file ram_core.c +p"` on the stage-2 command line.
   `persistent_ram_post_init()` then logs the signature it found: zero
   means the RAM was cleared, other bytes mean something wrote over it.
2. Note where kexec puts stage 2's segments (`kexec_file_load` debug in
   stage 1) and compare with `0xae000000`.

Every orderly reboot on this kernel still hangs in `msm_kms_shutdown`, so
`reboot-to` needs a sysrq `b` behind it until that is fixed.

### The RAM does not survive a reset; pstore is out (2026-12-02)

Stage 2 was booted with `initcall_blacklist=ramoops_init` (image `eccf1aba`),
so nothing in Linux touched `0xae000000`, and the region was read raw
through `/dev/mem` (32-bit aligned reads; byte reads take a bus error on
the device mapping). On a ramoops boot that read shows the live console
record (`DBGC` at `0x20000`), so the method works.

- **Cold reset** (sysrq `b`, reboot mode `cold`, PSCI `SYSTEM_RESET`): the
  marker written before it was gone. 93 % of the region read zero and the
  rest was sparse one- and two-bit noise, the pattern of DRAM left
  unrefreshed, not text.
- **Warm reset** (`echo warm > /sys/kernel/reboot/mode`, then sysrq `b`,
  so PSCI `SYSTEM_RESET2`): the phone froze on its last frame, off the
  network, and did not reset itself in 8 minutes. Vol Down + Power got it
  to fastboot. After that hard reset the region was almost all zero again
  (721 nonzero bytes against 27,221, the 313 that matched most likely
  stuck bits).

So on leap the RAM is lost on the reset Linux can do, and the warm reset
that would keep it hangs, most likely the same hang as a panic's restart.
pstore will not record the `platform` failure. The next step finds the
failing callback by elimination instead: unbind or blacklist driver groups
that have `suspend_late`/`suspend_noirq` callbacks and rerun
`pm_test=platform`, with the bootloader request written first.

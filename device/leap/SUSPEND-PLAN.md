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

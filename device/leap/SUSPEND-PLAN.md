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

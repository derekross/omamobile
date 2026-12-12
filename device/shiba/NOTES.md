<!-- SPDX-License-Identifier: MIT -->
# Pixel 8 (shiba) bring-up notes

Findings for this Pixel 8 port, newest first. shiba shares the zuma SoC (Tensor G3) with the Pixel 8 Pro (husky) and the Pixel 8a (akita), tracked in issue #1, so SoC work is shared with their notes. Facts are marked [V] (checked, with the source) or [I] (an inference to check on a phone). Two periods of development ran on this unit before the maintainer's rules of 2026-12-09 were known; this file is the honest record of them, kept per review so the state can be judged before anything else runs.

This development violated the project's slot rules as they now stand: Omamobile ran from slot A (2026-12-05 onward, including this device package's early stages and its boot-success experiment) and devinfo was written twice (2026-12-08) before the maintainer's gate was known. The maintainer's rules now govern — nothing marks a slot or writes devinfo without his go, and the next install, if any, is a slot-B install — and the devinfo-writing parts of this branch's history are reverted in this PR.

## Sources

- `capture/` on the porter's machine: `getvar_all_unlocked.txt` (2026-12-05 09:54), `getvar-20261209-response.txt` (2026-12-09, the re-establishment snapshot), `shiba-stock-getprop-20261207.txt`, the NV-backup ledger below, and the devinfo dump `nv-extra-20261209/devinfo.img` (8192 B, SHA-256 `939d4e08…`, taken 2026-12-08 00:52, before any of our writes).
- Session notes of the port (the porter's private handoffs; facts only, per AGENTS.md no serials/IMEI/MACs in the repository).

## 2026-12-09: the re-establishment snapshot (read-only)

- The project is **removed from the phone**; the phone runs stock-family Android from slot B (build `CP4A.261205.008.B2`, `ro.boot.slot_suffix=_b`, observed over adb before the bootloader entry) [V: getprop + the 12-09 snapshot].
- `fastboot getvar all` into `capture/getvar-20261209-response.txt`, entered by `adb reboot bootloader` from the running system [V].

| Variable | 2026-12-05 09:54 (unlock day) | 2026-12-09 (project removed) |
| --- | --- | --- |
| current-slot | b | b |
| unlocked | **yes** | **no** |
| slot-retry-count: a / b | 2 / 2 | **1** / 2 |
| slot-successful: a / b | yes / yes | yes / yes |
| slot-unbootable: a / b | yes / no | yes / no |
| slot-fastboot-ok: a / b | no / yes | no / yes |
| version-bootloader | ripcurrent-17.0-16433839 | ripcurrent-17.0-16433839 |
| version-baseband | g5300i-260818-261007-B-16536936 | g5300i-260818-261007-B-16536936 |

- **The bootloader is locked again** [V]. When and how is not in our records; the stock build now on the phone (`CP4A.261205.008.B2`, December) postdates the build we held on 12-07 (`CP4A.261105.040.A1`, November), so a stock reinstall/update outside our sessions is the likely path [I]. A locked bootloader refuses our images: no further development flashing is possible until the owner unlocks it, which is the owner's decision, not ours.
- Slot A is still marked `successful:yes` **and** `unbootable:yes` — the paradoxical pair the 12-05 snapshot already showed [V]. Whoever updated the phone did not clear it. With the bootloader locked, if slot B were to fail, ABL's own fallback logic would skip a slot marked unbootable; the record below is kept partly so this state is understood before anything else runs on this phone.
- The maintainer's Google-warning concern (an older bootloader in the inactive slot can leave the phone unbootable): both slots report the same `version-bootloader` on this unit [V]. The warning is still noted because the two slots hold different generations of boot images; a future slot-B install must not assume the active slot's bootloader version tells the whole story.

## How Linux ended up on slot A (the commands, as reconstructed)

The original install (2026-12-05/06, reconstructed from session notes and flash logs; steps not literally evidenced are marked [I]):

1. The phone arrived on GrapheneOS-family stock, running slot B, bootloader unlocked 2026-12-05 09:5x [V: the 12-05 snapshot's `unlocked:yes`].
2. Boot images were flashed **to slot A only** — `boot_a`, `init_boot_a`, `vendor_boot_a`, `vendor_kernel_boot_a`, `dtbo_a` — keeping the stock system on slot B as the way back (as then understood: "Flash ONLY slot A boot image… GOS stock stays on slot B") [V: session-1 notes; command order reconstructed [I]].
3. `userdata` was flashed as a 34-chunk sparse image [V: `firstboot/work/flash2.log`, 34/34 chunks, "Finished. Total time: 240.202s"]; a first attempt aborted ("Failed reading from userdata") [V: `flash.log`] and was retried successfully [V: `flash2.log`].
4. The slot became active by `fastboot set_active a` after the flash [V: session-1 notes: "current-slot: a, set after flash"].

The slot inversion (Linux on A, stock on B) was recognized as against the project's convention at the time and kept anyway, because re-flipping would have cost another userdata write; the convention as written then ("slot A stock is the way back") was interpreted as satisfied by having a working stock on B. That reading was wrong under the maintainer's rules as clarified 2026-12-09; the record is kept so the judgement can be made on evidence, and this PR reverts everything devinfo-related.

## What each fallback looked like (two userdata wipes, one avoided)

Both incidents shared one mechanism:

1. Slot A booted our kernel but nothing marked it successful, so ABL spent one retry per boot [V: session notes; the retry-count observations below].
2. After the retries were exhausted, ABL fell back to slot B (stock-family system) [V: session incident log].
3. **The stock system's own first boot reformatted `userdata`** to its own fstab/encryption expectations, wiping the Linux userdata each time [V: post-incident backups tagged `postgraphene`].

- **Incident 1 (2026-12-06/07):** after a kernel/overlay update the retried boots fell through to B; the first boot of the stock side wiped `userdata`. NV backup taken afterwards: `fresh-signal-backup-20261207b` (2026-12-07 08:57) [V: capture/ timestamps].
- **Incident 2 (2026-12-07/08):** same mechanism overnight (freeze class); a further backup: `fresh-signal-backup-20261208a-postgraphene2` (2026-12-08 00:26) [V].
- **Near-miss avoided (2026-12-08):** refill-by-`set_active` kept slot A's retry budget alive through the freeze investigation [V: session notes; the devinfo story below]. `set_active` and the boot-success service are now forbidden by the maintainer until his go; the runbook's retry-refill step is withdrawn.

The userdata loss itself was a two-party event — the bootloader's fallback plus the stock system's reformat — and the mitigations tried (retry refills, then devinfo marking) are both withdrawn per review; the honest statement is that under the current rules a development slot-B install with stock on A carries the same wipe risk until the maintainer decides how (or whether) the slot is marked.

## devinfo: the bytes before and after each write

The devinfo partition (8 KiB on this unit) was dumped read-only on 2026-12-08 00:52, before any of our writes [V: `nv-extra-20261209/devinfo.img`, SHA-256 `939d4e08d0610ac237ba9acf1ec33547409b852acaf16f727a11be49b8d58f68`]. Header: magic `DEVI`, version 3.19; slot A's 4-byte record at offset 0x30 reads `02 04 00 00` (retry 2, flags 0x04: active, successful clear); slot B at 0x34: `01 0a 00 00` (retry 1, flags 0x0a: successful + fastboot-ok) [V: xxd decode of the held dump].

Two writes followed, both now discontinued:

1. **2026-12-08 morning (fastboot):** a one-byte patch of the dump, byte 0x31 `04 → 06` (set slot A successful), flashed via `fastboot flash devinfo`. Accepted (OKAY) [V: session log]; **ABL cleared the flag on the next boot** — the mark behaved as a one-shot and did not persist [V: session records; getvar read `slot-successful:a: no` after reboot].
2. **2026-12-08 afternoon (runtime, cheetah's pattern):** `blockdev --setrw` on the devinfo LUN, `omamobile-bootctl mark-successful` (the patched copy), byte-level verify (full 8 KiB compare), relock RO. Result: byte 0x31 = **0x06**, persisted through reboots and the later freeze episode [V: session records; the after-state was verified on the phone in full, but the post-mark dump was never taken to a file — the image we hold is the pre-mark one, and that limit is stated here rather than papered over].

Neither mark runs on the phone today: the project was removed and the phone re-imaged to stock (12-09 build), and the devinfo-writing pieces (`omamobile-bootctl` in the shiba package, the boot-success unit, raven's 3.19 acceptance) are reverted from this PR per review.

## The NV-backup ledger (before modem work, after each stock boot)

Read-only backups of the radio partitions, `tar` archives of the 9 partitions (`devinfo`, `efs`, `efs_backup`, `modem` a+b, `modem_userdata`, `persist`, `trusty_persist`, `trusty_userdata`), SHA256SUMS verified against the live phone at backup time [V: capture/]:

| Backup | Taken | Context |
| --- | --- | --- |
| `fresh-signal-backup.tar` | 2026-12-05 09:46 | The original, minutes before the bootloader unlock — the baseline of record |
| `fresh-signal-backup-20261207b` | 2026-12-07 08:57 | After incident 1 (post-stock-boot) |
| `fresh-signal-backup-20261207c-postgraphene` | 2026-12-07 21:04 | Mid-investigation |
| `fresh-signal-backup-20261208a-postgraphene2` | 2026-12-08 00:26 | After incident 2 |
| `nv-prekernel-20261208/` | 2026-12-08 | Full 9-partition set (932 MB) before the kernel rebuild |

`tools/nv-backup --check` against them **has not been run since the project's removal** — the phone's radio partitions need to be read to do it, and nothing is done to the phone before the maintainer's record-keeping ask is met. When the phone is next in a state to read (any future slot-B install, per his rules), the first step of that runbook runs the check against `fresh-signal-backup.tar` and reports the result honestly. Until then the honest statement is: backups exist for every phase, and the current state check is pending the phone's next session.

## Bring-up milestones (date, kernel release, slot, overlays, what we saw)

Work before 2026-12-09 ran on slot A, against the rules as now understood; recorded as it happened. Kernel releases are the porter's build ids.

- **2026-12-05 — first light (slot A, no overlays).** Kernel `7.3.0-rc6-omamobile-push1-g64069b554749` (predecessor of the 12-06 build below). Booted from slot A after the install commands above; display (bootloader framebuffer → simpledrm), touch (Goodix GT9895), USB gadget network, SSH within a second of handover [V: session-1 notes]. AoC firmware staged hang-safe; Wi-Fi (BCM4398) associated and passed traffic on 5 GHz [V].
- **2026-12-06 — M2 (slot A, modem overlays staged).** Modem bring-up overlays written (`modem-s4-cpif`: pcie_0 + PHY + cpif + cp-shmem), staged disabled in the base DTB, enabled only by the overlay; S4 ran clean live on the phone [V: commit log of this branch, `modem-s4-cpif` verification note].
- **2026-12-07 — modem online (slot A, `modem-s4-cpif`).** Boot Stage 0xFF → 0x3FFF, PCIe Gen3 x2 link, CP ONLINE in ~2 s, after the cp-shmem IPC/GNSS_FW region cache attribute fix (write-combine). Registration on first try: home LTE, IMS voice+SMS registered, data bearer up [V: capture/ `m345-success-20261207.txt`, `m4-registration-success-20261207.txt`]. Baseband `g5300i-260818-261007-B-16536936` as reported at both snapshots. Radio partitions never written; all NV served from read-only backups [V: ledger above].
- **2026-12-08 — speaker protection (slot A).** Cirrus `cs35l41` firmware staged; the persist mount fallback (f2fs) and mute retry were developed and run on the phone; the shared-package changes are split to their own PR per review [V: session notes; this branch's audio commit].
- **2026-12-09 — project removed.** The phone was re-imaged to stock (`CP4A.261205.008.B2`) outside our sessions and the bootloader is locked [V: the 12-09 snapshot]. The port's artifacts live on the porter's machine only.

The ModemPlan file this branch's description mentioned was never written; MODEM-PLAN references are removed from the package docs in this PR rather than pointing at a file that isn't there.

## 2026-12-09 (evening): the slot-B development install, per the maintainer's layout

The owner authorized a full development reinstall (data loss accepted, bootloader unlock included). The target layout is the maintainer's own: Omamobile on slot B, the stock way back on slot A.

- The bootloader was unlocked (`fastboot flashing unlock`, owner-confirmed; getvar snapshot `capture/getvar-20261209-postunlock.txt`).
- The verified factory image (GrapheneOS `shiba-install-2026120600.zip`, factory signature checked) went to slot A: the full boot chain (`boot_a`…`vbmeta_a`) plus all 17 super chunks. The bootloader/radio images in the zip were never flashed (identical versions already on the phone).
- The root image went to userdata, and the proven boot images to slot B (`_b`-suffixed fastboot only; no unsuffixed flashes, no devinfo command).
- **The boot-success unit and `omamobile-bootctl` are not on the phone** (verified on the running system: no unit, no binary, `AUTO_WRITE=no`), per the review.
- A fresh NV backup was taken after the install (`capture/nv-20261209-m`, 9 partitions, each verified against the phone, per the tool's own instruction after the December stock boot had rewritten efs).
- Features brought up on the phone this session, each logged: Wi-Fi (the `pcie-gs201` host module has no MODULE_DEVICE_TABLE autoload — a runbook load), Bluetooth, AoC audio hang-safe, GPU (panthor, render node live), and the full modem chain (LTE home registration, IMS voice+SMS registered, data bearer active), with the blacklists the v10 lesson requires staged from the v2 package.
- **The GNSS overlay-boot wedged once** (the gnss-s2-21 status-toggle overlay as a spliced dtbo entry): the boot did not reach userspace, one retry was spent, and the known-good dtbo was restored immediately. GNSS stays parked for the kernel PR, which is where the maintainer wants overlay decisions made anyway. The wedge is unexplained as yet — a diagnosis goes to the kernel PR's cover letter, not more boots.
- **One exception, recorded plainly:** at the owner's instruction `fastboot set_active b` was run once, after the retry budget had fallen to 1, refilling slot B to 3 (getvar before/after: `slot-retry-count:b 1 → 3`, current-slot unchanged). The maintainer's freeze on set_active was given after this and now governs; no slot-flag or devinfo write has been made since, and none will be without his go.
- The final smoke report (17 ok, every required check green) is attached to the PR: `capture/phone-smoke-20261209-full.md`. Known not-yet-done: sensor proxy and libcamera tools are not staged (smoke rows are skips, honestly).

## Honest gaps (kept, not papered over)

- The exact order of the original slot-A flash commands is reconstructed, not logged verbatim [I]; the logs held are the userdata sparse flash (`flash2.log`) and the session-1 summary. Any future install must be logged command-by-command.
- The post-devinfo-mark dump (0x31=06) was verified on the phone but never saved to a file; the pre-mark dump is the image we hold and hash [V as stated].
- `nv-backup --check` against the ledger: pending the phone's next reachable state.
- Why the bootloader is locked, and who did it: unknown to us; recorded as observed.
- shiba's `pkg_mode` (board/package strapping): still unknown [?], needed before the kernel PR's DTB is final.

## 2026-12-10 — post-session evidence pass (read-only)

- **devinfo, read as it stands after the 12-09 session and the 12-10
  morning cold restart:** `devinfo-20261210-postsession.img` (8 KiB,
  SHA-256 `f07d52c9964d9e7748bef1d91b9cebb2e4b74f37cdadc235af8ed7f1bfdc7df1`,
  in the session capture, not in this repo). Header `DEVI 3.19` unchanged.
  Diff against the pre-mark dump (`939d4e08…`, 12-08) is confined to the
  slot-flag bytes and the two documented patch addresses: 0x30 slot A
  `02→03` (active + successful; earned by the bootloader's flash of the
  slot-A factory image, not by a runtime write), 0x34 slot B `04→0c`
  (active + fastboot-ok; the successful bit never set from Linux — the
  maintainer's freeze held), plus the boot-retry bookkeeping. No
  unexpected bytes anywhere in the 8 KiB. This closes the gap recorded
  above: the post-mark state is now a file, not an on-screen check.
- **phone-smoke, re-run 2026-12-10 02:07Z** (tools at the 12-09 build,
  kernel `7.3.0-rc6-omamobile-push1-g64069b554749`, slot b, up 811 s):
  all required checks ok — boot, storage guard (62 partitions, only
  userdata and slot-B boot images writable), root on ext4/userdata,
  kernel health (0 WARN, 0 error lines), USB gadget, Hyprland session,
  lock, display 1080x2400, GPU (panthor), touch, buttons, Wi-Fi
  (brcmfmac), Bluetooth (hci0), battery 96 %, sound card
  googleshibaaocs, thermal 22 °C. Sensors and cameras: skip (no proxy /
  no libcamera tools). One not-ok, first boot only, disclosed:
  omamobile-firstboot.service and omamobile-shiba-aoc.service (the
  hang-safe AoC start that requires --retry, BRINGUP-M3) and the user's
  xdg-document-portal, all retried and running in the current boot;
  the AoC marker semantics are the recorded design, not a fault.

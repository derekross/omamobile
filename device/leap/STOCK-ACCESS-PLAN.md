<!-- SPDX-License-Identifier: MIT -->
# leap: stock Android for app testing, and back

Status (2026-12-02): the owner approved the design and all four
decisions as proposed. [`bringup/stock-access`](bringup/stock-access) is
written: shellcheck is clean, and `status` and `--dry-run backup` were run
against the phone. Nothing destructive has run yet.

- The descriptor names the NV set for `tools/nv-backup` (`NV_PARTS` five,
  `persist` in `NV_BACKUP_EXTRA`). A first backup with the tool,
  `~/android/reference/leap-nv-20261202`, matches the hand-made
  `leap-backup-20261130b-nv` on all six partitions.
- The initramfs's busybox `tar` (Alpine 3.24, BusyBox 1.37) was checked in
  an arm64 container on an archive written by GNU tar with
  `--numeric-owner`. It kept numeric owners (`1000:984`), hard links and
  150-character names. Symlinks come out owned by root, and on this root
  nearly all of them are anyway. It has no xattr or ACL support, so the
  backup saves file capabilities (`getcap`) and ACLs (`getfacl`) as lists,
  which `to-linux` applies after the first boot.
- **First backup** (2026-12-02, 7 min, the session stopped meanwhile):
  `~/android/reference/leap-root-20261202-0825`. That is 222,472 entries,
  3.8 GB compressed, kernel `…g7f1f1ecdad64`, 9 file capabilities, ACL and
  package lists, verified, mode 0600 in a 0700 directory (it holds Wi-Fi
  keys and the home directory). GnuPG agent sockets were skipped, which is
  expected: sockets are made again at runtime. `to-stock` and `to-linux`
  have not run.

## Goal

The owner sometimes needs stock Android on leap to test apps. Stock and
Omarchy cannot share `userdata`. With Omarchy's root on it, stock stops at
its recovery screen and changes nothing ([NOTES](NOTES.md), 2026-12-01), so
every switch is a round trip:

1. Linux to stock. Back up the Linux root, wipe `userdata`, boot stock.
2. Stock to Linux. Wipe again, bring the Linux root back exactly as it was,
   and check the NV partitions.

A true dual boot would split the GPT. That is out of scope: it is a GPT
write, which needs a `CONTRIBUTING` §3.1 entry and the maintainer's
approval.

Pass: after a round trip the phone boots the same Omarchy: the same
packages, `/etc`, `/home`, Wi-Fi and theme, and the device package's state.
The NV partitions match a backup taken after the stock boot. Stock comes up
fresh each time (Google sign-in and apps again). That is accepted.

## Facts (2026-12-02)

- The root is ext4 `omamobile-root` on `userdata` (`sde36`, 926 GiB).
  9.5 GB are used: `/usr` 7.5 GB, `/var` 1.3 GB, `/home` 347 MB, `/opt`
  344 MB, `/etc` 96 MB. The laptop has room. A file-level backup is
  therefore about 10 GB, against 926 GiB for a block image.
- If `userdata` is not ext4 labelled `omamobile-root`, the initramfs
  (`out-leap-display`, also inside the haptics image) stays up with SSH.
  It has `mkfs.ext4`, `e2fsck` and busybox `tar`. Its storage guard leaves
  `userdata` writable and everything else read-only.
- Stock booted cleanly after `userdata` **and** `metadata` were erased in
  the bootloader (2026-11-15/16). Whether erasing `userdata` alone is
  enough has not been tried.
- A stock boot rewrites `persist`. Every stock boot so far changed it and
  nothing else. The NV set is `fsc`, `modem_a`, `modem_b`, `modemst1`,
  `modemst2` and `persist`, read-only over SSH. The descriptor has no
  `NV_PARTS` yet.

## Rules that shape it

- An unsuffixed `fastboot flash userdata` is allowed only through
  `tools/install-phone`, and `metadata` is not ours (AGENTS §1). So the
  script **never runs a fastboot write**. Linux writes `userdata` only from
  the RAM-booted initramfs, under the guard. The bootloader erases
  (`userdata`, `metadata`) are typed by the owner, and the script only
  prints them.
- The NV partitions are only ever read.

## Design: `device/leap/bringup/stock-access`

`stock-access backup|to-stock|to-linux|status`, with `--dry-run`
everywhere. Each step checks the phone (`motorola,leap` over SSH, or
`product leap` in fastboot) and stops on anything unexpected.

1. **`backup` (Linux running, read-only for the phone).**
   - Stop the session (`sddm`) so the files are quiet; announce it first.
   - Stream the root as root over SSH:
     `tar --one-file-system --numeric-owner --xattrs --acls` without
     `/proc`, `/sys`, `/dev`, `/run`, `/tmp` and the pacman package cache.
   - Save next to it the file capabilities (`getcap -r /`), the package
     list and a manifest of sizes and sha256.
   - Read the archive back on the laptop to verify it, then start the
     session again.
   - Output goes to `~/android/reference/leap-root-<date>/`, private and
     never committed (it holds Wi-Fi keys and the home directory).
2. **`to-stock`.**
   - Refuse without a verified backup from the last hour (or `--backup
     DIR`) and a fresh NV check.
   - Send the phone to the bootloader (`reboot-to bootloader`), then print
     for the owner to type: `fastboot erase userdata`, `fastboot erase
     metadata` and `fastboot reboot`.
   - The phone boots stock. Charge under stock if needed: stock charges
     cool with a clean `userdata`.
3. **`to-linux`.**
   1. The owner reaches the bootloader (from stock, `adb reboot
      bootloader` or the buttons) and types `fastboot erase userdata` and
      `fastboot erase metadata`. This throws away stock's data.
   2. The script RAM-boots the chain image (haptics image by default).
      The initramfs finds no root and stays up over SSH.
   3. Over SSH into the initramfs:
      1. Check that the guard leaves only `userdata` writable.
      2. Run `mkfs.ext4 -L omamobile-root` on it.
      3. Mount it and stream the backup in with busybox `tar -xp`.
      4. Re-apply the saved file capabilities, sync, unmount and
         `e2fsck -fn`.
   4. RAM boot again. The initramfs finds the root and switches to it.
      Apply the capabilities with `setcap` from the list, if busybox could
      not, and run `systemd-tmpfiles --create`. Then the usual
      `trial-check`.
   5. Take a fresh NV backup, since stock rewrote `persist`. Compare it with
      the last one: only `persist` may differ.
4. **`status`.** Read-only: where the phone is (Linux, initramfs,
   fastboot), the backups present and the last NV backup.

## Open decisions (owner)

1. A full-root backup (exact restore, about 10 GB, about 5-10 min each
   way) instead of `/home` plus a fresh image plus `provision` (loses
   everything set up since November). **Proposed: full root.**
2. A restore through the initramfs (`mkfs` plus `tar`, no fastboot write)
   instead of `fastboot flash` of an image (needs the `install-phone`
   exception). **Proposed: initramfs.**
3. Use `tools/nv-backup` for the NV backups. It reads its partitions from
   the descriptor. Add `NV_PARTS="fsc modem_a modem_b modemst1
   modemst2"`, which its `--check` fails on if they change, and
   `NV_BACKUP_EXTRA="persist"`: copied, but a change is only reported,
   since every stock boot rewrites it. **Proposed: yes.**
4. Erase `metadata` along with `userdata` on both legs. This is the proven
   path. Erasing `userdata` alone is untested and could leave stock in
   recovery.

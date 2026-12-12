<!-- SPDX-License-Identifier: MIT -->
# Modem link modules

The default link remains `modprobe pcie-gs201-cp allow_hw=1` when no device
configuration exists. The Pixel 9 Pro XL needs a separate PHY before its PCIe
host; its device package may supply the ordered list as
`/usr/lib/omamobile-modem/link.conf`. This directory is staged by this package
and is separate from extracted vendor files. This package does not install
link.conf or enable another device's drivers. The device package owns its file.

The file is data, never a shell fragment. Each nonempty, noncomment line is:

```
module key=value key=value
```

A module starts with an ASCII letter and contains only letters, digits,
underscores and hyphens. Parameter names start with a letter or underscore;
remaining characters are letters, digits or underscores. Values are nonempty
and contain only letters, digits, underscore, period, comma, colon, plus,
slash or hyphen. Arguments are separated by spaces or tabs; a module without
parameters is valid. Blank lines and whole-line comments are allowed. Shell
quotes, substitutions, assignments, functions, options and inline comments
are refused, as are empty configurations, symlinks and unreadable/nonregular
files. A raw ASCII-text check rejects NUL and other non-text bytes before
Bash reads lines; both passes use the same opened file. A missing file preserves the default; a present invalid file refuses.

All entries are validated before checking already-loaded parameters, checking
the sleep inhibitor, creating the bring-up latch or loading modules. Missing
or mismatched parameters on loaded modules still require a reboot; the
configuration cannot reassign MARK/HOLD or redefine refuse. The normal marker,
unclean-stop and hold decisions remain unchanged. Device-specific configuration
does not authorize starting a modem or replace its watchdog/backup/recovery
qualification. The maintainer allocates the package version at merge.

# On or off from the shell

`omamobile-modem-switch` (in `/usr/lib/omamobile-vendor/`) backs the Modem
switch on the shell's Mobile network page. It is offered only where
something starts `omamobile-modem-boot.target` at boot (the Pixel 7 Pro's
device package links it into `multi-user.target`) or where the switch has
masked it; elsewhere it refuses. "Off" masks the target and stops nothing in
this boot; "on" unmasks it and starts the stack only if this boot's modem
never started. The polkit action `org.omamobile.modem.switch` lets the user
of the active local session switch it without a password; anyone else is
refused.

# Sleep with the modem up

With the modem's drivers loaded the phone doesn't sleep:
`omamobile-modem-inhibit.service` holds a sleep and idle inhibitor until the
reboot. `omamobile-modem-sleep-policy` (in `/usr/lib/omamobile-vendor/`)
decides where it is skipped instead, as the unit's `ExecCondition=` and in
the start script alike. It is skipped only when all three hold:

- the device package declares suspend with the modem up verified, with a
  comment-only `/usr/lib/omamobile-modem/suspend-verified`. Only the Pixel 7
  Pro's (`omamobile-device-cheetah`) does, after MODEM-PLAN M6 passed on the
  reference phone on 2026-11-14. The attended runbook's pair from before (the
  owner's `/etc/omamobile/modem-suspend-enable` beside a device's
  `/usr/lib/omamobile-modem/suspend-runbook`) still counts; the owner's file
  alone never does;
- the owner hasn't opted out: `touch /etc/omamobile/modem-suspend-disable`
  keeps the inhibitor from the next boot;
- the running kernel's modem link module (`pcie-gs201-cp`) has the early
  sleep refusal of linux-omamobile#232 (kernel-2026.11.15 and later),
  found in the module file itself. On an older kernel, or an older slot, the
  inhibitor holds.

`omamobile-modem-sleep-policy check` prints the answer and its reason (exit 0
for yes); the journal of `omamobile-modem` and `omamobile-modem-inhibit` has
the same line from each boot.

# The capability files (5G)

The modem asks the phone side for a file that lists the band combinations it
may offer a 5G network. Without an answer 5G carries no data.
`omamobile-modem-uecapd` (unit `omamobile-modem-uecap.service`) answers from
the files of the owner's own factory image. It is off by default, is for the
Pixel 7 Pro only and sets no NR mode.

**With `[network] nr` set to anything but `off` in `modem-sit.conf`,** the
modem's own NR mode allows 5G, standalone included: answering it can then
change how the phone behaves on 5G. Standalone 5G has not been tried with an
answer.

It runs only when both are there:

- `/etc/omamobile/modem-uecap-enable`, which the owner creates;
- `/usr/lib/omamobile-vendor/modem/root/vendor/firmware/uecapconfig` with the
  files in it, copied by `tools/extract-vendor-chroot -p modem` when the
  image has them. A phone set up before 0.1.31 has none: extract again
  (MODEM-PLAN 8.3, U1).

Turn it on with `sudo touch /etc/omamobile/modem-uecap-enable` and reboot: it
has to be listening before 5G is first used in a boot. Remove the file and
reboot to turn it off. It never stops, starts or restarts the modem, and a
failure leaves it stopped with a line in its journal.

One program per channel: it takes a lock in `/run/omamobile-modem-uecap/`,
and the unit is skipped when another process has `/dev/oem_ipc1` open. Don't
run it beside any other program that serves the modem's side channels.

The journal gives each request as a directory number, sizes in round steps
and a result, never a file name or its exact length: either can give away the
SIM's home network.

For a fuller look, record what the modem sends. Put

```
UECAPD_OPTIONS=--keep /run/omamobile-modem-uecap/record.bin
```

in `/etc/default/omamobile-modem-uecap` and reboot, so the requests of the
boot are in it. Then:

```sh
sudo /usr/lib/omamobile-vendor/omamobile-modem-uecapd --all \
  --replay /run/omamobile-modem-uecap/record.bin \
  /usr/lib/omamobile-vendor/modem/root/vendor/firmware/uecapconfig
```

A recording holds whole messages, names included, is readable by root only,
stops at 4 MB and goes when the unit stops: keep it on the phone and never
attach it to an issue.

The plan, the runbook and what has run on a phone: MODEM-PLAN "The capability
file". The messages: MODEM-SIT-RESEARCH section 7.

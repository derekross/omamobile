# omamobile-powerd

Optional native C11 power, double-tap wake, and Bluetooth pairing daemons for
Omamobile, linked only against `glibc` and `libsystemd` (`sd-bus` / `sd-event`).

Each binary ships with a `-c` suffix and example systemd user drop-ins under
`/usr/share/omamobile/powerd/systemd/user/`, so `omamobile-powerd` installs
cleanly alongside `omamobile-shell` with zero pacman file conflicts.

## Binaries

| Binary | Replaces (opt-in) | Highlights |
|---|---|---|
| `/usr/bin/omamobile-doubletap-c` | `omamobile-doubletap` | `EVIOCSMASK` set to `0` while DSI panel is lit (zero wakeups during 120–240 Hz touch), `EVIOCSCLOCKID(CLOCK_MONOTONIC)` latency logging, stale event drain on `lit -> dark`, `sd-bus` `net.hadess.SensorProxy` pocket guard, best-effort `mlockall`. |
| `/usr/bin/omamobile-sleepd-c` | `omamobile-sleepd` | Direct `/proc/net/tcp{,6}` SSH check (no `ss` fork), direct `sd-bus` `org.freedesktop.login1` inhibitors / `PrepareForSleep` / `UPower` (no `busctl` or `jq` forks), persistent `pw-dump --monitor` pipe for PipeWire playback tracking (no `pactl` polling), late-armed `/sys/power/wakeup_count`, and 3-abort 10-minute backoff on `suspend_stats/fail` with wake/success reset. |
| `/usr/bin/omamobile-bt-agent-c` | `omamobile-bt-agent` | Native `sd-bus` + `sd-event` BlueZ `org.bluez.Agent1` helper speaking the exact JSONL stdin/stdout protocol of `BluetoothPanel.qml`, explicit per-call D-Bus timeouts, `Pairable` window management with `Busy` retry, and `Bonded`/`Paired` stale-bond repair detection. |

## Opting In

### Double-tap and sleep daemons (systemd user drop-ins)

Copy or symlink the shipped drop-ins into your user systemd config directory:

```bash
mkdir -p ~/.config/systemd/user/omamobile-doubletap.service.d \
         ~/.config/systemd/user/omamobile-sleepd.service.d

cp /usr/share/omamobile/powerd/systemd/user/omamobile-doubletap.service.d/powerd-c.conf \
   ~/.config/systemd/user/omamobile-doubletap.service.d/
cp /usr/share/omamobile/powerd/systemd/user/omamobile-sleepd.service.d/powerd-c.conf \
   ~/.config/systemd/user/omamobile-sleepd.service.d/

systemctl --user daemon-reload
systemctl --user restart omamobile-doubletap.service omamobile-sleepd.service
```

The drop-ins set `Nice=-10`, `OOMScoreAdjust=-1000`, and `LimitMEMLOCK=infinity`
so the wake and suspend watchers stay resident and responsive under memory
pressure.

### Bluetooth pairing helper (PATH symlink)

If `~/.local/bin` precedes `/usr/bin` in `PATH`, link `omamobile-bt-agent`:

```bash
mkdir -p ~/.local/bin
ln -sf /usr/bin/omamobile-bt-agent-c ~/.local/bin/omamobile-bt-agent
```

Remove the drop-ins and symlink to return immediately to `omamobile-shell`'s
default scripts.

## Environment Variables

- `omamobile-doubletap-c`: `OMAMOBILE_DOUBLETAP_SYSFS`, `OMAMOBILE_DOUBLETAP_DEVICE`, `OMAMOBILE_DOUBLETAP_KEYS_CMD`, `OMAMOBILE_DOUBLETAP_FRESH_MS`, `OMAMOBILE_DOUBLETAP_PROXIMITY`. Supports `--test [--dist-max PX]` for synthetic evdev streams on stdin.
- `omamobile-sleepd-c`: `OMAMOBILE_SLEEP_AFTER_OFF`, `OMAMOBILE_SLEEP_GRACE`, `OMAMOBILE_SLEEP_NOW_DELAY`, `OMAMOBILE_SLEEP_RECHECK`, `OMAMOBILE_SLEEP_RETRY`, `OMAMOBILE_SLEEP_BACKOFF_FAILS`, `OMAMOBILE_SLEEP_BACKOFF_SECS`, `OMAMOBILE_SLEEP_SYSFS`, `OMAMOBILE_SYS_POWER_DIR`, `OMAMOBILE_SLEEP_PROCFS`, `OMAMOBILE_SLEEP_CLOCK`, `OMAMOBILE_SLEEPD_STOP_AT`, `OMAMOBILE_SLEEP_ON_BATTERY_ONLY`, `OMAMOBILE_SLEEP_SSH_PORT`. Subcommands: `run` (default), `check`, `now`.
- `omamobile-bt-agent-c`: `--pairable-window SECONDS` (`1..3600`), `OMAMOBILE_BT_SYSTEMD_RUN`.

## Testing

```bash
./packages/omamobile-powerd/test/all
```

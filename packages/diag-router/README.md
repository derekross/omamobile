<!-- SPDX-License-Identifier: MIT -->
# diag-router — Qualcomm DIAG protocol router over QRTR and RPMSG

Upstream [linux-msm/diag](https://github.com/linux-msm/diag), pinned to commit
`23c12c167e93215853af4e59c021551767f6fec8` (`2026-07-09`, BSD-3-Clause;
upstream does not publish release tags).

## Why this package exists

On Qualcomm SoCs where Wi-Fi (`WCN3990` / `ath10k_snoc`) runs inside the
on-SoC MPSS modem processor (`remoteproc`), the modem firmware starts an
internal `diag` task and expects a Linux-side Qualcomm DIAG router on QRTR
service `4097`. Without `diag-router` answering QRTR service `4097`, the
MPSS heartbeat watchdog (`dog_hb`) triggers `Task starvation: diag` after
~120 seconds and crashes/restarts the modem, dropping `wlan0` in a repeating
2-minute crash loop (observed on the ASUS Zenfone 5 `x00qd` / SDM636).

None of the other four Qualcomm userspace helpers (`qrtr`, `rmtfs`,
`tqftpserv`, `pd-mapper`) implement QRTR service `4097`:

- `qrtr`: QRTR IPC library and lookup tools (name service stays in the kernel);
- `rmtfs`: QRTR service `14` (read-only RAM-shadow EFS storage);
- `pd-mapper`: QRTR service `64` (protection-domain map queries);
- `tqftpserv`: QRTR service `4096` (TFTP firmware serving);
- `diag-router`: QRTR service `4097` (Qualcomm DIAG protocol routing).

## Service behavior

The `diag-router.service` unit is shipped **unenabled** by default; device
packages that require it start it explicitly when bringing up MPSS. The unit
runs hardened (`ProtectSystem=strict`, `ProtectHome=yes`,
`NoNewPrivileges=yes`) and writes nothing to persistent storage. Built only
when named (`tools/build-packages` `NAMED_ONLY`).

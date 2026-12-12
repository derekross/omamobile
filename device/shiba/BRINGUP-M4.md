<!-- SPDX-License-Identifier: MIT -->
# shiba M4: the radio, the power path

**Status (2026-12-07/08): the modem came up and registered on this phone.** akita's M4 record was replaced wholesale per review. The NV-backup discipline around every step here is recorded in [NOTES.md](NOTES.md) (the ledger).

- 2026-12-07, kernel `7.3.0-rc6-omamobile-push1-g4464cd7b4612` (rebuilt for the cp-shmem cache fix), slot A, overlays: `modem-s4-cpif`.
- **Modem (M3-era numbering overlaps; kept here):** boot stage 0xFF → 0x3FFF, PCIe Gen3 x2 link to the modem, CP ONLINE ~2 s after the cp-shmem IPC/GNSS_FW regions went write-combine (cached→uncached). Registration on the first try: home LTE, IMS voice+SMS registered, data bearer up; a real call and a real SMS went through the full stack during the clients' install self-test. Radio partitions were never written; NV is served from the read-only backups.
- **The freeze class:** both boots after registration froze at the same wedge signature as upstream issue #1039 (the 9a's pcie-gs201-cp link power-up pause); root-caused to the known upstream bug class, not our DTS. The near-miss retry-refill on slot A was part of this investigation and is withdrawn per review.
- **Audio output:** the AoC came up hang-safe (`omamobile-shiba-aoc-start`); speaker protection wrote factory calibration to both CS35L41 DSPs and playback plus microphone capture verified. The persist fallback (f2fs, 48-byte speaker.cal) and the mute retry are shared-package changes, split to their own PR per review.
- **Power:** the MAX77759 fuel gauge and charger parts stay blacklisted (a runbook loads them by hand); no charger/fuel-gauge numbers are claimed for shiba — akita's ATL-pack measurements do not carry over.

## Results

Kept on the porter's machine: `capture/m345-success-20261207.txt`, `capture/m4-registration-success-20261207.txt`, session notes; the record in [NOTES.md](NOTES.md) is the citable summary.

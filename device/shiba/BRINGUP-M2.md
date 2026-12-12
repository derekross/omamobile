<!-- SPDX-License-Identifier: MIT -->
# shiba M2: the root filesystem

**Status (2026-12-05/06): as far as it went on this phone.** akita's M2 record was replaced wholesale per review; what follows is what shiba itself ran.

- 2026-12-05/06, kernel `7.3.0-rc6-omamobile-push1-g64069b554749`, slot A, overlays: none.
- Omarchy's root image ran from `userdata` (the 34-chunk sparse flash the NOTES.md records); firstboot completed (a PIN-keypad session); a second boot came up clean.
- The storage guard hid the boot partitions as designed; `userdata` remained the one partition desktop tools see.
- The USB gadget link at 172.16.42.1/24 carried SSH through handover; the link-local IPv6 address changes every boot (enumerate per session).

## Results

Kept on the porter's machine: session notes; the record in [NOTES.md](NOTES.md) is the citable summary. Suspend on zuma has not run on shiba (no SoC sleep sequence yet; the package pins s2idle), so akita's suspend measurements do not carry over.

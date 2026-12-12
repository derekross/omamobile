<!-- SPDX-License-Identifier: MIT -->
# shiba M3: the input surface

**Status (2026-12-05): as far as it went on this phone.** akita's M3 record was replaced wholesale per review.

- 2026-12-05, kernel `7.3.0-rc6-omamobile-push1-g64069b554749`, slot A, overlays: none.
- Touch: the Goodix GT9895 (stock DTBO entry 18, `goodix,brl-d`) worked from the first boot; the PIN pad unlocks the session by touch, the shell and on-screen keyboard work by hand.
- Buttons: Power wakes the screen; the power-key drop-in keeps a short press from powering off. shiba's forced-reset combination under our kernel is untested (on the Pixel 8 Pro it is Power + Volume Up held 15-30 s).
- Audio note (input side): shiba's audio is AoC-only; before the AoC start unit was staged there was no ALSA card at all, and a USB-C DAC worked as the interim path. Microphone capture worked after the AoC port (48 kHz `arecord`), recorded under M4 below.

## Results

Kept on the porter's machine: session notes; the record in [NOTES.md](NOTES.md) is the citable summary.

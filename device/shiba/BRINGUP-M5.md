<!-- SPDX-License-Identifier: MIT -->
# shiba M5: speed and thermal

**Status (2026-12-06/07): as far as it went on this phone.** akita's M5 record was replaced wholesale per review — its CPU/GPU/thermal numbers are the 8a's and are not claimed here.

- 2026-12-06/07, kernel `7.3.0-rc6-omamobile-push1-g4464cd7b4612` (rebuilt 12-07 for the cp-shmem fix; predecessor `g64069b554749`), slot A, overlays: `modem-s4-cpif`.
- The ACPM GPU clock file raises the cap to 723 MHz under the GPU thermal zone's throttle — the highest cap the battery current limiter allows per Google's `zuma-shiba-bcl.dtsi` (vdroop1; batoilo/smpl_gm cap 649, vdroop2 580). With no BCL driver nothing runs above stock's caps; the test checks the ceiling.
- What was seen on the phone: the session ran acceptably with the display on simpledrm (frame-copy latency noticeable under load, as expected before a display driver). No formal benchmark or thermals were recorded on shiba; none will be claimed here.

## Results

Kept on the porter's machine: session notes; the record in [NOTES.md](NOTES.md) is the citable summary. Formal CPU/GPU/thermal measurement of shiba is open work for a future session with a display driver in place.

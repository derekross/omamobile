<!-- SPDX-License-Identifier: MIT -->
# shiba M1: first light on zuma

**Status (2026-12-05): complete, as it happened.** These files are shiba's own record; akita's M-files were replaced wholesale per the PR review, and only what this phone actually saw is claimed. Every entry carries the date, the kernel release, the slot and the overlays in use.

- 2026-12-05, kernel `7.3.0-rc6-omamobile-push1-g64069b554749`, slot A (the inversion the NOTES.md records), overlays: none.
- Display: the bootloader's framebuffer handed off to simpledrm; console on the panel. Touch: the Goodix GT9895 on SPI, mainline `goodix_berlin_spi`, no firmware file needed.
- USB gadget network up at handover; SSH usable within seconds. `reboot-to bootloader` reaches fastboot (the package's `src/reboot-to.c` is the tested cheetah file byte-for-byte).
- Wi-Fi (BCM4398): firmware staged from the owner's own image by `tools/extract-vendor-firmware -d shiba`; associated on 5 GHz and passed traffic. Haptics (CS40L26) firmware loaded, needs an unbind/bind after staging.
- Milestone history, dates and evidence pointers: [NOTES.md](NOTES.md). Kernel state (which shiba commits sit on which kernel tag) is in the kernel PR's cover letter, not here.

## Results

Kept on the porter's machine: session notes and the `capture/` directory; the record in [NOTES.md](NOTES.md) is the citable summary. No benchmark numbers from akita's M-file carry over.

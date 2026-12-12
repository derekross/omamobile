# shiba audio bring-up plan (speakers + microphones)

Status: 2026-12-06, research done, no work started. Companion doc: BRINGUP notes.
The phone has NO ALSA card today: no `aplay -l` output, no /proc/asound entries.

## Why audio is hard on this phone (unlike Wi-Fi/BT/haptics)

Stock shiba drives ALL audio (speakers, mics) through Google's **AoC**
(audio co-processor) stack:
- Stock DTBs: `snd_card_dirty_pipe_st` `g123456789` with `dai_be_dp_rx`
  "DP_DMA_RX Playback" DMA back-ends, Google's `snd-aoc` driver family.
- The CS40L26 on this phone is wired as the **haptic** amp (works: firmware
  loaded, input device registered). It is NOT the speaker amp on shiba.
- Speaker/mic routing and processing happen inside the AoC firmware, not
  in the AP's I2S. The ABL provisions the AoC at boot (GSA/Trusty handshake),
  and the snd card appears only if the AoC image comes up.

Mainline + linux-omamobile have no zuma AoC driver. So there is no quick
"DTS node" fix; the whole path must be ported or bypassed.

## Proven upstream precedents (do read before working)

1. **raven (gs101)**: complete AoC audio bring-up, works (both speakers,
   mics). Runbook-style: device/raven/AUDIO-PLAN.md — stages R1 (Trusty +
   GSA via tools/aoc-stage), R2 (AoC start), then the snd card, speaker
   protection firmware (omamobile-audio 0.4.4+, omamobile-speaker-protection),
   UCM2 profiles, PipeWire. Kernel branch `omamobile-gs101-aoc` (kernel #6/#8).
2. **tegu (zumapro)**: `google,tegu-aoc-snd-card`, TAS2572 amps, mic through
   the AoC card; omamobile-device-tegu 0.2.3 starts it at boot from the DT.
   Their sensors also go through AoC + Trusty (93 services), per kernel #162.
3. **cheetah**: audio cell "works (audio)" in DEVICES.md.

zuma sits between gs101 and zumapro; the AoC doorbell/mailbox/S2MPU layout
differs per SoC, so raven's stages transfer as process, not as code.

## Shiba audio runbook skeleton (A-stages, mirrors raven's R-stages)

- **A1 Research (mostly done)**: stock DT (blob*.dts captures) shows AoC
  snd card + DP DMA back-ends; mic/amp wiring still to mine from stock DT
  (A2B bus? which codec? tegu used TAS2572 — shiba's codec unknown yet;
  check vendor_a's audio HAL config: vendor/etc/audio_aidl etc.).
- **A2 Trusty + GSA on zuma**: port tools/aoc-stage stages; watchdog-safe
  probes exactly like raven R1 (SMC calls, /dev/trusty-ipc-dev0, GSA mailbox).
  Note: shiba already boots with the AoC region UNTOUCHED; nothing runs.
- **A3 AoC firmware load + snd card probe**: zuma AoC image comes from the
  vendor dump (super-dump/parts/product or system carrier files? TBD) —
  raven loads it through its GSA path; find zuma equivalent in raven code.
- **A4 UCM2 + PipeWire profile** for the resulting card (omamobile-audio
  package has ucm2/ machinery per-device: see tegu's entries).
- **A5 Speaker protection + limits**: raven ships protection firmware +
  factory calibration; shiba will need its own stage tuning.

## Hard requirements / cautions

- Keep the read-only storage guard intact; AoC bring-up must never write
  to any partition (raven's rule: everything stays in RAM).
- Aoc image licensing: it's proprietary Google firmware loaded to the co-
  processor in RAM — same class of thing as the Wi-Fi firmware (owner's own
  device, its own firmware).
- Budget: multi-session. Treat like raven: staged runbook, one milestone
  per session, each step's risk assessed in advance.

## Interim options (if owner wants sound sooner)

- **USB-C headset / USB audio dongle**:PipeWire will happily drive a USB
  DAC for playback + mic TODAY with zero kernel work. Recommended as the
  interim phone-call/mic path while the AoC port matures.

## Research findings 2026-12-06 (kernel tree + stock DT analysis)

- linux-omamobile (@9920f077 = phone's kernel) has the full Google AoC stack
  ported for **gs201 and zumapro only**: GS201_AOC / GS201_AOC_ALSA /
  GS201_AOC_MBOX / GS201_AOC_SYSMMU (drivers/soc/google/{aoc/*,gsa.c,
  gs201-aoc-*.c}). No zuma AoC DTS nodes; zuma-husky.dts in-tree has no aoc/
  trusty/gsa references — the husky AoC kernel branch is NOT in our tree
  (maintainer keeps it unmerged: "kernel side is not merged yet").
- Userspace is READY and waiting for a zuma AoC kernel: husky ships
  omamobile-husky-aoc-start (Trusty→GSA→SMMU→mailbox→core→aoc.bin→snd card),
  omamobile-audio has ucm2 conf.d/aoc-snd-card/google,husky-aoc-snd-card.conf.
  Porting shiba = kernel driver port (zuma registers/bases differ from gs201
  per SoC) + zuma-shiba.dts nodes + aoc.bin from OUR vendor_a (extract w/
  debugfs from super-dump) + ucm2 shiba card conf + device package service.
- Stock shiba DT (blob0.dts) also carries a **max98357a_hac node (disabled)**
  and disabled DP_DMA back-ends — stock's AoC card (snd_card_dirty_pipe_st,
  dai_be_dp_rx) is the live path. Whether the max98357a "hac" node indicates
  an AP-side I2S fallback for hearing-aid compliance is unknown — worth
  mining before committing to the AoC port. If a plain I2S+max98357a path
  exists physically (like achilles6's int_hp_buf), a NON-AoC minimal speaker
  path might be feasible with the SSI controller — investigate stock pins.
- Sequence recommendation: mine stock DT for the SSI/max98357a wiring first
  (hours, might yield a simple path); AoC port second (multi-session).

## max98357a verdict (dead end, 2026-12-06)

The stock max98357a_hac node (blob0.dts:12660) is a bare disabled stub — no
I2S/SSI controller reference, no sound-dai, no pins, nothing references it
except the phandle table. It is NOT a wired AP-side speaker path; there is
no shortcut. Live stock audio is solely `google-aoc-snd-card` (:11601).
Conclusion: shiba audio bring-up = full AoC port (kernel drivers + DTS +
aoc.bin + UCM2). Multi-session effort following raven's R-stage runbook
and husky's omamobile-husky-aoc-start userspace as the blueprint.

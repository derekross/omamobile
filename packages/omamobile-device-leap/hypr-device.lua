-- SPDX-License-Identifier: MIT
-- leap (razr ultra 2025): two panels, two touchscreens. Without an output,
-- Hyprland spreads a touchscreen over the whole two-panel layout and taps
-- miss on both panels. Loaded by omamobile-shell's phone.lua.
hl.device({ name = "goodix-berlin-capacitive-touchscreen", output = "DSI-1" })
hl.device({ name = "focaltech-cover-touchscreen", output = "DSI-2" })

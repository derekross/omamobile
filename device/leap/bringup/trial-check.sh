#!/bin/bash
# SPDX-License-Identifier: MIT
# trial-check.sh: health checks over fresh SSH; stop dead-man and clear marker only if all pass.
cd "$(dirname "$(readlink -f "$0")")/../../.."
OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh 'ok=1
 uname -r; cat /proc/cmdline
 f=$(dmesg | grep -iE "oops|BUG:|ufshcd_err|io-pgtable|Internal error|soft reset failed|failed to start g1" | grep -v ramoops); [ -n "$f" ] && { echo "FAULT: $f" | cut -c1-200; ok=0; }
 echo "dri: $(ls /dev/dri | tr "\n" " ")"
 test -e /sys/class/power_supply/qcom-battmgr-bat/capacity && echo "gauge $(cat /sys/class/power_supply/qcom-battmgr-bat/capacity)" || { echo NO GAUGE; ok=0; }
 systemctl is-active omamobile-leap-guard >/dev/null || { echo NO GUARD; ok=0; }
 pgrep -x Hyprland >/dev/null && echo hyprland || echo "NO HYPRLAND"
 echo "mods: $(lsmod | grep -oE "^(msm|goodix_berlin_spi|ath12k) " | tr "\n" " ")"
 echo "rw: $(for b in /sys/class/block/sd*[0-9]; do [ "$(cat $b/ro)" = 0 ] && sed -n s/PARTNAME=//p $b/uevent; done | tr "\n" " ")"
 mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
 for c in gcc_disp_hf_axi_clk gcc_usb3_prim_phy_pipe_clk; do echo "$c enable_count=$(cat /sys/kernel/debug/clk/$c/clk_enable_count) hw=$(cat /sys/kernel/debug/clk/$c/clk_hw_enable_status 2>/dev/null)"; done
 dmesg | grep -iE "dwc3|udc|utmi" | cut -c1-140 | head -5
 echo "max temp $(cat /sys/class/thermal/thermal_zone*/temp | sort -n | tail -1)"
 if [ $ok = 1 ]; then systemctl stop leap-trial-deadman.timer && rm -f /var/lib/omamobile/leap-trial-pending && sync && echo "DEADMAN STOPPED, marker cleared"; else echo "DEADMAN LEFT ARMED"; fi'
# note: the clock is not set here; a 1970->2026 jump was ruled out as the sddm-helper crash cause (NOTES 2026-11-19), but keep trials to one variable

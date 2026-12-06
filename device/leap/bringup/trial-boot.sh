#!/bin/bash
# SPDX-License-Identifier: MIT
# trial-boot.sh IMAGE: arm guard, reboot to bootloader, RAM boot IMAGE, wait up to 150 s for SSH.
set -u
cd "$(dirname "$(readlink -f "$0")")/../../.."
S="ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=2 -o LogLevel=ERROR root@172.16.42.1"
OMAMOBILE_SSH_CONFIG=/dev/null tools/phone-ssh --fresh 'set -e; systemctl is-enabled leap-trial-guard.service >/dev/null; test ! -e /var/lib/omamobile/leap-trial-pending; mkdir -p /var/lib/omamobile; touch /var/lib/omamobile/leap-trial-arm; sync; nohup sh -c "sleep 1; /usr/local/bin/reboot-to bootloader" >/dev/null 2>&1 & exit 0' || { echo "arm failed"; exit 1; }
for i in $(seq 40); do [[ $(fastboot devices | wc -l) == 1 ]] && break; sleep 3; done
device/leap/bringup/boot "$1" 2>&1 || exit 1
t0=$(date +%s); seen=""
while (( $(date +%s) - t0 < 150 )); do
  [[ -z $seen ]] && lsusb | grep -q '1d6b:0104' && { seen=$(( $(date +%s)-t0 )); echo "gadget on bus at ${seen} s"; }
  out=$($S 'cat /proc/cmdline; ls /var/lib/omamobile/ | grep leap-trial' 2>/dev/null) && { echo "ssh up at $(( $(date +%s)-t0 )) s"; echo "$out"; exit 0; }
  [[ $(fastboot devices | wc -l) == 1 ]] && (( $(date +%s) - t0 > 20 )) && { echo "back in fastboot at $(( $(date +%s)-t0 )) s"; exit 2; }
  sleep 1
done
echo "no ssh after 150 s"; exit 3

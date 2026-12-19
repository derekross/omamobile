#!/bin/sh
# SPDX-License-Identifier: MIT
# Exercise the exporter with synthetic tracefs files only.
set -eu
bb=${BUSYBOX:-busybox}
# shellcheck source=stock-ufs-uic-trace.sh
. "$(dirname "$0")/stock-ufs-uic-trace.sh"
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
ufs_trace_mount=$dir
ufs_trace_instance=$dir
ufs_trace_bb=$bb
ufs_irq_timing=yes
ufs_uic_probes=$(awk '$1 == "stock_ufs_uic_add" {print $2}' "$(dirname "$0")/stock-ufs-uic-trace.sh")
for name in $ufs_uic_probes; do
    echo "$name 1 0"
done > "$dir/kprobe_profile"
stock_inventory_log() { echo "$*"; }
lane='cmd=2 arg1=0x15600000'
event() {
    echo "  private-task-1 [003] d.... $1: uic_$2: (private-site) $3"
}
begin_lane() {
    event 2.650614 dispatch "$lane arg2=0x0 arg3=0x2"
    event 2.650623 sent "$lane arg2=0x0 arg3=0x2"
}
finish_lane() {
    if [ "$2" = -110 ]; then event "$1" expired "$lane"; fi
    for point in wait_lock clear cleared read_result; do
        event "$1" "$point" "$lane ret=$2"
    done
}
handler() {
    event "$1" enter 'irq=99'
    event "$1" before_is 'budget=32'
    event "$2" first_is 'status=0x400'
    command=$lane
    if [ "$3" = absent ]; then command='cmd=0 arg1=0x0'; fi
    event "$2" irq "status=0x400 enable=0x470 $command"
    event "$2" before_ack 'status=0x400 pending=0x400'
    for point in after_ack lock locked "$3"; do
        event "$2" "$point" 'pending=0x400'
    done
    if [ "$3" = present ]; then
        event "$2" reply "$lane arg2=0x0 arg3=0x0"
        event "$2" exit 'handled=1'
    else
        event "$2" exit 'handled=0'
    fi
}
replay() {
    count=$(wc -l < "$dir/rows")
    printf '# entries-in-buffer/entries-written: %d/%d\n' "$count" "$count" > "$dir/trace"
    cat "$dir/rows" >> "$dir/trace"
    stock_ufs_uic_trace_dump > "$dir/result"
}
reject() {
    if replay; then echo 'accepted incomplete capture' >&2; exit 1; fi
}
{
    begin_lane
    handler 2.650630 2.650640 present
    finish_lane 2.650660 0
} > "$dir/rows"
replay
grep -q 'cpu=003 uic_present' "$dir/result"
grep -q 'complete=1' "$dir/result"
if grep -q private "$dir/result"; then exit 1; fi
{
    begin_lane
    finish_lane 3.164027 -110
    handler 3.579460 3.579474 absent
} > "$dir/rows"
replay
grep -q '3.579460 cpu=003 uic_enter' "$dir/result"
grep -q 'uic_absent pending=0x400' "$dir/result"
{
    begin_lane
    event 2.650630 enter 'irq=99'
    event 2.650631 before_is 'budget=32'
    finish_lane 3.164027 -110
    handler 2.650630 3.579474 absent | tail -n +3
} > "$dir/rows"
replay
grep -q '2.650630 cpu=003 uic_enter' "$dir/result"
grep -q '3.579474 cpu=003 uic_first_is' "$dir/result"
echo 'CPU:3 [LOST EVENTS]' >> "$dir/rows"
reject
begin_lane > "$dir/rows"
reject
finish_lane 3.164027 -110 >> "$dir/rows"
echo 'unparsed' >> "$dir/rows"
reject
{
    begin_lane
    i=0
    while [ "$i" -lt 14 ]; do
        handler 2.650630 2.650640 present
        i=$((i+1))
    done
    finish_lane 2.650660 0
} > "$dir/rows"
reject
grep -q 'complete=0' "$dir/result"
{ begin_lane; handler 2.650630 2.650640 present; finish_lane 2.650660 0; } > "$dir/rows"
# The parent is shared. Only a same-CPU chain through the mapped action
# qualifies. The virtual numbers deliberately differ from the v63 boot.
ufs_delivery=yes
ufs_trace_events=$dir/events
for path in irq_gia/gia_irq_handler_entry irq_gia/gia_irq_handler_exit \
    irq_gia/gia_domain_map irq_gia/gia_irq_unmask irq/irq_handler_entry power/cpu_idle; do
    mkdir -p "$ufs_trace_events/$path"
    touch "$ufs_trace_events/$path/format"
done
stock_ufs_delivery_enable > "$dir/arm"
grep -q 'hwirq == 26' "$ufs_trace_events/irq_gia/gia_domain_map/filter"
grep -q 'CPU == 0 || name == "ufshcd"' "$ufs_trace_events/irq/irq_handler_entry/filter"
grep -q 'cpu_id == 0' "$ufs_trace_events/power/cpu_idle/filter"
test "$(find "$ufs_trace_events" -name enable | wc -l)" -eq 6
rm "$ufs_trace_events/power/cpu_idle/format"
if stock_ufs_delivery_enable; then exit 1; fi
route() {
    echo "  private-task-1 [003] d.... $1: gia_$2: dev_name=hsios_multicast_aggr_2@3c272040, $3"
}
delivery_rows() {
    route 2.600000 domain_map 'virq=99, hwirq=26'
    route 2.610000 irq_unmask 'hwirq=26, virq=99'
    begin_lane
    echo '  private-task-1 [000] d.... 2.650624: cpu_idle: state=4294967295 cpu_id=0'
    echo '  private-task-1 [000] d.... 2.650625: irq_handler_entry: irq=44 name=private'
    if [ "$1" = absent ]; then
        finish_lane 3.164027 -110
        echo '  private-task-1 [000] d.... 3.400000: irq_handler_entry: irq=45 name=private'
        at=3.579460
    else
        at=2.650630
    fi
    route "$at" irq_handler_entry 'hwirq=410, virq=88'
    echo "  private-task-1 [003] d.... $at: irq_handler_entry: irq=99 name=ufshcd"
    handler "$at" "$at" "$1"
    route "$at" irq_handler_exit 'hwirq=410, virq=88'
    if [ "$1" = present ]; then finish_lane 2.650660 0; fi
}
delivery_rows present > "$dir/rows"
replay
grep -q 'delivery leaf=99 paired=1 closed=1' "$dir/result"
grep -q 'kind=idle count=1' "$dir/result"
grep -q 'kind=other_irq count=1 .*gap_us=35' "$dir/result"
if grep -q private "$dir/result"; then exit 1; fi
delivery_rows absent > "$dir/good"
cp "$dir/good" "$dir/rows"
replay
grep -q 'kind=other_irq count=2 .*after_expiry=1' "$dir/result"
grep -q 'gia_irq_handler_exit' "$dir/result"
for edit in '/gia_irq_handler_entry/d' '/gia_irq_handler_exit/d' '/gia_domain_map/d; /gia_irq_unmask/d' \
    's/irq=99 name=ufshcd/irq=98 name=ufshcd/' '/name=ufshcd/s/003/002/' \
    's/hwirq=410/hwirq=411/' 's/hwirq=26/hwirq=27/' '/uic_absent/d' '/uic_exit/d'; do
    sed "$edit" "$dir/good" > "$dir/rows"
    reject
done
{
    delivery_rows present
    delivery_rows present
} > "$dir/rows"
replay
grep -q 'paired=2 closed=2' "$dir/result"
grep -q 'lane=2 kind=other_irq count=1' "$dir/result"
ufs_delivery=no
{ begin_lane; handler 2.650630 2.650640 present; finish_lane 2.650660 0; } > "$dir/rows"
sed '1s/ 0$/ 1/' "$dir/kprobe_profile" > "$dir/missed"
mv "$dir/missed" "$dir/kprobe_profile"
reject
echo 'UIC timing replay and loss checks passed'

# Use the validated mapping above, with a different simulated IRQ from D1.
[ "$ufs_shutdown_leaf" = 99 ]
. "$(dirname "$0")/stock-ufs-shutdown.sh"
ufs_trace_instance=$dir/late
ufs_trace_events=$ufs_trace_instance/events
ufs_uic_group=grizzly_end
ufs_uic_probes=
mkdir -p "$ufs_trace_instance/options"
echo '[mono]' > "$ufs_trace_instance/trace_clock"
for path in irq_gia/gia_irq_handler_entry irq_gia/gia_irq_handler_exit irq/irq_handler_entry power/cpu_idle; do
    mkdir -p "$ufs_trace_events/$path"
    touch "$ufs_trace_events/$path/format"
done
for name in $(awk '$1 == "stock_ufs_uic_add" {print $2}' "$(dirname "$0")"/stock-ufs-*.sh); do
    mkdir -p "$ufs_trace_events/grizzly_end/$name"
done
: > "$dir/kprobe_events"
stock_ufs_shutdown_events
[ "$(grep -c '^p:grizzly_end/' "$dir/kprobe_events")" -eq 29 ]
for name in clk_request clk_transport clk_reply; do
    grep -Fxq 'lpcm == 8 && id == 0' "$ufs_trace_events/grizzly_end/$name/filter"
done
grep -Fq 'clk_cpm:goog_cpm_clk_send_mba_mail+0xec ' "$dir/kprobe_events"
grep -Fq 'cmd=-20(%x29):x32 arg1=-16(%x29):x32' "$dir/kprobe_events"
grep -qx 'cpu_id == 0' "$ufs_trace_events/power/cpu_idle/filter"
grep -Fxq 'CPU == 0 || (irq == 99 && name == "ufshcd")' "$ufs_trace_events/irq/irq_handler_entry/filter"
grep -q '0x81180000 .*0xd0850000' "$ufs_trace_events/grizzly_end/uic_expired/filter"
grep -qx 'pending & 0x400' "$ufs_trace_events/grizzly_end/uic_absent/filter"
stock_ufs_uic_trace_remove
[ "$(grep -c '^-:grizzly_end/' "$dir/kprobe_events")" -eq 29 ]
echo 'shutdown mapping, filters and cleanup passed'

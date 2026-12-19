# SPDX-License-Identifier: MIT
# shellcheck shell=sh

stock_ufs_uic_add() {
    ufs_group=${ufs_uic_group:-grizzly_uic}
    ufs_uic_event=$ufs_trace_events/$ufs_group/$1
    printf 'p:%s/%s %s\n' "$ufs_group" "$1" "$2" >> "$ufs_trace_mount/kprobe_events" || return 1
    ufs_uic_probes="$ufs_uic_probes $1"
    if [ "$#" -eq 3 ]; then
        printf '%s\n' "$3" > "$ufs_uic_event/filter" || return 1
    fi
    printf '1\n' > "$ufs_uic_event/enable"
}

# Use only the temporary instance. Let tracefs validate each filter
# against this kernel before the stock UFS module can load.
stock_ufs_delivery_event() {
    route_dir=$ufs_trace_events/$1
    [ -r "$route_dir/format" ] &&
        printf '%s\n' "$2" > "$route_dir/filter" &&
        printf '1\n' > "$route_dir/enable"
}

stock_ufs_delivery_enable() {
    route_node='dev_name ~ "*3c272040*"'
    for route_event in gia_irq_handler_entry gia_irq_handler_exit; do
        stock_ufs_delivery_event "irq_gia/$route_event" "$route_node" || return 1
    done
    # Mapping may predate arming. Unmask also carries the child mapping.
    for route_event in gia_domain_map gia_irq_unmask; do
        stock_ufs_delivery_event "irq_gia/$route_event" "$route_node && hwirq == 26" || return 1
    done
    stock_ufs_delivery_event irq/irq_handler_entry 'CPU == 0 || name == "ufshcd"' &&
        stock_ufs_delivery_event power/cpu_idle 'cpu_id == 0' || return 1
    stock_inventory_log 'UFS delivery armed HSIO input=26 CPU0 IRQ and idle'
}

# Exact D1 only. Sample existing CPU registers, never the MMIO window.
# Entry is just after PACIASP. Exit is after w0 receives the return code.
stock_ufs_uic_timing_enable() {
    IFS= read -r timing_clock < "$ufs_trace_instance/trace_clock" || return 1
    case $timing_clock in *'[mono]'*) ;; *) return 1 ;; esac
    printf '0\n' > "$ufs_trace_instance/options/overwrite" || return 1
    if [ "${ufs_delivery:-no}" = yes ]; then
        stock_ufs_delivery_enable || return 1
    fi
    stock_ufs_uic_add uic_enter 'ufshcd_intr+0x4 irq=%x0:u32' &&
    stock_ufs_uic_add uic_before_is 'ufshcd_intr+0x3c budget=%x25:u32' &&
    stock_ufs_uic_add uic_first_is 'ufshcd_intr+0x44 status=%x0:x32' &&
    stock_ufs_uic_add uic_before_ack 'ufshcd_intr+0xec status=%x20:x32 pending=%x22:x32' &&
    stock_ufs_uic_add uic_after_ack 'ufshcd_intr+0xf8 pending=%x22:x32' &&
    stock_ufs_uic_add uic_lock 'ufshcd_intr+0x104 pending=%x22:x32' &&
    stock_ufs_uic_add uic_locked 'ufshcd_intr+0x110 pending=%x22:x32' &&
    # The fallthrough from CBZ proves presence. Its target is also used
    # for other causes, so only classify absence with bit 10 set.
    stock_ufs_uic_add uic_present 'ufshcd_intr+0x118 pending=%x22:x32' &&
    stock_ufs_uic_add uic_absent 'ufshcd_intr+0x1c8 pending=%x22:x32' 'pending & 0x400' &&
    stock_ufs_uic_add uic_exit 'ufshcd_intr+0xac8 handled=%x0:u32' || return 1

    timing_lane='cmd=+0(%x19):u32 arg1=+4(%x19):x32 ret=%x21:s32'
    # The timeout branch precedes printk and the active flag recheck.
    stock_ufs_uic_add uic_expired 'ufshcd_wait_for_uic_cmd+0x80 cmd=+0(%x19):u32 arg1=+4(%x19):x32' "$lane_filter" &&
    stock_ufs_uic_add uic_wait_lock "ufshcd_wait_for_uic_cmd+0x40 $timing_lane" "$lane_filter" &&
    stock_ufs_uic_add uic_clear "ufshcd_wait_for_uic_cmd+0x50 $timing_lane" "$lane_filter" &&
    stock_ufs_uic_add uic_cleared "ufshcd_wait_for_uic_cmd+0x54 $timing_lane" "$lane_filter"
}

stock_ufs_uic_trace_enable() {
    [ "$("$ufs_trace_bb" uname -r)" = 6.12.81-android16-6-gf5369e7496cb-ab16467452-4k ] &&
        [ -f "$ufs_trace_mount/kprobe_events" ] &&
        [ ! -d "$ufs_trace_mount/events/grizzly_uic" ] || return 1
    "$ufs_trace_bb" awk '$1 == "ufs" { found=1 } END { exit found }' /proc/modules || return 1

    read_filter='cmd == 1 && (arg1 == 0x15870000 || arg1 == 0x15860000)'
    power_filter='cmd == 2 && arg1 == 0x15710000'
    # Lane setup is the intermittent pre-inventory timeout. Keep its DME SET
    # in the same bounded register/RAM-only trace as the capability reads.
    lane_filter='cmd == 2 && arg1 == 0x15600000'
    wait_filter="($read_filter) || ($lane_filter)"
    command_filter="($wait_filter) || ($power_filter)"
    command='cmd=+0(%x19):u32 arg1=+4(%x19):x32 arg2=+8(%x19):x32 arg3=+12(%x19):x32'
    # Both stock dispatch branches go through these two points. The first
    # is after the command becomes active, before the argument writes.
    stock_ufs_uic_add uic_dispatch "__ufshcd_send_uic_cmd+0x88 $command" "$command_filter" &&
    stock_ufs_uic_add uic_sent "__ufshcd_send_uic_cmd+0x10c $command" "$command_filter" &&
    stock_ufs_uic_add uic_read_result "ufshcd_wait_for_uic_cmd+0x68 $command ret=%x21:s32" "$wait_filter" ||
        return 1
    # This wrapper only issues PA_PWRMODE. x0 holds the just-returned status.
    stock_ufs_uic_add uic_power_result 'ufshcd_uic_change_pwr_mode+0x90 ret=%x0:s32' ||
        return 1

    # IRQ has already read IS and IE. The command pointer comes from HBA
    # RAM and can be null after the waiter clears it on timeout.
    command='cmd=+0(+432(%x19)):u32 arg1=+4(+432(%x19)):x32'
    irq_filter="(status & 0x470) && (($command_filter) || cmd == 0)"
    if [ "${ufs_irq_timing:-no}" = yes ]; then
        stock_ufs_uic_timing_enable || return 1
        irq_filter='status & 0x470'
    fi
    stock_ufs_uic_add uic_irq "ufshcd_intr+0xe0 status=%x20:x32 enable=%x0:x32 $command" \
        "$irq_filter" || return 1
    command='cmd=+0(%x27):u32 arg1=+4(%x27):x32'
    # At +0x184 stock has copied the ARG2 result into RAM and has just read ARG3.
    stock_ufs_uic_add uic_reply "ufshcd_intr+0x184 $command arg2=+8(%x27):x32 arg3=%x0:x32" "$command_filter" &&
    stock_ufs_uic_add uic_power_irq "ufshcd_intr+0x1ac $command pending=%x22:x32" "$power_filter"
}

stock_ufs_uic_trace_remove() {
    ufs_uic_cleanup=0
    for ufs_uic_name in $ufs_uic_probes; do
        printf '0\n' > "$ufs_trace_events/${ufs_uic_group:-grizzly_uic}/$ufs_uic_name/enable" || ufs_uic_cleanup=1
        printf '%s\n' "-:${ufs_uic_group:-grizzly_uic}/$ufs_uic_name" >> "$ufs_trace_mount/kprobe_events" ||
            ufs_uic_cleanup=1
    done
    return "$ufs_uic_cleanup"
}

# A scan can produce many unrelated interrupts. Keep 16 rows before
# each lane dispatch, its entire wait and 16 following rows. On timeout
# continue through the late completion and handler exit even across noise.
stock_ufs_uic_timing_dump() {
    delivery=0
    if [ "${ufs_delivery:-no}" = yes ]; then delivery=1; fi
    timing_output=$("$ufs_trace_bb" awk -v delivery="$delivery" -v names="$ufs_uic_probes" '
        BEGIN {
            limit=(delivery ? 192 : 128)
            n=split(names, list, " ")
            for (i=1; i<=n; i++) allowed[list[i]]=1
        }
        function activity(kind, ts) {
            if (!(active || late)) return
            if (!hits[kind]++) first[kind]=ts
            last_ts[kind]=ts
            if (expired) after[kind]++
            if (kind=="other_irq") {
                if (ts-prev_irq>gap) { gap=ts-prev_irq; gap_start=prev_irq }
                prev_irq=ts
            }
            if (kind=="idle") idle_state=body
        }
        function report(ts,    i,k) {
            if (!delivery || !window || lanes>4) return
            for (i=1; i<=2; i++) {
                k=(i==1 ? "idle" : "other_irq")
                printf "cpu0 lane=%d kind=%s count=%d first=%s last=%s", lanes,k,hits[k],first[k],last_ts[k]
                printf " after_expiry=%d",after[k]
                if (i==2 && ts!="") {
                    if (ts-prev_irq>gap) { gap=ts-prev_irq; gap_start=prev_irq }
                    printf " gap_start=%s gap_us=%.0f", gap_start, gap*1000000
                }
                after[k]=0
                if (i==1 && hits[k]) printf " %s", idle_state
                print ""
                hits[k]=0
                first[k]=last_ts[k]=""
            }
            window=0
        }
        function route(    f,n,irq,hw) {
            if (name=="cpu_idle") {
                if (cpu+0 || body !~ /^state=[0-9]+ cpu_id=0$/) bad++
                else activity("idle",event[1])
                return 0
            }
            if (name=="irq_handler_entry") {
                if (body !~ /^irq=[0-9]+ name=.+$/) { bad++; return 0 }
                if (body !~ / name=ufshcd$/) {
                    if (cpu+0) bad++
                    else activity("other_irq",event[1])
                    return 0
                }
                sub(/ name=.*/, "", body)
                action[cpu]=substr(body,5)
                return 1
            }
            if (body !~ /^dev_name=[^, ]*3c272040[^, ]*, (virq=[0-9]+, hwirq=[0-9]+|hwirq=[0-9]+, virq=[0-9]+)$/) {
                bad++
                return 0
            }
            split(body,f,", ")
            for (n=2; n<=3; n++) {
                if (f[n] ~ /^virq=/) irq=substr(f[n],6)
                else hw=substr(f[n],7)
            }
            body="hwirq=" hw " virq=" irq
            if (name=="gia_domain_map" || name=="gia_irq_unmask") {
                if (hw!=26 || !irq || (leaf && leaf!=irq)) bad++
                leaf=irq
                return 1
            }
            if (name=="gia_irq_handler_entry") {
                if (hw!=410 || parent[cpu]) bad++
                parent[cpu]=irq
                action[cpu]=0
            } else if (name=="gia_irq_handler_exit") {
                if (paired[cpu]) {
                    if (hw!=410 || parent[cpu]!=irq || !returned[cpu]) bad++
                    else closed++
                }
                parent[cpu]=paired[cpu]=0
            } else bad++
            return 1
        }
        function emit(i, text) {
            if (i <= last) return
            last=i
            if (++selected <= limit) print text
        }
        /entries-in-buffer\/entries-written:/ && match($0, /[0-9]+\/[0-9]+/) {
            split(substr($0, RSTART, RLENGTH), counts, "/")
        }
        /^#/ { next }
        /LOST EVENTS/ { lost++; next }
        {
            if (!match($0, /\[[0-9]+\]/)) { bad++; next }
            cpu=substr($0, RSTART+1, RLENGTH-2)
            if (!match($0, /[0-9]+\.[0-9]+: [a-z_]+: /)) { bad++; next }
            split(substr($0, RSTART, RLENGTH), event, ": ")
            body=substr($0, RSTART+RLENGTH)
            name=event[2]
            parsed++
            if (name in allowed) {
                if (!sub(/^\([^)]*\) /, "", body) ||
                    body !~ /^([a-z][a-z0-9]*=(0x[0-9a-fA-F]+|-?[0-9]+) ?)+$/) {
                    bad++
                    next
                }
            } else {
                if (!delivery) { bad++; next }
                if (!route()) next
            }
            row=event[1] " cpu=" cpu " " name " " body
            total++
            lane=(body ~ /(^| )arg1=0x15600000( |$)/)
            if (lane && name=="uic_dispatch") {
                if (active || (delivery && late)) bad++
                window=1
                expired=gap=0
                prev_irq=gap_start=event[1]
                active=1
                lanes++
                for (i=total-16; i<total; i++)
                    if (i>0) emit(i, history[i%16])
            }
            if (lane && name=="uic_expired") expired=1
            if (delivery && name=="uic_enter" && (active || late)) {
                if (!parent[cpu] || !leaf || action[cpu]!=leaf || body!="irq=" leaf) bad++
                else {
                    paired[cpu]=1
                    returned[cpu]=0
                    pairs++
                    matched[lanes]=1
                }
                action[cpu]=0
            }
            if (delivery && name=="uic_exit" && paired[cpu]) returned[cpu]=1
            history[total%16]=row
            if (active || total<=through || late) emit(total, row)
            if (lane && name=="uic_read_result") {
                if (!active) bad++
                active=0
                through=total+16
                late=(body ~ /ret=-110( |$)/)
                if (!late) report(event[1])
            }
            if (late && name=="uic_absent") late_cpu=cpu
            if (late && name=="uic_exit" && cpu==late_cpu) {
                late=0
                late_cpu=""
                report(event[1])
            }
        }
        END {
            report()
            if (delivery) {
                for (i=1; i<=lanes; i++) if (!matched[i]) bad++
                if (lanes>4 || late || !leaf || !pairs || pairs!=closed) bad++
                printf "delivery leaf=%d paired=%d closed=%d\n",leaf,pairs,closed
            }
            ok=(counts[1]!="" && counts[1]==counts[2] && parsed==counts[1] &&
                lanes>0 && !active && !lost && !bad && selected<=limit)
            printf "timing entries=%s/%s parsed=%d selected=%d malformed=%d lost=%d lanes=%d complete=%d\n",
                counts[1], counts[2], parsed, selected, bad, lost, lanes, ok
        }
    ' "$ufs_trace_instance/trace") || return 1
    while IFS= read -r timing_line; do
        stock_inventory_log "UFS UIC $timing_line" || return 1
        case $timing_line in
            "delivery leaf="*)
                mapped_leaf=${timing_line#delivery leaf=}
                ufs_shutdown_leaf=${mapped_leaf%% *} ;;
        esac
        timing_summary=$timing_line
    done <<EOF_TIMING
$timing_output
EOF_TIMING
    timing_profile=$("$ufs_trace_bb" awk -v names="$ufs_uic_probes" '
        BEGIN {
            n=split(names, list, " ")
            for (i=1; i<=n; i++) wanted[list[i]]=1
        }
        ($1 in wanted) && $3 ~ /^[0-9]+$/ {
            delete wanted[$1]
            found++
            missed+=$3
        }
        END { printf "profile probes=%d missed=%d", found, missed }
    ' "$ufs_trace_mount/kprobe_profile") || return 1
    stock_inventory_log "UFS UIC timing $timing_profile" || return 1
    [ "$timing_profile" = 'profile probes=21 missed=0' ] || return 1
    case $timing_summary in *' complete=1') return 0 ;; *) return 1 ;; esac
}

stock_ufs_uic_trace_dump() {
    printf '0\n' > "$ufs_trace_instance/tracing_on" || return 1
    if [ "${ufs_irq_timing:-no}" = yes ]; then
        stock_ufs_uic_timing_dump
        return $?
    fi
    # Export bounded numeric fields with timestamps, without kernel pointers or task names.
    ufs_uic_output=$("$ufs_trace_bb" awk '
        /entries-in-buffer\/entries-written:/ && match($0, /[0-9]+\/[0-9]+/) {
            split(substr($0, RSTART, RLENGTH), counts, "/")
        }
        /LOST EVENTS/ { lost++ }
        match($0, /[0-9]+\.[0-9]+: uic_(dispatch|sent|read_result|power_result|irq|reply|power_irq): /) {
            split(substr($0, RSTART, RLENGTH), event, ": ")
            body = substr($0, RSTART + RLENGTH)
            if (!sub(/^\([^)]*\) /, "", body) ||
                body !~ /^([a-z][a-z0-9]*=(0x[0-9a-fA-F]+|-?[0-9]+) ?)+$/) {
                invalid++
                next
            }
            if (event[2] == "uic_dispatch" &&
                body ~ /(^| )arg1=0x15600000( |$)/)
                lane_dispatch++
            if (++matched <= 128)
                print event[1], event[2], body
        }
        END {
            if (counts[1] == "") exit 1
            printf "summary entries=%s/%s matches=%d omitted=%d malformed=%d lost=%d lane_dispatch=%d\n",
                counts[1], counts[2], matched, (matched > 128 ? matched - 128 : 0), invalid, lost, lane_dispatch
        }
    ' "$ufs_trace_instance/trace") || return 1
    ufs_uic_summary=
    while IFS= read -r ufs_uic_line; do
        stock_inventory_log "UFS UIC trace $ufs_uic_line" || return 1
        ufs_uic_summary=$ufs_uic_line
    done <<EOF
$ufs_uic_output
EOF
    ufs_uic_profile=$("$ufs_trace_bb" awk '
        $1 ~ /^uic_(dispatch|sent|read_result|power_result|irq|reply|power_irq)$/ {
            found++; missed += $3
        }
        END { printf "profile probes=%d missed=%d", found, missed }
    ' "$ufs_trace_mount/kprobe_profile") || return 1
    stock_inventory_log "UFS UIC trace $ufs_uic_profile" || return 1
    [ "$ufs_uic_profile" = 'profile probes=7 missed=0' ] || return 1
    printf '%s\n' "$ufs_uic_summary" | "$ufs_trace_bb" awk '
        $1 == "summary" {
            split($2, fields, "[=/]")
            split($7, lane, "=")
            if (fields[2] == fields[3] && $3 != "matches=0" &&
                $4 == "omitted=0" && $5 == "malformed=0" && $6 == "lost=0" &&
                lane[1] == "lane_dispatch" && lane[2] > 0) ok=1
        }
        END { exit !ok }
    '
}

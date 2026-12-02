# SPDX-License-Identifier: MIT
# shellcheck shell=sh
# Sourced by stock-inventory-init only for the guarded stock D1 Composer run.
# Record init exec attempts and ELF interpreter opens, not display MMIO or IRQs.
# shellcheck disable=SC2016,SC2154

stock_composer_trace_cleanup() {
    if [ -d "$composer_instance" ]; then
        printf '0\n' > "$composer_instance/tracing_on" || :
        "$bb" rmdir "$composer_instance" || :
    fi
    for probe in enter exit main_enter main_exit creds_result selinux_result parent_transition kernel_transition transition_result nnp_result avc_args avc_result check_result file_creds_result interpreter_enter interpreter_exit; do
        printf '%s\n' "-:grizzly_exec/$probe" >> "$composer_tracefs/kprobe_events" || :
    done
    "$bb" umount "$composer_tracefs"
}

stock_composer_trace_arm() {
    composer_tracefs=/grizzly-composer/tracefs
    composer_instance=$composer_tracefs/instances/grizzly_composer
    [ "$("$bb" uname -r)" = 6.12.81-android16-6-gf5369e7496cb-ab16467452-4k ] ||
        return 1
    "$bb" awk '$3 == "do_execveat_common" { exec++ }
               $3 == "alloc_bprm" { main++ }
               $3 == "open_exec" { interpreter++ }
               $3 == "security_bprm_creds_for_exec" { creds++ }
               $3 == "selinux_bprm_creds_for_exec" { selinux++ }
               $3 == "security_transition_sid_user" { parent_transition++ }
               $3 == "security_transition_sid" { transition++ }
               $3 == "check_nnp_nosuid" { nnp++ }
               $3 == "avc_has_perm" { avc++ }
               $3 == "security_bprm_check" { check++ }
               $3 == "security_bprm_creds_from_file" { file_creds++ }
               END { exit (exec != 1 || main != 1 || interpreter != 1 ||
                            creds != 1 || selinux != 1 || parent_transition != 1 || transition != 1 ||
                            nnp != 1 || avc != 1 || check != 1 || file_creds != 1) }' /proc/kallsyms || return 1
    "$bb" mkdir -m 0700 "$composer_tracefs" &&
        "$bb" mount -t tracefs -o nosuid,nodev,noexec tracefs "$composer_tracefs" || return 1
    if [ -e "$composer_instance" ] || [ -e "$composer_tracefs/events/grizzly_exec" ]; then
        "$bb" umount "$composer_tracefs"
        return 1
    fi
    if ! { "$bb" mkdir "$composer_instance" &&
           printf '0\n' > "$composer_instance/tracing_on" &&
           printf 'mono\n' > "$composer_instance/trace_clock" &&
           printf '0\n' > "$composer_instance/options/overwrite" &&
           printf '8192\n' > "$composer_instance/buffer_size_kb" &&
           printf '%s\n' 'p:grizzly_exec/enter do_execveat_common filename=+0(+0(%x1)):string' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/exit do_execveat_common result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'p:grizzly_exec/main_enter alloc_bprm filename=+0(+0(%x1)):string' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/main_exit alloc_bprm result=$retval:s64' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/creds_result security_bprm_creds_for_exec result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/selinux_result selinux_bprm_creds_for_exec result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'p:grizzly_exec/parent_transition security_transition_sid_user ssid=%x0:x32 tsid=%x1:x32 tclass=%x2:x16' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'p:grizzly_exec/kernel_transition security_transition_sid ssid=%x0:x32 tsid=%x1:x32 tclass=%x2:x16' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/transition_result security_transition_sid result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/nnp_result check_nnp_nosuid result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'p:grizzly_exec/avc_args avc_has_perm ssid=%x0:x32 tsid=%x1:x32 tclass=%x2:x16 requested=%x3:x32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/avc_result avc_has_perm result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/check_result security_bprm_check result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/file_creds_result security_bprm_creds_from_file result=$retval:s32' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'p:grizzly_exec/interpreter_enter open_exec filename=+0(%x0):string' >> "$composer_tracefs/kprobe_events" &&
           printf '%s\n' 'r32:grizzly_exec/interpreter_exit open_exec result=$retval:s64' >> "$composer_tracefs/kprobe_events" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/enter/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/exit/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/main_enter/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/main_exit/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/creds_result/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/selinux_result/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/parent_transition/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/kernel_transition/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/transition_result/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/nnp_result/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/avc_args/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/avc_result/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/check_result/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/file_creds_result/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/interpreter_enter/enable" &&
           printf '1\n' > "$composer_instance/events/grizzly_exec/interpreter_exit/enable" &&
           printf '1\n' > "$composer_instance/tracing_on"; }; then
        stock_composer_trace_cleanup
        return 1
    fi
    stock_inventory_log 'Composer init exec, SELinux transition arguments, AVC arguments and interpreter-open trace armed before stock init'
}

stock_composer_trace_start() {
    composer_trace_arm_deadline=41
    composer_trace_export_deadline=42
    if [ -f /grizzly-inventory/ram-composer-late-usb ] &&
       [ ! -L /grizzly-inventory/ram-composer-late-usb ]; then
        composer_trace_arm_deadline=113
        composer_trace_export_deadline=114
    fi
    stock_composer_check_time "$composer_trace_arm_deadline" &&
        /grizzly-composer/trace-collector start || return 1
    stock_inventory_log "Composer init exec trace collector armed for ${composer_trace_export_deadline}-second export"
}

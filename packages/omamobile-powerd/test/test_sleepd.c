/* SPDX-License-Identifier: MIT */
#define SLEEPD_UNIT_TEST
#include "sleepd.c"

#include <assert.h>

static int g_failures = 0;

static void check(const char *name, bool cond) {
    printf("%s - sleepd: %s\n", cond ? "ok" : "not ok", name);
    if (!cond)
        g_failures++;
}

static void mkdir_p(const char *path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

static void write_text(const char *path, const char *text) {
    FILE *fp = fopen(path, "w");
    assert(fp != NULL);
    fputs(text, fp);
    fclose(fp);
}

static int g_wc_write_calls = 0;
static char g_wc_last_written[64];
static int g_wc_forced_err = 0;

static int mock_wc_write(const char *path, const char *buf, size_t len) {
    (void)path;
    g_wc_write_calls++;
    size_t n = (len < sizeof(g_wc_last_written) - 1U) ? len : sizeof(g_wc_last_written) - 1U;
    memcpy(g_wc_last_written, buf, n);
    g_wc_last_written[n] = '\0';
    return g_wc_forced_err;
}

int main(void) {
    char tmpdir[] = "/tmp/sl-test-XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char proc_net[PATH_MAX], power_dir[PATH_MAX], p[PATH_MAX];
    snprintf(proc_net, sizeof(proc_net), "%s/proc/net", tmpdir);
    snprintf(power_dir, sizeof(power_dir), "%s/power", tmpdir);
    mkdir_p(proc_net);
    mkdir_p(power_dir);

    char proc_root[PATH_MAX];
    snprintf(proc_root, sizeof(proc_root), "%s/proc", tmpdir);

    /* 1. /proc/net/tcp{,6} SSH detection */
    check("missing /proc/net/tcp{,6} fails safe (refuses sleep)",
          sl_ssh_open(proc_root, 22));

    assert(sl_join(p, sizeof(p), "%s/tcp", proc_net));
    write_text(p,
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: 00000000:0016 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 1234\n"
        "   1: 012A10AC:01BB 022A10AC:C001 01 00000000:00000000 00:00000000 00000000  1000        0 5678\n");
    assert(sl_join(p, sizeof(p), "%s/tcp6", proc_net));
    write_text(p,
        "  sl  local_address                         remote_address                        st\n"
        "   0: 00000000000000000000000000000000:0016 00000000000000000000000000000000:0000 0A\n");
    check("LISTEN on :22 and established on :443 do not count as SSH",
          !sl_ssh_open(proc_root, 22));

    assert(sl_join(p, sizeof(p), "%s/tcp", proc_net));
    write_text(p,
        "  sl  local_address rem_address   st\n"
        "   0: 012A10AC:0016 022A10AC:C822 01\n");
    check("IPv4 ESTABLISHED on :22 detected in /proc/net/tcp",
          sl_ssh_open(proc_root, 22));

    assert(sl_join(p, sizeof(p), "%s/tcp", proc_net));
    write_text(p, "  sl  local_address rem_address   st\n");
    assert(sl_join(p, sizeof(p), "%s/tcp6", proc_net));
    write_text(p,
        "  sl  local_address                         remote_address                        st\n"
        "   0: 0000000000000000FFFF0000012A10AC:0016 0000000000000000FFFF0000022A10AC:D001 01\n");
    check("IPv6 ESTABLISHED on :22 detected in /proc/net/tcp6",
          sl_ssh_open(proc_root, 22));

    /* 2. wakeup_count late-arming & concurrent-wakeup abort skip */
    uint64_t wc = 0;
    check("missing wakeup_count returns UNAVAILABLE",
          sl_wakeup_count_arm(power_dir, false, 0, &wc, mock_wc_write) == SL_WC_UNAVAILABLE);

    assert(sl_join(p, sizeof(p), "%s/wakeup_count", power_dir));
    write_text(p, "42\n");
    g_wc_write_calls = 0;
    g_wc_forced_err = 0;
    check("wakeup_count late-arm writes exact count back",
          sl_wakeup_count_arm(power_dir, true, 42, &wc, mock_wc_write) == SL_WC_ARMED &&
          wc == 42 && g_wc_write_calls == 1 && strcmp(g_wc_last_written, "42\n") == 0);

    g_wc_forced_err = -EINVAL;
    check("wakeup_count kernel EINVAL signals concurrent-wakeup abort skip",
          sl_wakeup_count_arm(power_dir, true, 42, &wc, mock_wc_write) == SL_WC_ABORTED);

    write_text(p, "43\n");
    g_wc_forced_err = 0;
    check("wakeup_count incremented between pre-check and arm aborts suspend",
          sl_wakeup_count_arm(power_dir, true, 42, &wc, mock_wc_write) == SL_WC_ABORTED);

    g_wc_forced_err = -EACCES;
    check("read-only wakeup_count with unchanged value succeeds as RO_OK",
          sl_wakeup_count_arm(power_dir, true, 43, &wc, mock_wc_write) == SL_WC_RO_OK);

    /* 3. 3-abort 10-min backoff & wake/success reset */
    struct sl_abort_tracker tr;
    bool resumed = false, failed = false, backoff = false;
    sl_abort_init(&tr, 10, 0, 3, 600);

    sl_abort_update(&tr, 1000, 10, 1, &resumed, &failed, &backoff);
    check("1st abort increments count without entering backoff",
          failed && !backoff && tr.consecutive_aborts == 1 && !sl_abort_in_backoff(&tr, 1000));

    sl_abort_update(&tr, 1030, 10, 2, &resumed, &failed, &backoff);
    check("2nd abort increments count without entering backoff",
          failed && !backoff && tr.consecutive_aborts == 2 && !sl_abort_in_backoff(&tr, 1030));

    sl_abort_update(&tr, 1060, 10, 3, &resumed, &failed, &backoff);
    check("3rd abort enters 10-minute (600s) backoff",
          failed && backoff && tr.consecutive_aborts == 3 &&
          sl_abort_in_backoff(&tr, 1060) &&
          sl_abort_in_backoff(&tr, 1659) &&
          !sl_abort_in_backoff(&tr, 1660));

    sl_abort_reset(&tr);
    check("wake resets abort counter and backoff cleanly",
          tr.consecutive_aborts == 0 && !sl_abort_in_backoff(&tr, 1100));

    sl_abort_update(&tr, 2000, 10, 6, &resumed, &failed, &backoff);
    check("burst of 3 aborts enters backoff", backoff && sl_abort_in_backoff(&tr, 2000));
    sl_abort_update(&tr, 2010, 11, 6, &resumed, &failed, &backoff);
    check("successful suspend resets backoff and counter",
          resumed && tr.consecutive_aborts == 0 && !sl_abort_in_backoff(&tr, 2010));

    /* 4. PipeWire pw-dump incremental JSON tracking */
    struct sl_pw_tracker pw;
    sl_pw_init(&pw);
    char sink_name[128] = "";

    const char *init_dump =
        "[\n"
        "  {\"id\": 0, \"type\": \"PipeWire:Interface:Core\", \"info\": {\"name\": \"pipewire-0\"}},\n"
        "  {\"id\": 50, \"type\": \"PipeWire:Interface:Node\", \"info\": {\"state\": \"suspended\", "
        "    \"props\": {\"media.class\": \"Audio/Sink\", \"node.name\": \"alsa_output.aoc\"}}},\n"
        "  {\"id\": 51, \"type\": \"PipeWire:Interface:Node\", \"info\": {\"state\": \"running\", "
        "    \"props\": {\"media.class\": \"Audio/Source\", \"node.name\": \"alsa_input.mic\"}}}\n"
        "]\n";
    sl_pw_feed(&pw, init_dump, strlen(init_dump));
    check("suspended sink and running mic source do not block sleep",
          !sl_pw_any_running(&pw, sink_name, sizeof(sink_name)));

    /* Feed incremental state change byte-by-byte to test streaming boundaries. */
    const char *upd_run =
        "[{\"id\": 50, \"type\": \"PipeWire:Interface:Node\", \"info\": {\"state\": \"running\"}}]\n";
    for (size_t i = 0; upd_run[i]; i++)
        sl_pw_feed(&pw, &upd_run[i], 1);
    check("incremental pw-dump state->running detects playback and keeps sink name",
          sl_pw_any_running(&pw, sink_name, sizeof(sink_name)) &&
          strcmp(sink_name, "alsa_output.aoc") == 0);

    const char *upd_idle = "[{\"id\": 50, \"info\": {\"state\": \"idle\"}}]\n";
    sl_pw_feed(&pw, upd_idle, strlen(upd_idle));
    check("incremental pw-dump state->idle clears running state",
          !sl_pw_any_running(&pw, sink_name, sizeof(sink_name)));

    const char *stream_add =
        "[{\"id\": 88, \"type\": \"PipeWire:Interface:Node\", \"info\": {\"state\": \"running\", "
        "\"props\": {\"media.class\": \"Stream/Output/Audio\", \"node.name\": \"music-player\"}}}]\n";
    sl_pw_feed(&pw, stream_add, strlen(stream_add));
    check("running Stream/Output/Audio detected",
          sl_pw_any_running(&pw, sink_name, sizeof(sink_name)) &&
          strcmp(sink_name, "music-player") == 0);

    const char *stream_rm = "[{\"id\": 88, \"info\": null}]\n";
    sl_pw_feed(&pw, stream_rm, strlen(stream_rm));
    check("pw-dump info:null removes running stream node",
          !sl_pw_any_running(&pw, sink_name, sizeof(sink_name)));
    sl_pw_free(&pw);

    /* 5. Inhibitor token matching, wake IRQ & PMIC keys, Hyprland DPMS JSON */
    check("inhibitor what token matches exact sleep token",
          sl_what_contains_sleep("sleep") &&
          sl_what_contains_sleep("shutdown:sleep") &&
          sl_what_contains_sleep("idle:sleep:shutdown") &&
          !sl_what_contains_sleep("nosleep") &&
          !sl_what_contains_sleep("sleepy:idle"));

    assert(sl_join(p, sizeof(p), "%s/interrupts", proc_root));
    write_text(p,
        " 160:         80          0  mt-eint     144 Level     mt6358-irq\n"
        " 187:          8          3  mt6358-irq   48 Edge      mtk-pmic-keys\n"
        " 111:         76          1  gpa10   0 Edge      KEY_POWER\n");
    uint64_t pmic_sum = 0;
    check("mtk-pmic-keys sums across CPUs",
          sl_read_pmic_keys(proc_root, &pmic_sum) && pmic_sum == 11);

    assert(sl_join(p, sizeof(p), "%s/pm_wakeup_irq", power_dir));
    write_text(p, "111\n");
    char reason[256];
    sl_wake_reason(power_dir, proc_root, reason, sizeof(reason));
    check("wake_reason formats IRQ and power-key detection",
          strstr(reason, "IRQ 111:") != NULL &&
          sl_is_power_key_wake(reason, false) &&
          sl_is_power_key_wake("IRQ 160: 80 0 mt-eint 144 Level mt6358-irq", true) &&
          !sl_is_power_key_wake("IRQ 160: 80 0 mt-eint 144 Level mt6358-irq", false));

    check("Hyprland monitors JSON parses dpmsStatus without false positives",
          !sl_hypr_dpms_all_off_json("[{\"name\":\"DSI-1\",\"dpmsStatus\": true,\"vrr\": false}]") &&
          sl_hypr_dpms_all_off_json("[{\"name\":\"DSI-1\",\"dpmsStatus\": false,\"vrr\": false}]") &&
          !sl_hypr_dpms_all_off_json("garbage"));

    return g_failures ? 1 : 0;
}

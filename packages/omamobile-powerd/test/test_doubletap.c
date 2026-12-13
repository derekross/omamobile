/* SPDX-License-Identifier: MIT */
#define DOUBLETAP_UNIT_TEST
#include "doubletap.c"

#include <assert.h>
#include <sys/stat.h>

static int g_failures = 0;

static void check(const char *name, bool cond) {
    printf("%s - doubletap: %s\n", cond ? "ok" : "not ok", name);
    if (!cond)
        g_failures++;
}

static int feed_tap(struct dt_state *st, double t, int32_t x, int32_t y, double len) {
    int wakes = 0;
    if (dt_feed(st, t, EV_ABS, ABS_MT_POSITION_X, x)) wakes++;
    if (dt_feed(st, t, EV_ABS, ABS_MT_POSITION_Y, y)) wakes++;
    if (dt_feed(st, t, EV_KEY, BTN_TOUCH, 1)) wakes++;
    if (dt_feed(st, t + len, EV_KEY, BTN_TOUCH, 0)) wakes++;
    return wakes;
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

static void make_input_dev(const char *root, int n, const char *props,
                           const char *keys, const char *abs_) {
    char dir[PATH_MAX], p[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/class/input/event%d/device/capabilities", root, n);
    mkdir_p(dir);
    snprintf(p, sizeof(p), "%s/class/input/event%d/device/properties", root, n);
    write_text(p, props);
    snprintf(p, sizeof(p), "%s/class/input/event%d/device/capabilities/key", root, n);
    write_text(p, keys);
    snprintf(p, sizeof(p), "%s/class/input/event%d/device/capabilities/abs", root, n);
    write_text(p, abs_);
}

/* Mock ioctl recorder for EVIOCSMASK / EVIOCSCLOCKID / EVIOCGABS. */
struct mock_ioctl_rec {
    int clock_calls;
    int last_clock;
    int mask_calls;
    unsigned long last_ev_mask;
    bool saw_zero_mask;
    bool saw_enable_mask;
    bool saw_key_mask;
    bool saw_abs_mask;
};

static struct mock_ioctl_rec g_ioctl_rec;

static int mock_ioctl(int fd, unsigned long req, void *arg) {
    (void)fd;
    if (req == EVIOCSCLOCKID) {
        g_ioctl_rec.clock_calls++;
        g_ioctl_rec.last_clock = *(int *)arg;
        return 0;
    }
    if (req == EVIOCGABS(ABS_MT_POSITION_X)) {
        struct input_absinfo *info = (struct input_absinfo *)arg;
        info->minimum = 0;
        info->maximum = 1080;
        return 0;
    }
    if (req == EVIOCSMASK) {
        struct input_mask *m = (struct input_mask *)arg;
        const unsigned long *bits = (const unsigned long *)(uintptr_t)m->codes_ptr;
        g_ioctl_rec.mask_calls++;
        if (m->type == EV_SYN && m->codes_size >= sizeof(unsigned long)) {
            g_ioctl_rec.last_ev_mask = bits[0];
            if (bits[0] == 0UL)
                g_ioctl_rec.saw_zero_mask = true;
            if ((bits[0] & ((1UL << EV_KEY) | (1UL << EV_ABS))) == ((1UL << EV_KEY) | (1UL << EV_ABS)))
                g_ioctl_rec.saw_enable_mask = true;
        } else if (m->type == EV_KEY) {
            unsigned int w = BTN_TOUCH / DT_LONG_BITS;
            unsigned int b = BTN_TOUCH % DT_LONG_BITS;
            if ((w + 1U) * sizeof(unsigned long) <= m->codes_size && ((bits[w] >> b) & 1UL))
                g_ioctl_rec.saw_key_mask = true;
        } else if (m->type == EV_ABS) {
            unsigned int wx = ABS_MT_POSITION_X / DT_LONG_BITS;
            unsigned int bx = ABS_MT_POSITION_X % DT_LONG_BITS;
            unsigned int wy = ABS_MT_POSITION_Y / DT_LONG_BITS;
            unsigned int by = ABS_MT_POSITION_Y % DT_LONG_BITS;
            if ((wy + 1U) * sizeof(unsigned long) <= m->codes_size &&
                ((bits[wx] >> bx) & 1UL) && ((bits[wy] >> by) & 1UL))
                g_ioctl_rec.saw_abs_mask = true;
        }
        return 0;
    }
    errno = ENOTTY;
    return -1;
}

/* Mock proximity ops. */
struct mock_prox {
    bool has;
    bool near;
    bool absent;
    int claim_calls;
    int release_calls;
    double now;
};

static bool mp_get_bool(struct dt_prox *p, const char *prop, bool *out) {
    struct mock_prox *m = (struct mock_prox *)p->userdata;
    if (m->absent)
        return false;
    if (strcmp(prop, "HasProximity") == 0) {
        *out = m->has;
        return true;
    }
    if (strcmp(prop, "ProximityNear") == 0) {
        *out = m->near;
        return true;
    }
    return false;
}

static bool mp_call_void(struct dt_prox *p, const char *method) {
    struct mock_prox *m = (struct mock_prox *)p->userdata;
    if (m->absent)
        return false;
    if (strcmp(method, "ClaimProximity") == 0)
        m->claim_calls++;
    else if (strcmp(method, "ReleaseProximity") == 0)
        m->release_calls++;
    return true;
}

static double mp_now(struct dt_prox *p) {
    struct mock_prox *m = (struct mock_prox *)p->userdata;
    return m->now;
}

static void mp_sleep(struct dt_prox *p, long ms) {
    struct mock_prox *m = (struct mock_prox *)p->userdata;
    m->now += (double)ms / 1000.0;
}

static const struct dt_prox_ops g_mock_prox_ops = {
    .get_bool = mp_get_bool,
    .call_void = mp_call_void,
    .now_sec = mp_now,
    .sleep_ms = mp_sleep,
};

struct watch_rec {
    int wakes;
    int locks;
    int near_ignored;
};

static void rec_wake(void *ctx, double lat) {
    (void)lat;
    ((struct watch_rec *)ctx)->wakes++;
}
static void rec_lock(void *ctx) {
    ((struct watch_rec *)ctx)->locks++;
}
static void rec_near(void *ctx) {
    ((struct watch_rec *)ctx)->near_ignored++;
}

static void write_ev(int fd, double t, uint16_t type, uint16_t code, int32_t val) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.time.tv_sec = (time_t)t;
    ev.time.tv_usec = (suseconds_t)((t - (double)ev.time.tv_sec) * 1e6 + 0.5);
    ev.type = type;
    ev.code = code;
    ev.value = val;
    ssize_t n = write(fd, &ev, sizeof(ev));
    assert(n == (ssize_t)sizeof(ev));
}

static void write_tap_pipe(int fd, double t, int32_t x, int32_t y) {
    write_ev(fd, t, EV_ABS, ABS_MT_POSITION_X, x);
    write_ev(fd, t, EV_ABS, ABS_MT_POSITION_Y, y);
    write_ev(fd, t, EV_KEY, BTN_TOUCH, 1);
    write_ev(fd, t + 0.08, EV_KEY, BTN_TOUCH, 0);
}

int main(void) {
    /* 1. DoubleTap state machine tests */
    struct dt_state st;
    dt_init(&st, 150.0);
    check("two quick taps in one place wake",
          feed_tap(&st, 10.0, 500, 1000, 0.08) + feed_tap(&st, 10.25, 520, 1010, 0.08) == 1);

    dt_init(&st, 150.0);
    check("single tap does not wake", feed_tap(&st, 10.0, 500, 1000, 0.08) == 0);

    dt_init(&st, 150.0);
    check("taps >400ms apart do not wake",
          feed_tap(&st, 10.0, 500, 1000, 0.08) + feed_tap(&st, 10.6, 500, 1000, 0.08) == 0);

    dt_init(&st, 150.0);
    check("taps far apart do not wake",
          feed_tap(&st, 10.0, 100, 1000, 0.08) + feed_tap(&st, 10.2, 700, 1000, 0.08) == 0);

    dt_init(&st, 150.0);
    check("long press then tap does not wake",
          feed_tap(&st, 10.0, 500, 1000, 0.6) + feed_tap(&st, 10.7, 500, 1000, 0.08) == 0);

    dt_init(&st, 150.0);
    check("tap then long press does not wake",
          feed_tap(&st, 10.0, 500, 1000, 0.08) + feed_tap(&st, 10.2, 500, 1000, 0.6) == 0);

    dt_init(&st, 150.0);
    check("three quick taps wake once",
          feed_tap(&st, 10.0, 500, 1000, 0.08) +
          feed_tap(&st, 10.2, 500, 1000, 0.08) +
          feed_tap(&st, 10.4, 500, 1000, 0.08) == 1);

    dt_init(&st, 150.0);
    check("four quick taps wake twice",
          feed_tap(&st, 10.0, 500, 1000, 0.08) +
          feed_tap(&st, 10.2, 500, 1000, 0.08) +
          feed_tap(&st, 10.4, 500, 1000, 0.08) +
          feed_tap(&st, 10.6, 500, 1000, 0.08) == 2);

    /* 2. Bitmask parsing (MSW first) */
    check("bitmask reads MSW-first words",
          dt_bitmask_has_bit("1 0", DT_LONG_BITS) &&
          !dt_bitmask_has_bit("1 0", 0) &&
          dt_bitmask_has_bit("400 0 0 0 0", 10 + 4 * DT_LONG_BITS));

    /* 3. Touchscreen discovery in fake sysfs */
    char tmpdir[] = "/tmp/dt-test-XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    char found[PATH_MAX];
    check("no input devices: none", !dt_find_touchscreen(tmpdir, found, sizeof(found)));

    /* BTN_TOUCH = 0x14a = 330 -> word 5 bit 10 on 64-bit (0x400 0 0 0 0 0) */
    char key_btn_touch[128];
    if (DT_LONG_BITS == 64)
        snprintf(key_btn_touch, sizeof(key_btn_touch), "400 0 0 0 0 0\n");
    else
        snprintf(key_btn_touch, sizeof(key_btn_touch), "400 0 0 0 0 0 0 0 0 0 0\n");
    const char *abs_mt = "60000000000000\n"; /* bits 0x35 (53) and 0x36 (54) */

    make_input_dev(tmpdir, 0, "0\n", "100000\n", "0\n");
    make_input_dev(tmpdir, 2, "1\n", key_btn_touch, abs_mt);
    make_input_dev(tmpdir, 10, "2\n", key_btn_touch, abs_mt);
    make_input_dev(tmpdir, 11, "2\n", key_btn_touch, abs_mt);
    check("finds first direct multi-touch by numeric event order",
          dt_find_touchscreen(tmpdir, found, sizeof(found)) &&
          strcmp(found, "/dev/input/event10") == 0);

    /* 4. EVIOCSMASK & EVIOCSCLOCKID ioctl tests */
    memset(&g_ioctl_rec, 0, sizeof(g_ioctl_rec));
    check("EVIOCSCLOCKID sets CLOCK_MONOTONIC",
          dt_evdev_set_clock_monotonic(99, mock_ioctl) == 0 &&
          g_ioctl_rec.clock_calls == 1 && g_ioctl_rec.last_clock == CLOCK_MONOTONIC);
    check("EVIOCSMASK disable sets zero type mask",
          dt_evdev_set_mask(99, false, mock_ioctl) == 0 &&
          g_ioctl_rec.saw_zero_mask && g_ioctl_rec.last_ev_mask == 0UL);
    check("EVIOCSMASK enable sets EV_KEY|EV_ABS + BTN_TOUCH + MT_X/Y",
          dt_evdev_set_mask(99, true, mock_ioctl) == 0 &&
          g_ioctl_rec.saw_enable_mask && g_ioctl_rec.saw_key_mask && g_ioctl_rec.saw_abs_mask);

    /* 5. Proximity unit tests */
    struct mock_prox mp = { .has = true, .near = true, .absent = false, .now = 100.0 };
    struct dt_prox prox;
    dt_prox_init(&prox, &g_mock_prox_ops, &mp);
    prox.fresh_ms = 0;
    dt_prox_claim(&prox);
    check("proximity near reads true", dt_prox_near(&prox));
    dt_prox_claim(&prox);
    check("one claim across multiple touches", mp.claim_calls == 1);
    dt_prox_release(&prox);
    check("release ends claim", mp.release_calls == 1 && !prox.claimed);

    mp = (struct mock_prox){ .has = false, .near = true, .absent = false, .now = 100.0 };
    dt_prox_init(&prox, &g_mock_prox_ops, &mp);
    prox.fresh_ms = 0;
    dt_prox_claim(&prox);
    check("HasProximity=false does not claim and reads far", mp.claim_calls == 0 && !dt_prox_near(&prox));

    mp = (struct mock_prox){ .has = true, .near = true, .absent = true, .now = 100.0 };
    dt_prox_init(&prox, &g_mock_prox_ops, &mp);
    dt_prox_claim(&prox);
    check("absent proxy reads far", !prox.claimed && !dt_prox_near(&prox));

    /* 6. DRM DSI DPMS + poll timeout */
    char dpms_dir[PATH_MAX], dpms_file[PATH_MAX];
    check("no DSI connector reads dark and has_dsi=false",
          dt_screen_dark(tmpdir) && !dt_has_dsi(tmpdir));
    snprintf(dpms_dir, sizeof(dpms_dir), "%s/class/drm/card0-DSI-1", tmpdir);
    mkdir_p(dpms_dir);
    assert((size_t)snprintf(dpms_file, sizeof(dpms_file), "%s/dpms", dpms_dir) < sizeof(dpms_file));
    write_text(dpms_file, "On\n");
    check("lit DSI panel reads not dark and has_dsi=true",
          !dt_screen_dark(tmpdir) && dt_has_dsi(tmpdir));
    write_text(dpms_file, "Off\n");
    check("off DSI panel reads dark", dt_screen_dark(tmpdir));

    check("poll_timeout dark idle vs lit/claimed",
          dt_poll_timeout_ms(true, false) == DT_DARK_IDLE_POLL_MS &&
          dt_poll_timeout_ms(true, true) == DT_DARK_POLL_MS &&
          dt_poll_timeout_ms(false, false) == DT_DARK_POLL_MS);

    /* 7. Lit-screen zero-read + stale drain + dark wake + proximity suppression */
    write_text(dpms_file, "On\n");
    int pfd[2];
    assert(pipe2(pfd, O_NONBLOCK | O_CLOEXEC) == 0);
    /* Queue a double-tap while screen is LIT. */
    write_tap_pipe(pfd[1], 10.0, 500, 1000);
    write_tap_pipe(pfd[1], 10.2, 500, 1000);

    memset(&g_ioctl_rec, 0, sizeof(g_ioctl_rec));
    mp = (struct mock_prox){ .has = true, .near = false, .absent = false, .now = 200.0 };
    dt_prox_init(&prox, &g_mock_prox_ops, &mp);
    prox.fresh_ms = 0;

    struct watch_rec wrec = { 0 };
    struct dt_watch_hooks hooks = {
        .on_wake = rec_wake,
        .on_lock = rec_lock,
        .on_near_ignored = rec_near,
        .ioctl_fn = mock_ioctl,
        .ctx = &wrec,
        .max_iterations = 2,
    };
    (void)dt_watch_fd(pfd[0], tmpdir, &prox, &hooks);
    /* Verify zero events were read while lit (all 8 input_events remain queued). */
    size_t still_queued = dt_evdev_drain(pfd[0]);
    check("lit screen sets EVIOCSMASK=0 and performs zero evdev reads",
          g_ioctl_rec.saw_zero_mask && wrec.wakes == 0 && still_queued == 8U);

    /* Now dark screen with proximity far -> wakes; with proximity near -> suppressed. */
    write_text(dpms_file, "Off\n");
    write_tap_pipe(pfd[1], 20.0, 500, 1000);
    write_tap_pipe(pfd[1], 20.2, 500, 1000);
    /* First watch_fd drains stale events on startup -> should NOT wake from stale taps! */
    memset(&wrec, 0, sizeof(wrec));
    hooks.max_iterations = 1;
    close(pfd[1]); /* EOF after drain */
    (void)dt_watch_fd(pfd[0], tmpdir, &prox, &hooks);
    close(pfd[0]);
    check("stale events present before dark watch are drained without waking", wrec.wakes == 0);

    /* Live dark double-tap with proximity near -> suppressed! */
    assert(pipe2(pfd, O_NONBLOCK | O_CLOEXEC) == 0);
    mp = (struct mock_prox){ .has = true, .near = true, .absent = false, .now = 300.0 };
    dt_prox_init(&prox, &g_mock_prox_ops, &mp);
    prox.fresh_ms = 0;
    memset(&wrec, 0, sizeof(wrec));
    /* Start lit, transition to dark via child writer, then send double-tap. */
    pid_t writer = fork();
    if (writer == 0) {
        close(pfd[0]);
        usleep(100000);
        write_tap_pipe(pfd[1], 30.0, 500, 1000);
        write_tap_pipe(pfd[1], 30.2, 500, 1000);
        usleep(50000);
        close(pfd[1]);
        _exit(0);
    }
    close(pfd[1]);
    hooks.max_iterations = 10;
    (void)dt_watch_fd(pfd[0], tmpdir, &prox, &hooks);
    close(pfd[0]);
    int st_w = 0;
    waitpid(writer, &st_w, 0);
    check("dark double-tap with proximity near is suppressed",
          wrec.wakes == 0 && wrec.near_ignored == 1);

    /* Live dark double-tap with proximity far -> wakes! */
    assert(pipe2(pfd, O_NONBLOCK | O_CLOEXEC) == 0);
    mp = (struct mock_prox){ .has = true, .near = false, .absent = false, .now = 400.0 };
    dt_prox_init(&prox, &g_mock_prox_ops, &mp);
    prox.fresh_ms = 0;
    memset(&wrec, 0, sizeof(wrec));
    writer = fork();
    if (writer == 0) {
        close(pfd[0]);
        usleep(100000);
        write_tap_pipe(pfd[1], 40.0, 500, 1000);
        write_tap_pipe(pfd[1], 40.2, 500, 1000);
        usleep(50000);
        close(pfd[1]);
        _exit(0);
    }
    close(pfd[1]);
    hooks.max_iterations = 10;
    (void)dt_watch_fd(pfd[0], tmpdir, &prox, &hooks);
    close(pfd[0]);
    waitpid(writer, &st_w, 0);
    check("dark double-tap with proximity far triggers wake",
          wrec.wakes == 1 && wrec.near_ignored == 0);

    return g_failures ? 1 : 0;
}

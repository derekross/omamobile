/* SPDX-License-Identifier: MIT */
/*
 * omamobile-doubletap-c: native C11 double-tap-to-wake evdev daemon.
 *
 * Watches the first direct multi-touch input device (INPUT_PROP_DIRECT,
 * BTN_TOUCH, ABS_MT_POSITION_X) without grabbing it. While the internal DSI
 * panel is lit, applies EVIOCSMASK=0 and does not poll the evdev fd, giving
 * zero wakeups during 120-240 Hz touch activity. On lit->dark transitions it
 * locks an unlocked session, enables EV_SYN|EV_KEY|EV_ABS masking, drains
 * stale buffered events, and claims net.hadess.SensorProxy proximity on the
 * first dark touch as a pocket guard.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>

#define DT_TAP_MAX_SEC        0.30
#define DT_GAP_MAX_SEC        0.40
#define DT_DIST_RATIO         0.14
#define DT_WAIT_SEC           5
#define DT_FRESH_DEFAULT_MS   300
#define DT_RELEASE_AFTER_SEC  2.0
#define DT_DBUS_TIMEOUT_USEC  (200ULL * 1000ULL)
#define DT_DARK_POLL_MS       250
#define DT_DARK_IDLE_POLL_MS  2000
#define DT_DEFAULT_X_RANGE    1080
#define DT_LONG_BITS          ((unsigned int)(sizeof(unsigned long) * 8U))

#define DT_PROX_DEST          "net.hadess.SensorProxy"
#define DT_PROX_PATH          "/net/hadess/SensorProxy"
#define DT_PROX_IFACE         "net.hadess.SensorProxy"
#define DT_PROPS_IFACE        "org.freedesktop.DBus.Properties"

#define DT_MAX_DPMS_PATHS     16

#ifdef DOUBLETAP_UNIT_TEST
#define DT_MAYBE_UNUSED __attribute__((unused))
#else
#define DT_MAYBE_UNUSED
#endif

static volatile sig_atomic_t g_dt_stop = 0;

static DT_MAYBE_UNUSED void dt_handle_signal(int sig) {
    (void)sig;
    g_dt_stop = 1;
}

static double dt_mono_sec(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void dt_sleep_ms(long ms) {
    if (ms <= 0)
        return;
    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&req, &req) != 0 && errno == EINTR && !g_dt_stop) {
    }
}

/* ---------------------------------------------------------- sysfs bitmasks */

static bool dt_bitmask_has_bit(const char *text, unsigned int bit) {
    unsigned long words[64];
    size_t nwords = 0;
    const char *p = text;

    if (!text)
        return false;

    while (*p != '\0') {
        while (*p != '\0' && isspace((unsigned char)*p))
            p++;
        if (*p == '\0')
            break;
        char *end = NULL;
        errno = 0;
        unsigned long val = strtoul(p, &end, 16);
        if (end == p || errno == ERANGE)
            return false;
        if (nwords >= sizeof(words) / sizeof(words[0]))
            return false;
        words[nwords++] = val;
        p = end;
    }

    if (nwords == 0)
        return false;

    unsigned int word_from_lsb = bit / DT_LONG_BITS;
    unsigned int bit_in_word = bit % DT_LONG_BITS;
    if (word_from_lsb >= nwords)
        return false;

    size_t idx = nwords - 1U - word_from_lsb;
    return ((words[idx] >> bit_in_word) & 1UL) != 0UL;
}

static bool dt_read_small_file(const char *path, char *buf, size_t sz) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    ssize_t n = read(fd, buf, sz - 1U);
    close(fd);
    if (n < 0)
        return false;
    buf[n] = '\0';
    return true;
}

static void dt_trim(char *s) {
    if (!s)
        return;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1U]))
        s[--len] = '\0';
    size_t start = 0;
    while (s[start] != '\0' && isspace((unsigned char)s[start]))
        start++;
    if (start > 0)
        memmove(s, s + start, len - start + 1U);
}

/* ----------------------------------------------------- touchscreen lookup */

struct dt_event_num {
    long num;
    char name[64];
};

static int dt_cmp_event_num(const void *a, const void *b) {
    const struct dt_event_num *ea = (const struct dt_event_num *)a;
    const struct dt_event_num *eb = (const struct dt_event_num *)b;
    if (ea->num < eb->num)
        return -1;
    if (ea->num > eb->num)
        return 1;
    return 0;
}

static bool dt_find_touchscreen(const char *sysfs, char *out, size_t out_sz) {
    char dir_path[PATH_MAX];
    snprintf(dir_path, sizeof(dir_path), "%s/class/input", sysfs ? sysfs : "/sys");

    DIR *dir = opendir(dir_path);
    if (!dir)
        return false;

    struct dt_event_num entries[256];
    size_t count = 0;
    struct dirent *de;

    while ((de = readdir(dir)) != NULL && count < sizeof(entries) / sizeof(entries[0])) {
        if (strncmp(de->d_name, "event", 5) != 0)
            continue;
        char *end = NULL;
        errno = 0;
        long num = strtol(de->d_name + 5, &end, 10);
        if (errno != 0 || end == de->d_name + 5 || *end != '\0' || num < 0)
            continue;
        if (strlen(de->d_name) >= sizeof(entries[count].name))
            continue;
        entries[count].num = num;
        memcpy(entries[count].name, de->d_name, strlen(de->d_name) + 1U);
        count++;
    }
    closedir(dir);

    qsort(entries, count, sizeof(entries[0]), dt_cmp_event_num);

    for (size_t i = 0; i < count; i++) {
        char p_props[PATH_MAX], p_key[PATH_MAX], p_abs[PATH_MAX];
        char buf_props[256], buf_key[1024], buf_abs[512];

        if ((size_t)snprintf(p_props, sizeof(p_props), "%s/%s/device/properties",
                             dir_path, entries[i].name) >= sizeof(p_props))
            continue;
        if ((size_t)snprintf(p_key, sizeof(p_key), "%s/%s/device/capabilities/key",
                             dir_path, entries[i].name) >= sizeof(p_key))
            continue;
        if ((size_t)snprintf(p_abs, sizeof(p_abs), "%s/%s/device/capabilities/abs",
                             dir_path, entries[i].name) >= sizeof(p_abs))
            continue;

        if (!dt_read_small_file(p_props, buf_props, sizeof(buf_props)))
            continue;
        if (!dt_read_small_file(p_key, buf_key, sizeof(buf_key)))
            continue;
        if (!dt_read_small_file(p_abs, buf_abs, sizeof(buf_abs)))
            continue;

        if (dt_bitmask_has_bit(buf_props, INPUT_PROP_DIRECT) &&
            dt_bitmask_has_bit(buf_key, BTN_TOUCH) &&
            dt_bitmask_has_bit(buf_abs, ABS_MT_POSITION_X)) {
            snprintf(out, out_sz, "/dev/input/%s", entries[i].name);
            return true;
        }
    }

    return false;
}

/* ----------------------------------------------------------- DRM DSI DPMS */

struct dt_dpms_list {
    char paths[DT_MAX_DPMS_PATHS][PATH_MAX];
    size_t count;
};

static void dt_dsi_dpms_paths(const char *sysfs, struct dt_dpms_list *list) {
    char pattern[PATH_MAX];
    glob_t g;

    list->count = 0;
    snprintf(pattern, sizeof(pattern), "%s/class/drm/*-DSI-*/dpms", sysfs ? sysfs : "/sys");
    if (glob(pattern, 0, NULL, &g) != 0)
        return;

    for (size_t i = 0; i < g.gl_pathc && list->count < DT_MAX_DPMS_PATHS; i++) {
        snprintf(list->paths[list->count], sizeof(list->paths[0]), "%s", g.gl_pathv[i]);
        list->count++;
    }
    globfree(&g);
}

#ifdef DOUBLETAP_UNIT_TEST
static bool dt_has_dsi(const char *sysfs) {
    struct dt_dpms_list list;
    dt_dsi_dpms_paths(sysfs, &list);
    return list.count > 0;
}
#endif

static bool dt_screen_dark_paths(const struct dt_dpms_list *list) {
    size_t read_ok = 0;
    bool any_not_on = false;

    if (!list || list->count == 0)
        return true;

    for (size_t i = 0; i < list->count; i++) {
        char buf[64];
        if (!dt_read_small_file(list->paths[i], buf, sizeof(buf)))
            continue;
        dt_trim(buf);
        read_ok++;
        if (strcmp(buf, "On") != 0)
            any_not_on = true;
    }

    return read_ok == 0 || any_not_on;
}

#ifdef DOUBLETAP_UNIT_TEST
static bool dt_screen_dark(const char *sysfs) {
    struct dt_dpms_list list;
    dt_dsi_dpms_paths(sysfs, &list);
    return dt_screen_dark_paths(&list);
}
#endif

/* -------------------------------------------------- evdev mask & clockid */

typedef int (*dt_ioctl_fn)(int fd, unsigned long req, void *arg);

static int dt_default_ioctl(int fd, unsigned long req, void *arg) {
    return ioctl(fd, req, arg);
}

static int dt_evdev_x_range(int fd, dt_ioctl_fn ioctl_fn) {
    struct input_absinfo info;
    memset(&info, 0, sizeof(info));
    if (!ioctl_fn)
        ioctl_fn = dt_default_ioctl;
    if (ioctl_fn(fd, EVIOCGABS(ABS_MT_POSITION_X), &info) == 0 &&
        info.maximum > info.minimum) {
        return info.maximum - info.minimum;
    }
    return DT_DEFAULT_X_RANGE;
}

static int dt_evdev_set_clock_monotonic(int fd, dt_ioctl_fn ioctl_fn) {
    int clk = CLOCK_MONOTONIC;
    if (!ioctl_fn)
        ioctl_fn = dt_default_ioctl;
    return ioctl_fn(fd, EVIOCSCLOCKID, &clk);
}

static void dt_set_bit(unsigned long *arr, size_t nwords, unsigned int bit) {
    unsigned int w = bit / DT_LONG_BITS;
    unsigned int b = bit % DT_LONG_BITS;
    if (w < nwords)
        arr[w] |= (1UL << b);
}

static int dt_evdev_set_mask(int fd, bool enable, dt_ioctl_fn ioctl_fn) {
    if (!ioctl_fn)
        ioctl_fn = dt_default_ioctl;

    unsigned long ev_mask[1] = { 0 };
    if (enable)
        ev_mask[0] = (1UL << EV_SYN) | (1UL << EV_KEY) | (1UL << EV_ABS);

    struct input_mask m;
    memset(&m, 0, sizeof(m));
    m.type = EV_SYN;
    m.codes_size = (uint32_t)sizeof(ev_mask);
    m.codes_ptr = (uint64_t)(uintptr_t)ev_mask;

    int r = ioctl_fn(fd, EVIOCSMASK, &m);
    if (r < 0 || !enable)
        return r;

    /* Restrict EV_KEY to BTN_TOUCH only. */
    unsigned long key_mask[(KEY_CNT + DT_LONG_BITS - 1U) / DT_LONG_BITS];
    memset(key_mask, 0, sizeof(key_mask));
    dt_set_bit(key_mask, sizeof(key_mask) / sizeof(key_mask[0]), BTN_TOUCH);
    m.type = EV_KEY;
    m.codes_size = (uint32_t)sizeof(key_mask);
    m.codes_ptr = (uint64_t)(uintptr_t)key_mask;
    (void)ioctl_fn(fd, EVIOCSMASK, &m);

    /* Restrict EV_ABS to ABS_MT_POSITION_X and ABS_MT_POSITION_Y only. */
    unsigned long abs_mask[(ABS_CNT + DT_LONG_BITS - 1U) / DT_LONG_BITS];
    memset(abs_mask, 0, sizeof(abs_mask));
    dt_set_bit(abs_mask, sizeof(abs_mask) / sizeof(abs_mask[0]), ABS_MT_POSITION_X);
    dt_set_bit(abs_mask, sizeof(abs_mask) / sizeof(abs_mask[0]), ABS_MT_POSITION_Y);
    m.type = EV_ABS;
    m.codes_size = (uint32_t)sizeof(abs_mask);
    m.codes_ptr = (uint64_t)(uintptr_t)abs_mask;
    (void)ioctl_fn(fd, EVIOCSMASK, &m);

    return 0;
}

static size_t dt_evdev_drain(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    bool restore = false;
    if (flags >= 0 && !(flags & O_NONBLOCK)) {
        if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0)
            restore = true;
    }

    struct input_event evs[64];
    size_t drained = 0;
    for (int iter = 0; iter < 64; iter++) {
        ssize_t n = read(fd, evs, sizeof(evs));
        if (n <= 0)
            break;
        drained += (size_t)n / sizeof(struct input_event);
    }

    if (restore)
        (void)fcntl(fd, F_SETFL, flags);
    return drained;
}

/* ------------------------------------------------- double-tap state machine */

struct dt_state {
    double dist_max;
    int32_t x;
    int32_t y;
    bool has_down;
    double down_at;
    int32_t down_x;
    int32_t down_y;
    bool has_last_tap;
    double last_tap_at;
    int32_t last_tap_x;
    int32_t last_tap_y;
};

static void dt_init(struct dt_state *st, double dist_max) {
    memset(st, 0, sizeof(*st));
    st->dist_max = dist_max;
}

static void dt_reset(struct dt_state *st) {
    st->has_down = false;
    st->has_last_tap = false;
}

static bool dt_feed(struct dt_state *st, double t, uint16_t type, uint16_t code, int32_t value) {
    if (type == EV_ABS && code == ABS_MT_POSITION_X) {
        st->x = value;
    } else if (type == EV_ABS && code == ABS_MT_POSITION_Y) {
        st->y = value;
    } else if (type == EV_KEY && code == BTN_TOUCH) {
        if (value == 1) {
            st->has_down = true;
            st->down_at = t;
            st->down_x = st->x;
            st->down_y = st->y;
        } else if (st->has_down) {
            double down_at = st->down_at;
            int32_t down_x = st->down_x;
            int32_t down_y = st->down_y;
            st->has_down = false;

            if (t - down_at > DT_TAP_MAX_SEC) {
                st->has_last_tap = false;
                return false;
            }

            bool had_last = st->has_last_tap;
            double last_at = st->last_tap_at;
            int32_t last_x = st->last_tap_x;
            int32_t last_y = st->last_tap_y;

            st->has_last_tap = true;
            st->last_tap_at = t;
            st->last_tap_x = down_x;
            st->last_tap_y = down_y;

            if (had_last && (down_at - last_at <= DT_GAP_MAX_SEC)) {
                double dist = (double)llabs((long long)down_x - (long long)last_x) +
                              (double)llabs((long long)down_y - (long long)last_y);
                if (dist <= st->dist_max) {
                    st->has_last_tap = false;
                    return true;
                }
            }
        }
    }
    return false;
}

static int dt_poll_timeout_ms(bool was_dark, bool claimed) {
    return (was_dark && !claimed) ? DT_DARK_IDLE_POLL_MS : DT_DARK_POLL_MS;
}

/* ------------------------------------------- sd-bus SensorProxy proximity */

struct dt_prox;

struct dt_prox_ops {
    bool (*get_bool)(struct dt_prox *p, const char *prop, bool *out);
    bool (*call_void)(struct dt_prox *p, const char *method);
    double (*now_sec)(struct dt_prox *p);
    void (*sleep_ms)(struct dt_prox *p, long ms);
};

struct dt_prox {
    sd_bus *bus;
    bool claimed;
    double claimed_at;
    long fresh_ms;
    const struct dt_prox_ops *ops;
    void *userdata;
};

static sd_bus *dt_prox_bus(struct dt_prox *p) {
    if (!p->bus) {
        if (sd_bus_open_system(&p->bus) < 0)
            p->bus = NULL;
    }
    return p->bus;
}

static bool dt_prox_dbus_get_bool(struct dt_prox *p, const char *prop, bool *out) {
    sd_bus *bus = dt_prox_bus(p);
    if (!bus)
        return false;

    sd_bus_message *m = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;

    if (sd_bus_message_new_method_call(bus, &m, DT_PROX_DEST, DT_PROX_PATH,
                                       DT_PROPS_IFACE, "Get") < 0)
        goto finish;
    (void)sd_bus_message_set_auto_start(m, 0);
    if (sd_bus_message_append(m, "ss", DT_PROX_IFACE, prop) < 0)
        goto finish;

    if (sd_bus_call(bus, m, DT_DBUS_TIMEOUT_USEC, &err, &reply) < 0)
        goto finish;

    if (sd_bus_message_enter_container(reply, 'v', "b") < 0)
        goto finish;
    int val = 0;
    if (sd_bus_message_read_basic(reply, 'b', &val) < 0)
        goto finish;
    (void)sd_bus_message_exit_container(reply);

    *out = (val != 0);
    ok = true;

finish:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

static bool dt_prox_dbus_call_void(struct dt_prox *p, const char *method) {
    sd_bus *bus = dt_prox_bus(p);
    if (!bus)
        return false;

    sd_bus_message *m = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;

    if (sd_bus_message_new_method_call(bus, &m, DT_PROX_DEST, DT_PROX_PATH,
                                       DT_PROX_IFACE, method) < 0)
        goto finish;
    (void)sd_bus_message_set_auto_start(m, 0);

    if (sd_bus_call(bus, m, DT_DBUS_TIMEOUT_USEC, &err, &reply) >= 0)
        ok = true;

finish:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

static double dt_prox_default_now(struct dt_prox *p) {
    (void)p;
    return dt_mono_sec();
}

static void dt_prox_default_sleep(struct dt_prox *p, long ms) {
    (void)p;
    dt_sleep_ms(ms);
}

static const struct dt_prox_ops g_dt_prox_dbus_ops = {
    .get_bool = dt_prox_dbus_get_bool,
    .call_void = dt_prox_dbus_call_void,
    .now_sec = dt_prox_default_now,
    .sleep_ms = dt_prox_default_sleep,
};

static void dt_prox_init(struct dt_prox *p, const struct dt_prox_ops *ops, void *userdata) {
    memset(p, 0, sizeof(*p));
    p->ops = ops ? ops : &g_dt_prox_dbus_ops;
    p->userdata = userdata;
    p->fresh_ms = DT_FRESH_DEFAULT_MS;

    const char *env_fresh = getenv("OMAMOBILE_DOUBLETAP_FRESH_MS");
    if (env_fresh && *env_fresh) {
        char *end = NULL;
        long v = strtol(env_fresh, &end, 10);
        if (end != env_fresh && *end == '\0' && v >= 0 && v <= 5000)
            p->fresh_ms = v;
    }
}

static void dt_prox_claim(struct dt_prox *p) {
    if (p->claimed)
        return;
    const char *override = getenv("OMAMOBILE_DOUBLETAP_PROXIMITY");
    if (override && strcmp(override, "off") == 0)
        return;
    if (override && (strcmp(override, "near") == 0 || strcmp(override, "far") == 0)) {
        p->claimed = true;
        p->claimed_at = p->ops->now_sec(p);
        return;
    }
    bool has_prox = false;
    if (p->ops->get_bool(p, "HasProximity", &has_prox) && has_prox) {
        if (p->ops->call_void(p, "ClaimProximity")) {
            p->claimed = true;
            p->claimed_at = p->ops->now_sec(p);
        }
    }
}

static bool dt_prox_near(struct dt_prox *p) {
    if (!p->claimed)
        return false;
    const char *override = getenv("OMAMOBILE_DOUBLETAP_PROXIMITY");
    if (override && strcmp(override, "near") == 0)
        return true;
    if (override && strcmp(override, "far") == 0)
        return false;

    double elapsed = p->ops->now_sec(p) - p->claimed_at;
    double fresh_sec = (double)p->fresh_ms / 1000.0;
    if (elapsed < fresh_sec) {
        long wait_ms = (long)((fresh_sec - elapsed) * 1000.0 + 0.5);
        if (wait_ms > 0)
            p->ops->sleep_ms(p, wait_ms);
    }

    bool near = false;
    if (!p->ops->get_bool(p, "ProximityNear", &near))
        return false;
    return near;
}

static void dt_prox_release(struct dt_prox *p) {
    if (!p->claimed)
        return;
    p->claimed = false;
    const char *override = getenv("OMAMOBILE_DOUBLETAP_PROXIMITY");
    if (override && (strcmp(override, "near") == 0 || strcmp(override, "far") == 0))
        return;
    (void)p->ops->call_void(p, "ReleaseProximity");
}

static DT_MAYBE_UNUSED void dt_prox_close(struct dt_prox *p) {
    dt_prox_release(p);
    if (p->bus) {
        sd_bus_unref(p->bus);
        p->bus = NULL;
    }
}

/* ----------------------------------------------------- actions & watch loop */

static void dt_run_keys(const char *arg) {
    pid_t pid = fork();
    if (pid == 0) {
        const char *cmd = getenv("OMAMOBILE_DOUBLETAP_KEYS_CMD");
        if (!cmd || !*cmd)
            cmd = "omamobile-keys";
        execlp(cmd, cmd, arg, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
}

struct dt_watch_hooks {
    void (*on_wake)(void *ctx, double latency_ms);
    void (*on_lock)(void *ctx);
    void (*on_near_ignored)(void *ctx);
    dt_ioctl_fn ioctl_fn;
    void *ctx;
    int max_iterations; /* 0 = unlimited */
};

static void dt_default_wake(void *ctx, double latency_ms) {
    (void)ctx;
    if (latency_ms >= 0.0 && latency_ms < 10000.0) {
        printf("omamobile-doubletap-c: wake (press-to-dispatch %.1f ms)\n", latency_ms);
        fflush(stdout);
    }
    dt_run_keys("double-tap");
}

static void dt_default_lock(void *ctx) {
    (void)ctx;
    dt_run_keys("dark-unlocked");
}

static void dt_default_near_ignored(void *ctx) {
    (void)ctx;
    printf("omamobile-doubletap: proximity near, double tap ignored\n");
    fflush(stdout);
}

static int dt_watch_fd(int fd, const char *sysfs, struct dt_prox *prox,
                       const struct dt_watch_hooks *hooks) {
    dt_ioctl_fn ioctl_fn = (hooks && hooks->ioctl_fn) ? hooks->ioctl_fn : dt_default_ioctl;
    void (*on_wake)(void *, double) = (hooks && hooks->on_wake) ? hooks->on_wake : dt_default_wake;
    void (*on_lock)(void *) = (hooks && hooks->on_lock) ? hooks->on_lock : dt_default_lock;
    void (*on_near)(void *) = (hooks && hooks->on_near_ignored) ? hooks->on_near_ignored : dt_default_near_ignored;
    void *ctx = hooks ? hooks->ctx : NULL;
    int max_iter = hooks ? hooks->max_iterations : 0;

    bool mono_clk = (dt_evdev_set_clock_monotonic(fd, ioctl_fn) == 0);
    int xrange = dt_evdev_x_range(fd, ioctl_fn);
    struct dt_state taps;
    dt_init(&taps, DT_DIST_RATIO * (double)xrange);

    struct dt_dpms_list dpms;
    dt_dsi_dpms_paths(sysfs, &dpms);
    bool can_tell = (dpms.count > 0);
    bool was_dark = can_tell ? dt_screen_dark_paths(&dpms) : false;

    /* Start with mask=0 while lit so kernel queues zero events on 120-240 Hz touch. */
    (void)dt_evdev_set_mask(fd, !can_tell || was_dark, ioctl_fn);
    if (!can_tell || was_dark)
        (void)dt_evdev_drain(fd);

    double last_touch = 0.0;
    int iter = 0;

    while (!g_dt_stop && (max_iter == 0 || iter < max_iter)) {
        iter++;
        if (can_tell) {
            bool dark = dt_screen_dark_paths(&dpms);
            if (dark && !was_dark) {
                on_lock(ctx);
                (void)dt_evdev_set_mask(fd, true, ioctl_fn);
                (void)dt_evdev_drain(fd);
                dt_reset(&taps);
            } else if (!dark && was_dark) {
                dt_prox_release(prox);
                (void)dt_evdev_set_mask(fd, false, ioctl_fn);
                dt_reset(&taps);
            }
            was_dark = dark;
        }

        int timeout_ms = dt_poll_timeout_ms(was_dark, prox->claimed);

        /* While lit, do not poll or read the evdev fd at all. */
        if (can_tell && !was_dark) {
            int pr = poll(NULL, 0, timeout_ms);
            if (pr < 0 && errno != EINTR)
                break;
            if (prox->claimed && (prox->ops->now_sec(prox) - last_touch >= DT_RELEASE_AFTER_SEC))
                dt_prox_release(prox);
            continue;
        }

        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;

        int pr = poll(&pfd, 1, timeout_ms);
        if (pr == 0) {
            if (prox->claimed && (prox->ops->now_sec(prox) - last_touch >= DT_RELEASE_AFTER_SEC))
                dt_prox_release(prox);
            continue;
        }
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (!(pfd.revents & POLLIN) && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)))
            break;

        struct input_event evs[64];
        ssize_t n = read(fd, evs, sizeof(evs));
        if (n == 0)
            break;
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            dt_prox_release(prox);
            return -errno;
        }

        size_t nev = (size_t)n / sizeof(struct input_event);
        for (size_t i = 0; i < nev; i++) {
            double ev_t = (double)evs[i].time.tv_sec + (double)evs[i].time.tv_usec / 1e6;
            if (evs[i].type == EV_KEY && evs[i].code == BTN_TOUCH && evs[i].value == 1) {
                last_touch = prox->ops->now_sec(prox);
                if (!prox->claimed && dt_screen_dark_paths(&dpms))
                    dt_prox_claim(prox);
            }
            if (dt_feed(&taps, ev_t, evs[i].type, evs[i].code, evs[i].value)) {
                if (dt_prox_near(prox)) {
                    on_near(ctx);
                } else {
                    double lat = mono_clk ? ((dt_mono_sec() - ev_t) * 1000.0) : -1.0;
                    on_wake(ctx, lat);
                }
            }
        }
    }

    dt_prox_release(prox);
    return 0;
}

#ifndef DOUBLETAP_UNIT_TEST

static void dt_mlock_best_effort(void) {
#ifdef MCL_ONFAULT
    if (mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT) == 0)
        return;
#endif
    (void)mlockall(MCL_CURRENT | MCL_FUTURE);
}

static int dt_run_stdin_test(double dist_max) {
    struct dt_state st;
    dt_init(&st, dist_max);

    struct dt_prox prox;
    dt_prox_init(&prox, NULL, NULL);

    struct input_event evs[64];
    int wakes = 0;
    for (;;) {
        ssize_t n = read(STDIN_FILENO, evs, sizeof(evs));
        if (n == 0)
            break;
        if (n < 0) {
            if (errno == EINTR)
                continue;
            dt_prox_close(&prox);
            return 1;
        }
        size_t nev = (size_t)n / sizeof(struct input_event);
        for (size_t i = 0; i < nev; i++) {
            double ev_t = (double)evs[i].time.tv_sec + (double)evs[i].time.tv_usec / 1e6;
            if (evs[i].type == EV_KEY && evs[i].code == BTN_TOUCH && evs[i].value == 1) {
                if (!prox.claimed)
                    dt_prox_claim(&prox);
            }
            if (dt_feed(&st, ev_t, evs[i].type, evs[i].code, evs[i].value)) {
                if (dt_prox_near(&prox)) {
                    printf("proximity-ignored\n");
                } else {
                    wakes++;
                    printf("wake\n");
                }
                fflush(stdout);
            }
        }
    }
    dt_prox_close(&prox);
    return wakes >= 0 ? 0 : 1;
}

static void dt_say(char *last, size_t last_sz, const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (strcmp(last, msg) != 0) {
        printf("omamobile-doubletap: %s\n", msg);
        fflush(stdout);
        snprintf(last, last_sz, "%s", msg);
    }
}

int main(int argc, char **argv) {
    bool test_mode = false;
    double dist_max = DT_DIST_RATIO * (double)DT_DEFAULT_X_RANGE;
    const char *sysfs = getenv("OMAMOBILE_DOUBLETAP_SYSFS");
    if (!sysfs || !*sysfs)
        sysfs = "/sys";
    const char *dev_override = getenv("OMAMOBILE_DOUBLETAP_DEVICE");

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test") == 0) {
            test_mode = true;
        } else if (strcmp(argv[i], "--dist-max") == 0 && i + 1 < argc) {
            dist_max = atof(argv[++i]);
        } else if (strcmp(argv[i], "--sysfs") == 0 && i + 1 < argc) {
            sysfs = argv[++i];
        } else if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) {
            dev_override = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            fprintf(stderr, "Usage: omamobile-doubletap-c [--test [--dist-max PX]] [--sysfs DIR] [--device PATH]\n");
            return 0;
        } else {
            fprintf(stderr, "Usage: omamobile-doubletap-c [--test [--dist-max PX]] [--sysfs DIR] [--device PATH]\n");
            return 2;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = dt_handle_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    if (test_mode)
        return dt_run_stdin_test(dist_max);

    dt_mlock_best_effort();

    struct dt_prox prox;
    dt_prox_init(&prox, NULL, NULL);
    char said[512] = "";

    while (!g_dt_stop) {
        char path[PATH_MAX];
        if (dev_override && *dev_override) {
            snprintf(path, sizeof(path), "%s", dev_override);
        } else if (!dt_find_touchscreen(sysfs, path, sizeof(path))) {
            dt_say(said, sizeof(said), "no touchscreen yet");
            dt_sleep_ms(DT_WAIT_SEC * 1000L);
            continue;
        }

        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            dt_say(said, sizeof(said), "%s: %s", path, strerror(errno));
            dt_sleep_ms(DT_WAIT_SEC * 1000L);
            continue;
        }

        dt_say(said, sizeof(said), "watching %s", path);
        int rc = dt_watch_fd(fd, sysfs, &prox, NULL);
        close(fd);
        if (rc < 0 && !g_dt_stop)
            dt_say(said, sizeof(said), "%s: %s", path, strerror(-rc));
        if (dev_override && *dev_override && g_dt_stop)
            break;
        if (!g_dt_stop)
            dt_sleep_ms(DT_WAIT_SEC * 1000L);
    }

    dt_prox_close(&prox);
    return 0;
}

#endif /* DOUBLETAP_UNIT_TEST */

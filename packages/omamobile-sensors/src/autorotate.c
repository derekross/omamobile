/* SPDX-License-Identifier: MIT */
/*
 * omamobile-autorotate: rotate Hyprland's screen and touch input with the phone.
 *
 * Client of net.hadess.SensorProxy on D-Bus (served on Pixel devices by
 * omamobile-sensor-proxy). Claims the accelerometer while rotation is unlocked,
 * debounces orientation changes (0.4 s settle, 0.75 s post-apply cooldown,
 * flat/undefined cancellation), holds portrait while the lock screen is up,
 * and sleeps in poll(..., -1) with zero timers armed when idle.
 */

#define _GNU_SOURCE

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>

#define SENSOR_NAME "net.hadess.SensorProxy"
#define SENSOR_PATH "/net/hadess/SensorProxy"
#define DBUS_NAME   "org.freedesktop.DBus"
#define DBUS_PATH   "/org/freedesktop/DBus"

#define DEFAULT_SETTLE_MS    400ULL
#define DEFAULT_COOLDOWN_MS  750ULL
#define LOCK_POLL_MS        1000ULL
#define DBUS_TIMEOUT_USEC   (5ULL * 1000ULL * 1000ULL)
#define CMD_TIMEOUT_MS      5000

enum orientation {
    ORIENT_NONE      = -1,
    ORIENT_NORMAL    = 0,
    ORIENT_LEFT_UP   = 1,
    ORIENT_BOTTOM_UP = 2,
    ORIENT_RIGHT_UP  = 3,
};

static void log_msg(const char *fmt, ...)
{
    va_list ap;
    fputs("omamobile-autorotate: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

static uint64_t now_monotonic_usec(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 1000ULL;
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static uint64_t now_monotonic_ms(void)
{
    return now_monotonic_usec() / 1000ULL;
}

static int parse_orientation(const char *s)
{
    if (!s)
        return ORIENT_NONE;
    if (strcmp(s, "normal") == 0)
        return ORIENT_NORMAL;
    if (strcmp(s, "left-up") == 0)
        return ORIENT_LEFT_UP;
    if (strcmp(s, "bottom-up") == 0)
        return ORIENT_BOTTOM_UP;
    if (strcmp(s, "right-up") == 0)
        return ORIENT_RIGHT_UP;
    return ORIENT_NONE;
}

static uint64_t parse_ms_env_str(const char *val, uint64_t def_ms)
{
    if (!val || !*val)
        return def_ms;
    char *end = NULL;
    errno = 0;
    double sec = strtod(val, &end);
    if (errno != 0 || end == val)
        return def_ms;
    while (*end && isspace((unsigned char)*end))
        end++;
    if (*end != '\0')
        return def_ms;
    if (!(sec >= 0.0 && sec <= 60.0))
        return def_ms;
    return (uint64_t)(sec * 1000.0 + 0.5);
}

/* -------------------------------------------------------------------------
 * Pure rotation state machine (clock-injected for deterministic self-tests)
 * ------------------------------------------------------------------------- */

struct rotator_ops {
    bool (*is_shell_locked)(void *ctx);
    void (*apply_transform)(void *ctx, int transform);
    void (*log_portrait_locked)(void *ctx);
};

struct rotator_sm {
    uint64_t settle_ms;
    uint64_t cooldown_ms;
    uint64_t lock_poll_ms;

    int current;
    int wanted;

    int pending;
    uint64_t pending_due_ms;

    uint64_t cooldown_until_ms;

    bool lock_poll_active;
    uint64_t lock_poll_due_ms;

    struct rotator_ops ops;
    void *ctx;
};

static void sm_init(struct rotator_sm *sm, uint64_t settle_ms, uint64_t cooldown_ms,
                    uint64_t lock_poll_ms, struct rotator_ops ops, void *ctx)
{
    memset(sm, 0, sizeof(*sm));
    sm->settle_ms = settle_ms;
    sm->cooldown_ms = cooldown_ms;
    sm->lock_poll_ms = lock_poll_ms;
    sm->current = ORIENT_NONE;
    sm->wanted = ORIENT_NONE;
    sm->pending = ORIENT_NONE;
    sm->ops = ops;
    sm->ctx = ctx;
}

static bool sm_needs_lock_poll(const struct rotator_sm *sm)
{
    if (sm->current > ORIENT_NORMAL)
        return true;
    if (sm->wanted > ORIENT_NORMAL && sm->wanted != sm->current)
        return true;
    return false;
}

static void sm_sync_lock_poll(struct rotator_sm *sm, uint64_t now_ms)
{
    if (sm_needs_lock_poll(sm)) {
        if (!sm->lock_poll_active) {
            sm->lock_poll_active = true;
            sm->lock_poll_due_ms = now_ms + sm->lock_poll_ms;
        }
    } else {
        sm->lock_poll_active = false;
        sm->lock_poll_due_ms = 0;
    }
}

static void sm_apply(struct rotator_sm *sm, int transform, uint64_t now_ms)
{
    if (transform == sm->current)
        return;
    sm->current = transform;
    sm->cooldown_until_ms = now_ms + sm->cooldown_ms;
    if (sm->ops.apply_transform)
        sm->ops.apply_transform(sm->ctx, transform);
}

static void sm_commit(struct rotator_sm *sm, int orient, uint64_t now_ms)
{
    if (orient < ORIENT_NORMAL || orient > ORIENT_RIGHT_UP)
        return;
    sm->wanted = orient;
    bool locked = sm->ops.is_shell_locked ? sm->ops.is_shell_locked(sm->ctx) : false;
    if (locked) {
        if (sm->current != ORIENT_NORMAL) {
            if (sm->ops.log_portrait_locked)
                sm->ops.log_portrait_locked(sm->ctx);
            sm_apply(sm, ORIENT_NORMAL, now_ms);
        }
        sm_sync_lock_poll(sm, now_ms);
        return;
    }
    sm_apply(sm, orient, now_ms);
    sm_sync_lock_poll(sm, now_ms);
}

static void sm_on_release(struct rotator_sm *sm)
{
    sm->pending = ORIENT_NONE;
    sm->pending_due_ms = 0;
}

static void sm_on_orientation(struct rotator_sm *sm, int orient, uint64_t now_ms)
{
    if (orient < ORIENT_NORMAL || orient > ORIENT_RIGHT_UP) {
        /* undefined / flat cancels any pending rotation */
        sm->pending = ORIENT_NONE;
        sm->pending_due_ms = 0;
        return;
    }

    if (orient == sm->pending)
        return;

    if (orient == sm->current && orient == sm->wanted) {
        /* Returned to current orientation before settle elapsed */
        sm->pending = ORIENT_NONE;
        sm->pending_due_ms = 0;
        return;
    }

    uint64_t due = now_ms + sm->settle_ms;
    if (sm->cooldown_until_ms > due)
        due = sm->cooldown_until_ms;

    if (due <= now_ms) {
        sm->pending = ORIENT_NONE;
        sm->pending_due_ms = 0;
        sm_commit(sm, orient, now_ms);
    } else {
        sm->pending = orient;
        sm->pending_due_ms = due;
    }
}

static void sm_tick(struct rotator_sm *sm, uint64_t now_ms)
{
    if (sm->pending != ORIENT_NONE && now_ms >= sm->pending_due_ms) {
        int orient = sm->pending;
        sm->pending = ORIENT_NONE;
        sm->pending_due_ms = 0;
        sm_commit(sm, orient, now_ms);
    }

    if (sm->lock_poll_active && now_ms >= sm->lock_poll_due_ms) {
        bool locked = sm->ops.is_shell_locked ? sm->ops.is_shell_locked(sm->ctx) : false;
        if (locked && sm->current != ORIENT_NORMAL) {
            if (sm->ops.log_portrait_locked)
                sm->ops.log_portrait_locked(sm->ctx);
            sm_apply(sm, ORIENT_NORMAL, now_ms);
        } else if (!locked && sm->wanted != ORIENT_NONE && sm->wanted != sm->current) {
            sm_apply(sm, sm->wanted, now_ms);
        }

        if (sm_needs_lock_poll(sm)) {
            sm->lock_poll_due_ms = now_ms + sm->lock_poll_ms;
        } else {
            sm->lock_poll_active = false;
            sm->lock_poll_due_ms = 0;
        }
    }
}

static bool sm_next_deadline_ms(const struct rotator_sm *sm, uint64_t *out_ms)
{
    bool has = false;
    uint64_t best = 0;

    if (sm->pending != ORIENT_NONE) {
        has = true;
        best = sm->pending_due_ms;
    }
    if (sm->lock_poll_active) {
        if (!has || sm->lock_poll_due_ms < best) {
            has = true;
            best = sm->lock_poll_due_ms;
        }
    }
    if (has && out_ms)
        *out_ms = best;
    return has;
}

/* -------------------------------------------------------------------------
 * Minimal recursive-descent JSON parser for `hyprctl -j monitors`
 * ------------------------------------------------------------------------- */

struct json_cursor {
    const char *p;
    int depth;
};

static void json_skip_ws(struct json_cursor *c)
{
    while (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r')
        c->p++;
}

static bool json_parse_string(struct json_cursor *c, char *out, size_t cap)
{
    json_skip_ws(c);
    if (*c->p != '"')
        return false;
    c->p++;
    size_t n = 0;
    while (*c->p && *c->p != '"') {
        unsigned char ch = (unsigned char)*c->p++;
        if (ch < 0x20)
            return false;
        if (ch == '\\') {
            char esc = *c->p++;
            if (!esc)
                return false;
            switch (esc) {
            case '"':  ch = '"';  break;
            case '\\': ch = '\\'; break;
            case '/':  ch = '/';  break;
            case 'b':  ch = '\b'; break;
            case 'f':  ch = '\f'; break;
            case 'n':  ch = '\n'; break;
            case 'r':  ch = '\r'; break;
            case 't':  ch = '\t'; break;
            case 'u':
                for (int i = 0; i < 4; i++) {
                    if (!isxdigit((unsigned char)c->p[i]))
                        return false;
                }
                c->p += 4;
                ch = '?';
                break;
            default:
                return false;
            }
        }
        if (out && cap > 0 && n + 1 < cap)
            out[n++] = (char)ch;
    }
    if (*c->p != '"')
        return false;
    c->p++;
    if (out && cap > 0)
        out[n] = '\0';
    return true;
}

static bool json_parse_number(struct json_cursor *c, double *out)
{
    json_skip_ws(c);
    const char *start = c->p;
    if (*c->p == '-')
        c->p++;
    if (!isdigit((unsigned char)*c->p))
        return false;
    while (isdigit((unsigned char)*c->p))
        c->p++;
    if (*c->p == '.') {
        c->p++;
        if (!isdigit((unsigned char)*c->p))
            return false;
        while (isdigit((unsigned char)*c->p))
            c->p++;
    }
    if (*c->p == 'e' || *c->p == 'E') {
        c->p++;
        if (*c->p == '+' || *c->p == '-')
            c->p++;
        if (!isdigit((unsigned char)*c->p))
            return false;
        while (isdigit((unsigned char)*c->p))
            c->p++;
    }
    if (out) {
        char *end = NULL;
        errno = 0;
        double v = strtod(start, &end);
        if (errno != 0 || end != c->p)
            return false;
        *out = v;
    }
    return true;
}

static bool json_skip_value(struct json_cursor *c);

static bool json_skip_object(struct json_cursor *c)
{
    if (++c->depth > 32)
        return false;
    c->p++; /* '{' */
    json_skip_ws(c);
    if (*c->p == '}') {
        c->p++;
        c->depth--;
        return true;
    }
    for (;;) {
        if (!json_parse_string(c, NULL, 0))
            return false;
        json_skip_ws(c);
        if (*c->p != ':')
            return false;
        c->p++;
        if (!json_skip_value(c))
            return false;
        json_skip_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == '}') {
            c->p++;
            c->depth--;
            return true;
        }
        return false;
    }
}

static bool json_skip_array(struct json_cursor *c)
{
    if (++c->depth > 32)
        return false;
    c->p++; /* '[' */
    json_skip_ws(c);
    if (*c->p == ']') {
        c->p++;
        c->depth--;
        return true;
    }
    for (;;) {
        if (!json_skip_value(c))
            return false;
        json_skip_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == ']') {
            c->p++;
            c->depth--;
            return true;
        }
        return false;
    }
}

static bool json_skip_value(struct json_cursor *c)
{
    json_skip_ws(c);
    if (*c->p == '"')
        return json_parse_string(c, NULL, 0);
    if (*c->p == '{')
        return json_skip_object(c);
    if (*c->p == '[')
        return json_skip_array(c);
    if (*c->p == '-' || isdigit((unsigned char)*c->p))
        return json_parse_number(c, NULL);
    if (strncmp(c->p, "true", 4) == 0) {
        c->p += 4;
        return true;
    }
    if (strncmp(c->p, "false", 5) == 0) {
        c->p += 5;
        return true;
    }
    if (strncmp(c->p, "null", 4) == 0) {
        c->p += 4;
        return true;
    }
    return false;
}

static bool parse_monitors_json(const char *json, const char *want_name,
                                char *out_name, size_t out_cap, double *out_scale)
{
    struct json_cursor c = { .p = json ? json : "", .depth = 0 };
    json_skip_ws(&c);
    if (*c.p != '[')
        return false;
    c.p++;
    json_skip_ws(&c);
    if (*c.p == ']')
        return false;

    for (;;) {
        json_skip_ws(&c);
        if (*c.p != '{')
            return false;
        c.p++;
        json_skip_ws(&c);

        char mon_name[128] = { 0 };
        bool has_name = false;
        double scale = 1.0;

        if (*c.p != '}') {
            for (;;) {
                char key[64];
                if (!json_parse_string(&c, key, sizeof(key)))
                    return false;
                json_skip_ws(&c);
                if (*c.p != ':')
                    return false;
                c.p++;
                json_skip_ws(&c);

                if (strcmp(key, "name") == 0 && *c.p == '"') {
                    if (!json_parse_string(&c, mon_name, sizeof(mon_name)))
                        return false;
                    has_name = (mon_name[0] != '\0');
                } else if (strcmp(key, "scale") == 0 &&
                           (*c.p == '-' || isdigit((unsigned char)*c.p))) {
                    double v = 1.0;
                    if (!json_parse_number(&c, &v))
                        return false;
                    if (v > 0.0)
                        scale = v;
                } else {
                    if (!json_skip_value(&c))
                        return false;
                }

                json_skip_ws(&c);
                if (*c.p == ',') {
                    c.p++;
                    continue;
                }
                if (*c.p == '}')
                    break;
                return false;
            }
        }
        c.p++; /* '}' */

        if (has_name && (!want_name || strcmp(mon_name, want_name) == 0)) {
            snprintf(out_name, out_cap, "%s", mon_name);
            *out_scale = scale;
            return true;
        }

        json_skip_ws(&c);
        if (*c.p == ',') {
            c.p++;
            continue;
        }
        if (*c.p == ']')
            return false;
        return false;
    }
}

/* -------------------------------------------------------------------------
 * Subprocess execution (fork/execvp with timeout, no shell)
 * ------------------------------------------------------------------------- */

static int run_cmd(char *const argv[], char *out, size_t out_cap,
                   bool merge_stderr, int timeout_ms)
{
    if (out && out_cap > 0)
        out[0] = '\0';

    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0)
        return -1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }

    if (pid == 0) {
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, NULL);
        signal(SIGPIPE, SIG_DFL);

        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (!merge_stderr)
                dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)
                close(devnull);
        }
        dup2(pfd[1], STDOUT_FILENO);
        if (merge_stderr)
            dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);

        execvp(argv[0], argv);
        _exit(127);
    }

    close(pfd[1]);
    int flags = fcntl(pfd[0], F_GETFL, 0);
    if (flags >= 0)
        fcntl(pfd[0], F_SETFL, flags | O_NONBLOCK);

    uint64_t deadline = now_monotonic_ms() + (uint64_t)timeout_ms;
    size_t used = 0;
    bool timed_out = false;
    char drain[512];

    for (;;) {
        uint64_t now = now_monotonic_ms();
        if (now >= deadline) {
            timed_out = true;
            break;
        }
        int rem = (int)(deadline - now);
        struct pollfd pf = { .fd = pfd[0], .events = POLLIN, .revents = 0 };
        int n = poll(&pf, 1, rem);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0) {
            timed_out = true;
            break;
        }
        if (pf.revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t r = read(pfd[0], drain, sizeof(drain));
            if (r > 0) {
                if (out && out_cap > 1 && used + 1 < out_cap) {
                    size_t avail = (out_cap - 1) - used;
                    size_t copy = (size_t)r < avail ? (size_t)r : avail;
                    memcpy(out + used, drain, copy);
                    used += copy;
                }
            } else if (r == 0) {
                break;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                break;
            }
        }
    }

    if (out && out_cap > 0)
        out[used] = '\0';
    close(pfd[0]);

    if (timed_out)
        kill(pid, SIGKILL);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            return -1;
    }
    if (timed_out)
        return -1;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return -1;
}

static bool monitor_name_safe(const char *mon)
{
    if (!mon || !*mon)
        return false;
    for (const unsigned char *p = (const unsigned char *)mon; *p; p++) {
        if (*p < 0x20 || *p == '"' || *p == '\\' || *p == '\'')
            return false;
    }
    return true;
}

static bool query_monitor(const char *want_name, char *out_name, size_t out_cap, double *out_scale)
{
    char buf[65536];
    char *argv[] = { "hyprctl", "-j", "monitors", NULL };
    int rc = run_cmd(argv, buf, sizeof(buf), false, CMD_TIMEOUT_MS);
    if (rc < 0)
        return false;
    return parse_monitors_json(buf, want_name, out_name, out_cap, out_scale);
}

static void apply_hyprland(int transform, const char *want_name, bool dry_run)
{
    char mon[128];
    double scale = 1.0;

    if (dry_run) {
        snprintf(mon, sizeof(mon), "%s", want_name ? want_name : "DSI-1");
    } else if (!query_monitor(want_name, mon, sizeof(mon), &scale)) {
        log_msg("no monitor");
        return;
    }

    if (!monitor_name_safe(mon)) {
        log_msg("no monitor");
        return;
    }

    char lua[512];
    int n = snprintf(
        lua, sizeof(lua),
        "hl.monitor({ output = \"%s\", mode = \"preferred\", position = \"auto\", "
        "scale = %g, transform = %d }); "
        "hl.config({ input = { touchdevice = { transform = %d, output = \"%s\" } } })",
        mon, scale, transform, transform, mon);
    if (n < 0 || (size_t)n >= sizeof(lua)) {
        log_msg("monitor command too long");
        return;
    }

    if (dry_run) {
        log_msg("would run: hyprctl eval '%s'", lua);
        return;
    }

    char out[1024];
    char *eval_argv[] = { "hyprctl", "eval", lua, NULL };
    int rc = run_cmd(eval_argv, out, sizeof(out), true, CMD_TIMEOUT_MS);
    if (rc != 0 || strcasestr(out, "error") != NULL) {
        char mon_rule[256];
        char t_str[16];
        snprintf(mon_rule, sizeof(mon_rule), "%s,preferred,auto,%g,transform,%d",
                 mon, scale, transform);
        snprintf(t_str, sizeof(t_str), "%d", transform);

        char *kw1[] = { "hyprctl", "keyword", "monitor", mon_rule, NULL };
        char *kw2[] = { "hyprctl", "keyword", "input:touchdevice:transform", t_str, NULL };
        char *kw3[] = { "hyprctl", "keyword", "input:touchdevice:output", mon, NULL };
        run_cmd(kw1, NULL, 0, true, CMD_TIMEOUT_MS);
        run_cmd(kw2, NULL, 0, true, CMD_TIMEOUT_MS);
        run_cmd(kw3, NULL, 0, true, CMD_TIMEOUT_MS);
    }
    log_msg("%s: transform %d", mon, transform);
}

static bool check_shell_locked(bool dry_run)
{
    if (dry_run) {
        const char *v = getenv("OMAMOBILE_TEST_LOCKED");
        return v && strcmp(v, "1") == 0;
    }
    char out[64];
    char *argv[] = { "omarchy-shell", "lock", "isLocked", NULL };
    int rc = run_cmd(argv, out, sizeof(out), false, CMD_TIMEOUT_MS);
    if (rc < 0)
        return false;
    char *s = out;
    while (*s && isspace((unsigned char)*s))
        s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
    return strcmp(s, "true") == 0;
}

/* -------------------------------------------------------------------------
 * Daemon runtime (sd-bus + inotify + timerfd + signalfd + poll)
 * ------------------------------------------------------------------------- */

struct app {
    const char *monitor;
    bool dry_run;
    bool session;
    bool quit;

    sd_bus *bus;
    sd_bus_slot *slot_props;
    sd_bus_slot *slot_owner;

    bool proxy_present;
    bool has_accel;
    bool claimed;

    char lock_path[PATH_MAX];
    char watch_dir[PATH_MAX];
    int inotify_fd;
    int watch_wd;

    int timer_fd;
    bool timer_armed;
    uint64_t timer_deadline_ms;

    int signal_fd;

    struct rotator_sm sm;
};

static bool app_is_shell_locked(void *ctx)
{
    struct app *a = ctx;
    return check_shell_locked(a->dry_run);
}

static void app_apply_transform(void *ctx, int transform)
{
    struct app *a = ctx;
    apply_hyprland(transform, a->monitor, a->dry_run);
}

static void app_log_portrait_locked(void *ctx)
{
    (void)ctx;
    log_msg("portrait while locked");
}

static void build_lock_path(char *buf, size_t cap)
{
    const char *xdg = getenv("XDG_STATE_HOME");
    if (xdg && *xdg) {
        snprintf(buf, cap, "%s/omamobile/rotation-lock", xdg);
        return;
    }
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(buf, cap, "%s/.local/state/omamobile/rotation-lock", home);
        return;
    }
    snprintf(buf, cap, "/tmp/omamobile-rotation-lock");
}

static void sync_timer(struct app *a)
{
    uint64_t deadline_ms = 0;
    bool want_armed = sm_next_deadline_ms(&a->sm, &deadline_ms);

    if (!want_armed) {
        if (a->timer_armed) {
            struct itimerspec its;
            memset(&its, 0, sizeof(its));
            timerfd_settime(a->timer_fd, 0, &its, NULL);
            a->timer_armed = false;
            a->timer_deadline_ms = 0;
        }
        return;
    }

    if (a->timer_armed && a->timer_deadline_ms == deadline_ms)
        return;

    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    uint64_t sec = deadline_ms / 1000ULL;
    uint64_t nsec = (deadline_ms % 1000ULL) * 1000000ULL;
    if (sec == 0 && nsec == 0)
        nsec = 1;
    its.it_value.tv_sec = (time_t)sec;
    its.it_value.tv_nsec = (long)nsec;

    if (timerfd_settime(a->timer_fd, TFD_TIMER_ABSTIME, &its, NULL) == 0) {
        a->timer_armed = true;
        a->timer_deadline_ms = deadline_ms;
    }
}

static void sync_lock_watch(struct app *a)
{
    if (a->inotify_fd < 0)
        return;

    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", a->lock_path);

    /* Walk up to the deepest existing directory containing lock_path. */
    for (;;) {
        char *slash = strrchr(dir, '/');
        if (!slash) {
            snprintf(dir, sizeof(dir), ".");
            break;
        }
        if (slash == dir) {
            dir[1] = '\0';
            break;
        }
        *slash = '\0';
        struct stat st;
        if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode))
            break;
    }

    if (a->watch_wd >= 0 && strcmp(dir, a->watch_dir) == 0)
        return;

    if (a->watch_wd >= 0) {
        inotify_rm_watch(a->inotify_fd, a->watch_wd);
        a->watch_wd = -1;
        a->watch_dir[0] = '\0';
    }

    uint32_t mask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO |
                    IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF;
    int wd = inotify_add_watch(a->inotify_fd, dir, mask);
    if (wd >= 0) {
        a->watch_wd = wd;
        snprintf(a->watch_dir, sizeof(a->watch_dir), "%s", dir);
    }
}

static bool bus_call_void(struct app *a, const char *method)
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(a->bus, SENSOR_NAME, SENSOR_PATH, SENSOR_NAME,
                               method, &err, NULL, "");
    if (r < 0) {
        log_msg("%s: %s", method, err.message ? err.message : strerror(-r));
        sd_bus_error_free(&err);
        return false;
    }
    return true;
}

static bool bus_get_has_accel(struct app *a, bool *out)
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int val = 0;
    int r = sd_bus_get_property_trivial(a->bus, SENSOR_NAME, SENSOR_PATH,
                                        SENSOR_NAME, "HasAccelerometer",
                                        &err, 'b', &val);
    sd_bus_error_free(&err);
    if (r < 0)
        return false;
    *out = (val != 0);
    return true;
}

static int bus_get_orientation(struct app *a)
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    char *s = NULL;
    int r = sd_bus_get_property_string(a->bus, SENSOR_NAME, SENSOR_PATH,
                                       SENSOR_NAME, "AccelerometerOrientation",
                                       &err, &s);
    sd_bus_error_free(&err);
    if (r < 0 || !s) {
        free(s);
        return ORIENT_NONE;
    }
    int orient = parse_orientation(s);
    free(s);
    return orient;
}

static void update_claim(struct app *a)
{
    bool rot_locked = (access(a->lock_path, F_OK) == 0);
    if (rot_locked && a->claimed) {
        a->claimed = !bus_call_void(a, "ReleaseAccelerometer");
        sm_on_release(&a->sm);
        log_msg("rotation locked");
        sync_timer(a);
    } else if (!rot_locked && !a->claimed && a->proxy_present && a->has_accel) {
        a->claimed = bus_call_void(a, "ClaimAccelerometer");
        if (a->claimed) {
            int orient = bus_get_orientation(a);
            sm_on_orientation(&a->sm, orient, now_monotonic_ms());
            sync_timer(a);
        }
    }
}

static void on_proxy_appeared(struct app *a)
{
    a->proxy_present = true;
    bool has_accel = false;
    if (!bus_get_has_accel(a, &has_accel)) {
        a->has_accel = false;
        return;
    }
    a->has_accel = has_accel;
    if (!a->has_accel) {
        log_msg("the sensor proxy has no accelerometer");
        return;
    }
    update_claim(a);
}

static void on_proxy_vanished(struct app *a)
{
    a->proxy_present = false;
    a->has_accel = false;
    a->claimed = false;
    sm_on_release(&a->sm);
    sync_timer(a);
}

static int on_properties_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_err)
{
    (void)ret_err;
    struct app *a = userdata;
    const char *iface = NULL;
    int r = sd_bus_message_read(m, "s", &iface);
    if (r < 0 || !iface || strcmp(iface, SENSOR_NAME) != 0)
        return 0;

    r = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (r < 0)
        return 0;

    bool got_has_accel = false;
    bool has_accel_val = false;
    bool got_orient = false;
    int orient_val = ORIENT_NONE;

    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char *key = NULL;
        if (sd_bus_message_read(m, "s", &key) < 0)
            break;

        if (strcmp(key, "AccelerometerOrientation") == 0) {
            if (sd_bus_message_enter_container(m, 'v', "s") >= 0) {
                const char *s = NULL;
                if (sd_bus_message_read(m, "s", &s) >= 0) {
                    got_orient = true;
                    orient_val = parse_orientation(s);
                }
                sd_bus_message_exit_container(m);
            } else {
                sd_bus_message_skip(m, "v");
            }
        } else if (strcmp(key, "HasAccelerometer") == 0) {
            if (sd_bus_message_enter_container(m, 'v', "b") >= 0) {
                int b = 0;
                if (sd_bus_message_read(m, "b", &b) >= 0) {
                    got_has_accel = true;
                    has_accel_val = (b != 0);
                }
                sd_bus_message_exit_container(m);
            } else {
                sd_bus_message_skip(m, "v");
            }
        } else {
            sd_bus_message_skip(m, "v");
        }
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);

    if (got_has_accel) {
        a->has_accel = has_accel_val;
        if (a->has_accel) {
            update_claim(a);
        } else if (a->claimed) {
            a->claimed = !bus_call_void(a, "ReleaseAccelerometer");
            sm_on_release(&a->sm);
            sync_timer(a);
        }
    }

    if (got_orient && a->claimed) {
        sm_on_orientation(&a->sm, orient_val, now_monotonic_ms());
        sync_timer(a);
    }
    return 0;
}

static int on_name_owner_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_err)
{
    (void)ret_err;
    struct app *a = userdata;
    const char *name = NULL;
    const char *old_owner = NULL;
    const char *new_owner = NULL;
    if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0)
        return 0;
    if (!name || strcmp(name, SENSOR_NAME) != 0)
        return 0;

    if (new_owner && *new_owner) {
        if (old_owner && *old_owner)
            on_proxy_vanished(a);
        on_proxy_appeared(a);
    } else {
        on_proxy_vanished(a);
    }
    return 0;
}

static void handle_inotify(struct app *a)
{
    union {
        struct inotify_event ev;
        char raw[4096];
    } buf;
    bool need_rearm = false;

    for (;;) {
        ssize_t len = read(a->inotify_fd, buf.raw, sizeof(buf.raw));
        if (len <= 0) {
            if (len < 0 && errno == EINTR)
                continue;
            break;
        }
        const char *p = buf.raw;
        while (p < buf.raw + len) {
            struct inotify_event ev;
            memcpy(&ev, p, sizeof(ev));
            if (ev.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) {
                a->watch_wd = -1;
                a->watch_dir[0] = '\0';
                need_rearm = true;
            }
            p += sizeof(struct inotify_event) + ev.len;
        }
        need_rearm = true;
    }

    if (need_rearm) {
        sync_lock_watch(a);
        update_claim(a);
    }
}

/* -------------------------------------------------------------------------
 * Self-tests (--self-test): pure state machine, JSON parser, env parsing
 * ------------------------------------------------------------------------- */

struct test_ctx {
    bool locked;
    int applied[32];
    int applied_count;
    int portrait_locked_logs;
};

static bool test_is_locked(void *ctx)
{
    return ((struct test_ctx *)ctx)->locked;
}

static void test_apply(void *ctx, int t)
{
    struct test_ctx *tc = ctx;
    if (tc->applied_count < 32)
        tc->applied[tc->applied_count++] = t;
}

static void test_log_portrait_locked(void *ctx)
{
    ((struct test_ctx *)ctx)->portrait_locked_logs++;
}

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            fprintf(stderr, "self-test failed at line %d: %s\n",        \
                    __LINE__, #cond);                                   \
            return 1;                                                   \
        }                                                               \
    } while (0)

static int run_self_test(void)
{
    /* 1. Orientation parsing */
    CHECK(parse_orientation("normal") == ORIENT_NORMAL);
    CHECK(parse_orientation("left-up") == ORIENT_LEFT_UP);
    CHECK(parse_orientation("bottom-up") == ORIENT_BOTTOM_UP);
    CHECK(parse_orientation("right-up") == ORIENT_RIGHT_UP);
    CHECK(parse_orientation("undefined") == ORIENT_NONE);
    CHECK(parse_orientation("") == ORIENT_NONE);
    CHECK(parse_orientation("bogus") == ORIENT_NONE);
    CHECK(parse_orientation(NULL) == ORIENT_NONE);

    /* 2. Env parsing */
    CHECK(parse_ms_env_str(NULL, 400) == 400);
    CHECK(parse_ms_env_str("", 400) == 400);
    CHECK(parse_ms_env_str("0", 400) == 0);
    CHECK(parse_ms_env_str("0.4", 750) == 400);
    CHECK(parse_ms_env_str("0.75", 400) == 750);
    CHECK(parse_ms_env_str(" -1 ", 400) == 400);
    CHECK(parse_ms_env_str("NaN", 400) == 400);
    CHECK(parse_ms_env_str("inf", 400) == 400);
    CHECK(parse_ms_env_str("0.5s", 400) == 400);

    /* 3. Settle debounce (0.4 s) + zero idle timers in portrait */
    struct rotator_ops ops = {
        .is_shell_locked = test_is_locked,
        .apply_transform = test_apply,
        .log_portrait_locked = test_log_portrait_locked,
    };
    struct test_ctx tc;
    struct rotator_sm sm;
    uint64_t dl = 0;

    memset(&tc, 0, sizeof(tc));
    sm_init(&sm, 400, 750, 1000, ops, &tc);
    CHECK(!sm_next_deadline_ms(&sm, &dl));

    sm_on_orientation(&sm, ORIENT_NORMAL, 1000);
    CHECK(tc.applied_count == 0);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 1400);
    sm_tick(&sm, 1399);
    CHECK(tc.applied_count == 0);
    sm_tick(&sm, 1400);
    CHECK(tc.applied_count == 1 && tc.applied[0] == 0);
    CHECK(sm.current == 0 && sm.wanted == 0);
    /* Idle in portrait: NO timers armed (even though cooldown_until is 2150) */
    CHECK(!sm_next_deadline_ms(&sm, &dl));

    /* 4. Post-apply cooldown (0.75 s): event at 1500 waits until 2150, not 1900 */
    sm_on_orientation(&sm, ORIENT_LEFT_UP, 1500);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 2150);
    sm_tick(&sm, 1900);
    CHECK(tc.applied_count == 1);
    sm_tick(&sm, 2149);
    CHECK(tc.applied_count == 1);
    sm_tick(&sm, 2150);
    CHECK(tc.applied_count == 2 && tc.applied[1] == 1);
    /* In landscape: lock poll is armed at 2150 + 1000 = 3150 */
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 3150);

    /* 5. 180-degree flip commits once (intermediate never applied) */
    memset(&tc, 0, sizeof(tc));
    sm_init(&sm, 400, 750, 1000, ops, &tc);
    sm_on_orientation(&sm, ORIENT_NORMAL, 1000);
    sm_tick(&sm, 1400);
    CHECK(tc.applied_count == 1 && tc.applied[0] == 0);

    sm_on_orientation(&sm, ORIENT_LEFT_UP, 3000);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 3400);
    sm_on_orientation(&sm, ORIENT_BOTTOM_UP, 3150);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 3550);
    sm_tick(&sm, 3400);
    CHECK(tc.applied_count == 1);
    sm_tick(&sm, 3550);
    CHECK(tc.applied_count == 2 && tc.applied[1] == 2);

    /* 6. undefined / flat cancels pending orientation */
    memset(&tc, 0, sizeof(tc));
    sm_init(&sm, 400, 750, 1000, ops, &tc);
    sm_on_orientation(&sm, ORIENT_NORMAL, 1000);
    sm_tick(&sm, 1400);
    sm_on_orientation(&sm, ORIENT_RIGHT_UP, 3000);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 3400);
    sm_on_orientation(&sm, ORIENT_NONE, 3200);
    CHECK(!sm_next_deadline_ms(&sm, &dl));
    sm_tick(&sm, 4000);
    CHECK(tc.applied_count == 1 && sm.current == 0);

    /* 7. Transient tilt back to current cancels pending orientation */
    sm_on_orientation(&sm, ORIENT_LEFT_UP, 5000);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 5400);
    sm_on_orientation(&sm, ORIENT_NORMAL, 5200);
    CHECK(!sm_next_deadline_ms(&sm, &dl));
    sm_tick(&sm, 6000);
    CHECK(tc.applied_count == 1 && sm.current == 0);

    /* 8. Lock-screen portrait hold and unlock restore */
    memset(&tc, 0, sizeof(tc));
    sm_init(&sm, 400, 750, 1000, ops, &tc);
    sm_on_orientation(&sm, ORIENT_LEFT_UP, 1000);
    sm_tick(&sm, 1400);
    CHECK(tc.applied_count == 1 && tc.applied[0] == 1);

    /* Screen locks while in landscape -> snaps to portrait on lock poll */
    tc.locked = true;
    sm_tick(&sm, 2400);
    CHECK(tc.applied_count == 2 && tc.applied[1] == 0);
    CHECK(tc.portrait_locked_logs == 1);
    CHECK(sm.wanted == 1 && sm.current == 0);
    /* Lock poll remains armed while wanted != current */
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 3400);
    sm_tick(&sm, 3400);
    CHECK(tc.applied_count == 2);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 4400);

    /* While locked, rotate to right-up -> wanted updates to 3, current stays 0 */
    sm_on_orientation(&sm, ORIENT_RIGHT_UP, 3500);
    CHECK(sm_next_deadline_ms(&sm, &dl) && dl == 3900);
    sm_tick(&sm, 3900);
    CHECK(tc.applied_count == 2);
    CHECK(sm.wanted == 3 && sm.current == 0);

    /* Unlock -> restores right-up (3) on the 4400 lock poll */
    tc.locked = false;
    sm_tick(&sm, 4400);
    CHECK(tc.applied_count == 3 && tc.applied[2] == 3);
    CHECK(sm.current == 3);

    /* Return to normal -> portrait, lock poll disarms completely */
    sm_on_orientation(&sm, ORIENT_NORMAL, 6000);
    sm_tick(&sm, 6400);
    CHECK(tc.applied_count == 4 && tc.applied[3] == 0);
    CHECK(!sm_next_deadline_ms(&sm, &dl));

    /* 9. Release cancels pending */
    sm_on_orientation(&sm, ORIENT_LEFT_UP, 8000);
    CHECK(sm_next_deadline_ms(&sm, &dl));
    sm_on_release(&sm);
    CHECK(!sm_next_deadline_ms(&sm, &dl));

    /* 10. hyprctl -j monitors JSON parser (nested objects before name) */
    const char *sample_json =
        "[\n"
        "  {\n"
        "    \"id\": 0,\n"
        "    \"activeWorkspace\": {\"id\": 1, \"name\": \"1\"},\n"
        "    \"specialWorkspace\": {\"id\": 0, \"name\": \"\"},\n"
        "    \"availableModes\": [\"1344x2992@120.00Hz\", \"1344x2992@60.00Hz\"],\n"
        "    \"name\": \"DSI-1\",\n"
        "    \"scale\": 2.66667,\n"
        "    \"transform\": 0\n"
        "  },\n"
        "  {\n"
        "    \"id\": 1,\n"
        "    \"name\": \"DP-1\",\n"
        "    \"scale\": 1.50\n"
        "  }\n"
        "]\n";
    char mon[128];
    double scale = 0.0;
    CHECK(parse_monitors_json(sample_json, NULL, mon, sizeof(mon), &scale));
    CHECK(strcmp(mon, "DSI-1") == 0);
    CHECK(scale > 2.66 && scale < 2.67);
    CHECK(parse_monitors_json(sample_json, "DP-1", mon, sizeof(mon), &scale));
    CHECK(strcmp(mon, "DP-1") == 0);
    CHECK(scale > 1.49 && scale < 1.51);
    CHECK(!parse_monitors_json(sample_json, "HDMI-A-1", mon, sizeof(mon), &scale));
    CHECK(!parse_monitors_json("[]", NULL, mon, sizeof(mon), &scale));
    CHECK(!parse_monitors_json("{not json", NULL, mon, sizeof(mon), &scale));

    return 0;
}

static void usage(FILE *out)
{
    fprintf(out,
            "Usage: omamobile-autorotate [--monitor NAME] [--dry-run] [--session] [--self-test]\n"
            "\n"
            "Options:\n"
            "  --monitor NAME  the output to rotate (default: the first one)\n"
            "  --dry-run       log the hyprctl calls instead of making them\n"
            "  --session       use the session bus (testing)\n"
            "  --self-test     run built-in state-machine tests and exit\n"
            "  -h, --help      show this help and exit\n");
}

int main(int argc, char **argv)
{
    struct app app;
    memset(&app, 0, sizeof(app));
    app.inotify_fd = -1;
    app.watch_wd = -1;
    app.timer_fd = -1;
    app.signal_fd = -1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0) {
            app.dry_run = true;
        } else if (strcmp(argv[i], "--session") == 0) {
            app.session = true;
        } else if (strcmp(argv[i], "--self-test") == 0) {
            return run_self_test();
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "--monitor") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "omamobile-autorotate: --monitor requires a value\n");
                return 2;
            }
            app.monitor = argv[++i];
        } else if (strncmp(argv[i], "--monitor=", 10) == 0) {
            app.monitor = argv[i] + 10;
        } else {
            fprintf(stderr, "omamobile-autorotate: unknown option: %s\n", argv[i]);
            usage(stderr);
            return 2;
        }
    }

    signal(SIGPIPE, SIG_IGN);

    uint64_t settle_ms = parse_ms_env_str(getenv("OMAMOBILE_AUTOROTATE_SETTLE"),
                                          DEFAULT_SETTLE_MS);
    uint64_t cooldown_ms = parse_ms_env_str(getenv("OMAMOBILE_AUTOROTATE_COOLDOWN"),
                                            DEFAULT_COOLDOWN_MS);
    struct rotator_ops ops = {
        .is_shell_locked = app_is_shell_locked,
        .apply_transform = app_apply_transform,
        .log_portrait_locked = app_log_portrait_locked,
    };
    sm_init(&app.sm, settle_ms, cooldown_ms, LOCK_POLL_MS, ops, &app);

    int rc = 1;

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
        log_msg("sigprocmask: %s", strerror(errno));
        goto out;
    }
    app.signal_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (app.signal_fd < 0) {
        log_msg("signalfd: %s", strerror(errno));
        goto out;
    }

    app.timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (app.timer_fd < 0) {
        log_msg("timerfd_create: %s", strerror(errno));
        goto out;
    }

    build_lock_path(app.lock_path, sizeof(app.lock_path));
    app.inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (app.inotify_fd >= 0)
        sync_lock_watch(&app);

    int r = app.session ? sd_bus_open_user(&app.bus) : sd_bus_open_system(&app.bus);
    if (r < 0) {
        log_msg("D-Bus connect failed: %s", strerror(-r));
        goto out;
    }
    sd_bus_set_method_call_timeout(app.bus, DBUS_TIMEOUT_USEC);

    r = sd_bus_add_match(
        app.bus, &app.slot_props,
        "type='signal',"
        "sender='" SENSOR_NAME "',"
        "path='" SENSOR_PATH "',"
        "interface='org.freedesktop.DBus.Properties',"
        "member='PropertiesChanged',"
        "arg0='" SENSOR_NAME "'",
        on_properties_changed, &app);
    if (r < 0) {
        log_msg("PropertiesChanged match failed: %s", strerror(-r));
        goto out;
    }

    r = sd_bus_add_match(
        app.bus, &app.slot_owner,
        "type='signal',"
        "sender='" DBUS_NAME "',"
        "path='" DBUS_PATH "',"
        "interface='" DBUS_NAME "',"
        "member='NameOwnerChanged',"
        "arg0='" SENSOR_NAME "'",
        on_name_owner_changed, &app);
    if (r < 0) {
        log_msg("NameOwnerChanged match failed: %s", strerror(-r));
        goto out;
    }

    {
        sd_bus_error err = SD_BUS_ERROR_NULL;
        sd_bus_message *reply = NULL;
        int has_owner = 0;
        r = sd_bus_call_method(app.bus, DBUS_NAME, DBUS_PATH, DBUS_NAME,
                               "NameHasOwner", &err, &reply, "s", SENSOR_NAME);
        sd_bus_error_free(&err);
        if (r >= 0) {
            if (sd_bus_message_read(reply, "b", &has_owner) >= 0 && has_owner)
                on_proxy_appeared(&app);
            sd_bus_message_unref(reply);
        }
    }

    rc = 0;
    while (!app.quit) {
        while ((r = sd_bus_process(app.bus, NULL)) > 0) {
            if (app.quit)
                break;
        }
        if (r < 0 || app.quit)
            break;

        sync_timer(&app);

        int bus_fd = sd_bus_get_fd(app.bus);
        int bus_events = sd_bus_get_events(app.bus);
        if (bus_fd < 0 || bus_events < 0)
            break;

        uint64_t bus_timeout_usec = UINT64_MAX;
        if (sd_bus_get_timeout(app.bus, &bus_timeout_usec) < 0)
            bus_timeout_usec = UINT64_MAX;

        int poll_timeout = -1;
        if (bus_timeout_usec != UINT64_MAX) {
            uint64_t now_usec = now_monotonic_usec();
            if (bus_timeout_usec <= now_usec) {
                poll_timeout = 0;
            } else {
                uint64_t diff_ms = (bus_timeout_usec - now_usec + 999ULL) / 1000ULL;
                poll_timeout = (diff_ms > (uint64_t)INT_MAX) ? INT_MAX : (int)diff_ms;
            }
        }

        struct pollfd fds[4];
        fds[0].fd = bus_fd;
        fds[0].events = (short)bus_events;
        fds[0].revents = 0;

        fds[1].fd = app.inotify_fd;
        fds[1].events = POLLIN;
        fds[1].revents = 0;

        fds[2].fd = app.timer_fd;
        fds[2].events = POLLIN;
        fds[2].revents = 0;

        fds[3].fd = app.signal_fd;
        fds[3].events = POLLIN;
        fds[3].revents = 0;

        int n = poll(fds, 4, poll_timeout);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            log_msg("poll: %s", strerror(errno));
            rc = 1;
            break;
        }

        if (fds[3].revents & POLLIN) {
            struct signalfd_siginfo si;
            while (read(app.signal_fd, &si, sizeof(si)) > 0)
                app.quit = true;
        }
        if (fds[1].revents & POLLIN)
            handle_inotify(&app);
        if (fds[2].revents & POLLIN) {
            uint64_t expirations = 0;
            while (read(app.timer_fd, &expirations, sizeof(expirations)) > 0) {
                /* drained */
            }
            app.timer_armed = false;
            app.timer_deadline_ms = 0;
            sm_tick(&app.sm, now_monotonic_ms());
            sync_timer(&app);
        }
    }

    if (app.claimed && app.proxy_present && app.bus && sd_bus_is_open(app.bus) > 0) {
        sd_bus_error err = SD_BUS_ERROR_NULL;
        sd_bus_call_method(app.bus, SENSOR_NAME, SENSOR_PATH, SENSOR_NAME,
                           "ReleaseAccelerometer", &err, NULL, "");
        sd_bus_error_free(&err);
    }

out:
    sd_bus_slot_unref(app.slot_owner);
    sd_bus_slot_unref(app.slot_props);
    sd_bus_flush_close_unref(app.bus);
    if (app.inotify_fd >= 0)
        close(app.inotify_fd);
    if (app.timer_fd >= 0)
        close(app.timer_fd);
    if (app.signal_fd >= 0)
        close(app.signal_fd);
    return rc;
}

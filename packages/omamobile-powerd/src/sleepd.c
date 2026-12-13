/* SPDX-License-Identifier: MIT */
/*
 * omamobile-sleepd-c: native C11 idle-suspend daemon.
 *
 * Eliminates periodic Bash subprocess forks:
 *   - Reads /proc/net/tcp and /proc/net/tcp6 directly for active SSH sessions
 *   - Queries org.freedesktop.login1 inhibitors and org.freedesktop.UPower
 *     directly via libsystemd sd-bus, and subscribes to PrepareForSleep
 *     signals on sd-event
 *   - Tracks PipeWire running audio streams incrementally via a single
 *     persistent `pw-dump --monitor` pipe on sd-event
 *   - Late-arms /sys/power/wakeup_count right before Suspend to avoid racing
 *     concurrent wakeup events
 *   - Tracks /sys/power/suspend_stats/fail with 3-abort 10-minute backoff and
 *     cleanly resets backoff on wake or successful suspend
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
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>

#define SL_DEFAULT_AFTER_OFF      30
#define SL_MIN_AFTER_OFF          5
#define SL_DEFAULT_GRACE          5
#define SL_DEFAULT_NOW_DELAY      2
#define SL_DEFAULT_POLL           2
#define SL_DEFAULT_IDLE_POLL      5
#define SL_DEFAULT_RECHECK        30
#define SL_DEFAULT_RETRY          30
#define SL_DEFAULT_BACKOFF_FAILS  3
#define SL_DEFAULT_BACKOFF_SECS   600
#define SL_DEFAULT_SSH_PORT       22
#define SL_DBUS_TIMEOUT_USEC      (500ULL * 1000ULL)
#define SL_SUSPEND_TIMEOUT_USEC   (30ULL * 1000000ULL)
#define SL_PW_MAX_NODES           256
#define SL_PW_OBJ_MAX             (256 * 1024)

#define SL_LOGIND_DEST   "org.freedesktop.login1"
#define SL_LOGIND_PATH   "/org/freedesktop/login1"
#define SL_LOGIND_IFACE  "org.freedesktop.login1.Manager"
#define SL_UPOWER_DEST   "org.freedesktop.UPower"
#define SL_UPOWER_PATH   "/org/freedesktop/UPower"
#define SL_UPOWER_IFACE  "org.freedesktop.UPower"
#define SL_PROPS_IFACE   "org.freedesktop.DBus.Properties"

#ifdef SLEEPD_UNIT_TEST
#define SL_MAYBE_UNUSED __attribute__((unused))
#else
#define SL_MAYBE_UNUSED
#endif

static bool sl_join(char *dst, size_t dst_sz, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(dst, dst_sz, fmt, ap);
    va_end(ap);
    return n >= 0 && (size_t)n < dst_sz;
}

static SL_MAYBE_UNUSED void sl_log(const char *fmt, ...) {
    va_list ap;
    fputs("omamobile-sleepd: ", stdout);
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
    fflush(stdout);
}

static SL_MAYBE_UNUSED long sl_env_long(const char *name, long defval) {
    const char *v = getenv(name);
    if (!v || !*v)
        return defval;
    char *end = NULL;
    errno = 0;
    long parsed = strtol(v, &end, 10);
    if (errno != 0 || end == v || *end != '\0' || parsed < 0)
        return defval;
    return parsed;
}

static bool sl_read_file(const char *path, char *buf, size_t sz) {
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

static void sl_trim(char *s) {
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1U]))
        s[--len] = '\0';
    size_t start = 0;
    while (s[start] != '\0' && isspace((unsigned char)s[start]))
        start++;
    if (start > 0)
        memmove(s, s + start, len - start + 1U);
}

static SL_MAYBE_UNUSED uint64_t sl_read_u64(const char *path, uint64_t defval) {
    char buf[64];
    if (!sl_read_file(path, buf, sizeof(buf)))
        return defval;
    sl_trim(buf);
    if (!buf[0])
        return defval;
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(buf, &end, 10);
    if (errno != 0 || end == buf || *end != '\0')
        return defval;
    return (uint64_t)v;
}

static SL_MAYBE_UNUSED long sl_now_sec(void) {
    const char *clock_file = getenv("OMAMOBILE_SLEEP_CLOCK");
    if (clock_file && *clock_file) {
        char buf[64];
        if (sl_read_file(clock_file, buf, sizeof(buf))) {
            sl_trim(buf);
            char *end = NULL;
            long v = strtol(buf, &end, 10);
            if (end != buf)
                return v;
        }
    }
    return (long)time(NULL);
}

/* ----------------------------------------------------- /proc/net/tcp{,6} */

static bool sl_proc_tcp_has_established(const char *path, uint16_t port, bool *opened) {
    FILE *fp = fopen(path, "re");
    if (!fp) {
        if (opened)
            *opened = false;
        return false;
    }
    if (opened)
        *opened = true;

    char line[512];
    bool first = true;
    bool found = false;

    while (fgets(line, sizeof(line), fp) != NULL) {
        if (first) {
            first = false;
            continue;
        }
        unsigned int sl_idx = 0;
        char local[128], remote[128];
        unsigned int st = 0;
        if (sscanf(line, " %u: %127s %127s %x", &sl_idx, local, remote, &st) != 4)
            continue;
        if (st != 0x01U) /* TCP_ESTABLISHED */
            continue;
        char *colon = strrchr(local, ':');
        if (!colon || colon[1] == '\0')
            continue;
        char *end = NULL;
        unsigned long lport = strtoul(colon + 1, &end, 16);
        if (end != colon + 1 && *end == '\0' && lport == (unsigned long)port) {
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}

/*
 * Check /proc/net/tcp and /proc/net/tcp6 directly for established sessions
 * bound to ssh_port. Fails safe (returns true) if /proc/net/tcp cannot be
 * opened, matching omamobile-sleepd's contract.
 */
static bool sl_ssh_open(const char *procfs, uint16_t ssh_port) {
    char p4[PATH_MAX], p6[PATH_MAX];
    const char *base = (procfs && *procfs) ? procfs : "/proc";
    snprintf(p4, sizeof(p4), "%s/net/tcp", base);
    snprintf(p6, sizeof(p6), "%s/net/tcp6", base);

    bool opened4 = false, opened6 = false;
    if (sl_proc_tcp_has_established(p4, ssh_port, &opened4))
        return true;
    if (sl_proc_tcp_has_established(p6, ssh_port, &opened6))
        return true;
    if (!opened4 && !opened6)
        return true; /* fail-safe: never sleep when socket table is unreadable */
    return false;
}

/* ------------------------------------------- wakeup_count & abort backoff */

enum sl_wc_result {
    SL_WC_UNAVAILABLE = 0, /* file missing: proceed */
    SL_WC_ARMED = 1,       /* wrote wakeup_count back cleanly */
    SL_WC_RO_OK = 2,       /* read-only mode: count unchanged since pre-check */
    SL_WC_ABORTED = 3      /* concurrent wakeup detected: skip suspend */
};

typedef int (*sl_wc_write_fn)(const char *path, const char *buf, size_t len);

static int sl_default_wc_write(const char *path, const char *buf, size_t len) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -errno;
    ssize_t n = write(fd, buf, len);
    int saved = (n < 0) ? errno : 0;
    close(fd);
    if (n < 0)
        return -saved;
    return ((size_t)n == len) ? 0 : -EIO;
}

static bool sl_wakeup_count_read(const char *power_dir, uint64_t *out) {
    char path[PATH_MAX];
    char buf[64];
    snprintf(path, sizeof(path), "%s/wakeup_count", power_dir);
    if (!sl_read_file(path, buf, sizeof(buf)))
        return false;
    sl_trim(buf);
    if (!buf[0])
        return false;
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(buf, &end, 10);
    if (errno != 0 || end == buf || *end != '\0')
        return false;
    *out = (uint64_t)v;
    return true;
}

/*
 * Late-arm /sys/power/wakeup_count right before Suspend.
 * If pre_count is provided and differs from the fresh read, a wakeup event
 * already fired during pre-suspend prep -> SL_WC_ABORTED.
 * Otherwise writes the count back to /sys/power/wakeup_count; EINVAL from
 * the kernel signals a concurrent wakeup -> SL_WC_ABORTED.
 * EACCES/EPERM/EROFS (unprivileged user session without write perms) falls
 * back to read-only change detection (SL_WC_RO_OK).
 */
static enum sl_wc_result sl_wakeup_count_arm(const char *power_dir,
                                             bool has_pre, uint64_t pre_count,
                                             uint64_t *out_count,
                                             sl_wc_write_fn write_fn) {
    uint64_t cur = 0;
    if (!sl_wakeup_count_read(power_dir, &cur))
        return SL_WC_UNAVAILABLE;
    if (out_count)
        *out_count = cur;
    if (has_pre && cur != pre_count)
        return SL_WC_ABORTED;

    char path[PATH_MAX];
    char text[32];
    snprintf(path, sizeof(path), "%s/wakeup_count", power_dir);
    int len = snprintf(text, sizeof(text), "%llu\n", (unsigned long long)cur);
    if (len <= 0)
        return SL_WC_UNAVAILABLE;

    if (!write_fn)
        write_fn = sl_default_wc_write;

    int rc = write_fn(path, text, (size_t)len);
    if (rc == 0)
        return SL_WC_ARMED;
    if (rc == -EINVAL)
        return SL_WC_ABORTED;
    if (rc == -EACCES || rc == -EPERM || rc == -EROFS) {
        uint64_t verify = 0;
        if (sl_wakeup_count_read(power_dir, &verify) && verify != cur)
            return SL_WC_ABORTED;
        return SL_WC_RO_OK;
    }
    return SL_WC_ABORTED;
}

struct sl_abort_tracker {
    uint64_t last_ok;
    uint64_t last_fail;
    int consecutive_aborts;
    int threshold;
    long backoff_secs;
    long backoff_until;
};

static void sl_abort_init(struct sl_abort_tracker *tr, uint64_t ok, uint64_t fail,
                          int threshold, long backoff_secs) {
    memset(tr, 0, sizeof(*tr));
    tr->last_ok = ok;
    tr->last_fail = fail;
    tr->threshold = (threshold > 0) ? threshold : SL_DEFAULT_BACKOFF_FAILS;
    tr->backoff_secs = (backoff_secs > 0) ? backoff_secs : SL_DEFAULT_BACKOFF_SECS;
}

static void sl_abort_reset(struct sl_abort_tracker *tr) {
    tr->consecutive_aborts = 0;
    tr->backoff_until = 0;
}

static void sl_abort_update(struct sl_abort_tracker *tr, long now,
                            uint64_t ok, uint64_t fail,
                            bool *resumed, bool *failed, bool *entered_backoff) {
    if (resumed) *resumed = false;
    if (failed) *failed = false;
    if (entered_backoff) *entered_backoff = false;

    if (ok != tr->last_ok) {
        tr->last_ok = ok;
        sl_abort_reset(tr);
        if (resumed) *resumed = true;
    }
    if (fail != tr->last_fail) {
        uint64_t delta = (fail > tr->last_fail) ? (fail - tr->last_fail) : 1ULL;
        tr->last_fail = fail;
        tr->consecutive_aborts += (int)delta;
        if (failed) *failed = true;
        if (tr->consecutive_aborts >= tr->threshold) {
            tr->backoff_until = now + tr->backoff_secs;
            if (entered_backoff) *entered_backoff = true;
        }
    }
}

static bool sl_abort_in_backoff(const struct sl_abort_tracker *tr, long now) {
    return tr->backoff_until > 0 && now < tr->backoff_until;
}

/* ------------------------------------------- PipeWire pw-dump JSON stream */

struct sl_pw_node {
    bool used;
    uint32_t id;
    bool is_audio_sink;
    bool running;
    char name[128];
};

struct sl_pw_tracker {
    struct sl_pw_node nodes[SL_PW_MAX_NODES];
    char *obj_buf;
    size_t obj_len;
    size_t obj_cap;
    int brace_depth;
    bool in_string;
    bool escape;
    bool overflow;
};

static void sl_pw_init(struct sl_pw_tracker *pw) {
    memset(pw, 0, sizeof(*pw));
}

static void sl_pw_free(struct sl_pw_tracker *pw) {
    free(pw->obj_buf);
    pw->obj_buf = NULL;
    pw->obj_len = 0;
    pw->obj_cap = 0;
}

static SL_MAYBE_UNUSED void sl_pw_clear_nodes(struct sl_pw_tracker *pw) {
    memset(pw->nodes, 0, sizeof(pw->nodes));
}

static struct sl_pw_node *sl_pw_find_node(struct sl_pw_tracker *pw, uint32_t id, bool create) {
    struct sl_pw_node *free_slot = NULL;
    for (size_t i = 0; i < SL_PW_MAX_NODES; i++) {
        if (pw->nodes[i].used && pw->nodes[i].id == id)
            return &pw->nodes[i];
        if (!pw->nodes[i].used && !free_slot)
            free_slot = &pw->nodes[i];
    }
    if (create && free_slot) {
        memset(free_slot, 0, sizeof(*free_slot));
        free_slot->used = true;
        free_slot->id = id;
        return free_slot;
    }
    return NULL;
}

static void sl_pw_remove_node(struct sl_pw_tracker *pw, uint32_t id) {
    for (size_t i = 0; i < SL_PW_MAX_NODES; i++) {
        if (pw->nodes[i].used && pw->nodes[i].id == id) {
            pw->nodes[i].used = false;
            return;
        }
    }
}

/* Minimal JSON scanner for a single top-level pw-dump object. */
static const char *sl_json_skip_ws(const char *p) {
    while (*p && isspace((unsigned char)*p))
        p++;
    return p;
}

static const char *sl_json_read_string(const char *p, char *out, size_t out_sz) {
    if (*p != '"')
        return NULL;
    p++;
    size_t w = 0;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            char e = *p++;
            switch (e) {
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case '"': case '\\': case '/': c = e; break;
            default: c = e; break;
            }
        }
        if (out && w + 1 < out_sz)
            out[w++] = c;
    }
    if (out && out_sz > 0)
        out[w] = '\0';
    return (*p == '"') ? (p + 1) : NULL;
}

static const char *sl_json_skip_value(const char *p) {
    p = sl_json_skip_ws(p);
    if (*p == '"')
        return sl_json_read_string(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        bool in_s = false;
        bool esc = false;
        while (*p) {
            char c = *p++;
            if (in_s) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') in_s = false;
                continue;
            }
            if (c == '"') in_s = true;
            else if (c == '{' || c == '[') depth++;
            else if (c == '}' || c == ']') {
                depth--;
                if (depth == 0)
                    return p;
            }
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p))
        p++;
    return p;
}

static void sl_pw_parse_props(const char *p, char *media_class, size_t mc_sz,
                              char *node_name, size_t nn_sz,
                              bool *has_mc, bool *has_nn) {
    p = sl_json_skip_ws(p);
    if (*p != '{')
        return;
    p++;
    while (*p) {
        p = sl_json_skip_ws(p);
        if (*p == '}')
            return;
        if (*p == ',') {
            p++;
            continue;
        }
        char key[128];
        p = sl_json_read_string(p, key, sizeof(key));
        if (!p)
            return;
        p = sl_json_skip_ws(p);
        if (*p != ':')
            return;
        p = sl_json_skip_ws(p + 1);
        if (strcmp(key, "media.class") == 0 && *p == '"') {
            p = sl_json_read_string(p, media_class, mc_sz);
            if (!p) return;
            *has_mc = true;
        } else if (strcmp(key, "node.name") == 0 && *p == '"') {
            p = sl_json_read_string(p, node_name, nn_sz);
            if (!p) return;
            *has_nn = true;
        } else {
            p = sl_json_skip_value(p);
            if (!p) return;
        }
    }
}

static void sl_pw_parse_info(const char *p, char *state, size_t state_sz, bool *has_state,
                             char *media_class, size_t mc_sz, bool *has_mc,
                             char *node_name, size_t nn_sz, bool *has_nn) {
    p = sl_json_skip_ws(p);
    if (*p != '{')
        return;
    p++;
    while (*p) {
        p = sl_json_skip_ws(p);
        if (*p == '}')
            return;
        if (*p == ',') {
            p++;
            continue;
        }
        char key[128];
        p = sl_json_read_string(p, key, sizeof(key));
        if (!p)
            return;
        p = sl_json_skip_ws(p);
        if (*p != ':')
            return;
        p = sl_json_skip_ws(p + 1);
        if (strcmp(key, "state") == 0 && *p == '"') {
            p = sl_json_read_string(p, state, state_sz);
            if (!p) return;
            *has_state = true;
        } else if (strcmp(key, "props") == 0 && *p == '{') {
            sl_pw_parse_props(p, media_class, mc_sz, node_name, nn_sz, has_mc, has_nn);
            p = sl_json_skip_value(p);
            if (!p) return;
        } else {
            p = sl_json_skip_value(p);
            if (!p) return;
        }
    }
}

static bool sl_pw_is_playback_class(const char *mc) {
    if (!mc || !*mc)
        return false;
    return strncmp(mc, "Audio/Sink", 10) == 0 ||
           strncmp(mc, "Stream/Output/Audio", 19) == 0;
}

static void sl_pw_handle_object(struct sl_pw_tracker *pw, const char *json) {
    const char *p = sl_json_skip_ws(json);
    if (*p != '{')
        return;
    p++;

    bool has_id = false;
    uint32_t id = 0;
    bool has_type = false;
    char type[96] = "";
    bool info_null = false;
    bool has_info_obj = false;
    bool has_state = false;
    char state[64] = "";
    bool has_mc = false;
    char media_class[96] = "";
    bool has_nn = false;
    char node_name[128] = "";

    while (*p) {
        p = sl_json_skip_ws(p);
        if (*p == '}')
            break;
        if (*p == ',') {
            p++;
            continue;
        }
        char key[64];
        p = sl_json_read_string(p, key, sizeof(key));
        if (!p)
            return;
        p = sl_json_skip_ws(p);
        if (*p != ':')
            return;
        p = sl_json_skip_ws(p + 1);

        if (strcmp(key, "id") == 0 && isdigit((unsigned char)*p)) {
            char *end = NULL;
            unsigned long v = strtoul(p, &end, 10);
            id = (uint32_t)v;
            has_id = true;
            p = end;
        } else if (strcmp(key, "type") == 0 && *p == '"') {
            p = sl_json_read_string(p, type, sizeof(type));
            if (!p) return;
            has_type = true;
        } else if (strcmp(key, "info") == 0) {
            if (strncmp(p, "null", 4) == 0) {
                info_null = true;
                p += 4;
            } else if (*p == '{') {
                has_info_obj = true;
                sl_pw_parse_info(p, state, sizeof(state), &has_state,
                                 media_class, sizeof(media_class), &has_mc,
                                 node_name, sizeof(node_name), &has_nn);
                p = sl_json_skip_value(p);
                if (!p) return;
            } else {
                p = sl_json_skip_value(p);
                if (!p) return;
            }
        } else {
            p = sl_json_skip_value(p);
            if (!p) return;
        }
    }

    if (!has_id)
        return;
    if (info_null) {
        sl_pw_remove_node(pw, id);
        return;
    }
    if (!has_info_obj)
        return;
    if (has_type && strcmp(type, "PipeWire:Interface:Node") != 0)
        return;

    bool create = (!has_type && sl_pw_find_node(pw, id, false) != NULL) ||
                  (has_type && strcmp(type, "PipeWire:Interface:Node") == 0);
    struct sl_pw_node *node = sl_pw_find_node(pw, id, create);
    if (!node)
        return;

    if (has_mc)
        node->is_audio_sink = sl_pw_is_playback_class(media_class);
    if (has_nn)
        snprintf(node->name, sizeof(node->name), "%s", node_name);
    if (has_state)
        node->running = (strcasecmp(state, "running") == 0);
}

static bool sl_pw_append_char(struct sl_pw_tracker *pw, char c) {
    if (pw->overflow)
        return false;
    if (pw->obj_len + 2U >= pw->obj_cap) {
        size_t next = (pw->obj_cap == 0) ? 4096U : pw->obj_cap * 2U;
        if (next > SL_PW_OBJ_MAX) {
            pw->overflow = true;
            return false;
        }
        char *nb = realloc(pw->obj_buf, next);
        if (!nb) {
            pw->overflow = true;
            return false;
        }
        pw->obj_buf = nb;
        pw->obj_cap = next;
    }
    pw->obj_buf[pw->obj_len++] = c;
    return true;
}

static void sl_pw_feed(struct sl_pw_tracker *pw, const char *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (pw->brace_depth > 0)
            (void)sl_pw_append_char(pw, c);

        if (pw->in_string) {
            if (pw->escape) {
                pw->escape = false;
            } else if (c == '\\') {
                pw->escape = true;
            } else if (c == '"') {
                pw->in_string = false;
            }
            continue;
        }

        if (c == '"') {
            pw->in_string = true;
        } else if (c == '{') {
            if (pw->brace_depth == 0) {
                pw->obj_len = 0;
                pw->overflow = false;
                (void)sl_pw_append_char(pw, c);
            }
            pw->brace_depth++;
        } else if (c == '}') {
            if (pw->brace_depth > 0) {
                pw->brace_depth--;
                if (pw->brace_depth == 0) {
                    if (!pw->overflow && pw->obj_buf) {
                        pw->obj_buf[pw->obj_len] = '\0';
                        sl_pw_handle_object(pw, pw->obj_buf);
                    }
                    pw->obj_len = 0;
                    pw->overflow = false;
                }
            }
        }
    }
}

static bool sl_pw_any_running(const struct sl_pw_tracker *pw, char *name_out, size_t name_sz) {
    for (size_t i = 0; i < SL_PW_MAX_NODES; i++) {
        if (pw->nodes[i].used && pw->nodes[i].is_audio_sink && pw->nodes[i].running) {
            if (name_out && name_sz > 0) {
                if (pw->nodes[i].name[0])
                    snprintf(name_out, name_sz, "%s", pw->nodes[i].name);
                else
                    snprintf(name_out, name_sz, "node-%u", pw->nodes[i].id);
            }
            return true;
        }
    }
    return false;
}

/* ------------------------------------------- login1 inhibitors & UPower */

static bool sl_what_contains_sleep(const char *what) {
    if (!what)
        return false;
    const char *p = what;
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t len = colon ? (size_t)(colon - p) : strlen(p);
        if (len == 5U && memcmp(p, "sleep", 5U) == 0)
            return true;
        if (!colon)
            break;
        p = colon + 1;
    }
    return false;
}

static SL_MAYBE_UNUSED bool sl_logind_blocker(sd_bus *bus, char *who_out, size_t who_sz) {
    if (!bus)
        return false;

    sd_bus_message *m = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool blocked = false;

    if (sd_bus_message_new_method_call(bus, &m, SL_LOGIND_DEST, SL_LOGIND_PATH,
                                       SL_LOGIND_IFACE, "ListInhibitors") < 0)
        goto finish;
    (void)sd_bus_message_set_auto_start(m, 0);

    if (sd_bus_call(bus, m, SL_DBUS_TIMEOUT_USEC, &err, &reply) < 0)
        goto finish;

    if (sd_bus_message_enter_container(reply, 'a', "(ssssuu)") < 0)
        goto finish;

    const char *what = NULL, *who = NULL, *why = NULL, *mode = NULL;
    uint32_t uid = 0, pid = 0;
    while (sd_bus_message_read(reply, "(ssssuu)", &what, &who, &why, &mode, &uid, &pid) > 0) {
        if (mode && strcmp(mode, "block") == 0 && sl_what_contains_sleep(what)) {
            if (who_out && who_sz > 0)
                snprintf(who_out, who_sz, "%s", (who && *who) ? who : "unknown");
            blocked = true;
            break;
        }
    }
    (void)sd_bus_message_exit_container(reply);

finish:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return blocked;
}

static SL_MAYBE_UNUSED bool sl_upower_on_battery(sd_bus *bus, bool *on_battery) {
    if (!bus || !on_battery)
        return false;

    sd_bus_message *m = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;

    if (sd_bus_message_new_method_call(bus, &m, SL_UPOWER_DEST, SL_UPOWER_PATH,
                                       SL_PROPS_IFACE, "Get") < 0)
        goto finish;
    (void)sd_bus_message_set_auto_start(m, 0);
    if (sd_bus_message_append(m, "ss", SL_UPOWER_IFACE, "OnBattery") < 0)
        goto finish;

    if (sd_bus_call(bus, m, SL_DBUS_TIMEOUT_USEC, &err, &reply) < 0)
        goto finish;

    if (sd_bus_message_enter_container(reply, 'v', "b") < 0)
        goto finish;
    int val = 0;
    if (sd_bus_message_read_basic(reply, 'b', &val) < 0)
        goto finish;
    (void)sd_bus_message_exit_container(reply);

    *on_battery = (val != 0);
    ok = true;

finish:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

/* ------------------------------------------- interrupts & wake reason */

static bool sl_read_pmic_keys(const char *procfs, uint64_t *sum_out) {
    char path[PATH_MAX];
    if (!sl_join(path, sizeof(path), "%s/interrupts", (procfs && *procfs) ? procfs : "/proc"))
        return false;
    FILE *fp = fopen(path, "re");
    if (!fp)
        return false;

    char line[1024];
    bool found = false;
    uint64_t total = 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        if (!strstr(line, "mtk-pmic-keys"))
            continue;
        sl_trim(line);
        /* Verify last whitespace token is exactly "mtk-pmic-keys". */
        char *last = strrchr(line, ' ');
        char *last_tab = strrchr(line, '\t');
        if (last_tab && (!last || last_tab > last))
            last = last_tab;
        const char *tok = last ? (last + 1) : line;
        if (strcmp(tok, "mtk-pmic-keys") != 0)
            continue;

        found = true;
        char *p = strchr(line, ':');
        if (!p)
            continue;
        p++;
        while (*p) {
            while (*p && isspace((unsigned char)*p))
                p++;
            if (!isdigit((unsigned char)*p))
                break;
            char *end = NULL;
            unsigned long long v = strtoull(p, &end, 10);
            if (end == p || (*end != '\0' && !isspace((unsigned char)*end)))
                break;
            total += (uint64_t)v;
            p = end;
        }
    }
    fclose(fp);
    if (found && sum_out)
        *sum_out = total;
    return found;
}

static void sl_wake_reason(const char *power_dir, const char *procfs, char *out, size_t out_sz) {
    char path[PATH_MAX], irq[64];
    if (!sl_join(path, sizeof(path), "%s/pm_wakeup_irq", power_dir) ||
        !sl_read_file(path, irq, sizeof(irq))) {
        snprintf(out, out_sz, "no wake IRQ recorded");
        return;
    }
    sl_trim(irq);
    if (!irq[0]) {
        snprintf(out, out_sz, "no wake IRQ recorded");
        return;
    }

    char ipath[PATH_MAX];
    if (!sl_join(ipath, sizeof(ipath), "%s/interrupts", (procfs && *procfs) ? procfs : "/proc")) {
        snprintf(out, out_sz, "IRQ %s: (unknown)", irq);
        return;
    }
    FILE *fp = fopen(ipath, "re");
    char desc[256] = "";
    if (fp) {
        char line[1024];
        size_t irq_len = strlen(irq);
        while (fgets(line, sizeof(line), fp) != NULL) {
            char *p = line;
            while (*p && isspace((unsigned char)*p))
                p++;
            if (strncmp(p, irq, irq_len) == 0 && p[irq_len] == ':') {
                p += irq_len + 1;
                /* Collapse consecutive spaces cleanly. */
                size_t w = 0;
                bool prev_sp = false;
                while (*p && *p != '\n' && *p != '\r' && w + 1 < sizeof(desc)) {
                    if (isspace((unsigned char)*p)) {
                        if (!prev_sp && w > 0)
                            desc[w++] = ' ';
                        prev_sp = true;
                    } else {
                        desc[w++] = *p;
                        prev_sp = false;
                    }
                    p++;
                }
                while (w > 0 && desc[w - 1] == ' ')
                    w--;
                desc[w] = '\0';
                break;
            }
        }
        fclose(fp);
    }

    if (desc[0])
        snprintf(out, out_sz, "IRQ %s: %s", irq, desc);
    else
        snprintf(out, out_sz, "IRQ %s: (unknown)", irq);
}

static bool sl_ends_with_token(const char *str, const char *token) {
    size_t slen = strlen(str);
    size_t tlen = strlen(token);
    if (slen < tlen)
        return false;
    if (memcmp(str + slen - tlen, token, tlen) != 0)
        return false;
    return (slen == tlen) || isspace((unsigned char)str[slen - tlen - 1U]);
}

static bool sl_is_power_key_wake(const char *woke, bool pmic_delta_pos) {
    if (pmic_delta_pos &&
        (sl_ends_with_token(woke, "mt6358-irq") || sl_ends_with_token(woke, "mt6397-irq")))
        return true;
    return sl_ends_with_token(woke, "KEY_POWER") ||
           sl_ends_with_token(woke, "Power") ||
           sl_ends_with_token(woke, "mtk-pmic-keys");
}

/* ------------------------------------------- Hyprland IPC & screen state */

static bool sl_hypr_dpms_all_off_json(const char *json) {
    if (!json || !*json)
        return false;
    const char *p = json;
    int seen = 0;
    while ((p = strstr(p, "\"dpmsStatus\"")) != NULL) {
        p += 12;
        while (*p && (isspace((unsigned char)*p) || *p == ':'))
            p++;
        if (strncmp(p, "true", 4) == 0)
            return false;
        if (strncmp(p, "false", 5) == 0) {
            seen++;
            p += 5;
        } else {
            return false;
        }
    }
    return seen > 0;
}

static SL_MAYBE_UNUSED bool sl_hypr_ipc_monitors_off(void) {
    const char *sig = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (!sig || !*sig || !xdg || !*xdg)
        return false;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;

    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/hypr/%s/.socket.sock", xdg, sig);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return false;
    }

    const char cmd[] = "j/monitors";
    if (write(fd, cmd, sizeof(cmd) - 1U) < 0) {
        close(fd);
        return false;
    }

    char buf[16384];
    size_t total = 0;
    while (total + 1U < sizeof(buf)) {
        ssize_t n = read(fd, buf + total, sizeof(buf) - 1U - total);
        if (n <= 0)
            break;
        total += (size_t)n;
    }
    close(fd);
    buf[total] = '\0';
    return sl_hypr_dpms_all_off_json(buf);
}

#ifndef SLEEPD_UNIT_TEST

/* ------------------------------------------- Runtime config & daemon */

struct sl_config {
    long after_off;
    long grace;
    long now_delay;
    long poll_sec;
    long idle_poll_sec;
    long recheck;
    long retry;
    int backoff_fails;
    long backoff_secs;
    uint16_t ssh_port;
    bool on_battery_only;
    char sysfs[PATH_MAX];
    char power_dir[PATH_MAX];
    char procfs[PATH_MAX];
    char home[PATH_MAX];
    char panel[128];
    char unit[128];
};

static bool sl_run_capture(char *const argv[], char *out, size_t out_sz, int timeout_ms) {
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) < 0)
        return false;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execvp(argv[0], argv);
        _exit(127);
    }

    close(pipefd[1]);
    size_t total = 0;
    struct pollfd pfd = { .fd = pipefd[0], .events = POLLIN, .revents = 0 };
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);

    while (total + 1U < out_sz) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000L + (now.tv_nsec - start.tv_nsec) / 1000000L;
        int rem = (timeout_ms > 0) ? (int)(timeout_ms - elapsed) : 1000;
        if (rem <= 0) {
            kill(pid, SIGKILL);
            break;
        }
        int pr = poll(&pfd, 1, rem);
        if (pr <= 0) {
            if (pr < 0 && errno == EINTR)
                continue;
            kill(pid, SIGKILL);
            break;
        }
        ssize_t n = read(pipefd[0], out + total, out_sz - 1U - total);
        if (n <= 0)
            break;
        total += (size_t)n;
    }
    close(pipefd[0]);
    out[total] = '\0';

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void sl_detect_panel(struct sl_config *cfg) {
    const char *env_panel = getenv("OMAMOBILE_SLEEP_PANEL");
    if (env_panel && *env_panel) {
        snprintf(cfg->panel, sizeof(cfg->panel), "%s", env_panel);
        return;
    }
    char out[128] = "";
    char *argv[] = { "omarchy-hw-display", NULL };
    if (sl_run_capture(argv, out, sizeof(out), 1000)) {
        sl_trim(out);
        if (out[0]) {
            snprintf(cfg->panel, sizeof(cfg->panel), "%s", out);
            return;
        }
    }
    /* Direct sysfs fallback without spawning anything. */
    char dir_path[PATH_MAX];
    if (!sl_join(dir_path, sizeof(dir_path), "%s/class/backlight", cfg->sysfs))
        return;
    DIR *d = opendir(dir_path);
    if (!d)
        return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.')
            continue;
        if (sl_join(cfg->panel, sizeof(cfg->panel), "%s", de->d_name))
            break;
    }
    closedir(d);
}

static void sl_config_init(struct sl_config *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->after_off = sl_env_long("OMAMOBILE_SLEEP_AFTER_OFF", SL_DEFAULT_AFTER_OFF);
    if (cfg->after_off < SL_MIN_AFTER_OFF)
        cfg->after_off = SL_MIN_AFTER_OFF;
    cfg->grace = sl_env_long("OMAMOBILE_SLEEP_GRACE", SL_DEFAULT_GRACE);
    cfg->now_delay = sl_env_long("OMAMOBILE_SLEEP_NOW_DELAY", SL_DEFAULT_NOW_DELAY);
    cfg->poll_sec = sl_env_long("OMAMOBILE_SLEEP_POLL", SL_DEFAULT_POLL);
    if (cfg->poll_sec < 1) cfg->poll_sec = 1;
    cfg->idle_poll_sec = sl_env_long("OMAMOBILE_SLEEP_IDLE_POLL", SL_DEFAULT_IDLE_POLL);
    if (cfg->idle_poll_sec < 1) cfg->idle_poll_sec = 1;
    cfg->recheck = sl_env_long("OMAMOBILE_SLEEP_RECHECK", SL_DEFAULT_RECHECK);
    cfg->retry = sl_env_long("OMAMOBILE_SLEEP_RETRY", SL_DEFAULT_RETRY);
    cfg->backoff_fails = (int)sl_env_long("OMAMOBILE_SLEEP_BACKOFF_FAILS", SL_DEFAULT_BACKOFF_FAILS);
    cfg->backoff_secs = sl_env_long("OMAMOBILE_SLEEP_BACKOFF_SECS", SL_DEFAULT_BACKOFF_SECS);
    cfg->ssh_port = (uint16_t)sl_env_long("OMAMOBILE_SLEEP_SSH_PORT", SL_DEFAULT_SSH_PORT);

    const char *batt = getenv("OMAMOBILE_SLEEP_ON_BATTERY_ONLY");
    cfg->on_battery_only = (batt && strcmp(batt, "1") == 0);

    const char *sysfs = getenv("OMAMOBILE_SLEEP_SYSFS");
    snprintf(cfg->sysfs, sizeof(cfg->sysfs), "%s", (sysfs && *sysfs) ? sysfs : "/sys");

    const char *pdir = getenv("OMAMOBILE_SYS_POWER_DIR");
    if (pdir && *pdir)
        (void)sl_join(cfg->power_dir, sizeof(cfg->power_dir), "%s", pdir);
    else
        (void)sl_join(cfg->power_dir, sizeof(cfg->power_dir), "%s/power", cfg->sysfs);

    const char *procfs = getenv("OMAMOBILE_SLEEP_PROCFS");
    snprintf(cfg->procfs, sizeof(cfg->procfs), "%s", (procfs && *procfs) ? procfs : "/proc");

    const char *home = getenv("HOME");
    snprintf(cfg->home, sizeof(cfg->home), "%s", (home && *home) ? home : "/tmp");

    const char *unit = getenv("OMAMOBILE_SLEEP_UNIT");
    snprintf(cfg->unit, sizeof(cfg->unit), "%s", (unit && *unit) ? unit : "omamobile-sleepd.service");

    sl_detect_panel(cfg);
}

static bool sl_toggle_enabled(const struct sl_config *cfg) {
    char path[PATH_MAX];
    struct stat st;
    if (!sl_join(path, sizeof(path), "%s/.local/state/omarchy/toggles/omamobile-sleep", cfg->home))
        return false;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool sl_stay_awake_on(const struct sl_config *cfg) {
    char path[PATH_MAX];
    if (!sl_join(path, sizeof(path), "%s/.local/state/omarchy/indicators/stay-awake", cfg->home))
        return false;
    return access(path, F_OK) == 0;
}

static bool sl_backlight_dark(const struct sl_config *cfg) {
    if (!cfg->panel[0])
        return false;
    char path[PATH_MAX], buf[32];
    if (!sl_join(path, sizeof(path), "%s/class/backlight/%s/bl_power", cfg->sysfs, cfg->panel))
        return false;
    if (!sl_read_file(path, buf, sizeof(buf)))
        return false;
    sl_trim(buf);
    return buf[0] != '\0' && strcmp(buf, "0") != 0;
}

static bool sl_dsi_dpms_off(const struct sl_config *cfg) {
    char pattern[PATH_MAX];
    glob_t g;
    if (!sl_join(pattern, sizeof(pattern), "%s/class/drm/*-DSI-*/dpms", cfg->sysfs))
        return false;
    if (glob(pattern, 0, NULL, &g) != 0)
        return false;
    bool any_read = false;
    bool all_off = true;
    for (size_t i = 0; i < g.gl_pathc; i++) {
        char buf[32];
        if (!sl_read_file(g.gl_pathv[i], buf, sizeof(buf)))
            continue;
        sl_trim(buf);
        any_read = true;
        if (strcmp(buf, "On") == 0)
            all_off = false;
    }
    globfree(&g);
    return any_read && all_off;
}

static bool sl_screen_off(const struct sl_config *cfg) {
    if (sl_backlight_dark(cfg))
        return true;
    if (sl_dsi_dpms_off(cfg))
        return true;
    return sl_hypr_ipc_monitors_off();
}

static bool sl_lock_secure(void) {
    const char *state_file = getenv("OMAMOBILE_SLEEP_LOCK_STATE_FILE");
    if (state_file && *state_file) {
        char buf[256];
        if (sl_read_file(state_file, buf, sizeof(buf)))
            return strstr(buf, "\"secure\":true") != NULL || strstr(buf, "\"secure\": true") != NULL;
        return false;
    }
    char out[512] = "";
    char *argv[] = { "omarchy-shell", "lock", "status", NULL };
    if (!sl_run_capture(argv, out, sizeof(out), 2000))
        return false;
    return strstr(out, "\"secure\":true") != NULL || strstr(out, "\"secure\": true") != NULL;
}

static void sl_notify_lock_dark(void) {
    if (getenv("OMAMOBILE_SLEEP_LOCK_STATE_FILE"))
        return;
    char out[64];
    char *argv[] = { "omarchy-shell", "lock", "dark", NULL };
    (void)sl_run_capture(argv, out, sizeof(out), 3000);
}

static void sl_spawn_keys_wake(void) {
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        const char *cmd = getenv("OMAMOBILE_SLEEP_KEYS_CMD");
        if (!cmd || !*cmd)
            cmd = "omamobile-keys";
        execlp(cmd, cmd, "wake", (char *)NULL);
        _exit(127);
    }
}

static bool sl_refusal(const struct sl_config *cfg, sd_bus *bus,
                       const struct sl_pw_tracker *pw,
                       char *reason, size_t reason_sz) {
    if (!sl_toggle_enabled(cfg)) {
        snprintf(reason, reason_sz, "the omamobile-sleep toggle is off");
        return true;
    }
    if (!sl_screen_off(cfg)) {
        snprintf(reason, reason_sz, "the screen is on");
        return true;
    }
    if (!sl_lock_secure()) {
        snprintf(reason, reason_sz, "the lock isn't secure");
        return true;
    }
    if (sl_stay_awake_on(cfg)) {
        snprintf(reason, reason_sz, "Stay awake is on");
        return true;
    }
    if (sl_ssh_open(cfg->procfs, cfg->ssh_port)) {
        snprintf(reason, reason_sz, "an SSH session is open");
        return true;
    }
    if (cfg->on_battery_only) {
        bool on_batt = true;
        if (sl_upower_on_battery(bus, &on_batt) && !on_batt) {
            snprintf(reason, reason_sz, "on external power");
            return true;
        }
    }
    char who[128] = "";
    if (sl_logind_blocker(bus, who, sizeof(who))) {
        snprintf(reason, reason_sz, "a sleep inhibitor is held (%s)", who);
        return true;
    }
    if (pw && sl_pw_any_running(pw, who, sizeof(who))) {
        snprintf(reason, reason_sz, "audio is playing (%s)", who);
        return true;
    }
    return false;
}

static bool sl_request_suspend(const struct sl_config *cfg, sd_bus *bus,
                               const char *cause,
                               bool *has_pmic, uint64_t *last_pmic) {
    if (has_pmic && *has_pmic && last_pmic) {
        uint64_t cur = 0;
        if (sl_read_pmic_keys(cfg->procfs, &cur))
            *last_pmic = cur;
    }

    uint64_t wc_pre = 0;
    bool has_wc_pre = sl_wakeup_count_read(cfg->power_dir, &wc_pre);

    sl_log("sleeping (%s)", cause);
    sl_notify_lock_dark();

    uint64_t wc_armed = 0;
    enum sl_wc_result wc = sl_wakeup_count_arm(cfg->power_dir, has_wc_pre, wc_pre, &wc_armed, NULL);
    if (wc == SL_WC_ABORTED) {
        sl_log("concurrent wakeup detected via wakeup_count; skipping suspend");
        return false;
    }

    const char *cmd = getenv("OMAMOBILE_SLEEP_SUSPEND_CMD");
    if (cmd && *cmd) {
        char out[256];
        char *argv[] = { (char *)cmd, "suspend", NULL };
        if (!sl_run_capture(argv, out, sizeof(out), 30000)) {
            sl_log("suspend command failed");
            return false;
        }
        return true;
    }

    if (!bus) {
        sl_log("no system bus for logind Suspend");
        return false;
    }

    sd_bus_message *m = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;

    if (sd_bus_message_new_method_call(bus, &m, SL_LOGIND_DEST, SL_LOGIND_PATH,
                                       SL_LOGIND_IFACE, "Suspend") < 0)
        goto finish;
    if (sd_bus_message_append(m, "b", 0) < 0)
        goto finish;

    int r = sd_bus_call(bus, m, SL_SUSPEND_TIMEOUT_USEC, &err, &reply);
    if (r < 0) {
        sl_log("logind Suspend failed: %s", err.message ? err.message : strerror(-r));
        goto finish;
    }
    ok = true;

finish:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

static void sl_pw_snapshot_once(struct sl_pw_tracker *pw) {
    const char *cmd = getenv("OMAMOBILE_SLEEP_PW_DUMP_CMD");
    if (!cmd || !*cmd)
        cmd = "pw-dump";

    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) < 0)
        return;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execlp(cmd, cmd, (char *)NULL);
        _exit(127);
    }
    close(pipefd[1]);

    char buf[8192];
    struct pollfd pfd = { .fd = pipefd[0], .events = POLLIN, .revents = 0 };
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (;;) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000L + (now.tv_nsec - start.tv_nsec) / 1000000L;
        if (elapsed >= 2000L) {
            kill(pid, SIGKILL);
            break;
        }
        int pr = poll(&pfd, 1, (int)(2000L - elapsed));
        if (pr <= 0) {
            if (pr < 0 && errno == EINTR)
                continue;
            kill(pid, SIGKILL);
            break;
        }
        ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n <= 0)
            break;
        sl_pw_feed(pw, buf, (size_t)n);
    }
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
}

/* ------------------------------------------- sd-event daemon state */

struct sl_daemon {
    struct sl_config cfg;
    sd_event *ev;
    sd_bus *bus;
    sd_bus_slot *sleep_slot;
    sd_event_source *timer_src;
    sd_event_source *pw_src;
    pid_t pw_pid;
    int pw_fd;
    long pw_retry_at;
    struct sl_pw_tracker pw;
    struct sl_abort_tracker aborts;

    bool has_pmic;
    uint64_t last_pmic;

    bool has_off_since;
    long off_since;
    long deadline;
    long requested;
    char cause[128];
    char said[256];
    bool has_now_at;
    long now_at;
    bool has_refused_at;
    long refused_at;
    bool want_now;
    bool resumed_evt;
};

static void sl_daemon_stop_pw(struct sl_daemon *d) {
    if (d->pw_src) {
        sd_event_source_unref(d->pw_src);
        d->pw_src = NULL;
    }
    if (d->pw_fd >= 0) {
        close(d->pw_fd);
        d->pw_fd = -1;
    }
    if (d->pw_pid > 0) {
        kill(d->pw_pid, SIGTERM);
        int status = 0;
        (void)waitpid(d->pw_pid, &status, WNOHANG);
        d->pw_pid = -1;
    }
}

static int sl_on_pw_io(sd_event_source *s, int fd, uint32_t revents, void *userdata) {
    (void)s;
    struct sl_daemon *d = (struct sl_daemon *)userdata;
    if (revents & POLLIN) {
        char buf[8192];
        for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n > 0) {
                sl_pw_feed(&d->pw, buf, (size_t)n);
            } else if (n == 0) {
                sl_daemon_stop_pw(d);
                sl_pw_clear_nodes(&d->pw);
                d->pw_retry_at = sl_now_sec() + 5;
                return 0;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                    break;
                sl_daemon_stop_pw(d);
                sl_pw_clear_nodes(&d->pw);
                d->pw_retry_at = sl_now_sec() + 5;
                return 0;
            }
        }
    }
    if (revents & (POLLHUP | POLLERR)) {
        sl_daemon_stop_pw(d);
        sl_pw_clear_nodes(&d->pw);
        d->pw_retry_at = sl_now_sec() + 5;
    }
    return 0;
}

static void sl_daemon_start_pw(struct sl_daemon *d) {
    if (d->pw_fd >= 0)
        return;
    const char *cmd = getenv("OMAMOBILE_SLEEP_PW_DUMP_CMD");
    if (cmd && strcmp(cmd, "none") == 0)
        return;
    if (!cmd || !*cmd)
        cmd = "pw-dump";

    int pipefd[2];
    if (pipe2(pipefd, O_NONBLOCK | O_CLOEXEC) < 0)
        return;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return;
    }
    if (pid == 0) {
        close(pipefd[0]);
        /* Blocking stdout for child pw-dump. */
        int fl = fcntl(pipefd[1], F_GETFL, 0);
        if (fl >= 0)
            (void)fcntl(pipefd[1], F_SETFL, fl & ~O_NONBLOCK);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execlp(cmd, cmd, "--monitor", (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    d->pw_pid = pid;
    d->pw_fd = pipefd[0];
    if (sd_event_add_io(d->ev, &d->pw_src, d->pw_fd, EPOLLIN, sl_on_pw_io, d) < 0) {
        sl_daemon_stop_pw(d);
    }
}

static void sl_schedule_tick(struct sl_daemon *d, uint64_t delay_usec);

static void sl_step(struct sl_daemon *d) {
    /* Reap any exited children (omamobile-keys, pw-dump). */
    for (;;) {
        int st = 0;
        pid_t p = waitpid(-1, &st, WNOHANG);
        if (p <= 0)
            break;
        if (p == d->pw_pid) {
            d->pw_pid = -1;
            sl_daemon_stop_pw(d);
            sl_pw_clear_nodes(&d->pw);
            d->pw_retry_at = sl_now_sec() + 5;
        }
    }

    long t = sl_now_sec();
    const char *stop_env = getenv("OMAMOBILE_SLEEPD_STOP_AT");
    if (stop_env && *stop_env && t >= strtol(stop_env, NULL, 10)) {
        sd_event_exit(d->ev, 0);
        return;
    }

    if (d->pw_fd < 0 && t >= d->pw_retry_at)
        sl_daemon_start_pw(d);

    char p_ok[PATH_MAX], p_fail[PATH_MAX], p_dev[PATH_MAX];
    (void)sl_join(p_ok, sizeof(p_ok), "%s/suspend_stats/success", d->cfg.power_dir);
    (void)sl_join(p_fail, sizeof(p_fail), "%s/suspend_stats/fail", d->cfg.power_dir);
    (void)sl_join(p_dev, sizeof(p_dev), "%s/suspend_stats/last_failed_dev", d->cfg.power_dir);

    bool evt = d->want_now || d->resumed_evt;
    uint64_t ok_now = sl_read_u64(p_ok, d->aborts.last_ok);

    if (d->has_refused_at && !evt && t < d->refused_at + d->cfg.recheck &&
        sl_backlight_dark(&d->cfg) && ok_now == d->aborts.last_ok) {
        sl_schedule_tick(d, (uint64_t)d->cfg.poll_sec * 1000000ULL);
        return;
    }
    d->resumed_evt = false;
    d->has_refused_at = false;

    uint64_t fail_now = sl_read_u64(p_fail, d->aborts.last_fail);
    bool resumed = false, failed = false, entered_backoff = false;
    sl_abort_update(&d->aborts, t, ok_now, fail_now, &resumed, &failed, &entered_backoff);

    if (resumed) {
        char woke[320];
        sl_wake_reason(d->cfg.power_dir, d->cfg.procfs, woke, sizeof(woke));
        sl_log("resumed, woken by %s", woke);

        bool pmic_delta_pos = false;
        if (d->has_pmic) {
            uint64_t cur = 0;
            if (sl_read_pmic_keys(d->cfg.procfs, &cur)) {
                if (cur > d->last_pmic)
                    pmic_delta_pos = true;
                d->last_pmic = cur;
            }
        }
        if (sl_is_power_key_wake(woke, pmic_delta_pos)) {
            sl_log("a power-key wake: lighting the lock screen");
            sl_spawn_keys_wake();
        }
        d->has_off_since = true;
        d->off_since = t;
        d->deadline = t + d->cfg.grace;
        snprintf(d->cause, sizeof(d->cause), "dark resume, %ld s grace", d->cfg.grace);
        d->requested = -1;
        d->said[0] = '\0';
    }

    if (failed) {
        char dev[128] = "unknown";
        if (sl_read_file(p_dev, dev, sizeof(dev))) {
            sl_trim(dev);
            if (!dev[0])
                snprintf(dev, sizeof(dev), "unknown");
        }
        sl_log("the suspend failed (last failed device: %s)", dev);
        if (entered_backoff) {
            sl_log("%d consecutive suspend aborts; backing off for %ld s",
                   d->aborts.consecutive_aborts, d->aborts.backoff_secs);
        }
    }

    if (d->want_now) {
        d->want_now = false;
        d->has_now_at = true;
        d->now_at = t;
    }
    if (d->has_now_at && (t - d->now_at > 5))
        d->has_now_at = false;

    bool screen_is_off = sl_screen_off(&d->cfg);
    if (!screen_is_off) {
        /* User woke the screen: reset abort backoff cleanly. */
        sl_abort_reset(&d->aborts);
    }

    if (!sl_toggle_enabled(&d->cfg) || !screen_is_off || !sl_lock_secure()) {
        d->has_off_since = false;
        d->said[0] = '\0';
        d->requested = -1;
        if (d->has_pmic && sl_read_u64(p_ok, d->aborts.last_ok) == d->aborts.last_ok) {
            uint64_t cur = 0;
            if (sl_read_pmic_keys(d->cfg.procfs, &cur))
                d->last_pmic = cur;
        }
        long next_s = d->has_now_at ? d->cfg.poll_sec : d->cfg.idle_poll_sec;
        sl_schedule_tick(d, (uint64_t)next_s * 1000000ULL);
        return;
    }

    if (!d->has_off_since) {
        d->has_off_since = true;
        d->off_since = t;
        d->deadline = t + d->cfg.after_off;
        snprintf(d->cause, sizeof(d->cause), "screen off and locked for %ld s", d->cfg.after_off);
    }

    if (d->has_now_at) {
        if (d->now_at + d->cfg.now_delay < d->deadline) {
            d->deadline = d->now_at + d->cfg.now_delay;
            snprintf(d->cause, sizeof(d->cause), "power key");
        }
        d->has_now_at = false;
    }

    if (t >= d->deadline) {
        char reason[256] = "";
        if (sl_abort_in_backoff(&d->aborts, t)) {
            snprintf(reason, sizeof(reason), "suspend abort backoff (%ld s left)",
                     d->aborts.backoff_until - t);
            if (strcmp(reason, d->said) != 0) {
                sl_log("not sleeping: %s", reason);
                snprintf(d->said, sizeof(d->said), "%s", reason);
            }
            d->has_refused_at = true;
            d->refused_at = t;
        } else if (sl_refusal(&d->cfg, d->bus, &d->pw, reason, sizeof(reason))) {
            if (strcmp(reason, d->said) != 0) {
                sl_log("not sleeping: %s", reason);
                snprintf(d->said, sizeof(d->said), "%s", reason);
            }
            d->has_refused_at = true;
            d->refused_at = t;
        } else if (d->requested < 0 || (t - d->requested >= d->cfg.retry)) {
            d->said[0] = '\0';
            d->requested = t;
            (void)sl_request_suspend(&d->cfg, d->bus, d->cause, &d->has_pmic, &d->last_pmic);
        }
    }

    if (d->has_pmic && sl_read_u64(p_ok, d->aborts.last_ok) == d->aborts.last_ok) {
        uint64_t cur = 0;
        if (sl_read_pmic_keys(d->cfg.procfs, &cur))
            d->last_pmic = cur;
    }

    sl_schedule_tick(d, (uint64_t)d->cfg.poll_sec * 1000000ULL);
}

static int sl_on_timer(sd_event_source *s, uint64_t usec, void *userdata) {
    (void)s;
    (void)usec;
    struct sl_daemon *d = (struct sl_daemon *)userdata;
    d->timer_src = sd_event_source_unref(d->timer_src);
    sl_step(d);
    return 0;
}

static void sl_schedule_tick(struct sl_daemon *d, uint64_t delay_usec) {
    d->timer_src = sd_event_source_unref(d->timer_src);
    (void)sd_event_add_time_relative(d->ev, &d->timer_src, CLOCK_MONOTONIC,
                                     delay_usec, 50000ULL, sl_on_timer, d);
}

static int sl_on_prepare_for_sleep(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct sl_daemon *d = (struct sl_daemon *)userdata;
    int going_to_sleep = 0;
    if (sd_bus_message_read(m, "b", &going_to_sleep) >= 0 && !going_to_sleep) {
        d->resumed_evt = true;
        sl_schedule_tick(d, 0);
    }
    return 0;
}

static int sl_on_usr1(sd_event_source *s, const struct signalfd_siginfo *si, void *userdata) {
    (void)s;
    (void)si;
    struct sl_daemon *d = (struct sl_daemon *)userdata;
    d->want_now = true;
    sl_schedule_tick(d, 0);
    return 0;
}

static int sl_on_term(sd_event_source *s, const struct signalfd_siginfo *si, void *userdata) {
    (void)s;
    (void)si;
    struct sl_daemon *d = (struct sl_daemon *)userdata;
    sd_event_exit(d->ev, 0);
    return 0;
}

static void sl_mlock_best_effort(void) {
#ifdef MCL_ONFAULT
    if (mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT) == 0)
        return;
#endif
    (void)mlockall(MCL_CURRENT | MCL_FUTURE);
}

static int sl_cmd_run(void) {
    sl_mlock_best_effort();

    struct sl_daemon d;
    memset(&d, 0, sizeof(d));
    d.pw_fd = -1;
    d.pw_pid = -1;
    d.requested = -1;
    sl_config_init(&d.cfg);
    sl_pw_init(&d.pw);

    char p_ok[PATH_MAX], p_fail[PATH_MAX];
    (void)sl_join(p_ok, sizeof(p_ok), "%s/suspend_stats/success", d.cfg.power_dir);
    (void)sl_join(p_fail, sizeof(p_fail), "%s/suspend_stats/fail", d.cfg.power_dir);
    sl_abort_init(&d.aborts, sl_read_u64(p_ok, 0), sl_read_u64(p_fail, 0),
                  d.cfg.backoff_fails, d.cfg.backoff_secs);
    d.has_pmic = sl_read_pmic_keys(d.cfg.procfs, &d.last_pmic);

    if (sd_event_default(&d.ev) < 0) {
        fprintf(stderr, "omamobile-sleepd-c: failed to initialize sd-event\n");
        return 1;
    }

    sigset_t ss;
    sigemptyset(&ss);
    sigaddset(&ss, SIGTERM);
    sigaddset(&ss, SIGINT);
    sigaddset(&ss, SIGUSR1);
    (void)sigprocmask(SIG_BLOCK, &ss, NULL);
    (void)sd_event_add_signal(d.ev, NULL, SIGTERM, sl_on_term, &d);
    (void)sd_event_add_signal(d.ev, NULL, SIGINT, sl_on_term, &d);
    (void)sd_event_add_signal(d.ev, NULL, SIGUSR1, sl_on_usr1, &d);

    if (sd_bus_open_system(&d.bus) >= 0) {
        (void)sd_bus_attach_event(d.bus, d.ev, SD_EVENT_PRIORITY_NORMAL);
        (void)sd_bus_match_signal(d.bus, &d.sleep_slot,
                                  SL_LOGIND_DEST, SL_LOGIND_PATH,
                                  SL_LOGIND_IFACE, "PrepareForSleep",
                                  sl_on_prepare_for_sleep, &d);
    }

    sl_daemon_start_pw(&d);

    sl_log("watching: sleep %ld s after the screen goes off behind a secure lock, %ld s after a dark resume (toggle omamobile-sleep)",
           d.cfg.after_off, d.cfg.grace);

    sl_schedule_tick(&d, 0);
    int rc = sd_event_loop(d.ev);

    sl_daemon_stop_pw(&d);
    sl_pw_free(&d.pw);
    sd_event_source_unref(d.timer_src);
    sd_bus_slot_unref(d.sleep_slot);
    sd_bus_unref(d.bus);
    sd_event_unref(d.ev);
    return rc < 0 ? 1 : 0;
}

static int sl_cmd_check(void) {
    struct sl_config cfg;
    sl_config_init(&cfg);

    sd_bus *bus = NULL;
    (void)sd_bus_open_system(&bus);

    struct sl_pw_tracker pw;
    sl_pw_init(&pw);
    sl_pw_snapshot_once(&pw);

    char reason[256] = "";
    bool blocked = sl_refusal(&cfg, bus, &pw, reason, sizeof(reason));

    sl_pw_free(&pw);
    sd_bus_unref(bus);

    if (blocked) {
        printf("not sleeping: %s\n", reason);
        return 1;
    }
    printf("nothing stops sleep\n");
    return 0;
}

static int sl_cmd_now(void) {
    struct sl_config cfg;
    sl_config_init(&cfg);
    if (!sl_toggle_enabled(&cfg))
        return 0;

    char out[64];
    char *check_argv[] = { "systemctl", "--user", "--quiet", "is-active", cfg.unit, NULL };
    if (sl_run_capture(check_argv, out, sizeof(out), 2000)) {
        char *kill_argv[] = { "systemctl", "--user", "kill", "--signal=USR1", "--kill-whom=main", cfg.unit, NULL };
        (void)sl_run_capture(kill_argv, out, sizeof(out), 2000);
        return 0;
    }

    if (cfg.now_delay > 0)
        sleep((unsigned int)cfg.now_delay);

    sd_bus *bus = NULL;
    (void)sd_bus_open_system(&bus);

    struct sl_pw_tracker pw;
    sl_pw_init(&pw);
    sl_pw_snapshot_once(&pw);

    char reason[256] = "";
    if (sl_refusal(&cfg, bus, &pw, reason, sizeof(reason))) {
        sl_log("not sleeping: %s", reason);
    } else {
        (void)sl_request_suspend(&cfg, bus, "power key, no watcher running", NULL, NULL);
    }

    sl_pw_free(&pw);
    sd_bus_unref(bus);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "run") == 0))
        return sl_cmd_run();
    if (argc == 2 && strcmp(argv[1], "check") == 0)
        return sl_cmd_check();
    if (argc == 2 && strcmp(argv[1], "now") == 0)
        return sl_cmd_now();
    fprintf(stderr, "Usage: omamobile-sleepd-c [run|now|check]\n");
    return 2;
}

#endif /* SLEEPD_UNIT_TEST */

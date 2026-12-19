// SPDX-License-Identifier: MIT
// D1 trace_pipe reader. The caller supplies a private tracefs instance as cwd.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int output, profile, live, started, ended;
static unsigned leaf, sequence, rows;
static char trial[33];
static char batch[870], line[1024];
static size_t used, partial;

static int flush(const char *state)
{
    char msg[960];
    int n = snprintf(msg, sizeof(msg), "<6>UFS69 %u %s %u trial=%s %s\n",
                     ++sequence, state, rows, trial, batch);
    if (sequence > 9 || n < 0 || (size_t)n >= sizeof(msg) ||
        write(output, msg, n) != n)
        return -1;
    used = 0;
    batch[0] = 0;
    return 0;
}

// Only the named numeric fields in the private event definitions can escape.
// Omit the task prefix, kprobe location, raw symbols and device strings.
static int numeric(char *s)
{
    static const char *const keys[] = {
        "irq", "budget", "status", "enable", "pending", "handled",
        "cmd", "arg1", "arg2", "arg3", "ret", "lpcm", "id", "op", "active", "flags", NULL
    };
    for (char *p = s; *p;) {
        char *eq = strchr(p, '=');
        if (!eq) return 0;
        unsigned i = 0;
        while (keys[i] && (strlen(keys[i]) != (size_t)(eq-p) ||
               strncmp(keys[i], p, eq-p))) i++;
        if (!keys[i]) return 0;
        p = eq + 1;
        const char *digits = "0123456789";
        if (!strncmp(p, "0x", 2)) {
            p += 2;
            digits = "0123456789abcdefABCDEF";
        } else if (*p == '-') p++;
        size_t n = strspn(p, digits);
        if (!n || n > 10) return 0;
        p += n;
        if (*p && *p++ != ' ') return 0;
    }
    return 1;
}

static const char *const events[] = {
    "wl_begin", "wl_end", "power_call", "power_join", "suspend_call",
    "suspend_ret", "uic_dispatch", "uic_sent", "uic_expired",
    "uic_wait_lock", "uic_clear", "uic_cleared", "uic_read_result",
    "uic_enter", "uic_before_is", "uic_first_is", "uic_irq",
    "uic_before_ack", "uic_after_ack", "uic_lock", "uic_locked",
    "uic_present", "uic_absent", "uic_reply", "uic_exit",
    "device_off", "clk_request", "clk_transport", "clk_reply", NULL
};

// The startup probes are gone. Require each shutdown probe exactly once
// and zero missed hits through wl_end, including both boundary hits.
static int check_profile(void)
{
    char data[8192], name[80], extra;
    unsigned seen = 0, hits, missed;
    size_t len = 0;
    while (len < sizeof(data)-1) {
        ssize_t n = read(profile, data+len, sizeof(data)-1-len);
        if (n < 0) return -1;
        if (!n) break;
        len += n;
    }
    if (!len || len == sizeof(data)-1 || data[len-1] != '\n' ||
        memchr(data, 0, len)) return -1;
    data[len] = 0;
    for (char *p = strtok(data, "\n"); p; p = strtok(NULL, "\n")) {
        if (sscanf(p, "%79s %u %u %c", name, &hits, &missed, &extra) != 3 || missed)
            return -1;
        unsigned i = 0;
        while (events[i] && strcmp(events[i], name)) i++;
        if (!events[i] || (seen & (1u << i)) || (i < 2 && hits != 1)) return -1;
        seen |= 1u << i;
    }
    enum { probes = sizeof(events) / sizeof(events[0]) - 1 };
    _Static_assert(probes < 32, "profile mask exhausted");
    return seen == (1u << probes)-1 ? 0 : -1;
}

// Count only existing tracepoints. Times are microseconds on the mono clock.
struct activity {
    unsigned irq, enter, exit, first, last, gap;
};
static struct activity during, late;
static unsigned sent, expiry, parent, previous;
static int idle = -1, initial = -1;

static int observe(unsigned now, const char *name, const char *body)
{
    if (!started || ended) return 0;
    if (now < previous) return -1;
    previous = now;
    if (!strcmp(name, "uic_sent") && strstr(body, "arg1=0xd0850000")) {
        if (sent) return -1;
        sent = now;
        initial = idle;
    }
    if (!sent || parent) return 0;
    struct activity *a = expiry ? &late : &during;
    unsigned delta = now - (expiry ? expiry : sent);
    if (!strcmp(name, "gia_irq_handler_entry")) parent = now;
    else if (!strcmp(name, "uic_expired") && strstr(body, "arg1=0xd0850000")) {
        if (expiry) return -1;
        expiry = now;
    } else if (strcmp(name, "wl_end")) {
        if (!strcmp(name, "irq_handler_entry")) a->irq++;
        else if (!strcmp(name, "cpu_idle")) {
            if (idle) a->enter++;
            else a->exit++;
        } else return 0;
        if (a->irq + a->enter + a->exit == 1) a->first = delta;
        if (delta - a->last > a->gap) a->gap = delta - a->last;
        a->last = delta;
        return 0;
    }
    // Include the gap from the last event to the closing edge.
    if (delta - a->last > a->gap) a->gap = delta - a->last;
    return 0;
}

static int summary(char *buf, size_t size)
{
    if (!sent) return -1;
    int n = snprintf(buf, size,
        "idle=%d expiry=%u parent=%u wait=%u,%u,%u,%u,%u,%u late=%u,%u,%u,%u,%u,%u",
        initial, expiry, parent, during.irq, during.enter, during.exit, during.first,
        during.last, during.gap, late.irq, late.enter, late.exit, late.first,
        late.last, late.gap);
    return n < 0 || (size_t)n >= size ? -1 : 0;
}

static int record(char *s)
{
    unsigned cpu, sec, us, irq, hw;
    char name[32], clean[224], row[288];
    int offset = 0;
    char *start = strstr(s, " [");
    if (start) start++;
    if (strstr(s, "LOST EVENTS") || !start ||
        sscanf(start, "[%3u] %*s %u.%6u: %31[a-z_]: %n",
               &cpu, &sec, &us, name, &offset) != 4 || !offset)
        return -1;
    char *body = start + offset;
    if (sec > 123 || us >= 1000000) return -1;
    unsigned now = sec * 1000000 + us;
    if (!strcmp(name, "cpu_idle")) {
        unsigned state;
        int end = 0;
        if (cpu || sscanf(body, "state=%u cpu_id=0%n", &state, &end) != 1 ||
            !end || body[end]) return -1;
        idle = state != ~0u;
        return observe(now, name, body);
    }
    if (!strcmp(name, "tracing_mark_write")) {
        if (live || strcmp(body, "grizzly69")) return -1;
        live = 1;
        snprintf(clean, sizeof(clean), "irq=%u", leaf);
        body = clean;
    } else {
        if (!strcmp(name, "wl_begin")) {
            if (!live || started) return -1;
            started = 1;
        }
        if (!started) return 0;
        if (!strcmp(name, "gia_irq_handler_entry") || !strcmp(name, "gia_irq_handler_exit")) {
            char *v = strstr(body, "virq="), *h = strstr(body, "hwirq=");
            if (!v || !h || !strstr(body, "3c272040") ||
                sscanf(v, "virq=%u", &irq) != 1 || !irq ||
                sscanf(h, "hwirq=%u", &hw) != 1 || hw != 410) return -1;
            snprintf(clean, sizeof(clean), "virq=%u", irq);
            body = clean;
        } else if (!strcmp(name, "irq_handler_entry")) {
            int end = 0;
            if (sscanf(body, "irq=%u name=%n", &irq, &end) != 1 || !end || !body[end])
                return -1;
            int ufs = !strcmp(body + end, "ufshcd");
            if (irq != leaf) {
                if (cpu || ufs) return -1;
                return observe(now, name, body);
            }
            if (!ufs) return -1;
            snprintf(clean, sizeof(clean), "irq=%u", irq);
            body = clean;
        } else {
            unsigned i = 0;
            while (events[i] && strcmp(events[i], name)) i++;
            if (!events[i] || *body != '(' || !(body = strchr(body, ')'))) return -1;
            body++;
            while (*body == ' ') body++;
            if (!numeric(body) || (!*body && strncmp(name, "wl_", 3))) return -1;
        }
        if (strcmp(name, "irq_handler_entry") && observe(now, name, body)) return -1;
        if (!strcmp(name, "wl_end")) {
            if (ended || *body || summary(clean, sizeof(clean))) return -1;
            body = clean;
        }
    }
    int n = snprintf(row, sizeof(row), "%u.%06u/%u %s %s|", sec, us, cpu, name, body);
    if (n <= 0 || (size_t)n >= sizeof(row)) return -1;
    if (used + n >= sizeof(batch) && flush(ended ? "tail" : "data")) return -1;
    memcpy(batch + used, row, n + 1);
    used += n;
    rows++;
    if (!started) return flush("live");
    // Commit the checked boundary in the same write as the final row.
    // The restart can beat even a 2 ms wait for more pipe activity.
    if (!strcmp(name, "wl_end")) {
        if (check_profile()) return -1;
        ended = 1;
        return flush("end");
    }
    if (ended) return !strcmp(name, "gia_irq_handler_exit") ? flush("tail") : 0;
    if (!strcmp(name, "uic_expired") ||
        (!strcmp(name, "uic_sent") && strstr(body, "arg1=0xd0850000")))
        return flush("data");
    return 0;
}

static int consume(const char *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (!buf[i] || partial == sizeof(line)-1) return -1;
        if (buf[i] == '\n') {
            line[partial] = 0;
            partial = 0;
            if (record(line)) return -1;
        } else line[partial++] = buf[i];
    }
    return 0;
}

#ifndef REPLAY
static int collect(void)
{
    struct pollfd pipe = { .fd = open("trace_pipe", O_RDONLY | O_NONBLOCK), .events = POLLIN };
    profile = open("../../kprobe_profile", O_RDONLY);
    int marker = open("trace_marker", O_WRONLY);
    if (profile < 0 || pipe.fd < 0 || marker < 0 || write(marker, "grizzly69", 9) != 9) return -1;
    close(marker);
    for (;;) {
        struct timespec now;
        if (clock_gettime(CLOCK_BOOTTIME, &now) || now.tv_sec >= 123 ||
            (!live && now.tv_sec >= 120)) return -1;
        int ready = poll(&pipe, 1, ended ? 2 : 20);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (pipe.revents & (POLLERR | POLLHUP | POLLNVAL))) return -1;
        if (!ready) {
            if (ended) return partial ? -1 : 0;
            continue;
        }
        char buf[4096];
        ssize_t n = read(pipe.fd, buf, sizeof(buf));
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0 || consume(buf, n)) return -1;
    }
}
#endif

static int read_trial(const char *path)
{
    char buf[33];
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    if (n != 32) return -1;
    buf[n] = 0;
    if (strspn(buf, "0123456789abcdef") != 32) return -1;
    memcpy(trial, buf, sizeof(trial));
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 || sscanf(argv[1], "%u", &leaf) != 1 || !leaf) return 1;
#ifdef REPLAY
    if (read_trial(".timer-armed")) return 1;
    profile = open("kprobe_profile", O_RDONLY);
    output = STDOUT_FILENO;
    char buf[37];
    ssize_t n;
    while ((n = read(STDIN_FILENO, buf, sizeof(buf))) > 0)
        if (consume(buf, n)) break;
    int bad = n || partial || !ended;
#else
    output = open("/dev/kmsg", O_WRONLY | O_NONBLOCK);
    if (output < 0) return 1;
    if (read_trial("/grizzly-composer/.timer-armed")) return 1;
    // Sample the kernel's existing reboot policy, never a hardware register.
    char mode[16];
    int fd = open("/sys/kernel/reboot/mode", O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, mode, sizeof(mode));
    if (fd >= 0) close(fd);
    dprintf(output, "<6>grizzly-reset: trial=%s pre_shutdown mode=%s\n", trial,
            n < 0 ? "unknown" : n == 5 && !memcmp(mode, "warm\n", 5) ? "warm" : "other");
    int bad = collect();
#endif
    // "end" is a transport boundary only. Check the event chain separately.
    if (bad) {
        flush("incomplete");
        return 1;
    }
    return used && flush("tail");
}

/* SPDX-License-Identifier: MIT */
/*
 * omamobile-bt-agent-c: native C11 BlueZ org.bluez.Agent1 pairing helper.
 *
 * Uses libsystemd sd-bus + sd-event with exact JSONL stdin/stdout wire
 * compatibility with omamobile-shell's BluetoothPanel.qml, explicit per-call
 * D-Bus timeouts, adapter Pairable window ownership with Busy retries, and
 * Bonded/Paired stale-bond repair detection.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>

#define BT_BLUEZ          "org.bluez"
#define BT_AGENT_PATH     "/org/omamobile/bluetooth/agent"
#define BT_AGENT_IFACE    "org.bluez.Agent1"
#define BT_AGENT_MGR      "org.bluez.AgentManager1"
#define BT_DEVICE_IFACE   "org.bluez.Device1"
#define BT_ADAPTER_IFACE  "org.bluez.Adapter1"
#define BT_PROPS_IFACE    "org.freedesktop.DBus.Properties"
#define BT_OBJMGR_IFACE   "org.freedesktop.DBus.ObjectManager"

/* Explicit per-call D-Bus timeouts (microseconds). */
#define BT_TIMEOUT_DEFAULT_USEC     (10ULL * 1000000ULL)
#define BT_TIMEOUT_DISCONNECT_USEC  (20ULL * 1000000ULL)
#define BT_TIMEOUT_CONNECT_USEC     (40ULL * 1000000ULL)
#define BT_TIMEOUT_PAIR_USEC        (90ULL * 1000000ULL)

#define BT_MAX_DEVICES    256
#define BT_MAX_PENDING    32
#define BT_MAX_ACCEPTED   64
#define BT_BUSY_MAX_TRIES 25
#define BT_BUSY_RETRY_US  (200ULL * 1000ULL)

/* ---------------------------------------------------------- pure helpers */

enum bt_req_kind {
    BT_REQ_NONE = 0,
    BT_REQ_PIN,
    BT_REQ_PASSKEY,
    BT_REQ_CONFIRM,
    BT_REQ_AUTHORIZE
};

enum bt_pairable_event {
    BT_PEVT_START = 0,
    BT_PEVT_REQUEST,
    BT_PEVT_CHANGED,
    BT_PEVT_EXIT
};

struct bt_plan_step {
    const char *prop; /* "PairableTimeout" or "Pairable" */
    bool is_bool;
    uint32_t u32_val;
    bool bool_val;
};

struct bt_cmd {
    char cmd[32];
    char address[64];
    bool has_id;
    int64_t id;
    bool has_accept;
    bool accept;
    bool has_on;
    bool on;
    bool has_value;
    char value[64];
};

static void bt_json_escape(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && w + 1 < dst_sz; p++) {
        const char *rep = NULL;
        char ubuf[8];
        switch (*p) {
        case '"':  rep = "\\\""; break;
        case '\\': rep = "\\\\"; break;
        case '\b': rep = "\\b";  break;
        case '\f': rep = "\\f";  break;
        case '\n': rep = "\\n";  break;
        case '\r': rep = "\\r";  break;
        case '\t': rep = "\\t";  break;
        default:
            if (*p < 0x20U) {
                snprintf(ubuf, sizeof(ubuf), "\\u%04x", (unsigned int)*p);
                rep = ubuf;
            }
            break;
        }
        if (rep) {
            size_t rlen = strlen(rep);
            if (w + rlen >= dst_sz)
                break;
            memcpy(dst + w, rep, rlen);
            w += rlen;
        } else {
            dst[w++] = (char)*p;
        }
    }
    dst[w] = '\0';
}

static bool bt_parse_args(int argc, char **argv, uint32_t *window_out) {
    *window_out = 0;
    if (argc <= 1)
        return true;
    if (argc == 3 && strcmp(argv[1], "--pairable-window") == 0) {
        const char *s = argv[2];
        if (!s || !*s)
            return false;
        for (const char *p = s; *p; p++) {
            if (!isdigit((unsigned char)*p))
                return false;
        }
        errno = 0;
        unsigned long v = strtoul(s, NULL, 10);
        if (errno != 0 || v == 0 || v > 3600UL)
            return false;
        *window_out = (uint32_t)v;
        return true;
    }
    return false;
}

static size_t bt_pairable_plan(uint32_t window, enum bt_pairable_event ev,
                               bool wanted, bool current,
                               struct bt_plan_step out[2]) {
    if (window == 0)
        return 0;

    switch (ev) {
    case BT_PEVT_START:
        out[0] = (struct bt_plan_step){ .prop = "PairableTimeout", .is_bool = false, .u32_val = window };
        out[1] = (struct bt_plan_step){ .prop = "Pairable", .is_bool = true, .bool_val = false };
        return 2;
    case BT_PEVT_REQUEST:
        if (wanted) {
            out[0] = (struct bt_plan_step){ .prop = "PairableTimeout", .is_bool = false, .u32_val = window };
            out[1] = (struct bt_plan_step){ .prop = "Pairable", .is_bool = true, .bool_val = true };
            return 2;
        }
        out[0] = (struct bt_plan_step){ .prop = "Pairable", .is_bool = true, .bool_val = false };
        return 1;
    case BT_PEVT_CHANGED:
        if (current && !wanted) {
            out[0] = (struct bt_plan_step){ .prop = "Pairable", .is_bool = true, .bool_val = false };
            return 1;
        }
        return 0;
    case BT_PEVT_EXIT:
        out[0] = (struct bt_plan_step){ .prop = "Pairable", .is_bool = true, .bool_val = false };
        return 1;
    }
    return 0;
}

static bool bt_validate_reply(enum bt_req_kind kind, bool has_value, const char *value,
                              char *pin_out, size_t pin_sz, uint32_t *passkey_out) {
    if (kind == BT_REQ_PIN) {
        if (!has_value || !value)
            return false;
        size_t len = strlen(value);
        if (len < 1U || len > 16U)
            return false;
        if (pin_out && pin_sz > 0)
            snprintf(pin_out, pin_sz, "%s", value);
        return true;
    }
    if (kind == BT_REQ_PASSKEY) {
        if (!has_value || !value)
            return false;
        size_t len = strlen(value);
        if (len < 1U || len > 6U)
            return false;
        for (size_t i = 0; i < len; i++) {
            if (!isdigit((unsigned char)value[i]))
                return false;
        }
        unsigned long v = strtoul(value, NULL, 10);
        if (v > 999999UL)
            return false;
        if (passkey_out)
            *passkey_out = (uint32_t)v;
        return true;
    }
    return kind == BT_REQ_CONFIRM || kind == BT_REQ_AUTHORIZE;
}

static bool bt_is_stale_bond(bool has_paired, bool paired, bool has_bonded, bool bonded) {
    return has_paired && has_bonded && (paired != bonded);
}

static bool bt_should_repair_on_error(bool has_paired, bool paired,
                                      bool has_bonded, bool bonded,
                                      const char *err_name) {
    if (bt_is_stale_bond(has_paired, paired, has_bonded, bonded))
        return true;
    if (!err_name)
        return false;
    if (has_bonded && !bonded &&
        (strstr(err_name, "AuthenticationFailed") != NULL ||
         strstr(err_name, "AuthenticationRejected") != NULL ||
         strstr(err_name, "AlreadyExists") != NULL))
        return true;
    return false;
}

/* Minimal strict JSON object parser for stdin commands. */
static const char *bt_js_ws(const char *p) {
    while (*p && isspace((unsigned char)*p))
        p++;
    return p;
}

static const char *bt_js_str(const char *p, char *out, size_t out_sz) {
    if (*p != '"')
        return NULL;
    p++;
    size_t w = 0;
    while (*p && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        if (c < 0x20U)
            return NULL;
        if (c == '\\') {
            if (!*p)
                return NULL;
            char e = *p++;
            switch (e) {
            case '"': case '\\': case '/': c = (unsigned char)e; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            default:  c = (unsigned char)e; break;
            }
        }
        if (out && w + 1 < out_sz)
            out[w++] = (char)c;
    }
    if (*p != '"')
        return NULL;
    if (out && out_sz > 0)
        out[w] = '\0';
    return p + 1;
}

static const char *bt_js_skip(const char *p) {
    p = bt_js_ws(p);
    if (*p == '"')
        return bt_js_str(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        bool in_s = false, esc = false;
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
    const char *start = p;
    while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p))
        p++;
    return (p > start) ? p : NULL;
}

static bool bt_parse_command(const char *line, struct bt_cmd *out) {
    if (!line || !out)
        return false;
    memset(out, 0, sizeof(*out));
    const char *p = bt_js_ws(line);
    if (*p != '{')
        return false;
    p++;

    bool has_cmd = false;
    bool expect_comma = false;
    for (;;) {
        p = bt_js_ws(p);
        if (*p == '}') {
            p = bt_js_ws(p + 1);
            return has_cmd && (*p == '\0');
        }
        if (expect_comma) {
            if (*p != ',')
                return false;
            p = bt_js_ws(p + 1);
        }
        char key[64];
        p = bt_js_str(p, key, sizeof(key));
        if (!p)
            return false;
        p = bt_js_ws(p);
        if (*p != ':')
            return false;
        p = bt_js_ws(p + 1);

        if (strcmp(key, "cmd") == 0) {
            if (*p != '"')
                return false;
            p = bt_js_str(p, out->cmd, sizeof(out->cmd));
            if (!p)
                return false;
            has_cmd = true;
        } else if (strcmp(key, "address") == 0 && *p == '"') {
            p = bt_js_str(p, out->address, sizeof(out->address));
            if (!p)
                return false;
        } else if (strcmp(key, "id") == 0 && (*p == '-' || isdigit((unsigned char)*p))) {
            char *end = NULL;
            errno = 0;
            long long v = strtoll(p, &end, 10);
            if (errno != 0 || end == p)
                return false;
            out->id = (int64_t)v;
            out->has_id = true;
            p = end;
        } else if (strcmp(key, "accept") == 0 &&
                   (strncmp(p, "true", 4) == 0 || strncmp(p, "false", 5) == 0)) {
            if (strncmp(p, "true", 4) == 0) {
                out->accept = true;
                p += 4;
            } else {
                out->accept = false;
                p += 5;
            }
            out->has_accept = true;
        } else if (strcmp(key, "on") == 0 &&
                   (strncmp(p, "true", 4) == 0 || strncmp(p, "false", 5) == 0)) {
            if (strncmp(p, "true", 4) == 0) {
                out->on = true;
                p += 4;
            } else {
                out->on = false;
                p += 5;
            }
            out->has_on = true;
        } else if (strcmp(key, "value") == 0) {
            if (*p == '"') {
                p = bt_js_str(p, out->value, sizeof(out->value));
                if (!p)
                    return false;
                out->has_value = true;
            } else if (strncmp(p, "null", 4) == 0) {
                out->has_value = false;
                p += 4;
            } else if (*p == '-' || isdigit((unsigned char)*p)) {
                const char *start = p;
                if (*p == '-') p++;
                while (isdigit((unsigned char)*p)) p++;
                size_t len = (size_t)(p - start);
                if (len >= sizeof(out->value))
                    len = sizeof(out->value) - 1U;
                memcpy(out->value, start, len);
                out->value[len] = '\0';
                out->has_value = true;
            } else {
                p = bt_js_skip(p);
                if (!p)
                    return false;
            }
        } else {
            p = bt_js_skip(p);
            if (!p)
                return false;
        }
        expect_comma = true;
    }
}

static void bt_format_device_event(char *buf, size_t sz, const char *address,
                                   bool has_rssi, int16_t rssi,
                                   bool has_appearance, uint16_t appearance,
                                   bool has_class, uint32_t dev_class) {
    char esc_addr[128];
    char rssi_s[32], app_s[32], cls_s[32];
    bt_json_escape(address ? address : "", esc_addr, sizeof(esc_addr));
    if (has_rssi) snprintf(rssi_s, sizeof(rssi_s), "%d", (int)rssi);
    else snprintf(rssi_s, sizeof(rssi_s), "null");
    if (has_appearance) snprintf(app_s, sizeof(app_s), "%u", (unsigned int)appearance);
    else snprintf(app_s, sizeof(app_s), "null");
    if (has_class) snprintf(cls_s, sizeof(cls_s), "%u", (unsigned int)dev_class);
    else snprintf(cls_s, sizeof(cls_s), "null");

    snprintf(buf, sz,
             "{\"event\": \"device\", \"address\": \"%s\", \"rssi\": %s, \"appearance\": %s, \"class\": %s}",
             esc_addr, rssi_s, app_s, cls_s);
}

static void bt_format_error_result(char *buf, size_t sz,
                                   const char *op, const char *address,
                                   const char *stage, const char *err_name,
                                   const char *err_msg) {
    char e_op[64], e_addr[128], e_stage[64], e_name[256], e_msg[512];
    bt_json_escape(op ? op : "", e_op, sizeof(e_op));
    bt_json_escape(address ? address : "", e_addr, sizeof(e_addr));
    bt_json_escape(stage ? stage : "", e_stage, sizeof(e_stage));
    bt_json_escape(err_name ? err_name : "", e_name, sizeof(e_name));
    bt_json_escape(err_msg ? err_msg : "", e_msg, sizeof(e_msg));

    int n = snprintf(buf, sz,
                     "{\"event\": \"result\", \"op\": \"%s\", \"address\": \"%s\", \"ok\": false, "
                     "\"stage\": \"%s\", \"error\": \"%s\", \"message\": \"%s\"}",
                     e_op, e_addr, e_stage, e_name, e_msg);
    if (n < 0 || (size_t)n >= sz) {
        if (sz > 0)
            buf[sz - 1U] = '\0';
    }
}

static bool bt_address_from_removed_path(const char *path, char *out, size_t out_sz) {
    if (!path)
        return false;
    const char *slash = strrchr(path, '/');
    const char *tail = slash ? (slash + 1) : path;
    if (strncmp(tail, "dev_", 4) != 0)
        return false;
    const char *src = tail + 4;
    size_t w = 0;
    while (*src && w + 1 < out_sz) {
        out[w++] = (*src == '_') ? ':' : *src;
        src++;
    }
    out[w] = '\0';
    return w > 0;
}

#ifndef BT_AGENT_UNIT_TEST

/* ----------------------------------------------------------- D-Bus runtime */

struct bt_device {
    bool used;
    char path[192];
    char address[32];
    bool has_rssi;
    int16_t rssi;
    bool has_appearance;
    uint16_t appearance;
    bool has_class;
    uint32_t dev_class;
    bool has_paired;
    bool paired;
    bool has_bonded;
    bool bonded;
    bool has_trusted;
    bool trusted;
};

struct bt_pending_req {
    bool used;
    int64_t id;
    enum bt_req_kind kind;
    sd_bus_message *call;
    char device_path[192];
};

struct bt_app {
    sd_bus *bus;
    sd_event *ev;
    sd_bus_slot *vtable_slot;
    sd_bus_slot *props_slot;
    sd_bus_slot *added_slot;
    sd_bus_slot *removed_slot;
    sd_event_source *stdin_src;
    sd_event_source *disc_timer;

    char adapter_path[192];
    uint32_t pairable_window;
    bool pairable_wanted;
    bool has_target_pairable;
    bool target_pairable;
    bool has_target_timeout;
    uint32_t target_timeout;

    bool discovery_wanted;
    bool discovery_running;

    int64_t next_id;
    struct bt_device devices[BT_MAX_DEVICES];
    struct bt_pending_req pending[BT_MAX_PENDING];
    char accepted[BT_MAX_ACCEPTED][192];
    size_t n_accepted;

    char stdin_buf[16384];
    size_t stdin_len;
};

static void bt_emit_raw(const char *json_line) {
    fputs(json_line, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

static void bt_emit_error(const char *message) {
    char esc[512], line[640];
    bt_json_escape(message ? message : "unknown error", esc, sizeof(esc));
    snprintf(line, sizeof(line), "{\"event\": \"error\", \"message\": \"%s\"}", esc);
    bt_emit_raw(line);
}

static void bt_emit_ok_result(const char *op, const char *address, const char *stage) {
    char e_op[64], e_addr[128], e_stage[64], line[512];
    bt_json_escape(op, e_op, sizeof(e_op));
    bt_json_escape(address, e_addr, sizeof(e_addr));
    bt_json_escape(stage, e_stage, sizeof(e_stage));
    snprintf(line, sizeof(line),
             "{\"event\": \"result\", \"op\": \"%s\", \"address\": \"%s\", \"ok\": true, \"stage\": \"%s\"}",
             e_op, e_addr, e_stage);
    bt_emit_raw(line);
}

static void bt_emit_stale_bond(const char *address, bool paired, bool bonded) {
    char e_addr[128], line[320];
    bt_json_escape(address ? address : "", e_addr, sizeof(e_addr));
    snprintf(line, sizeof(line),
             "{\"event\": \"stale-bond\", \"address\": \"%s\", \"paired\": %s, \"bonded\": %s}",
             e_addr, paired ? "true" : "false", bonded ? "true" : "false");
    bt_emit_raw(line);
}

static struct bt_device *bt_find_device_by_path(struct bt_app *app, const char *path, bool create) {
    struct bt_device *free_slot = NULL;
    for (size_t i = 0; i < BT_MAX_DEVICES; i++) {
        if (app->devices[i].used && strcmp(app->devices[i].path, path) == 0)
            return &app->devices[i];
        if (!app->devices[i].used && !free_slot)
            free_slot = &app->devices[i];
    }
    if (create && free_slot) {
        memset(free_slot, 0, sizeof(*free_slot));
        free_slot->used = true;
        snprintf(free_slot->path, sizeof(free_slot->path), "%s", path);
        return free_slot;
    }
    return NULL;
}

static struct bt_device *bt_find_device_by_addr(struct bt_app *app, const char *address) {
    if (!address || !*address)
        return NULL;
    for (size_t i = 0; i < BT_MAX_DEVICES; i++) {
        if (app->devices[i].used && strcasecmp(app->devices[i].address, address) == 0)
            return &app->devices[i];
    }
    return NULL;
}

static bool bt_is_accepted(const struct bt_app *app, const char *path) {
    for (size_t i = 0; i < app->n_accepted; i++) {
        if (strcmp(app->accepted[i], path) == 0)
            return true;
    }
    return false;
}

static void bt_add_accepted(struct bt_app *app, const char *path) {
    if (bt_is_accepted(app, path) || app->n_accepted >= BT_MAX_ACCEPTED)
        return;
    snprintf(app->accepted[app->n_accepted], sizeof(app->accepted[0]), "%s", path);
    app->n_accepted++;
}

static void bt_remove_accepted(struct bt_app *app, const char *path) {
    for (size_t i = 0; i < app->n_accepted; i++) {
        if (strcmp(app->accepted[i], path) == 0) {
            if (i + 1 < app->n_accepted)
                memmove(&app->accepted[i], &app->accepted[i + 1],
                        (app->n_accepted - i - 1U) * sizeof(app->accepted[0]));
            app->n_accepted--;
            return;
        }
    }
}

static bool bt_get_device_bool_prop(struct bt_app *app, const char *path,
                                    const char *prop, bool *out) {
    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, path, BT_PROPS_IFACE, "Get") < 0)
        goto done;
    if (sd_bus_message_append(m, "ss", BT_DEVICE_IFACE, prop) < 0)
        goto done;
    if (sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply) < 0)
        goto done;
    if (sd_bus_message_enter_container(reply, 'v', "b") < 0)
        goto done;
    int b = 0;
    if (sd_bus_message_read_basic(reply, 'b', &b) < 0)
        goto done;
    *out = (b != 0);
    ok = true;
done:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

static void bt_get_device_address(struct bt_app *app, const char *path, char *out, size_t out_sz) {
    struct bt_device *dev = bt_find_device_by_path(app, path, false);
    if (dev && dev->address[0]) {
        snprintf(out, out_sz, "%s", dev->address);
        return;
    }
    out[0] = '\0';
    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, path, BT_PROPS_IFACE, "Get") < 0)
        goto done;
    if (sd_bus_message_append(m, "ss", BT_DEVICE_IFACE, "Address") < 0)
        goto done;
    if (sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply) < 0)
        goto done;
    if (sd_bus_message_enter_container(reply, 'v', "s") < 0)
        goto done;
    const char *s = NULL;
    if (sd_bus_message_read_basic(reply, 's', &s) >= 0 && s)
        snprintf(out, out_sz, "%s", s);
done:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
}

static bool bt_set_device_flag(struct bt_app *app, const char *path, const char *prop, bool on) {
    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, path, BT_PROPS_IFACE, "Set") < 0)
        goto done;
    if (sd_bus_message_append(m, "ssv", BT_DEVICE_IFACE, prop, "b", on ? 1 : 0) < 0)
        goto done;
    if (sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply) >= 0)
        ok = true;
done:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

static bool bt_remove_device(struct bt_app *app, const char *device_path) {
    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, app->adapter_path,
                                       BT_ADAPTER_IFACE, "RemoveDevice") < 0)
        goto done;
    if (sd_bus_message_append(m, "o", device_path) < 0)
        goto done;
    if (sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply) >= 0)
        ok = true;
done:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

static void bt_trust_accepted(struct bt_app *app, const char *path) {
    bt_remove_accepted(app, path);
    (void)bt_set_device_flag(app, path, "Trusted", true);
}

/* ------------------------------------------- Pairable with Busy retry */

struct bt_set_adapter_ctx {
    struct bt_app *app;
    struct bt_plan_step step;
    int tries;
};

static void bt_set_adapter_async(struct bt_app *app, struct bt_plan_step step, int tries);

static int bt_on_adapter_retry_timer(sd_event_source *s, uint64_t usec, void *userdata) {
    (void)usec;
    struct bt_set_adapter_ctx *ctx = (struct bt_set_adapter_ctx *)userdata;
    sd_event_source_unref(s);
    bt_set_adapter_async(ctx->app, ctx->step, ctx->tries);
    free(ctx);
    return 0;
}

static bool bt_target_matches(const struct bt_app *app, const struct bt_plan_step *step) {
    if (step->is_bool)
        return app->has_target_pairable && app->target_pairable == step->bool_val;
    return app->has_target_timeout && app->target_timeout == step->u32_val;
}

static int bt_on_set_adapter_reply(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_set_adapter_ctx *ctx = (struct bt_set_adapter_ctx *)userdata;
    const sd_bus_error *err = sd_bus_message_get_error(m);
    if (err && err->name && strstr(err->name, "Busy") != NULL &&
        ctx->tries < BT_BUSY_MAX_TRIES && bt_target_matches(ctx->app, &ctx->step)) {
        ctx->tries++;
        if (sd_event_add_time_relative(ctx->app->ev, NULL, CLOCK_MONOTONIC,
                                       BT_BUSY_RETRY_US, 10000ULL,
                                       bt_on_adapter_retry_timer, ctx) >= 0) {
            return 0; /* ctx owned by timer */
        }
    }
    free(ctx);
    return 0;
}

static void bt_set_adapter_async(struct bt_app *app, struct bt_plan_step step, int tries) {
    if (step.is_bool) {
        app->has_target_pairable = true;
        app->target_pairable = step.bool_val;
    } else {
        app->has_target_timeout = true;
        app->target_timeout = step.u32_val;
    }

    sd_bus_message *m = NULL;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, app->adapter_path,
                                       BT_PROPS_IFACE, "Set") < 0)
        return;

    int r;
    if (step.is_bool)
        r = sd_bus_message_append(m, "ssv", BT_ADAPTER_IFACE, step.prop, "b", step.bool_val ? 1 : 0);
    else
        r = sd_bus_message_append(m, "ssv", BT_ADAPTER_IFACE, step.prop, "u", step.u32_val);
    if (r < 0) {
        sd_bus_message_unref(m);
        return;
    }

    struct bt_set_adapter_ctx *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        sd_bus_message_unref(m);
        return;
    }
    ctx->app = app;
    ctx->step = step;
    ctx->tries = tries;

    if (sd_bus_call_async(app->bus, NULL, m, bt_on_set_adapter_reply, ctx, BT_TIMEOUT_DEFAULT_USEC) < 0)
        free(ctx);
    sd_bus_message_unref(m);
}

static void bt_run_pairable_plan(struct bt_app *app, enum bt_pairable_event ev, bool current) {
    struct bt_plan_step steps[2];
    size_t n = bt_pairable_plan(app->pairable_window, ev, app->pairable_wanted, current, steps);
    for (size_t i = 0; i < n; i++)
        bt_set_adapter_async(app, steps[i], 0);
}

/* ------------------------------------------- Discovery session */

static int bt_on_start_discovery_reply(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const sd_bus_error *err = sd_bus_message_get_error(m);
    if (!err || (err->name && strstr(err->name, "InProgress") != NULL))
        app->discovery_running = true;
    return 0;
}

static void bt_start_discovery(struct bt_app *app) {
    if (!app->discovery_wanted || app->discovery_running)
        return;
    sd_bus_message *m = NULL;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, app->adapter_path,
                                       BT_ADAPTER_IFACE, "StartDiscovery") < 0)
        return;
    (void)sd_bus_call_async(app->bus, NULL, m, bt_on_start_discovery_reply, app, BT_TIMEOUT_DEFAULT_USEC);
    sd_bus_message_unref(m);
}

static void bt_stop_discovery(struct bt_app *app) {
    app->discovery_wanted = false;
    if (!app->discovery_running)
        return;
    app->discovery_running = false;
    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, app->adapter_path,
                                       BT_ADAPTER_IFACE, "StopDiscovery") >= 0) {
        (void)sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply);
    }
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
}

static int bt_on_disc_timer(sd_event_source *s, uint64_t usec, void *userdata) {
    struct bt_app *app = (struct bt_app *)userdata;
    bt_start_discovery(app);
    (void)sd_event_source_set_time(s, usec + 2000000ULL);
    (void)sd_event_source_set_enabled(s, SD_EVENT_ONESHOT);
    return 0;
}

/* ------------------------------------------- Agent1 D-Bus vtable */

static int bt_store_pending(struct bt_app *app, enum bt_req_kind kind,
                            const char *device_path, sd_bus_message *m, int64_t *id_out) {
    for (size_t i = 0; i < BT_MAX_PENDING; i++) {
        if (!app->pending[i].used) {
            app->pending[i].used = true;
            app->pending[i].id = app->next_id++;
            app->pending[i].kind = kind;
            app->pending[i].call = sd_bus_message_ref(m);
            snprintf(app->pending[i].device_path, sizeof(app->pending[i].device_path), "%s", device_path);
            *id_out = app->pending[i].id;
            return 0;
        }
    }
    return -ENOSPC;
}

static int bt_agent_release(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)userdata;
    (void)ret_error;
    return sd_bus_reply_method_return(m, "");
}

static int bt_agent_request_pin(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *device = NULL;
    if (sd_bus_message_read(m, "o", &device) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Bad arguments");

    int64_t id = 0;
    if (bt_store_pending(app, BT_REQ_PIN, device, m, &id) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Too many pending requests");

    char addr[64], esc[128], line[320];
    bt_get_device_address(app, device, addr, sizeof(addr));
    bt_json_escape(addr, esc, sizeof(esc));
    snprintf(line, sizeof(line),
             "{\"event\": \"request\", \"id\": %lld, \"type\": \"pin\", \"address\": \"%s\"}",
             (long long)id, esc);
    bt_emit_raw(line);
    return 1;
}

static int bt_agent_display_pin(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *device = NULL, *pin = NULL;
    if (sd_bus_message_read(m, "os", &device, &pin) < 0)
        return sd_bus_reply_method_return(m, "");

    char addr[64], e_addr[128], e_pin[64], line[384];
    bt_get_device_address(app, device, addr, sizeof(addr));
    bt_json_escape(addr, e_addr, sizeof(e_addr));
    bt_json_escape(pin, e_pin, sizeof(e_pin));
    snprintf(line, sizeof(line),
             "{\"event\": \"request\", \"id\": 0, \"type\": \"display-pin\", \"address\": \"%s\", \"pin\": \"%s\"}",
             e_addr, e_pin);
    bt_emit_raw(line);
    return sd_bus_reply_method_return(m, "");
}

static int bt_agent_request_passkey(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *device = NULL;
    if (sd_bus_message_read(m, "o", &device) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Bad arguments");

    int64_t id = 0;
    if (bt_store_pending(app, BT_REQ_PASSKEY, device, m, &id) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Too many pending requests");

    char addr[64], esc[128], line[320];
    bt_get_device_address(app, device, addr, sizeof(addr));
    bt_json_escape(addr, esc, sizeof(esc));
    snprintf(line, sizeof(line),
             "{\"event\": \"request\", \"id\": %lld, \"type\": \"passkey\", \"address\": \"%s\"}",
             (long long)id, esc);
    bt_emit_raw(line);
    return 1;
}

static int bt_agent_display_passkey(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *device = NULL;
    uint32_t passkey = 0;
    uint16_t entered = 0;
    if (sd_bus_message_read(m, "ouq", &device, &passkey, &entered) < 0)
        return sd_bus_reply_method_return(m, "");

    char addr[64], e_addr[128], line[384];
    bt_get_device_address(app, device, addr, sizeof(addr));
    bt_json_escape(addr, e_addr, sizeof(e_addr));
    snprintf(line, sizeof(line),
             "{\"event\": \"request\", \"id\": 0, \"type\": \"display-passkey\", \"address\": \"%s\", "
             "\"passkey\": %u, \"entered\": %u}",
             e_addr, (unsigned int)passkey, (unsigned int)entered);
    bt_emit_raw(line);
    return sd_bus_reply_method_return(m, "");
}

static int bt_agent_request_confirm(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *device = NULL;
    uint32_t passkey = 0;
    if (sd_bus_message_read(m, "ou", &device, &passkey) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Bad arguments");

    int64_t id = 0;
    if (bt_store_pending(app, BT_REQ_CONFIRM, device, m, &id) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Too many pending requests");

    char addr[64], esc[128], line[384];
    bt_get_device_address(app, device, addr, sizeof(addr));
    bt_json_escape(addr, esc, sizeof(esc));
    snprintf(line, sizeof(line),
             "{\"event\": \"request\", \"id\": %lld, \"type\": \"confirm\", \"address\": \"%s\", \"passkey\": %u}",
             (long long)id, esc, (unsigned int)passkey);
    bt_emit_raw(line);
    return 1;
}

static int bt_agent_request_auth(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *device = NULL;
    if (sd_bus_message_read(m, "o", &device) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Bad arguments");

    int64_t id = 0;
    if (bt_store_pending(app, BT_REQ_AUTHORIZE, device, m, &id) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Too many pending requests");

    char addr[64], esc[128], line[320];
    bt_get_device_address(app, device, addr, sizeof(addr));
    bt_json_escape(addr, esc, sizeof(esc));
    snprintf(line, sizeof(line),
             "{\"event\": \"request\", \"id\": %lld, \"type\": \"authorize\", \"address\": \"%s\"}",
             (long long)id, esc);
    bt_emit_raw(line);
    return 1;
}

static int bt_agent_authorize_service(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *device = NULL, *uuid = NULL;
    if (sd_bus_message_read(m, "os", &device, &uuid) < 0)
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Not paired");

    bool trusted = false;
    if (bt_get_device_bool_prop(app, device, "Trusted", &trusted) && trusted)
        return sd_bus_reply_method_return(m, "");

    if (bt_is_accepted(app, device)) {
        bool paired = false, bonded = false;
        bool ok_p = bt_get_device_bool_prop(app, device, "Paired", &paired);
        bool ok_b = bt_get_device_bool_prop(app, device, "Bonded", &bonded);
        if ((ok_p && paired) || (ok_b && bonded)) {
            bt_trust_accepted(app, device);
            return sd_bus_reply_method_return(m, "");
        }
    }

    return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Not paired");
}

static int bt_agent_cancel(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    for (size_t i = 0; i < BT_MAX_PENDING; i++) {
        if (app->pending[i].used) {
            (void)sd_bus_reply_method_errorf(app->pending[i].call, "org.bluez.Error.Canceled", "Canceled");
            sd_bus_message_unref(app->pending[i].call);
            app->pending[i].call = NULL;
            app->pending[i].used = false;
        }
    }
    bt_emit_raw("{\"event\": \"cancel\"}");
    return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable g_bt_agent_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", bt_agent_release, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPinCode", "o", "s", bt_agent_request_pin, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPinCode", "os", "", bt_agent_display_pin, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPasskey", "o", "u", bt_agent_request_passkey, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", bt_agent_display_passkey, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", bt_agent_request_confirm, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestAuthorization", "o", "", bt_agent_request_auth, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AuthorizeService", "os", "", bt_agent_authorize_service, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "", "", bt_agent_cancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

/* ------------------------------------------- ObjectManager & Properties */

static bool bt_read_device_props_dict(sd_bus_message *m, struct bt_device *dev, bool *extras_changed) {
    if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
        return false;

    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const char *key = NULL;
        if (sd_bus_message_read_basic(m, 's', &key) < 0)
            break;

        const char *contents = NULL;
        char type = 0;
        if (sd_bus_message_peek_type(m, &type, &contents) < 0 || type != 'v') {
            (void)sd_bus_message_skip(m, "v");
            (void)sd_bus_message_exit_container(m);
            continue;
        }

        if (strcmp(key, "Address") == 0 && strcmp(contents, "s") == 0) {
            const char *val = NULL;
            if (sd_bus_message_enter_container(m, 'v', "s") >= 0) {
                if (sd_bus_message_read_basic(m, 's', &val) >= 0 && val)
                    snprintf(dev->address, sizeof(dev->address), "%s", val);
                (void)sd_bus_message_exit_container(m);
            }
        } else if (strcmp(key, "RSSI") == 0 && strcmp(contents, "n") == 0) {
            int16_t v = 0;
            if (sd_bus_message_enter_container(m, 'v', "n") >= 0) {
                if (sd_bus_message_read_basic(m, 'n', &v) >= 0) {
                    dev->has_rssi = true;
                    dev->rssi = v;
                    if (extras_changed) *extras_changed = true;
                }
                (void)sd_bus_message_exit_container(m);
            }
        } else if (strcmp(key, "Appearance") == 0 && strcmp(contents, "q") == 0) {
            uint16_t v = 0;
            if (sd_bus_message_enter_container(m, 'v', "q") >= 0) {
                if (sd_bus_message_read_basic(m, 'q', &v) >= 0) {
                    dev->has_appearance = true;
                    dev->appearance = v;
                    if (extras_changed) *extras_changed = true;
                }
                (void)sd_bus_message_exit_container(m);
            }
        } else if (strcmp(key, "Class") == 0 && strcmp(contents, "u") == 0) {
            uint32_t v = 0;
            if (sd_bus_message_enter_container(m, 'v', "u") >= 0) {
                if (sd_bus_message_read_basic(m, 'u', &v) >= 0) {
                    dev->has_class = true;
                    dev->dev_class = v;
                    if (extras_changed) *extras_changed = true;
                }
                (void)sd_bus_message_exit_container(m);
            }
        } else if (strcmp(key, "Paired") == 0 && strcmp(contents, "b") == 0) {
            int v = 0;
            if (sd_bus_message_enter_container(m, 'v', "b") >= 0) {
                if (sd_bus_message_read_basic(m, 'b', &v) >= 0) {
                    dev->has_paired = true;
                    dev->paired = (v != 0);
                }
                (void)sd_bus_message_exit_container(m);
            }
        } else if (strcmp(key, "Bonded") == 0 && strcmp(contents, "b") == 0) {
            int v = 0;
            if (sd_bus_message_enter_container(m, 'v', "b") >= 0) {
                if (sd_bus_message_read_basic(m, 'b', &v) >= 0) {
                    dev->has_bonded = true;
                    dev->bonded = (v != 0);
                }
                (void)sd_bus_message_exit_container(m);
            }
        } else if (strcmp(key, "Trusted") == 0 && strcmp(contents, "b") == 0) {
            int v = 0;
            if (sd_bus_message_enter_container(m, 'v', "b") >= 0) {
                if (sd_bus_message_read_basic(m, 'b', &v) >= 0) {
                    dev->has_trusted = true;
                    dev->trusted = (v != 0);
                }
                (void)sd_bus_message_exit_container(m);
            }
        } else {
            (void)sd_bus_message_skip(m, "v");
        }
        (void)sd_bus_message_exit_container(m);
    }

    (void)sd_bus_message_exit_container(m);
    return true;
}

static void bt_emit_device(const struct bt_device *dev) {
    char line[320];
    bt_format_device_event(line, sizeof(line), dev->address,
                           dev->has_rssi, dev->rssi,
                           dev->has_appearance, dev->appearance,
                           dev->has_class, dev->dev_class);
    bt_emit_raw(line);
}

static bool bt_scan_managed_objects(struct bt_app *app, bool find_adapter_only) {
    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    bool ok = false;

    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, "/", BT_OBJMGR_IFACE, "GetManagedObjects") < 0)
        goto done;
    if (sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply) < 0)
        goto done;
    if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") < 0)
        goto done;

    while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
        const char *path = NULL;
        if (sd_bus_message_read_basic(reply, 'o', &path) < 0)
            break;
        if (sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") < 0)
            break;

        while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
            const char *iface = NULL;
            if (sd_bus_message_read_basic(reply, 's', &iface) < 0)
                break;

            if (find_adapter_only && strcmp(iface, BT_ADAPTER_IFACE) == 0 && !app->adapter_path[0]) {
                snprintf(app->adapter_path, sizeof(app->adapter_path), "%s", path);
                (void)sd_bus_message_skip(reply, "a{sv}");
            } else if (!find_adapter_only && strcmp(iface, BT_DEVICE_IFACE) == 0 &&
                       app->adapter_path[0] &&
                       strncmp(path, app->adapter_path, strlen(app->adapter_path)) == 0 &&
                       path[strlen(app->adapter_path)] == '/') {
                struct bt_device *dev = bt_find_device_by_path(app, path, true);
                if (dev) {
                    (void)bt_read_device_props_dict(reply, dev, NULL);
                    bt_emit_device(dev);
                } else {
                    (void)sd_bus_message_skip(reply, "a{sv}");
                }
            } else {
                (void)sd_bus_message_skip(reply, "a{sv}");
            }
            (void)sd_bus_message_exit_container(reply);
        }
        (void)sd_bus_message_exit_container(reply);
        (void)sd_bus_message_exit_container(reply);
    }
    (void)sd_bus_message_exit_container(reply);
    ok = true;

done:
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return ok;
}

static int bt_on_props_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *path = sd_bus_message_get_path(m);
    const char *iface = NULL;
    if (!path || sd_bus_message_read_basic(m, 's', &iface) < 0 || !iface)
        return 0;

    if (strcmp(iface, BT_ADAPTER_IFACE) == 0) {
        if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
            return 0;
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            const char *key = NULL;
            if (sd_bus_message_read_basic(m, 's', &key) < 0)
                break;
            const char *contents = NULL;
            char type = 0;
            if (sd_bus_message_peek_type(m, &type, &contents) >= 0 && type == 'v' && strcmp(contents, "b") == 0) {
                int v = 0;
                if (sd_bus_message_enter_container(m, 'v', "b") >= 0) {
                    if (sd_bus_message_read_basic(m, 'b', &v) >= 0) {
                        if (strcmp(key, "Discovering") == 0 && !v)
                            app->discovery_running = false;
                        if (strcmp(key, "Pairable") == 0 && strcmp(path, app->adapter_path) == 0)
                            bt_run_pairable_plan(app, BT_PEVT_CHANGED, v != 0);
                    }
                    (void)sd_bus_message_exit_container(m);
                }
            } else {
                (void)sd_bus_message_skip(m, "v");
            }
            (void)sd_bus_message_exit_container(m);
        }
        (void)sd_bus_message_exit_container(m);
        return 0;
    }

    if (strcmp(iface, BT_DEVICE_IFACE) == 0) {
        struct bt_device *dev = bt_find_device_by_path(app, path, false);
        struct bt_device tmp;
        bool tracked = (dev != NULL);
        if (!dev) {
            memset(&tmp, 0, sizeof(tmp));
            snprintf(tmp.path, sizeof(tmp.path), "%s", path);
            dev = &tmp;
        }
        bool extras_changed = false;
        (void)bt_read_device_props_dict(m, dev, &extras_changed);

        if (bt_is_accepted(app, path) &&
            ((dev->has_paired && dev->paired) || (dev->has_bonded && dev->bonded))) {
            bt_trust_accepted(app, path);
        }
        if (tracked && extras_changed)
            bt_emit_device(dev);
    }

    return 0;
}

static int bt_on_interfaces_added(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *path = NULL;
    if (sd_bus_message_read_basic(m, 'o', &path) < 0 || !path)
        return 0;

    size_t alen = strlen(app->adapter_path);
    if (strncmp(path, app->adapter_path, alen) != 0 || path[alen] != '/')
        return 0;

    if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") < 0)
        return 0;
    while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
        const char *iface = NULL;
        if (sd_bus_message_read_basic(m, 's', &iface) < 0)
            break;
        if (strcmp(iface, BT_DEVICE_IFACE) == 0) {
            struct bt_device *dev = bt_find_device_by_path(app, path, true);
            if (dev) {
                (void)bt_read_device_props_dict(m, dev, NULL);
                bt_emit_device(dev);
            } else {
                (void)sd_bus_message_skip(m, "a{sv}");
            }
        } else {
            (void)sd_bus_message_skip(m, "a{sv}");
        }
        (void)sd_bus_message_exit_container(m);
    }
    (void)sd_bus_message_exit_container(m);
    return 0;
}

static int bt_on_interfaces_removed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_app *app = (struct bt_app *)userdata;
    const char *path = NULL;
    if (sd_bus_message_read_basic(m, 'o', &path) < 0 || !path)
        return 0;

    struct bt_device *dev = bt_find_device_by_path(app, path, false);
    if (dev)
        dev->used = false;
    bt_remove_accepted(app, path);

    bool had_device_iface = false;
    if (sd_bus_message_enter_container(m, 'a', "s") >= 0) {
        const char *iface = NULL;
        while (sd_bus_message_read_basic(m, 's', &iface) > 0) {
            if (iface && strcmp(iface, BT_DEVICE_IFACE) == 0)
                had_device_iface = true;
        }
        (void)sd_bus_message_exit_container(m);
    }

    if (had_device_iface) {
        char addr[64];
        if (bt_address_from_removed_path(path, addr, sizeof(addr))) {
            char esc[128], line[256];
            bt_json_escape(addr, esc, sizeof(esc));
            snprintf(line, sizeof(line), "{\"event\": \"removed\", \"address\": \"%s\"}", esc);
            bt_emit_raw(line);
        }
    }
    return 0;
}

/* ------------------------------------------- Async device operations */

struct bt_op_ctx {
    struct bt_app *app;
    char op[32];
    char stage[32];
    char address[64];
    char path[192];
};

static int bt_on_connect_reply(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_op_ctx *ctx = (struct bt_op_ctx *)userdata;
    const sd_bus_error *err = sd_bus_message_get_error(m);
    if (!err) {
        bt_emit_ok_result(ctx->op, ctx->address, "connect");
    } else {
        bool paired = false, bonded = false;
        bool has_p = bt_get_device_bool_prop(ctx->app, ctx->path, "Paired", &paired);
        bool has_b = bt_get_device_bool_prop(ctx->app, ctx->path, "Bonded", &bonded);
        if (bt_should_repair_on_error(has_p, paired, has_b, bonded, err->name))
            bt_emit_stale_bond(ctx->address, paired, bonded);
        char line[1280];
        bt_format_error_result(line, sizeof(line), ctx->op, ctx->address, "connect",
                               err->name ? err->name : "", err->message ? err->message : "");
        bt_emit_raw(line);
    }
    free(ctx);
    return 0;
}

static void bt_do_connect(struct bt_app *app, const char *address, const char *path, const char *op) {
    (void)bt_set_device_flag(app, path, "Blocked", false);
    (void)bt_set_device_flag(app, path, "Trusted", true);

    sd_bus_message *m = NULL;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, path, BT_DEVICE_IFACE, "Connect") < 0)
        return;

    struct bt_op_ctx *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        sd_bus_message_unref(m);
        return;
    }
    ctx->app = app;
    snprintf(ctx->op, sizeof(ctx->op), "%s", op);
    snprintf(ctx->stage, sizeof(ctx->stage), "connect");
    snprintf(ctx->address, sizeof(ctx->address), "%s", address);
    snprintf(ctx->path, sizeof(ctx->path), "%s", path);

    if (sd_bus_call_async(app->bus, NULL, m, bt_on_connect_reply, ctx, BT_TIMEOUT_CONNECT_USEC) < 0) {
        char line[1280];
        bt_format_error_result(line, sizeof(line), op, address, "connect",
                               "org.freedesktop.DBus.Error.Failed", "Connect call failed");
        bt_emit_raw(line);
        free(ctx);
    }
    sd_bus_message_unref(m);
}

static int bt_on_pair_reply(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_op_ctx *ctx = (struct bt_op_ctx *)userdata;
    const sd_bus_error *err = sd_bus_message_get_error(m);

    if (!err) {
        (void)bt_set_device_flag(ctx->app, ctx->path, "Trusted", true);
        bt_do_connect(ctx->app, ctx->address, ctx->path, "pair");
        free(ctx);
        return 0;
    }

    bool paired = false, bonded = false;
    bool has_p = bt_get_device_bool_prop(ctx->app, ctx->path, "Paired", &paired);
    bool has_b = bt_get_device_bool_prop(ctx->app, ctx->path, "Bonded", &bonded);

    if (err->name && strstr(err->name, "AlreadyExists") != NULL &&
        !bt_is_stale_bond(has_p, paired, has_b, bonded)) {
        (void)bt_set_device_flag(ctx->app, ctx->path, "Trusted", true);
        bt_do_connect(ctx->app, ctx->address, ctx->path, "pair");
        free(ctx);
        return 0;
    }

    if (bt_should_repair_on_error(has_p, paired, has_b, bonded, err->name)) {
        bt_emit_stale_bond(ctx->address, paired, bonded);
        (void)bt_remove_device(ctx->app, ctx->path);
    }

    char line[1280];
    bt_format_error_result(line, sizeof(line), "pair", ctx->address, "pair",
                           err->name ? err->name : "", err->message ? err->message : "");
    bt_emit_raw(line);
    free(ctx);
    return 0;
}

static int bt_on_disconnect_reply(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)ret_error;
    struct bt_op_ctx *ctx = (struct bt_op_ctx *)userdata;
    const sd_bus_error *err = sd_bus_message_get_error(m);
    if (!err) {
        bt_emit_ok_result("disconnect", ctx->address, "disconnect");
    } else {
        char line[1280];
        bt_format_error_result(line, sizeof(line), "disconnect", ctx->address, "disconnect",
                               err->name ? err->name : "", err->message ? err->message : "");
        bt_emit_raw(line);
    }
    free(ctx);
    return 0;
}

static void bt_schedule_unblock(const char *address) {
    const char *runner = getenv("OMAMOBILE_BT_SYSTEMD_RUN");
    if (!runner || !*runner)
        runner = "systemd-run";

    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execlp(runner, runner, "--user", "--quiet", "--collect", "--on-active=120",
               "bluetoothctl", "unblock", address, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
}

static struct bt_device *bt_resolve_device_or_fail(struct bt_app *app, const char *address, const char *op) {
    struct bt_device *dev = bt_find_device_by_addr(app, address);
    if (!dev) {
        char line[1280];
        bt_format_error_result(line, sizeof(line), op, address, op,
                               "org.bluez.Error.DoesNotExist", "Device not found");
        bt_emit_raw(line);
        return NULL;
    }
    return dev;
}

static void bt_handle_command(struct bt_app *app, const struct bt_cmd *c) {
    if (strcmp(c->cmd, "pair") == 0) {
        struct bt_device *dev = bt_resolve_device_or_fail(app, c->address, "pair");
        if (!dev)
            return;

        bool paired = false, bonded = false;
        bool has_p = bt_get_device_bool_prop(app, dev->path, "Paired", &paired);
        bool has_b = bt_get_device_bool_prop(app, dev->path, "Bonded", &bonded);
        if (bt_is_stale_bond(has_p, paired, has_b, bonded)) {
            bt_emit_stale_bond(c->address, paired, bonded);
            (void)bt_remove_device(app, dev->path);
            char line[1280];
            bt_format_error_result(line, sizeof(line), "pair", c->address, "repair",
                                   "org.bluez.Error.AuthenticationFailed",
                                   "Removed stale Bluetooth bond; try pairing again");
            bt_emit_raw(line);
            return;
        }

        sd_bus_message *m = NULL;
        if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, dev->path, BT_DEVICE_IFACE, "Pair") < 0)
            return;
        struct bt_op_ctx *ctx = calloc(1, sizeof(*ctx));
        if (!ctx) {
            sd_bus_message_unref(m);
            return;
        }
        ctx->app = app;
        snprintf(ctx->op, sizeof(ctx->op), "pair");
        snprintf(ctx->stage, sizeof(ctx->stage), "pair");
        snprintf(ctx->address, sizeof(ctx->address), "%s", c->address);
        snprintf(ctx->path, sizeof(ctx->path), "%s", dev->path);
        if (sd_bus_call_async(app->bus, NULL, m, bt_on_pair_reply, ctx, BT_TIMEOUT_PAIR_USEC) < 0) {
            free(ctx);
        }
        sd_bus_message_unref(m);
    } else if (strcmp(c->cmd, "connect") == 0) {
        struct bt_device *dev = bt_resolve_device_or_fail(app, c->address, "connect");
        if (dev)
            bt_do_connect(app, c->address, dev->path, "connect");
    } else if (strcmp(c->cmd, "disconnect") == 0) {
        struct bt_device *dev = bt_resolve_device_or_fail(app, c->address, "disconnect");
        if (!dev)
            return;
        (void)bt_set_device_flag(app, dev->path, "Blocked", true);
        bt_schedule_unblock(c->address);

        sd_bus_message *m = NULL;
        if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, dev->path, BT_DEVICE_IFACE, "Disconnect") < 0)
            return;
        struct bt_op_ctx *ctx = calloc(1, sizeof(*ctx));
        if (!ctx) {
            sd_bus_message_unref(m);
            return;
        }
        ctx->app = app;
        snprintf(ctx->op, sizeof(ctx->op), "disconnect");
        snprintf(ctx->stage, sizeof(ctx->stage), "disconnect");
        snprintf(ctx->address, sizeof(ctx->address), "%s", c->address);
        snprintf(ctx->path, sizeof(ctx->path), "%s", dev->path);
        if (sd_bus_call_async(app->bus, NULL, m, bt_on_disconnect_reply, ctx, BT_TIMEOUT_DISCONNECT_USEC) < 0)
            free(ctx);
        sd_bus_message_unref(m);
    } else if (strcmp(c->cmd, "repair") == 0) {
        struct bt_device *dev = bt_resolve_device_or_fail(app, c->address, "repair");
        if (!dev)
            return;
        if (bt_remove_device(app, dev->path)) {
            bt_emit_ok_result("repair", c->address, "repair");
        } else {
            char line[1280];
            bt_format_error_result(line, sizeof(line), "repair", c->address, "repair",
                                   "org.bluez.Error.Failed", "Failed to remove device");
            bt_emit_raw(line);
        }
    } else if (strcmp(c->cmd, "cancel-pair") == 0) {
        struct bt_device *dev = bt_find_device_by_addr(app, c->address);
        if (dev) {
            sd_bus_message *m = NULL, *reply = NULL;
            sd_bus_error err = SD_BUS_ERROR_NULL;
            if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, dev->path,
                                               BT_DEVICE_IFACE, "CancelPairing") >= 0) {
                (void)sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply);
            }
            sd_bus_error_free(&err);
            sd_bus_message_unref(reply);
            sd_bus_message_unref(m);
        }
    } else if (strcmp(c->cmd, "reply") == 0) {
        if (!c->has_id)
            return;
        struct bt_pending_req *req = NULL;
        for (size_t i = 0; i < BT_MAX_PENDING; i++) {
            if (app->pending[i].used && app->pending[i].id == c->id) {
                req = &app->pending[i];
                break;
            }
        }
        if (!req)
            return;
        sd_bus_message *call = req->call;
        enum bt_req_kind kind = req->kind;
        char dev_path[192];
        snprintf(dev_path, sizeof(dev_path), "%s", req->device_path);
        req->call = NULL;
        req->used = false;

        if (!c->has_accept || !c->accept) {
            (void)sd_bus_reply_method_errorf(call, "org.bluez.Error.Rejected", "Rejected");
            sd_bus_message_unref(call);
            return;
        }
        char pin[32] = "";
        uint32_t passkey = 0;
        if (!bt_validate_reply(kind, c->has_value, c->value, pin, sizeof(pin), &passkey)) {
            (void)sd_bus_reply_method_errorf(call, "org.bluez.Error.Rejected", "Bad input");
            sd_bus_message_unref(call);
            return;
        }
        bt_add_accepted(app, dev_path);
        if (kind == BT_REQ_PIN)
            (void)sd_bus_reply_method_return(call, "s", pin);
        else if (kind == BT_REQ_PASSKEY)
            (void)sd_bus_reply_method_return(call, "u", passkey);
        else
            (void)sd_bus_reply_method_return(call, "");
        sd_bus_message_unref(call);
    } else if (strcmp(c->cmd, "discover") == 0) {
        if (c->has_on && c->on) {
            app->discovery_wanted = true;
            bt_start_discovery(app);
        } else {
            bt_stop_discovery(app);
        }
    } else if (strcmp(c->cmd, "pairable") == 0) {
        app->pairable_wanted = (c->has_on && c->on);
        bt_run_pairable_plan(app, BT_PEVT_REQUEST, false);
    }
}

static int bt_on_stdin(sd_event_source *s, int fd, uint32_t revents, void *userdata) {
    (void)s;
    struct bt_app *app = (struct bt_app *)userdata;

    if (revents & EPOLLIN) {
        ssize_t n = read(fd, app->stdin_buf + app->stdin_len,
                         sizeof(app->stdin_buf) - 1U - app->stdin_len);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EINTR))
                return 0;
            sd_event_exit(app->ev, 0);
            return 0;
        }
        app->stdin_len += (size_t)n;
        app->stdin_buf[app->stdin_len] = '\0';

        char *start = app->stdin_buf;
        char *nl = NULL;
        while ((nl = strchr(start, '\n')) != NULL) {
            *nl = '\0';
            struct bt_cmd cmd;
            if (bt_parse_command(start, &cmd))
                bt_handle_command(app, &cmd);
            start = nl + 1;
        }
        size_t rem = strlen(start);
        if (rem > 0 && start != app->stdin_buf)
            memmove(app->stdin_buf, start, rem);
        app->stdin_len = rem;
        if (app->stdin_len >= sizeof(app->stdin_buf) - 1U)
            app->stdin_len = 0; /* discard oversized garbage line */
    }
    if (revents & (EPOLLHUP | EPOLLERR)) {
        sd_event_exit(app->ev, 0);
    }
    return 0;
}

static int bt_on_signal(sd_event_source *s, const struct signalfd_siginfo *si, void *userdata) {
    (void)s;
    (void)si;
    struct bt_app *app = (struct bt_app *)userdata;
    sd_event_exit(app->ev, 0);
    return 0;
}

static void bt_exit_cleanup(struct bt_app *app) {
    bt_stop_discovery(app);
    app->pairable_wanted = false;

    struct bt_plan_step steps[2];
    size_t n = bt_pairable_plan(app->pairable_window, BT_PEVT_EXIT, false, false, steps);
    for (size_t i = 0; i < n; i++) {
        for (int attempt = 0; attempt < 10; attempt++) {
            sd_bus_message *m = NULL, *reply = NULL;
            sd_bus_error err = SD_BUS_ERROR_NULL;
            if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, app->adapter_path,
                                               BT_PROPS_IFACE, "Set") < 0)
                break;
            int r = steps[i].is_bool
                ? sd_bus_message_append(m, "ssv", BT_ADAPTER_IFACE, steps[i].prop, "b", steps[i].bool_val ? 1 : 0)
                : sd_bus_message_append(m, "ssv", BT_ADAPTER_IFACE, steps[i].prop, "u", steps[i].u32_val);
            if (r >= 0)
                r = sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply);
            bool busy = (r < 0 && err.name && strstr(err.name, "Busy") != NULL);
            sd_bus_error_free(&err);
            sd_bus_message_unref(reply);
            sd_bus_message_unref(m);
            if (!busy)
                break;
            struct timespec ts = { .tv_sec = 0, .tv_nsec = 200000000L };
            nanosleep(&ts, NULL);
        }
    }

    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    if (sd_bus_message_new_method_call(app->bus, &m, BT_BLUEZ, "/org/bluez",
                                       BT_AGENT_MGR, "UnregisterAgent") >= 0) {
        if (sd_bus_message_append(m, "o", BT_AGENT_PATH) >= 0)
            (void)sd_bus_call(app->bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply);
    }
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);

    for (size_t i = 0; i < BT_MAX_PENDING; i++) {
        if (app->pending[i].used) {
            sd_bus_message_unref(app->pending[i].call);
            app->pending[i].call = NULL;
            app->pending[i].used = false;
        }
    }
}

int main(int argc, char **argv) {
    struct bt_app app;
    memset(&app, 0, sizeof(app));
    app.next_id = 1;
    app.discovery_wanted = true;

    if (!bt_parse_args(argc, argv, &app.pairable_window)) {
        fprintf(stderr, "usage: omamobile-bt-agent-c [--pairable-window SECONDS]\n");
        return 2;
    }

    int r = sd_bus_open_system(&app.bus);
    if (r < 0) {
        bt_emit_error("Failed to connect to system D-Bus");
        return 1;
    }

    if (!bt_scan_managed_objects(&app, true) || !app.adapter_path[0]) {
        bt_emit_error("No Bluetooth adapter");
        sd_bus_unref(app.bus);
        return 1;
    }

    r = sd_event_default(&app.ev);
    if (r < 0) {
        bt_emit_error("Failed to initialize event loop");
        sd_bus_unref(app.bus);
        return 1;
    }

    r = sd_bus_add_object_vtable(app.bus, &app.vtable_slot, BT_AGENT_PATH,
                                 BT_AGENT_IFACE, g_bt_agent_vtable, &app);
    if (r < 0) {
        bt_emit_error("Failed to export BlueZ Agent1 object");
        goto fail;
    }

    /* RegisterAgent & RequestDefaultAgent with explicit timeouts. */
    {
        sd_bus_message *m = NULL, *reply = NULL;
        sd_bus_error err = SD_BUS_ERROR_NULL;
        r = sd_bus_message_new_method_call(app.bus, &m, BT_BLUEZ, "/org/bluez",
                                           BT_AGENT_MGR, "RegisterAgent");
        if (r >= 0) r = sd_bus_message_append(m, "os", BT_AGENT_PATH, "KeyboardDisplay");
        if (r >= 0) r = sd_bus_call(app.bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply);
        sd_bus_message_unref(reply);
        sd_bus_message_unref(m);
        if (r < 0) {
            bt_emit_error(err.message ? err.message : "RegisterAgent failed");
            sd_bus_error_free(&err);
            goto fail;
        }
        sd_bus_error_free(&err);

        m = NULL; reply = NULL;
        r = sd_bus_message_new_method_call(app.bus, &m, BT_BLUEZ, "/org/bluez",
                                           BT_AGENT_MGR, "RequestDefaultAgent");
        if (r >= 0) r = sd_bus_message_append(m, "o", BT_AGENT_PATH);
        if (r >= 0) r = sd_bus_call(app.bus, m, BT_TIMEOUT_DEFAULT_USEC, &err, &reply);
        sd_bus_message_unref(reply);
        sd_bus_message_unref(m);
        if (r < 0) {
            bt_emit_error(err.message ? err.message : "RequestDefaultAgent failed");
            sd_bus_error_free(&err);
            goto fail;
        }
        sd_bus_error_free(&err);
    }

    (void)sd_bus_set_close_on_exit(app.bus, 0);
    (void)sd_bus_attach_event(app.bus, app.ev, SD_EVENT_PRIORITY_NORMAL);

    (void)sd_bus_match_signal(app.bus, &app.props_slot, BT_BLUEZ, NULL,
                              BT_PROPS_IFACE, "PropertiesChanged", bt_on_props_changed, &app);
    (void)sd_bus_match_signal(app.bus, &app.added_slot, BT_BLUEZ, NULL,
                              BT_OBJMGR_IFACE, "InterfacesAdded", bt_on_interfaces_added, &app);
    (void)sd_bus_match_signal(app.bus, &app.removed_slot, BT_BLUEZ, NULL,
                              BT_OBJMGR_IFACE, "InterfacesRemoved", bt_on_interfaces_removed, &app);

    bt_run_pairable_plan(&app, BT_PEVT_START, false);
    (void)bt_scan_managed_objects(&app, false);

    int fl = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (fl >= 0)
        (void)fcntl(STDIN_FILENO, F_SETFL, fl | O_NONBLOCK);
    (void)sd_event_add_io(app.ev, &app.stdin_src, STDIN_FILENO, EPOLLIN, bt_on_stdin, &app);

    sigset_t ss;
    sigemptyset(&ss);
    sigaddset(&ss, SIGTERM);
    sigaddset(&ss, SIGINT);
    (void)sigprocmask(SIG_BLOCK, &ss, NULL);
    (void)sd_event_add_signal(app.ev, NULL, SIGTERM, bt_on_signal, &app);
    (void)sd_event_add_signal(app.ev, NULL, SIGINT, bt_on_signal, &app);

    (void)sd_event_add_time_relative(app.ev, &app.disc_timer, CLOCK_MONOTONIC,
                                     2000000ULL, 100000ULL, bt_on_disc_timer, &app);
    bt_start_discovery(&app);

    {
        char esc[256], line[384];
        bt_json_escape(app.adapter_path, esc, sizeof(esc));
        snprintf(line, sizeof(line), "{\"event\": \"ready\", \"adapter\": \"%s\"}", esc);
        bt_emit_raw(line);
    }

    (void)sd_event_loop(app.ev);

    bt_exit_cleanup(&app);
    sd_event_source_unref(app.disc_timer);
    sd_event_source_unref(app.stdin_src);
    sd_bus_slot_unref(app.removed_slot);
    sd_bus_slot_unref(app.added_slot);
    sd_bus_slot_unref(app.props_slot);
    sd_bus_slot_unref(app.vtable_slot);
    sd_event_unref(app.ev);
    sd_bus_flush_close_unref(app.bus);
    return 0;

fail:
    sd_bus_slot_unref(app.vtable_slot);
    sd_event_unref(app.ev);
    sd_bus_unref(app.bus);
    return 1;
}

#endif /* BT_AGENT_UNIT_TEST */

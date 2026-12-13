/* SPDX-License-Identifier: MIT */
#define BT_AGENT_UNIT_TEST
#include "bt-agent.c"

static int g_failures = 0;

static void check(const char *name, bool cond) {
    printf("%s - bt-agent: %s\n", cond ? "ok" : "not ok", name);
    if (!cond)
        g_failures++;
}

int main(void) {
    /* 1. JSON command parsing */
    struct bt_cmd c;
    check("parses pair command with address",
          bt_parse_command("{\"cmd\": \"pair\", \"address\": \"02:00:00:00:00:01\"}", &c) &&
          strcmp(c.cmd, "pair") == 0 && strcmp(c.address, "02:00:00:00:00:01") == 0);
    check("parses reply command with id, accept, string value",
          bt_parse_command("{\"cmd\": \"reply\", \"id\": 7, \"accept\": true, \"value\": \"012345\"}", &c) &&
          strcmp(c.cmd, "reply") == 0 && c.has_id && c.id == 7 &&
          c.has_accept && c.accept && c.has_value && strcmp(c.value, "012345") == 0);
    check("parses reply command with numeric value",
          bt_parse_command("{\"cmd\":\"reply\",\"id\":2,\"accept\":true,\"value\":123456}", &c) &&
          c.has_value && strcmp(c.value, "123456") == 0);
    check("parses discover/pairable boolean commands",
          bt_parse_command("{\"cmd\": \"pairable\", \"on\": true}", &c) &&
          strcmp(c.cmd, "pairable") == 0 && c.has_on && c.on);
    check("rejects non-JSON, arrays, and missing cmd",
          !bt_parse_command("not json", &c) &&
          !bt_parse_command("[1, 2]", &c) &&
          !bt_parse_command("{\"event\": \"ready\"}", &c) &&
          !bt_parse_command("{\"cmd\": 123}", &c));

    /* 2. CLI arguments */
    uint32_t win = 99;
    char *argv_empty[] = { "omamobile-bt-agent-c" };
    char *argv_ok[] = { "omamobile-bt-agent-c", "--pairable-window", "120" };
    char *argv_zero[] = { "omamobile-bt-agent-c", "--pairable-window", "0" };
    char *argv_neg[] = { "omamobile-bt-agent-c", "--pairable-window", "-5" };
    char *argv_big[] = { "omamobile-bt-agent-c", "--pairable-window", "3601" };
    char *argv_bad[] = { "omamobile-bt-agent-c", "--other", "120" };
    check("CLI accepts no args and --pairable-window 1..3600 only",
          bt_parse_args(1, argv_empty, &win) && win == 0 &&
          bt_parse_args(3, argv_ok, &win) && win == 120 &&
          !bt_parse_args(3, argv_zero, &win) &&
          !bt_parse_args(3, argv_neg, &win) &&
          !bt_parse_args(3, argv_big, &win) &&
          !bt_parse_args(3, argv_bad, &win));

    /* 3. Pairable window plan */
    struct bt_plan_step steps[2];
    check("window=0 produces empty plan for all events",
          bt_pairable_plan(0, BT_PEVT_START, true, true, steps) == 0 &&
          bt_pairable_plan(0, BT_PEVT_REQUEST, true, true, steps) == 0 &&
          bt_pairable_plan(0, BT_PEVT_CHANGED, false, true, steps) == 0 &&
          bt_pairable_plan(0, BT_PEVT_EXIT, true, true, steps) == 0);
    check("window=120 start sets timeout then Pairable=false",
          bt_pairable_plan(120, BT_PEVT_START, false, false, steps) == 2 &&
          strcmp(steps[0].prop, "PairableTimeout") == 0 && steps[0].u32_val == 120 &&
          strcmp(steps[1].prop, "Pairable") == 0 && !steps[1].bool_val);
    check("window=120 request on sets timeout then Pairable=true; off sets Pairable=false",
          bt_pairable_plan(120, BT_PEVT_REQUEST, true, false, steps) == 2 &&
          steps[0].u32_val == 120 && steps[1].bool_val &&
          bt_pairable_plan(120, BT_PEVT_REQUEST, false, true, steps) == 1 &&
          !steps[0].bool_val);
    check("window=120 changed enforces Pairable=false only when current && !wanted",
          bt_pairable_plan(120, BT_PEVT_CHANGED, false, true, steps) == 1 &&
          !steps[0].bool_val &&
          bt_pairable_plan(120, BT_PEVT_CHANGED, true, true, steps) == 0 &&
          bt_pairable_plan(120, BT_PEVT_CHANGED, true, false, steps) == 0 &&
          bt_pairable_plan(120, BT_PEVT_CHANGED, false, false, steps) == 0);
    check("window=120 exit turns Pairable off",
          bt_pairable_plan(120, BT_PEVT_EXIT, true, true, steps) == 1 && !steps[0].bool_val);

    /* 4. Reply validation */
    char pin[32];
    uint32_t pk = 0;
    check("PIN validation accepts 1-16 chars and rejects empty or 17 chars",
          bt_validate_reply(BT_REQ_PIN, true, "0000", pin, sizeof(pin), &pk) &&
          strcmp(pin, "0000") == 0 &&
          !bt_validate_reply(BT_REQ_PIN, true, "", pin, sizeof(pin), &pk) &&
          !bt_validate_reply(BT_REQ_PIN, true, "12345678901234567", pin, sizeof(pin), &pk));
    check("passkey validation accepts 0-999999 digits and rejects alpha/overflow/null",
          bt_validate_reply(BT_REQ_PASSKEY, true, "012345", pin, sizeof(pin), &pk) && pk == 12345 &&
          !bt_validate_reply(BT_REQ_PASSKEY, true, "1234567", pin, sizeof(pin), &pk) &&
          !bt_validate_reply(BT_REQ_PASSKEY, true, "12a", pin, sizeof(pin), &pk) &&
          !bt_validate_reply(BT_REQ_PASSKEY, false, NULL, pin, sizeof(pin), &pk) &&
          bt_validate_reply(BT_REQ_CONFIRM, false, NULL, pin, sizeof(pin), &pk));

    /* 5. Event formatting & path extraction */
    char buf[1280];
    bt_format_device_event(buf, sizeof(buf), "02:AA:BB:CC:DD:EE", true, -61, false, 0, true, 0x240418U);
    check("device event JSON carries rssi, null appearance, class",
          strcmp(buf, "{\"event\": \"device\", \"address\": \"02:AA:BB:CC:DD:EE\", \"rssi\": -61, \"appearance\": null, \"class\": 2360344}") == 0);

    bt_format_error_result(buf, sizeof(buf), "pair", "02:00:00:00:00:01", "pair",
                           "org.bluez.Error.AuthenticationFailed", "Auth \"failed\"");
    check("error result escapes quotes and includes fields",
          strstr(buf, "\"ok\": false") != NULL &&
          strstr(buf, "\"error\": \"org.bluez.Error.AuthenticationFailed\"") != NULL &&
          strstr(buf, "Auth \\\"failed\\\"") != NULL);

    char addr[64];
    check("removed path extracts MAC address",
          bt_address_from_removed_path("/org/bluez/hci0/dev_02_00_00_00_00_01", addr, sizeof(addr)) &&
          strcmp(addr, "02:00:00:00:00:01") == 0);

    /* 6. Explicit per-call D-Bus timeouts & Bonded/Paired stale-bond detection */
    check("explicit per-call D-Bus timeouts configured (10s/20s/40s/90s)",
          BT_TIMEOUT_DEFAULT_USEC == 10ULL * 1000000ULL &&
          BT_TIMEOUT_DISCONNECT_USEC == 20ULL * 1000000ULL &&
          BT_TIMEOUT_CONNECT_USEC == 40ULL * 1000000ULL &&
          BT_TIMEOUT_PAIR_USEC == 90ULL * 1000000ULL);

    check("stale bond detected when Paired != Bonded (both present)",
          bt_is_stale_bond(true, true, true, false) &&
          bt_is_stale_bond(true, false, true, true) &&
          !bt_is_stale_bond(true, true, true, true) &&
          !bt_is_stale_bond(true, false, true, false) &&
          !bt_is_stale_bond(true, true, false, false));

    check("bond repair triggers on auth error with unbonded state or mismatch",
          bt_should_repair_on_error(true, true, true, false, "org.bluez.Error.Failed") &&
          bt_should_repair_on_error(true, false, true, false, "org.bluez.Error.AuthenticationFailed") &&
          !bt_should_repair_on_error(true, true, true, true, "org.bluez.Error.AuthenticationFailed"));

    return g_failures ? 1 : 0;
}

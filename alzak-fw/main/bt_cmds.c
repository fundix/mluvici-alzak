/*
 * Console commands for Bluetooth (plan M2a):
 *   btn  the BTHome button (Shelly BLU Button1): state, on/off, learn, forget, key, actions;
 *   bt   the keypad host: start the stack, scan, connect, for the measurements on the board.
 * A pending pairing code and the button key are typed or shown only here, never logged.
 */
#include "bt_cmds.h"

#include "sdkconfig.h"

#if CONFIG_ALZAK_BT_HID

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "admin_cmds.h"
#include "ble_actions.h"
#include "bt_hid.h"
#include "esp_console.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "storage.h"

#define BT_SCAN_DEFAULT_S 20
#define BTN_LEARN_DEFAULT_S 30
#define KEY_HEX_LEN (2 * STORAGE_BTN_KEY_LEN)

static void print_heap(const char *label)
{
    printf("%s: free %u B, minimum %u B, largest block %u B\n", label,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

static void wipe(void *p, size_t n)
{
    volatile unsigned char *v = p;
    while (n--) {
        *v++ = 0;
    }
}

/* ---- btn: the BTHome button ---- */

static int btn_status(void)
{
    storage_settings_t st = {0};
    storage_settings_load(&st);
    bt_button_info_t info;
    bt_hid_button_info(&info);
    printf("bluetooth controls: %s%s\n", st.bt_keyboard_enabled ? "on" : "off (btn on)",
           st.bt_keyboard_enabled && !info.listening ? ", not listening: see the boot log" : "");

    storage_ble_button_t sb;
    if (storage_ble_button_get(&sb) == ESP_OK) {
        printf("button: %02x:%02x:%02x:%02x:%02x:%02x, key %s\n", sb.mac[0], sb.mac[1], sb.mac[2], sb.mac[3],
               sb.mac[4], sb.mac[5], sb.has_key ? "set" : "none (unencrypted button)");
    } else {
        printf("button: none, learn one with \"btn learn\"\n");
    }
    wipe(&sb, sizeof(sb));
    if (info.learning) {
        printf("learning: press the button now\n");
    }
    if (info.seen) {
        printf("last packet %lu s ago, rssi %d dBm, %s", (unsigned long)info.last_seen_s, info.rssi,
               info.encrypted ? "encrypted" : "unencrypted");
        if (info.has_battery) {
            printf(", battery %u %%", info.battery_pct);
        }
        printf("\n");
    } else if (info.listening && info.bound) {
        printf("no packet from the button since start\n");
    }
    printf("presses %lu, rejected %lu", (unsigned long)info.presses, (unsigned long)info.rejected);
    if (info.listening) {
        printf(", button task stack free (min) %lu B", (unsigned long)info.task_stack_free);
    }
    printf("\n");

    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    ble_actions_get(map);
    for (int i = 0; i < STORAGE_BTN_EVENTS; i++) {
        char text[STORAGE_ID_MAX + 32];
        ble_actions_describe(&map[i], text, sizeof(text));
        printf("  %-6s %s\n", ble_actions_event_name((storage_btn_event_t)i), text);
    }
    print_heap("heap");
    return 0;
}

static int btn_enable(bool on)
{
    storage_settings_t st = {0};
    esp_err_t err = storage_settings_load(&st);
    if (err == ESP_OK && st.bt_keyboard_enabled == on) {
        printf("bluetooth controls are already %s\n", on ? "on" : "off");
        return 0;
    }
    st.bt_keyboard_enabled = on;
    err = err == ESP_OK ? storage_settings_save(&st) : err;
    if (err != ESP_OK) {
        printf("saving failed: %s\n", esp_err_to_name(err));
        return 1;
    }
    printf("bluetooth controls %s: restarting\n", on ? "on" : "off");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return 0;
}

static bool parse_key(const char *hex, uint8_t key[STORAGE_BTN_KEY_LEN])
{
    if (strlen(hex) != KEY_HEX_LEN) {
        return false;
    }
    for (int i = 0; i < STORAGE_BTN_KEY_LEN; i++) {
        unsigned v = 0;
        for (int j = 0; j < 2; j++) {
            const char c = hex[2 * i + j];
            v <<= 4;
            if (c >= '0' && c <= '9') {
                v |= (unsigned)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                v |= (unsigned)(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                v |= (unsigned)(c - 'A' + 10);
            } else {
                return false;
            }
        }
        key[i] = (uint8_t)v;
    }
    return true;
}

static int btn_key(int argc, char **argv)
{
    esp_err_t err;
    if (argc == 3 && strcmp(argv[2], "clear") == 0) {
        err = bt_hid_button_set_key(NULL);
    } else if (argc == 3 && strcmp(argv[2], "-p") == 0) {
        printf("BTHome key of the button (32 hex characters from the Shelly app, not shown): ");
        fflush(stdout);
        char hex[KEY_HEX_LEN + 2] = {0};
        uint8_t key[STORAGE_BTN_KEY_LEN];
        const bool ok = admin_read_hidden_line(hex, sizeof(hex)) && parse_key(hex, key);
        printf("\n");
        err = ok ? bt_hid_button_set_key(key) : ESP_ERR_INVALID_ARG;
        wipe(hex, sizeof(hex));
        wipe(key, sizeof(key));
    } else {
        printf("usage: btn key -p | btn key clear\n");
        return 1;
    }
    if (err == ESP_ERR_INVALID_STATE) {
        printf("learn the button first (btn learn)\n");
    } else {
        printf("btn key: %s\n", err == ESP_ERR_INVALID_ARG ? "needs exactly 32 hex characters" : esp_err_to_name(err));
    }
    return err == ESP_OK ? 0 : 1;
}

static int btn_map(int argc, char **argv)
{
    storage_btn_event_t event;
    if (argc < 4 || !ble_actions_parse_event(argv[2], &event)) {
        printf("usage: btn map <press|double|triple|long> <play <id>|random [category]|none>\n");
        return 1;
    }
    storage_btn_binding_t b = {0};
    const char *what = argv[3];
    const char *arg = argc > 4 ? argv[4] : "";
    if (strcmp(what, "play") == 0 && argc == 5) {
        b.action = STORAGE_BTN_ACTION_PLAY;
    } else if (strcmp(what, "random") == 0 && argc <= 5) {
        b.action = STORAGE_BTN_ACTION_RANDOM;
    } else if (strcmp(what, "none") == 0 && argc == 4) {
        b.action = STORAGE_BTN_ACTION_NONE;
    } else {
        printf("usage: btn map <press|double|triple|long> <play <id>|random [category]|none>\n");
        return 1;
    }
    if (strlen(arg) >= sizeof(b.arg)) {
        printf("btn map: too long\n");
        return 1;
    }
    strcpy(b.arg, arg);
    const esp_err_t err = ble_actions_set(event, &b);
    printf("btn map %s: %s\n", argv[2], err == ESP_ERR_INVALID_ARG ? "invalid id or category" : esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static int cmd_btn(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "status";
    esp_err_t err = ESP_OK;
    if (strcmp(sub, "status") == 0) {
        return btn_status();
    } else if (strcmp(sub, "on") == 0 || strcmp(sub, "off") == 0) {
        return btn_enable(strcmp(sub, "on") == 0);
    } else if (strcmp(sub, "learn") == 0) {
        const long s = argc > 2 ? strtol(argv[2], NULL, 10) : BTN_LEARN_DEFAULT_S;
        err = bt_hid_button_learn(s < 0 ? 0 : (uint32_t)s);
        if (err == ESP_OK) {
            printf("press the button within %ld s, then check with \"btn\"\n", s);
        } else {
            printf("btn learn: %s\n", err == ESP_ERR_INVALID_STATE ? "bluetooth controls are off (btn on)"
                                      : err == ESP_ERR_INVALID_ARG ? "5-120 seconds"
                                                                   : esp_err_to_name(err));
        }
    } else if (strcmp(sub, "forget") == 0) {
        err = bt_hid_button_forget();
        printf("btn forget: %s\n", esp_err_to_name(err));
    } else if (strcmp(sub, "key") == 0) {
        return btn_key(argc, argv);
    } else if (strcmp(sub, "map") == 0) {
        return btn_map(argc, argv);
    } else if (strcmp(sub, "test") == 0 && argc == 3) {
        storage_btn_event_t event;
        err = ble_actions_parse_event(argv[2], &event) ? bt_hid_button_simulate(event) : ESP_ERR_INVALID_ARG;
        printf("btn test %s: %s\n", argv[2],
               err == ESP_ERR_INVALID_STATE ? "bluetooth controls are off (btn on)" : esp_err_to_name(err));
    } else {
        printf("usage: btn [status|on|off|learn [s]|forget|key -p|key clear|test <press|double|triple|long>|"
               "map <press|double|triple|long> ...]\n");
        return 1;
    }
    return err == ESP_OK ? 0 : 1;
}

/* ---- bt: the keypad host ---- */

static int bt_status(void)
{
    printf("bluetooth: %s, input reports %lu\n", bt_hid_state_name(bt_hid_get_state()),
           (unsigned long)bt_hid_reports());
    uint32_t code = 0;
    if (bt_hid_pairing_code(&code)) {
        printf("pairing code: type %06lu on the keypad, then Enter\n", (unsigned long)code);
    }
    print_heap("heap");
    return 0;
}

static int bt_list(void)
{
    bt_hid_candidate_t c[BT_HID_MAX_CANDIDATES];
    const size_t n = bt_hid_candidates(c, BT_HID_MAX_CANDIDATES);
    if (n == 0) {
        printf("no HID devices found (run \"bt scan\" and wait for it to finish)\n");
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        printf("%u: %-7s %02x:%02x:%02x:%02x:%02x:%02x rssi %4d  \"%s\"\n", (unsigned)i,
               c[i].ble ? "BLE" : "Classic", c[i].bda[0], c[i].bda[1], c[i].bda[2], c[i].bda[3], c[i].bda[4],
               c[i].bda[5], c[i].rssi, c[i].name);
    }
    return 0;
}

static int cmd_bt(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "status";
    esp_err_t err = ESP_OK;
    if (strcmp(sub, "status") == 0) {
        return bt_status();
    } else if (strcmp(sub, "list") == 0) {
        return bt_list();
    } else if (strcmp(sub, "start") == 0) {
        print_heap("before");
        err = bt_hid_start();
        printf("bt start: %s\n", err == ESP_ERR_INVALID_STATE ? "bluetooth controls are off (btn on)"
                                                               : esp_err_to_name(err));
        print_heap("after");
    } else if (strcmp(sub, "scan") == 0) {
        const long seconds = argc > 2 ? strtol(argv[2], NULL, 10) : BT_SCAN_DEFAULT_S;
        err = bt_hid_scan(seconds < 0 ? 0 : (uint32_t)seconds);
        printf("bt scan %ld s: %s%s\n", seconds, esp_err_to_name(err),
               err == ESP_OK ? " (\"bt list\" when it is done)" : "");
    } else if (strcmp(sub, "open") == 0 && argc > 2) {
        err = bt_hid_open((size_t)strtoul(argv[2], NULL, 10));
        printf("bt open: %s\n", esp_err_to_name(err));
    } else {
        printf("usage: bt [status|start|scan [seconds]|list|open <n>]\n");
        return 1;
    }
    return err == ESP_OK ? 0 : 1;
}

void bt_cmds_register(void)
{
    static const esp_console_cmd_t cmds[] = {
        {.command = "btn",
         .help = "Bluetooth button (Shelly BLU Button1): state, on/off, learn, forget, key, actions",
         .hint = "[status|on|off|learn [s]|forget|key -p|key clear|test <kind>|map <kind> ...]",
         .func = cmd_btn},
        {.command = "bt",
         .help = "Bluetooth keypad: state and heap, start the stack, scan, list, connect a found keypad",
         .hint = "[status|start|scan [seconds]|list|open <n>]",
         .func = cmd_bt},
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
}

#else

void bt_cmds_register(void) {}

#endif /* CONFIG_ALZAK_BT_HID */

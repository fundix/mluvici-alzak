/*
 * Serial console commands for the administrator (plan M1). The console is reachable only over USB,
 * which is how the setup AP password and the API tokens are handed over. They are printed with
 * printf on request and never go to the log.
 */
#include "admin_cmds.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ble_actions.h"
#include "esp_console.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "fw_update.h"
#include "network.h"
#include "storage.h"

const char *admin_player_status_name(player_status_t status)
{
    switch (status) {
    case PLAYER_QUEUED:          return "queued";
    case PLAYER_ERR_NOT_FOUND:   return "not_found";
    case PLAYER_ERR_MUTED:       return "muted";
    case PLAYER_ERR_DUPLICATE:   return "duplicate";
    case PLAYER_ERR_COOLDOWN:    return "cooldown";
    case PLAYER_ERR_QUEUE_FULL:  return "queue_full";
    case PLAYER_ERR_MAINTENANCE: return "maintenance";
    default:                     return "unknown";
    }
}

static const char *wifi_state_name(network_wifi_state_t state)
{
    switch (state) {
    case NETWORK_WIFI_UNCONFIGURED: return "unconfigured";
    case NETWORK_WIFI_CONNECTING:   return "connecting";
    case NETWORK_WIFI_CONNECTED:    return "connected";
    case NETWORK_WIFI_RETRYING:     return "retrying";
    default:                        return "unknown";
    }
}

static bool confirmed(int argc, char **argv)
{
    return argc == 2 && strcmp(argv[1], "yes") == 0;
}

static void print_result(const player_result_t *r)
{
    if (r->status == PLAYER_QUEUED) {
        printf("queued %s as request %" PRIu32 "\n", r->id, r->request_id);
    } else if (r->status == PLAYER_ERR_COOLDOWN) {
        printf("cooldown: %s again in %" PRIu32 " ms\n", r->id, r->retry_after_ms);
    } else {
        printf("refused: %s\n", admin_player_status_name(r->status));
    }
}

static int cmd_secrets(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static const struct {
        storage_secret_t which;
        const char *label;
    } items[] = {
        {STORAGE_SECRET_SOFTAP_PASSWORD, "setup AP password"},
        {STORAGE_SECRET_PLAYER_TOKEN, "player token (play, stop, volume, mute)"},
        {STORAGE_SECRET_ADMIN_TOKEN, "admin token (everything)"},
    };
    network_status_t net;
    network_get_status(&net);
    printf("Keep these private. Setup page on the setup AP: http://192.168.4.1/setup\n");
    printf("setup AP SSID: %s\n", net.ap_ssid[0] ? net.ap_ssid : "(not started)");
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        char value[STORAGE_SECRET_MAX + 1];
        esp_err_t err = storage_secret_get(items[i].which, value, sizeof(value));
        printf("%s: %s\n", items[i].label, err == ESP_OK ? value : esp_err_to_name(err));
        memset(value, 0, sizeof(value));
    }
    return 0;
}

static int cmd_wifi(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    network_status_t net;
    network_get_status(&net);
    printf("wifi: %s, network \"%s\", ip %s, rssi %d dBm, reconnects %" PRIu32 "\n",
           wifi_state_name(net.wifi), net.ssid, net.ip[0] ? net.ip : "-", net.rssi, net.reconnects);
    if (net.host[0]) {
        printf("web: http://%s/\n", net.host);
    }
    if (net.wifi == NETWORK_WIFI_RETRYING) {
        printf("next attempt in %" PRIu32 " ms\n", net.retry_in_ms);
    }
    if (net.ap_active) {
        printf("setup AP: on, %s", net.ap_ssid);
    } else {
        printf("setup AP: off");
    }
    if (net.service_remaining_s) {
        printf(", service mode %" PRIu32 " s left", net.service_remaining_s);
    }
    printf("\n");
    return 0;
}

static int cmd_service(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    esp_err_t err = network_enter_service_mode();
    printf("service mode: %s\n", err == ESP_OK ? "setup AP open for 10 min" : esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

#define HIDDEN_INPUT_TIMEOUT_MS 120000

/* Reads one line from the USB console without echo (the REPL does not read while a command runs). */
bool admin_read_hidden_line(char *buf, size_t size)
{
    size_t len = 0;
    for (int waited_ms = 0; waited_ms < HIDDEN_INPUT_TIMEOUT_MS;) {
        int c = fgetc(stdin);
        if (c == EOF) {
            vTaskDelay(pdMS_TO_TICKS(20));
            waited_ms += 20;
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (len == 0) {
                /* The USB Serial/JTAG console leaves the LF of the command line's CR LF in stdin:
                 * skip line ends before the first character instead of taking an empty password. */
                continue;
            }
            buf[len] = '\0';
            return true;
        }
        if ((c == 0x7f || c == '\b') && len > 0) {
            len--;
        } else if (c >= 0x20 && c < 0x7f && len + 1 < size) {
            buf[len++] = (char)c;
        }
    }
    buf[0] = '\0';
    return false;
}

static void wipe(void *p, size_t n)
{
    volatile unsigned char *v = p;
    while (n--) {
        *v++ = 0;
    }
}

/* USB provisioning (plan M1): stores the Wi-Fi credentials and restarts into station mode. */
static int cmd_wifi_set(int argc, char **argv)
{
    const bool ask_password = argc == 3 && strcmp(argv[2], "-p") == 0;
    if (!(argc == 2 || ask_password) || strlen(argv[1]) == 0 || strlen(argv[1]) > STORAGE_WIFI_SSID_MAX) {
        printf("usage: wifi-set <ssid> [-p]   (-p asks for the password without showing it;\n"
               "       without -p the network is open)\n");
        return 1;
    }
    storage_wifi_t creds;
    memset(&creds, 0, sizeof(creds));
    strncpy(creds.ssid, argv[1], STORAGE_WIFI_SSID_MAX);
    if (ask_password) {
        printf("password (not shown, Enter to finish): ");
        fflush(stdout);
        bool ok = admin_read_hidden_line(creds.password, sizeof(creds.password));
        printf("\n");
        if (!ok) {
            printf("wifi-set: no input, nothing saved\n");
            wipe(&creds, sizeof(creds));
            return 1;
        }
    }
    esp_err_t err = storage_wifi_set(&creds);
    wipe(&creds, sizeof(creds));
    if (err != ESP_OK) {
        printf("wifi-set: %s (password must be empty or 8-64 characters)\n", esp_err_to_name(err));
        return 1;
    }
    printf("Wi-Fi credentials saved, restarting into station mode\n");
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return 0;
}

static int cmd_wifi_forget(int argc, char **argv)
{
    if (!confirmed(argc, argv)) {
        printf("usage: wifi-forget yes   (deletes the Wi-Fi credentials and restarts)\n");
        return 1;
    }
    esp_err_t err = storage_wifi_clear();
    if (err != ESP_OK) {
        printf("wifi-forget: %s\n", esp_err_to_name(err));
        return 1;
    }
    printf("Wi-Fi credentials deleted, restarting into the setup AP\n");
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return 0;
}

static int cmd_sounds(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (!storage_sounds_available()) {
        printf("sound library unavailable (LittleFS not mounted)\n");
        return 1;
    }
    storage_sound_t *list = calloc(STORAGE_MAX_SOUNDS, sizeof(*list));
    if (list == NULL) {
        printf("no memory\n");
        return 1;
    }
    size_t total = 0;
    esp_err_t err = storage_sound_list(list, STORAGE_MAX_SOUNDS, &total);
    if (err == ESP_OK) {
        size_t shown = total < STORAGE_MAX_SOUNDS ? total : STORAGE_MAX_SOUNDS;
        for (size_t i = 0; i < shown; i++) {
            printf("%-24s %-12s %7" PRIu32 " B  %s\n", list[i].id, list[i].category, list[i].size_bytes,
                   list[i].title);
        }
        size_t fs_total = 0, fs_used = 0;
        storage_fs_info(&fs_total, &fs_used);
        printf("%u sounds, %u of %u B used\n", (unsigned)total, (unsigned)fs_used, (unsigned)fs_total);
    } else {
        printf("sounds: %s\n", esp_err_to_name(err));
    }
    free(list);
    return err == ESP_OK ? 0 : 1;
}

static bool parse_priority(const char *s, player_priority_t *out)
{
    if (strcmp(s, "high") == 0) {
        *out = PLAYER_PRIORITY_HIGH;
    } else if (strcmp(s, "normal") == 0) {
        *out = PLAYER_PRIORITY_NORMAL;
    } else if (strcmp(s, "low") == 0) {
        *out = PLAYER_PRIORITY_LOW;
    } else {
        return false;
    }
    return true;
}

static int cmd_say(int argc, char **argv)
{
    player_priority_t priority = PLAYER_PRIORITY_NORMAL;
    if (argc < 2 || argc > 3 || (argc == 3 && !parse_priority(argv[2], &priority))) {
        printf("usage: say <id> [high|normal|low]\n");
        return 1;
    }
    player_result_t r = player_play_id(argv[1], priority);
    print_result(&r);
    return r.status == PLAYER_QUEUED ? 0 : 1;
}

/* Same stored setting as PATCH /settings: applied first, so muting works even if the flash write fails. */
static int cmd_mute(int argc, char **argv)
{
    if (argc == 2 && (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0)) {
        const bool muted = strcmp(argv[1], "on") == 0;
        player_set_muted(muted);
        storage_settings_t s;
        esp_err_t err = storage_settings_load(&s);
        if (err == ESP_OK) {
            s.muted = muted;
            err = storage_settings_save(&s);
        }
        if (err != ESP_OK) {
            printf("applied but not saved: %s\n", esp_err_to_name(err));
        }
    } else if (argc != 1) {
        printf("usage: mute [on|off]\n");
        return 1;
    }
    printf("%s\n", player_is_muted() ? "muted" : "not muted");
    return 0;
}

/* Test aid: drops the station link once; the network component reconnects as after a real outage. */
static int cmd_wifi_drop(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    esp_err_t err = esp_wifi_disconnect();
    printf("wifi-drop: %s (check \"wifi\" for the reconnect)\n", esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static int cmd_random(int argc, char **argv)
{
    if (argc > 2) {
        printf("usage: random [category]\n");
        return 1;
    }
    player_result_t r = player_play_category(argc == 2 ? argv[1] : NULL, PLAYER_PRIORITY_NORMAL);
    print_result(&r);
    return r.status == PLAYER_QUEUED ? 0 : 1;
}

static int cmd_queue(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    player_info_t info;
    player_get_info(&info);
    printf("player: %s%s, request %" PRIu32 ", waiting %" PRIu32 ", last completed %s, %s\n",
           info.playing ? "playing " : "idle", info.playing ? info.current_id : "", info.current_request_id,
           info.queue_len, info.last_completed_id[0] ? info.last_completed_id : "-",
           player_is_muted() ? "muted" : "not muted");
    return 0;
}

static int cmd_fw(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    fw_update_info_t fw;
    fw_update_info(&fw);
    printf("firmware %s from %s%s, network updates %s\n", fw.version, fw.running,
           fw.pending_verify ? " (updated, not confirmed yet)" : "",
           fw.updates_accepted ? "accepted (signed)" : "refused (built without signing, see README)");
    if (fw.rolled_back[0] != '\0') {
        printf("the update in %s failed its self-test: the device returned to this firmware\n", fw.rolled_back);
    }
    return 0;
}

/* Same as PATCH /sounds/{id} {"id":...}: the button actions follow the sound to its new id. */
static int cmd_rename(int argc, char **argv)
{
    if (argc != 3) {
        printf("usage: rename <id> <new-id>\n");
        return 1;
    }
    if (player_sound_in_use(argv[1])) {
        printf("%s plays or waits in the queue: try again when it is done\n", argv[1]);
        return 1;
    }
    const esp_err_t err = storage_sound_update(argv[1], argv[2], NULL, NULL);
    switch (err) {
    case ESP_OK:
        ble_actions_sound_renamed(argv[1], argv[2]);
        printf("%s is now %s\n", argv[1], argv[2]);
        return 0;
    case ESP_ERR_INVALID_ARG:
        printf("ids: a-z, 0-9, _ and -, at most 48 characters\n");
        break;
    case ESP_ERR_NOT_FOUND:
        printf("no sound %s\n", argv[1]);
        break;
    case ESP_ERR_NOT_ALLOWED:
        printf("%s already exists\n", argv[2]);
        break;
    default:
        printf("rename failed: %s (an upload runs, the sound plays or the sounds are unavailable)\n",
               esp_err_to_name(err));
        break;
    }
    return 1;
}

static int cmd_format_sounds(int argc, char **argv)
{
    if (!confirmed(argc, argv)) {
        printf("usage: format-sounds yes   (formats LittleFS and deletes every sound)\n");
        return 1;
    }
    player_stop();
    esp_err_t err = storage_format_sounds();
    printf("format-sounds: %s\n", esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

void admin_cmds_register(void)
{
    static const esp_console_cmd_t commands[] = {
        {.command = "secrets", .help = "Show the setup AP password and the API tokens (USB only)", .func = cmd_secrets},
        {.command = "wifi", .help = "Show the Wi-Fi state", .func = cmd_wifi},
        {.command = "service", .help = "Open the setup AP for 10 minutes", .func = cmd_service},
        {.command = "wifi-set", .help = "Store Wi-Fi credentials over USB and restart", .hint = "<ssid> [-p]",
         .func = cmd_wifi_set},
        {.command = "wifi-forget", .help = "Delete the Wi-Fi credentials and restart", .hint = "yes",
         .func = cmd_wifi_forget},
        {.command = "sounds", .help = "List the sound library", .func = cmd_sounds},
        {.command = "say", .help = "Queue a sound by id through the player", .hint = "<id> [high|normal|low]",
         .func = cmd_say},
        {.command = "mute", .help = "Show or set and save the mute state", .hint = "[on|off]", .func = cmd_mute},
        {.command = "wifi-drop", .help = "Test aid: drop the Wi-Fi link once and let it reconnect",
         .func = cmd_wifi_drop},
        {.command = "random", .help = "Queue a random sound (from a category)", .hint = "[category]",
         .func = cmd_random},
        {.command = "queue", .help = "Show the player state", .func = cmd_queue},
        {.command = "rename", .help = "Give a sound a new id; the button actions follow it", .hint = "<id> <new-id>",
         .func = cmd_rename},
        {.command = "fw", .help = "Show the firmware version, slot and update state", .func = cmd_fw},
        {.command = "format-sounds", .help = "Format the sound library (deletes every sound)", .hint = "yes",
         .func = cmd_format_sounds},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&commands[i]));
    }
}

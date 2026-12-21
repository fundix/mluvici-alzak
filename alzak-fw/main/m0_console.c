#include "m0_console.h"

#include <inttypes.h>
#include "admin_cmds.h"
#include "bt_cmds.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "storage.h"

static const char *TAG = "console";

#define LOOP_MAX_COUNT       1000
#define LOOP_DEFAULT_GAP_MS  500
#define LOOP_CLIP_TIMEOUT_MS 15000
/* With Wi-Fi up, its and lwIP's buffers move the free heap by a few hundred bytes between clips.
   A leak of 6 B per clip still fails a 100-clip loop. */
#define LOOP_HEAP_JITTER_B   512

static bool parse_long(const char *s, long lo, long hi, long *out)
{
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (*s == '\0' || *end != '\0' || v < lo || v > hi) {
        return false;
    }
    *out = v;
    return true;
}

static bool parse_format(const char *s, audio_format_t *out)
{
    if (strcmp(s, "mp3") == 0) {
        *out = AUDIO_FORMAT_MP3;
    } else if (strcmp(s, "wav") == 0) {
        *out = AUDIO_FORMAT_WAV;
    } else {
        return false;
    }
    return true;
}

static void print_heap(const char *label)
{
    printf("%sheap free %u B, min %u B, largest block %u B\n", label,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

static int cmd_play(int argc, char **argv)
{
    audio_format_t format = AUDIO_FORMAT_MP3;
    if (argc > 2 || (argc == 2 && !parse_format(argv[1], &format))) {
        printf("usage: play [mp3|wav]\n");
        return 1;
    }
    audio_clip_t clip;
    m0_test_clip(format, &clip);
    esp_err_t err = audio_engine_play(&clip);
    if (err != ESP_OK) {
        printf("play: %s\n", esp_err_to_name(err));
        return 1;
    }
    return 0;
}

static int cmd_stop(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    player_stop();       /* empties the queue and stops its clip, like POST /stop */
    audio_engine_stop(); /* also stops a diagnostic clip played outside the queue */
    return 0;
}

static int cmd_vol(int argc, char **argv)
{
    long v;
    if (argc == 2 && parse_long(argv[1], 0, 100, &v)) {
        audio_engine_set_volume((uint8_t)v);
        /* Same stored setting as PATCH /settings, so the volume survives a restart. */
        storage_settings_t s;
        esp_err_t err = storage_settings_load(&s);
        if (err == ESP_OK) {
            s.volume_pct = (uint8_t)v;
            err = storage_settings_save(&s);
        }
        if (err != ESP_OK) {
            printf("applied but not saved: %s\n", esp_err_to_name(err));
        }
    } else if (argc != 1) {
        printf("usage: vol [0-100]\n");
        return 1;
    }
    printf("volume %u %% of max %u %% full scale\n", audio_engine_get_volume(), audio_engine_get_max_gain());
    return 0;
}

static int cmd_maxgain(int argc, char **argv)
{
    long v;
    if (argc == 2 && parse_long(argv[1], 5, 100, &v)) {
        audio_engine_set_max_gain((uint8_t)v);
        printf("not saved: put the final value in CONFIG_ALZAK_AUDIO_MAX_GAIN_PCT\n");
    } else if (argc != 1) {
        printf("usage: maxgain [5-100]\n");
        return 1;
    }
    printf("max %u %% full scale, volume %u %%\n", audio_engine_get_max_gain(), audio_engine_get_volume());
    return 0;
}

static int cmd_stats(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    audio_engine_stats_t st;
    audio_engine_get_stats(&st);
    printf("clips: started %" PRIu32 ", completed %" PRIu32 ", stopped %" PRIu32 ", failed %" PRIu32
           ", rejected %" PRIu32 "\n", st.started, st.completed, st.stopped, st.failed, st.rejected);
    printf("output: underruns %" PRIu32 ", write errors %" PRIu32 "\n", st.underruns, st.sink_errors);
    printf("last clip: latency %" PRIu32 " us, duration %" PRIu32 " ms, last error %s\n",
           st.last_latency_us, st.last_duration_ms, esp_err_to_name(st.last_error));
    /* What the DMA holds is heard after a chunk is handed over: add it to both times for the speaker. */
    printf("last stop: %" PRIu32 " us to the faded chunk in the output, DMA holds up to %d ms more\n",
           st.last_stop_us,
           CONFIG_ALZAK_AUDIO_DMA_DESC_NUM * CONFIG_ALZAK_AUDIO_DMA_FRAME_NUM * 1000 / AUDIO_SAMPLE_RATE_HZ);
    if (st.stack_free_min > 0) {
        printf("audio task stack free (min): %" PRIu32 " B\n", st.stack_free_min);
    } else {
        printf("audio task stack free (min): measured after the first clip\n");
    }
    printf("volume %u %% of max %u %% full scale\n", audio_engine_get_volume(), audio_engine_get_max_gain());
    print_heap("");
    printf("uptime %" PRId64 " s\n", esp_timer_get_time() / 1000000);
    return 0;
}

static int cmd_loop(int argc, char **argv)
{
    long count = 0;
    long gap_ms = LOOP_DEFAULT_GAP_MS;
    audio_format_t format = AUDIO_FORMAT_MP3;
    if (argc < 2 || argc > 4 || !parse_long(argv[1], 1, LOOP_MAX_COUNT, &count) ||
        (argc > 2 && !parse_format(argv[2], &format)) ||
        (argc > 3 && !parse_long(argv[3], 0, 60000, &gap_ms))) {
        printf("usage: loop <count 1-%d> [mp3|wav] [gap_ms]\n", LOOP_MAX_COUNT);
        return 1;
    }

    audio_clip_t clip;
    m0_test_clip(format, &clip);
    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);
    size_t heap_after_first = 0;
    long played = 0;
    long refused = 0;
    bool stalled = false;

    for (long i = 0; i < count; i++) {
        if (audio_engine_play(&clip) != ESP_OK) {
            refused++;
        }
        if (!audio_engine_wait_idle(LOOP_CLIP_TIMEOUT_MS)) {
            printf("clip %ld did not finish within %d ms: audio task stuck\n", i + 1, LOOP_CLIP_TIMEOUT_MS);
            stalled = true;
            break;
        }
        played++;
        if (i == 0) {
            heap_after_first = heap_caps_get_free_size(MALLOC_CAP_8BIT);
        }
        if ((i + 1) % 10 == 0) {
            printf("%ld/%ld\n", i + 1, count);
        }
        if (gap_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(gap_ms));
        }
    }

    audio_engine_get_stats(&after);
    const size_t heap_end = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    const uint32_t completed = after.completed - before.completed;
    printf("loop: %ld of %ld requested, completed %" PRIu32 ", stopped %" PRIu32 ", failed %" PRIu32
           ", refused %ld\n", played, count, completed, after.stopped - before.stopped,
           after.failed - before.failed, refused);
    printf("output: underruns %" PRIu32 ", write errors %" PRIu32 "\n",
           after.underruns - before.underruns, after.sink_errors - before.sink_errors);
    printf("heap free after clip 1: %u B, at the end: %u B (%+d B, allowed -%d B)\n", (unsigned)heap_after_first,
           (unsigned)heap_end, (int)heap_end - (int)heap_after_first, LOOP_HEAP_JITTER_B);
    print_heap("now: ");
    printf("audio task stack free (min): %" PRIu32 " B\n", after.stack_free_min);

    const bool ok = !stalled && refused == 0 && completed == (uint32_t)count &&
                    after.underruns == before.underruns && after.sink_errors == before.sink_errors &&
                    heap_end + LOOP_HEAP_JITTER_B >= heap_after_first;
    printf("%s\n", ok ? "LOOP OK" : "LOOP FAILED");
    return ok ? 0 : 1;
}

void m0_console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "alzak>";
    repl_cfg.task_stack_size = 6144;
    repl_cfg.max_cmdline_length = 128;
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    /* Hydro board: GPIO 21 (UART0 TX) drives the amplifier, the console is on the USB port */
    esp_console_dev_usb_serial_jtag_config_t usb_cfg = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_usb_serial_jtag(&usb_cfg, &repl_cfg, &repl);
#else
    esp_console_dev_uart_config_t uart_cfg = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_uart(&uart_cfg, &repl_cfg, &repl);
#endif
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "console unavailable: %s", esp_err_to_name(err));
        return;
    }

    static const esp_console_cmd_t commands[] = {
        {.command = "play", .help = "Play the test phrase once", .hint = "[mp3|wav]", .func = cmd_play},
        {.command = "stop", .help = "Stop playback with a short fade-out and empty the queue", .func = cmd_stop},
        {.command = "vol", .help = "Show or set and save the volume (% of the calibrated maximum)", .hint = "[0-100]",
         .func = cmd_vol},
        {.command = "maxgain", .help = "Show or set the calibrated maximum (% of full scale), not saved",
         .hint = "[5-100]", .func = cmd_maxgain},
        {.command = "loop", .help = "Play the test phrase repeatedly and report memory and dropouts",
         .hint = "<count> [mp3|wav] [gap_ms]", .func = cmd_loop},
        {.command = "stats", .help = "Show playback counters, stack and heap", .func = cmd_stats},
    };
    esp_console_register_help_command();
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&commands[i]));
    }
    admin_cmds_register();
    bt_cmds_register();
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

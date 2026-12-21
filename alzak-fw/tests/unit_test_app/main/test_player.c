#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "player.h"
#include "unity.h"

#define LOW    PLAYER_PRIORITY_LOW
#define NORMAL PLAYER_PRIORITY_NORMAL
#define HIGH   PLAYER_PRIORITY_HIGH

/* ---- Fakes: a library, an engine that records calls, a clock and a scripted random ---- */

typedef struct { const char *id, *category; bool present; } fake_sound_t;

#define FAKE_SOUNDS 14
#define FAKE_LOG    64

static fake_sound_t s_library[FAKE_SOUNDS];

static struct {
    int64_t now;
    uint32_t random;
    int fail_plays;              /* the next n play() calls fail as if the engine were busy */
    unsigned plays;              /* play() calls, failed ones included */
    char played[FAKE_LOG][PLAYER_ID_MAX + 1];
    unsigned stops;
} F;

static const fake_sound_t LIBRARY[FAKE_SOUNDS] = {
    {"tiket", "office", true},  {"zaloz_tiket", "office", true}, {"lokalne", "dev", true},
    {"produkce", "dev", true},  {"patek", "deploy", true},       {"feature", "dev", true},
    {"m1", "misc", true},       {"m2", "misc", true},            {"m3", "misc", true},
    {"m4", "misc", true},       {"m5", "misc", true},            {"m6", "misc", true},
    {"m7", "misc", true},       {"m8", "misc", true},
};

static esp_err_t fake_play(const char *id, void *ctx)
{
    strlcpy(F.played[F.plays++ % FAKE_LOG], id, sizeof(F.played[0]));
    if (F.fail_plays > 0) {
        F.fail_plays--;
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static void fake_stop(void *ctx) { F.stops++; }
static int64_t fake_now(void *ctx) { return F.now; }
static uint32_t fake_random(void *ctx) { return F.random; }

/* Index of id in the library, or -1. */
static int find(const char *id)
{
    for (int i = 0; i < FAKE_SOUNDS; i++) {
        if (s_library[i].present && strcmp(s_library[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

static bool fake_exists(const char *id, void *ctx) { return find(id) >= 0; }

static size_t fake_list(const char *category, char (*ids)[PLAYER_ID_MAX + 1], size_t max, void *ctx)
{
    size_t n = 0;
    for (size_t i = 0; i < FAKE_SOUNDS && n < max; i++) {
        if (s_library[i].present && (category == NULL || strcmp(s_library[i].category, category) == 0)) {
            strlcpy(ids[n++], s_library[i].id, PLAYER_ID_MAX + 1);
        }
    }
    return n;
}

static void library_remove(const char *id) { s_library[find(id)].present = false; }

static const player_ops_t FAKE_OPS = {
    .play = fake_play, .stop = fake_stop, .exists = fake_exists,
    .list = fake_list, .now_ms = fake_now, .random = fake_random,
};

static void setup(bool muted)
{
    memset(&F, 0, sizeof(F));
    F.now = 1000000;
    memcpy(s_library, LIBRARY, sizeof(s_library));
    TEST_ASSERT_EQUAL(ESP_OK, player_init(&FAKE_OPS, muted));
}

static const char *last_played(void)
{
    TEST_ASSERT_TRUE(F.plays > 0);
    return F.played[(F.plays - 1) % FAKE_LOG];
}

static player_info_t info(void)
{
    player_info_t i;
    player_get_info(&i);
    return i;
}

/* The engine reports the end of the clip that plays. */
static void finish(bool completed)
{
    player_info_t i = info();
    TEST_ASSERT_TRUE(i.playing);
    player_clip_done(i.current_id, completed);
}

static void expect_queued(player_result_t r, const char *id)
{
    TEST_ASSERT_EQUAL(PLAYER_QUEUED, r.status);
    TEST_ASSERT_EQUAL_STRING(id, r.id);
    TEST_ASSERT_TRUE(r.request_id > 0);
}

static void queue(const char *id, player_priority_t priority) { expect_queued(player_play_id(id, priority), id); }
static player_status_t status_of(const char *id) { return player_play_id(id, NORMAL).status; }

/* Queues the ids at normal priority, in order. */
static void queue_list(const char *const ids[], size_t n)
{
    for (size_t k = 0; k < n; k++) {
        queue(ids[k], NORMAL);
    }
}
#define QUEUE(...) queue_list((const char *const[]){__VA_ARGS__}, \
                              sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *))

/* ---- Queue and priorities ---- */
TEST_CASE("player: plays at once when idle and queues behind", "[player]")
{
    setup(false);
    player_result_t a = player_play_id("tiket", NORMAL);
    expect_queued(a, "tiket");
    TEST_ASSERT_EQUAL_STRING("tiket", last_played());
    player_result_t b = player_play_id("lokalne", NORMAL);
    expect_queued(b, "lokalne");
    TEST_ASSERT_TRUE(b.request_id > a.request_id);
    player_info_t i = info();
    TEST_ASSERT_TRUE(i.playing);
    TEST_ASSERT_EQUAL_STRING("tiket", i.current_id);
    TEST_ASSERT_EQUAL_UINT32(a.request_id, i.current_request_id);
    TEST_ASSERT_EQUAL_UINT32(1, i.queue_len);
    finish(true);
    i = info();
    TEST_ASSERT_EQUAL_STRING("lokalne", last_played());
    TEST_ASSERT_EQUAL_UINT32(b.request_id, i.current_request_id);
    TEST_ASSERT_EQUAL_UINT32(0, i.queue_len);
    TEST_ASSERT_EQUAL_STRING("tiket", i.last_completed_id);
    finish(true);
    TEST_ASSERT_FALSE(info().playing);
    TEST_ASSERT_EQUAL_STRING("", info().current_id);
    TEST_ASSERT_EQUAL(2, F.plays);
    TEST_ASSERT_EQUAL(0, F.stops);
}

TEST_CASE("player: priorities high normal low, arrival order within", "[player]")
{
    setup(false);
    queue("m1", LOW); /* plays */
    queue("m2", LOW);
    queue("m3", NORMAL);
    queue("m4", HIGH);
    queue("m5", NORMAL);
    queue("m6", HIGH);
    queue("m7", (player_priority_t)42); /* unknown: normal */
    /* a higher priority never interrupts the clip that plays */
    TEST_ASSERT_EQUAL(0, F.stops);
    TEST_ASSERT_EQUAL_STRING("m1", info().current_id);
    static const char *const order[] = {"m4", "m6", "m3", "m5", "m7", "m2"};
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); k++) {
        finish(true);
        TEST_ASSERT_EQUAL_STRING(order[k], last_played());
    }
    finish(true);
    TEST_ASSERT_FALSE(info().playing);
}

TEST_CASE("player: at most eight waiting, refuses unknown ids", "[player]")
{
    setup(false);
    QUEUE("m1", "m2", "m3", "m4", "m5", "m6", "m7", "m8", "tiket"); /* one plays, eight wait */
    TEST_ASSERT_EQUAL_UINT32(PLAYER_QUEUE_MAX, info().queue_len);
    TEST_ASSERT_EQUAL(PLAYER_ERR_QUEUE_FULL, player_play_id("patek", HIGH).status);
    TEST_ASSERT_EQUAL(PLAYER_ERR_QUEUE_FULL, player_play_category("deploy", NORMAL).status);
    TEST_ASSERT_EQUAL(1, F.plays);
    setup(false);
    char long_id[PLAYER_ID_MAX + 2];
    memset(long_id, 'a', sizeof(long_id) - 1);
    long_id[sizeof(long_id) - 1] = '\0';
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, status_of("nope"));
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, status_of(NULL));
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, status_of(""));
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, status_of(long_id));
    TEST_ASSERT_EQUAL(0, F.plays);
    TEST_ASSERT_FALSE(player_sound_in_use(NULL));
    player_ops_t bad = FAKE_OPS;
    bad.play = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, player_init(&bad, false));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, player_init(NULL, false));
}

/* ---- Repetition rules ---- */
TEST_CASE("player: same id refused while it waits or plays", "[player]")
{
    setup(false);
    queue("tiket", NORMAL);
    queue("lokalne", LOW);
    player_result_t r = player_play_id("tiket", HIGH);
    TEST_ASSERT_EQUAL(PLAYER_ERR_DUPLICATE, r.status);
    TEST_ASSERT_EQUAL_STRING("tiket", r.id);
    TEST_ASSERT_EQUAL(PLAYER_ERR_DUPLICATE, player_play_id("lokalne", HIGH).status);
    TEST_ASSERT_TRUE(player_sound_in_use("tiket"));
    TEST_ASSERT_TRUE(player_sound_in_use("lokalne"));
    TEST_ASSERT_FALSE(player_sound_in_use("patek"));
    TEST_ASSERT_EQUAL(1, F.plays);
    /* ten requests within a second: played once; the same burst after it completed: cooldown */
    setup(false);
    int queued = 0;
    for (int k = 0; k < 10; k++, F.now += 100) {
        player_status_t st = status_of("tiket");
        queued += st == PLAYER_QUEUED;
        TEST_ASSERT_TRUE(st == PLAYER_QUEUED || st == PLAYER_ERR_DUPLICATE);
    }
    TEST_ASSERT_EQUAL(1, queued);
    finish(true);
    for (int k = 0; k < 10; k++, F.now += 100) {
        TEST_ASSERT_EQUAL(PLAYER_ERR_COOLDOWN, status_of("tiket"));
    }
    TEST_ASSERT_EQUAL(1, F.plays);
}

TEST_CASE("player: cooldown after completion only", "[player]")
{
    setup(false);
    queue("tiket", NORMAL);
    const int64_t done_at = F.now;
    finish(true);
    F.now = done_at + 4000;
    player_result_t r = player_play_id("tiket", HIGH);
    TEST_ASSERT_EQUAL(PLAYER_ERR_COOLDOWN, r.status);
    TEST_ASSERT_EQUAL_UINT32(6000, r.retry_after_ms);
    TEST_ASSERT_EQUAL_STRING("tiket", r.id);
    F.now = done_at + PLAYER_COOLDOWN_MS - 1;
    TEST_ASSERT_EQUAL_UINT32(1, player_play_id("tiket", NORMAL).retry_after_ms);
    F.now = done_at + PLAYER_COOLDOWN_MS;
    queue("tiket", NORMAL);
    player_stop(); /* stopped: no cooldown */
    TEST_ASSERT_EQUAL(1, F.stops);
    finish(false);
    queue("tiket", NORMAL);
    finish(false); /* failed (the engine reports it as not completed): no cooldown */
    queue("tiket", NORMAL);
    TEST_ASSERT_EQUAL(4, F.plays);
    /* many ids cool down at once */
    setup(false);
    for (size_t k = 0; k < FAKE_SOUNDS; k++) {
        queue(s_library[k].id, NORMAL);
        F.now += 10;
        finish(true);
    }
    for (size_t k = 0; k < FAKE_SOUNDS; k++) {
        r = player_play_id(s_library[k].id, NORMAL);
        TEST_ASSERT_EQUAL(PLAYER_ERR_COOLDOWN, r.status);
        TEST_ASSERT_EQUAL_UINT32(PLAYER_COOLDOWN_MS - 10 * (FAKE_SOUNDS - k - 1), r.retry_after_ms);
    }
    F.now += PLAYER_COOLDOWN_MS;
    queue("tiket", NORMAL);
    queue("m8", NORMAL);
}

/* ---- Stop, mute, maintenance ---- */
TEST_CASE("player: stop clears a full queue", "[player]")
{
    setup(false);
    QUEUE("m1", "m2", "m3", "m4", "m5", "m6", "m7", "m8", "tiket"); /* one plays, eight wait */
    player_stop();
    TEST_ASSERT_EQUAL(1, F.stops);
    TEST_ASSERT_EQUAL_UINT32(0, info().queue_len);
    TEST_ASSERT_TRUE(info().playing); /* until the engine reports the end of the fade-out */
    TEST_ASSERT_FALSE(player_sound_in_use("m2"));
    finish(false);
    TEST_ASSERT_FALSE(info().playing);
    TEST_ASSERT_EQUAL(1, F.plays);
    queue("m2", NORMAL);
    TEST_ASSERT_EQUAL_STRING("m2", last_played());
    player_stop();
    player_stop(); /* twice while the fade-out runs */
    finish(false);
    player_stop(); /* idle: nothing to stop */
    TEST_ASSERT_EQUAL(3, F.stops);
}

TEST_CASE("player: mute and maintenance stop, clear and refuse", "[player]")
{
    setup(false);
    QUEUE("tiket", "lokalne");
    player_set_muted(true);
    TEST_ASSERT_TRUE(player_is_muted());
    TEST_ASSERT_EQUAL(1, F.stops);
    TEST_ASSERT_EQUAL_UINT32(0, info().queue_len);
    TEST_ASSERT_EQUAL(PLAYER_ERR_MUTED, player_play_id("patek", HIGH).status);
    TEST_ASSERT_EQUAL(PLAYER_ERR_MUTED, player_play_category("dev", NORMAL).status);
    TEST_ASSERT_EQUAL(PLAYER_ERR_MUTED, player_play_last(NORMAL).status);
    finish(false);
    TEST_ASSERT_EQUAL(1, F.plays);
    player_set_muted(false);
    TEST_ASSERT_FALSE(player_is_muted());
    queue("patek", NORMAL);
    /* maintenance (firmware update) wins over mute */
    queue("lokalne", NORMAL);
    player_set_maintenance(true);
    TEST_ASSERT_EQUAL(2, F.stops);
    TEST_ASSERT_EQUAL_UINT32(0, info().queue_len);
    TEST_ASSERT_EQUAL(PLAYER_ERR_MAINTENANCE, player_play_id("tiket", HIGH).status);
    TEST_ASSERT_EQUAL(PLAYER_ERR_MAINTENANCE, player_play_category(NULL, NORMAL).status);
    TEST_ASSERT_EQUAL(PLAYER_ERR_MAINTENANCE, player_play_last(NORMAL).status);
    player_set_muted(true);
    TEST_ASSERT_EQUAL(PLAYER_ERR_MAINTENANCE, status_of("tiket"));
    player_set_muted(false);
    finish(false);
    player_set_maintenance(false);
    queue("tiket", NORMAL);
    /* the stored mute state applies from the start */
    setup(true);
    TEST_ASSERT_TRUE(player_is_muted());
    TEST_ASSERT_EQUAL(PLAYER_ERR_MUTED, status_of("tiket"));
    TEST_ASSERT_EQUAL(0, F.plays);
}

/* ---- Random choice and repeat ---- */
TEST_CASE("player: random choice of an available id, avoiding the last", "[player]")
{
    setup(false);
    /* dev: lokalne, produkce, feature */
    F.random = 1;
    expect_queued(player_play_category("dev", NORMAL), "produkce");
    finish(true);
    /* produkce cools down: random picks among lokalne and feature */
    expect_queued(player_play_category("dev", NORMAL), "feature");
    finish(true);
    /* every cooldown over: the last played (feature) is skipped while another one is available;
       2 picks lokalne of {lokalne, produkce} (of all three it would pick feature) */
    F.now += 2 * PLAYER_COOLDOWN_MS;
    F.random = 2;
    expect_queued(player_play_category("dev", NORMAL), "lokalne");
    finish(true);
    /* one sound in the category: the last played may repeat */
    expect_queued(player_play_category("deploy", NORMAL), "patek");
    finish(true);
    F.now += 2 * PLAYER_COOLDOWN_MS;
    expect_queued(player_play_category("deploy", NORMAL), "patek");
    finish(false);
    /* the whole library: NULL and "" */
    F.random = 0;
    expect_queued(player_play_category(NULL, NORMAL), "tiket");
    finish(false);
    F.random = 7;
    expect_queued(player_play_category("", NORMAL), "m3"); /* index 7 of the 13 without tiket */
    finish(false);
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, player_play_category("nothing", NORMAL).status);
    /* nothing available in office: tiket plays, zaloz_tiket waits */
    setup(false);
    QUEUE("tiket", "zaloz_tiket");
    player_result_t r = player_play_category("office", NORMAL);
    TEST_ASSERT_EQUAL(PLAYER_ERR_DUPLICATE, r.status);
    TEST_ASSERT_EQUAL_STRING("", r.id);
    /* both complete, 3 s apart: the smallest wait is reported */
    finish(true);
    F.now += 3000;
    finish(true);
    F.now += 1000;
    r = player_play_category("office", NORMAL);
    TEST_ASSERT_EQUAL(PLAYER_ERR_COOLDOWN, r.status);
    TEST_ASSERT_EQUAL_UINT32(PLAYER_COOLDOWN_MS - 4000, r.retry_after_ms);
    TEST_ASSERT_EQUAL_STRING("tiket", r.id);
    /* deleted sounds are no candidates */
    library_remove("tiket");
    library_remove("zaloz_tiket");
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, player_play_category("office", NORMAL).status);
}

TEST_CASE("player: play last repeats the last completed clip", "[player]")
{
    setup(false);
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, player_play_last(NORMAL).status);
    queue("tiket", NORMAL);
    finish(true);
    queue("patek", NORMAL);
    player_stop();
    finish(false); /* stopped: not the last completed one */
    /* skips the cooldown of tiket, but not the duplicate rule */
    TEST_ASSERT_EQUAL(PLAYER_ERR_COOLDOWN, status_of("tiket"));
    expect_queued(player_play_last(NORMAL), "tiket");
    TEST_ASSERT_EQUAL_STRING("tiket", last_played());
    TEST_ASSERT_EQUAL(PLAYER_ERR_DUPLICATE, player_play_last(HIGH).status);
    finish(true);
    library_remove("tiket");
    TEST_ASSERT_EQUAL(PLAYER_ERR_NOT_FOUND, player_play_last(NORMAL).status);
}

/* ---- Engine interplay ---- */
TEST_CASE("player: a refused start drops the request and starts the next", "[player]")
{
    setup(false);
    F.fail_plays = 1;
    queue("tiket", NORMAL);
    TEST_ASSERT_EQUAL(1, F.plays);
    TEST_ASSERT_FALSE(info().playing);
    TEST_ASSERT_FALSE(player_sound_in_use("tiket"));
    QUEUE("m1", "m2", "m3");
    F.fail_plays = 1;
    finish(true); /* m2 is refused, m3 starts; m2 is not retried */
    TEST_ASSERT_EQUAL(4, F.plays);
    TEST_ASSERT_EQUAL_STRING("m2", F.played[2]);
    TEST_ASSERT_EQUAL_STRING("m3", last_played());
    finish(true);
    TEST_ASSERT_EQUAL(4, F.plays);
    /* every waiting request refused: the queue drains, nothing is stuck */
    QUEUE("m4", "m5", "m6");
    F.fail_plays = 10;
    finish(true);
    TEST_ASSERT_EQUAL(7, F.plays);
    TEST_ASSERT_FALSE(info().playing);
    TEST_ASSERT_EQUAL_UINT32(0, info().queue_len);
}

TEST_CASE("player: ignores the end of a clip it did not start", "[player]")
{
    setup(false);
    player_clip_done("test_phrase.mp3", true); /* idle: a console clip ended */
    TEST_ASSERT_EQUAL_STRING("", info().last_completed_id);
    QUEUE("tiket", "lokalne");
    player_clip_done("test_phrase.wav", true);
    player_clip_done("lokalne", true); /* waits, does not play */
    player_clip_done(NULL, true);
    player_info_t i = info();
    TEST_ASSERT_EQUAL_STRING("tiket", i.current_id);
    TEST_ASSERT_EQUAL_UINT32(1, i.queue_len);
    TEST_ASSERT_EQUAL_STRING("", i.last_completed_id);
    TEST_ASSERT_EQUAL(1, F.plays);
    player_clip_done("tiket", true);
    TEST_ASSERT_EQUAL_STRING("lokalne", info().current_id);
    TEST_ASSERT_EQUAL_STRING("tiket", info().last_completed_id);
    player_clip_done("tiket", true); /* a second report of the same end changes nothing */
    TEST_ASSERT_EQUAL_STRING("lokalne", info().current_id);
    TEST_ASSERT_EQUAL(2, F.plays);
}

/* ---- Concurrent callers (HTTP handlers, button, audio task) ---- */
static volatile bool s_hammer_run;

static void hammer_task(void *arg)
{
    static const char *const ids[] = {"tiket", "lokalne", "m1", "m2", "m3", "patek"};
    unsigned k = (unsigned)(uintptr_t)arg;
    while (s_hammer_run) {
        k++;
        player_play_id(ids[k % 6], (player_priority_t)(k % 3));
        player_play_category(k % 2 ? "misc" : NULL, LOW);
        if (k % 7 == 0) {
            player_stop();
        }
        vTaskDelay(1);
    }
    vTaskDelete(NULL);
}

TEST_CASE("player: concurrent callers keep the rules", "[player]")
{
    setup(false);
    s_hammer_run = true;
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(hammer_task, "hammer1", 3072, (void *)1, 5, NULL));
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(hammer_task, "hammer2", 3072, (void *)2, 5, NULL));
    for (int round = 0; round < 300; round++) {
        player_info_t i = info();
        TEST_ASSERT_TRUE(i.queue_len <= PLAYER_QUEUE_MAX);
        if (i.playing) {
            player_clip_done(i.current_id, round % 3 != 0); /* the audio task reports ends */
        }
        F.now += 50;
        vTaskDelay(1);
    }
    s_hammer_run = false;
    vTaskDelay(pdMS_TO_TICKS(50));
    player_stop();
    if (info().playing) {
        finish(false);
    }
    TEST_ASSERT_FALSE(info().playing);
    TEST_ASSERT_EQUAL_UINT32(0, info().queue_len);
    TEST_ASSERT_TRUE(F.plays > 10);
}

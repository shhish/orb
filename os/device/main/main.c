/*
 * Orb 2 on the board: touch, buttons, battery and power around the shell.
 *
 * Time comes from the network; until then, "clock" over USB sets it.
 *
 * Dev commands (os/orb send): "netdrop" (drop Wi-Fi), "clock SECONDS" (local time), "ask
 * FROM|QUESTION|PROJECT", "back", "face", "rest" (Always On now), "speechtest" (a tone
 * through the spoken-reply player), "lighttest" (a light sent its own brightness).
 */
#include <math.h>
#include <stdio.h>
#include <sys/time.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_touch.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ota.h"
#include "power.h"
#include "orb_board.h"

#include "devlink.h"
#include "gfx.h"
#include "link.h"
#include "net.h"
#include "present.h"
#include "shell.h"
#include "sound.h"

static const char *TAG = "orb";

#define GLASS_POOL_PX (6 * 1024)
#define BRIGHT 65
#define DIM 18
#define AMBIENT 8
/* On power the Orb rests as an Always On clock; on battery it dims, then
 * goes dark. */
#define DIM_AFTER_US (20 * 1000000LL)
#define AMBIENT_AFTER_US (2 * 60 * 1000000LL)
#define OFF_AFTER_US (60 * 1000000LL)
/* US Eastern. To come from the hub with the rest of the settings. */
#define TIMEZONE "EST5EDT,M3.2.0,M11.1.0"

/* Local wall-clock seconds, the shell's idea of time. */
static double local_now(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    time_t now = tv.tv_sec;
    struct tm utc;
    gmtime_r(&now, &utc);
    utc.tm_isdst = -1;
    return (double)now + difftime(now, mktime(&utc)) + tv.tv_usec / 1e6;
}

static gfx_frame_t s_frames[2];
static shell_t *s_shell;      /* PSRAM: only the screen task touches it, and TLS needs the internal kind */
static QueueHandle_t s_commands;
static world_t *s_world;       /* PSRAM: the shell keeps the copy it draws */
/* Set while the finger on the glass is a development injection. */
static bool s_injected;
static bool s_voice_test;
/* "rest": act as if idle for a while, to check Always On. */
static bool s_rest;
/* "sleeptest N": rest as on battery for N seconds, even on USB. */
static int64_t s_sleep_test_until;

/* Only the owner's own finger answers a real card. */
static void on_answer(void *ctx, const char *card, const char *option)
{
    (void)ctx;
    if (s_injected || !strncmp(card, "sample-", 7)) {
        printf("ANSWER not sent (injected or sample): %s\n", option);
        return;
    }
    link_answer(card, option);
}

/* What the screen loop tells the housekeeping task, and back. */
static volatile int s_battery = -1, s_brightness_now;
static volatile bool s_charging, s_usb, s_time_set;
static volatile double s_utc_offset;
static char s_stats[200];
static volatile bool s_stats_ready;

/* Everything that can block, off the screen loop: the power chip, the radio's
 * state, the hub's power report and all printing. */
/* Best scores, kept across restarts. Flash writes need an internal stack, so
 * the housekeeping task does them, off the screen loop. */
static int s_best[SHELL_KEPT];
static volatile bool s_best_waiting;

static void best_scores(bool save)
{
    static const char *const KEYS[SHELL_KEPT] = { "vault", "echo", "tether", "ward", "vault_day", "vault_run", "volume" };
    nvs_handle_t h;
    if (nvs_open("orb2_play", save ? NVS_READWRITE : NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    for (int i = 0; i < SHELL_KEPT; i++) {
        int32_t v = s_best[i];
        if (save) {
            nvs_set_i32(h, KEYS[i], v);
        } else if (nvs_get_i32(h, KEYS[i], &v) == ESP_OK) {
            s_best[i] = (int)v;
        }
    }
    if (save) {
        nvs_commit(h);
    }
    nvs_close(h);
}

/* Dark on battery, the radio goes off after a while and comes back now and then,
 * long enough for a question from the Mac to light the Orb. */
#define REST_AFTER_US (2 * 60 * 1000000LL)
#define CHECK_IN_EVERY_US (12 * 60 * 1000000LL)
#define CHECK_IN_FOR_US (12 * 1000000LL)
#define CELL_EMPTY_MV 3250          /* below this a flat cell starts to be a damaged one */
static TaskHandle_t s_house;
static volatile bool s_radio_off, s_was_online;
static volatile int64_t s_rest_test_until;

static void radio(bool off)
{
    if (off != s_radio_off) {
        s_radio_off = off;
        link_rest(off);
        xTaskNotifyGive(s_house);   /* the driver blocks: not here */
    }
}

static void housekeeping(void *arg)
{
    unsigned rounds = 0, empty = 0;
    bool quieted = false;
    for (;;) {
        /* After the first connection: nothing at startup should wait for the codecs. */
        if (!quieted && (s_was_online || esp_timer_get_time() > 90 * 1000000LL)) {
            quieted = true;
            sound_codecs_off();
        }
        if (s_best_waiting) {
            s_best_waiting = false;
            best_scores(true);
        }
        static orb_power_t power;           /* a read that fails changes nothing: zeros would look like a pulled cable */
        orb_power_t reading = { 0 };
        bool have = orb_board_power(&reading) == ESP_OK;
        if (have) {
            power = reading;
        }
        s_battery = have ? power.battery_pct : -1;
        s_charging = power.charging;
        if (power.usb && !s_usb && rounds) {
            orb_board_usb_reattach();       /* plugged in while asleep: the host asked, had no answer and gave up */
        }
        s_usb = power.usb;
        empty = have && !power.usb && power.battery_mv > 2500 && power.battery_mv < CELL_EMPTY_MV ? empty + 1 : 0;
        if (empty >= 3) {
            printf("BATTERY %d mV: turning off before the cell is harmed\n", power.battery_mv);
            vTaskDelay(pdMS_TO_TICKS(1500));
            orb_board_power_off();
        }
        net_status_t n;
        net_status(&n);
        if (n.time_set) {
            s_utc_offset = local_now() - (double)time(NULL);
            s_time_set = true;
        }
        link_power_t lp = { .battery_pct = s_battery, .battery_mv = power.battery_mv, .charging = power.charging,
                            .usb = power.usb, .dimmed = s_brightness_now == DIM, .dark = s_brightness_now == 0 };
        link_set_power(&lp);
        char hub[192];
        link_describe(hub, sizeof(hub));
        while (devlink_shooting()) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        /* A line goes to the Mac over the radio: dark on battery, one in thirty. */
        bool resting = !s_usb && s_brightness_now == 0;
        if (!resting || rounds++ % 30 == 0) {
            printf("NET slept=%u connected=%d time=%d rssi=%d reconnects=%lu | HUB %s | internal free=%u min=%u\n", (unsigned)power_slept_ms(), n.connected,
                   n.time_set, n.rssi, (unsigned long)n.reconnects, hub,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
        }
        for (int i = 0; i < 20; i++) {
            if (s_stats_ready) {
                fputs(s_stats, stdout);
                s_stats_ready = false;
#ifdef GFX_PROFILE
                extern volatile uint32_t gfx_prof[8];
                static const char *const names[] = { "rrect", "stroke", "arc", "text", "glass", "clear", "swap" };
                printf("PROF total ms:");
                for (int k = 0; k < 7; k++) {
                    printf(" %s=%.0f", names[k], gfx_prof[k] / 240e3);
                    gfx_prof[k] = 0;
                }
                printf("\n");
#endif
            }
            net_rest(s_radio_off);
            /* The gyroscope is never read, and carrying needs 21 readings a second, not 224. */
            orb_board_motion_configure(false, false);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(s_radio_off ? 2000 : 500));
            net_rest(s_radio_off);
        }
    }
}

/* Like answers, only the owner's own finger switches anything in the house. */
static void on_switch(void *ctx, const char *light, bool on)
{
    (void)ctx;
    if (s_injected) {
        printf("SWITCH not sent (injected): %s %d\n", light, on);
        return;
    }
    link_switch(light, on);
}

/* The room's lights, scenes and room choice: a real finger only. */
static void on_room(void *ctx, shell_room_cmd_t cmd, int level, const char *id)
{
    (void)ctx;
    if (s_injected) {
        printf("ROOM not sent (injected): %d %d %s\n", cmd, level, id);
        return;
    }
    if (cmd == SHELL_ROOM_LEVEL) {
        link_room_level(level);
    } else if (cmd == SHELL_ROOM_LIGHT) {
        link_light_level(id, level);
    } else if (cmd == SHELL_ROOM_SCENE) {
        link_scene(id);
    } else {
        link_room_pick(id);
    }
}

/*
 * Picked up and set down again: the hub works out the room from which room's
 * motion sensor saw you walk in. Carried means the reading leaves its resting
 * value; set down means still again for a second and a half.
 */
typedef struct {
    bool primed;                /* the resting reading starts from a real one */
    bool carried;
    float gx, gy, gz;           /* the resting reading, smoothed */
    int64_t lifted_at, still_since;
} carry_t;

static bool carry_step(carry_t *c, const orb_accel_t *g, int64_t now, unsigned *carried_ms)
{
    if (!c->primed) {
        *c = (carry_t){ .primed = true, .gx = g->x, .gy = g->y, .gz = g->z };
        return false;
    }
    float d = fabsf(g->x - c->gx) + fabsf(g->y - c->gy) + fabsf(g->z - c->gz);
    c->gx += 0.2f * (g->x - c->gx);
    c->gy += 0.2f * (g->y - c->gy);
    c->gz += 0.2f * (g->z - c->gz);
    if (!c->carried) {
        if (d > 0.25f) {
            c->carried = true;
            c->lifted_at = now;
            c->still_since = 0;
        }
        return false;
    }
    if (d > 0.05f) {
        c->still_since = 0;
        return false;
    }
    if (!c->still_since) {
        c->still_since = now;
    }
    if (now - c->still_since < 1500000) {
        return false;
    }
    c->carried = false;
    *carried_ms = (unsigned)((c->still_since - c->lifted_at) / 1000);
    return true;
}

static void command(const char *line)
{
    char copy[96];
    snprintf(copy, sizeof(copy), "%s", line);
    xQueueSend(s_commands, copy, 0);
}

/* No chime at night; the screen still wakes. A timer the owner set rings anyway. */
static bool quiet_hours(void)
{
    time_t local = (time_t)s_shell->clock;
    struct tm tm;
    gmtime_r(&local, &tm);
    return tm.tm_hour >= 22 || tm.tm_hour < 8;
}

/*
 * The microphone and anything that leaves the Orb answer a real finger only:
 * the Mac's test touches can open screens, never record, send or play.
 */
static void on_music(void *ctx, const char *action, int value)
{
    (void)ctx;
    if (!s_injected) {
        link_music(action, value);
    }
}

static void on_todo(void *ctx, shell_todo_cmd_t cmd, int stop)
{
    (void)ctx;
    link_todo(cmd == SHELL_TODO_MOVE ? "move" : cmd == SHELL_TODO_UNDO ? "undo" : "keep", stop);
}

static void on_voice(void *ctx, shell_voice_cmd_t cmd, const char *target, const char *to)
{
    (void)ctx;
    if (cmd == SHELL_VOICE_CANCEL) {
        link_voice_cancel();
    } else if (cmd == SHELL_VOICE_STOP) {
        link_voice_stop();
    } else if (s_injected) {
        return;
    } else if (cmd == SHELL_VOICE_START) {
        s_voice_test = false;
        link_voice_start(target, to);
    } else {
        link_voice_send();
    }
}

/* The path to the Mac and back with silence for audio, written down only. */
static void voice_test(void)
{
    static const int16_t silence[512];
    s_voice_test = true;
    link_voice_start("time", "Test");
    for (int i = 0; i < 30; i++) {
        link_voice_audio(silence, 512, 0);
    }
    link_voice_audio(NULL, 0, 0);
}

static void speech_test_done(const char *why)
{
    printf("SPEECHTEST ended: %s\n", why);
}

/* A second of a soft 440 Hz tone through the speech player, as the hub sends it. */
static void speech_test(void)
{
    static int16_t pcm[480];
    if (!sound_speech_begin(24000, speech_test_done)) {
        printf("SPEECHTEST no buffer\n");
        return;
    }
    for (int chunk = 0; chunk < 50; chunk++) {
        for (int i = 0; i < 480; i++) {
            int n = chunk * 480 + i;
            pcm[i] = (int16_t)(3000 * sinf(2 * 3.14159265f * 440 * n / 24000));
        }
        sound_speech_feed(pcm, 480);
    }
    sound_speech_end();
}

/* Commands run on the UI task, which owns the shell. True if it should wake. */
static bool run(char *line)
{
    if (!strcmp(line, "rest")) {
        s_rest = true;
        return false;
    }
    if (!strcmp(line, "samples")) {           /* a to-do card and a full day, as the hub sends them */
        link_show_samples();
        return true;
    }
    if (!strcmp(line, "voicetest")) {
        voice_test();
        return true;
    }
    if (!strcmp(line, "wake")) {
        return true;
    }
    if (!strcmp(line, "usbreattach")) {
        orb_board_usb_reattach();
        return false;
    }
    if (!strcmp(line, "status")) {
        char hub[192];
        link_describe(hub, sizeof(hub));
        printf("STATUS fw %s | HUB %s | internal free=%u min=%u psram free=%u | battery %d%%%s\n",
               esp_app_get_description()->version, hub, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), s_battery, s_usb ? " on USB" : "");
        return false;
    }
    if (!strcmp(line, "speechtest")) {        /* a spoken reply's path, with a tone for words */
        speech_test();
        return false;
    }
    if (!strcmp(line, "lighttest")) {         /* a light sent the brightness it already has */
        const world_home_t *h = &s_shell->world.home;
        for (int i = 0; i < h->lights; i++) {
            if (h->light[i].reachable) {
                int level = h->light[i].on ? (h->light[i].brightness > 0 ? h->light[i].brightness : 100) : 0;
                printf("LIGHTTEST %s at %d\n", h->light[i].name, level);
                link_light_level(h->light[i].id, level);
                return false;
            }
        }
        printf("LIGHTTEST no reachable light here\n");
        return false;
    }
    if (!strncmp(line, "chime ", 6)) {       /* the speaker path, at a stated volume */
        sound_volume((unsigned)atoi(line + 6));
        sound_chime();
        return false;
    }
    if (!strncmp(line, "resttest ", 9)) {      /* the radio off for some seconds, then speech at the instant it wakes */
        s_rest_test_until = esp_timer_get_time() + atoi(line + 9) * 1000000LL;
        return false;
    }
    if (!strcmp(line, "newscores")) {         /* forget what testing scored; the volume stays */
        memset(s_shell->best, 0, KEPT_VOLUME * sizeof(s_shell->best[0]));
        s_shell->best_changed = true;
        s_injected = false;                     /* test touches never save a score; this does */
        return false;
    }
    if (!strcmp(line, "codecs")) {            /* open and close them: must never upset the link */
        sound_codecs_off();
        return false;
    }
    if (!strncmp(line, "sleeptest ", 10)) {
        s_sleep_test_until = esp_timer_get_time() + atoi(line + 10) * 1000000LL;
        printf("SLEEP test, slept so far %u ms\n", (unsigned)power_slept_ms());
        return false;
    }
    if (!strcmp(line, "netdrop")) {
        net_drop();
        return false;
    }
    if (!strncmp(line, "clock ", 6)) {
        s_shell->clock = strtod(line + 6, NULL);
        return false;
    }
    if (!strncmp(line, "ask ", 4)) {
        char *from = strtok(line + 4, "|"), *q = strtok(NULL, "|"), *project = strtok(NULL, "|");
        if (from && q) {
            shell_ask(s_shell, from, q, project ? project : "");
        }
        return true;
    }
    if (!strcmp(line, "back") || !strcmp(line, "face")) {
        shell_button(s_shell, line[0] == 'b' ? SHELL_BUTTON_BACK : SHELL_BUTTON_FACE);
        return true;
    }
    return false;
}

void app_main(void)
{
    link_capture_console();     /* first, so the hub's log has the boot too */
    ESP_ERROR_CHECK(orb_board_init());
    for (int i = 0; i < 2; i++) {
        gfx_color_t *pool = heap_caps_malloc(GLASS_POOL_PX * sizeof(gfx_color_t), MALLOC_CAP_INTERNAL);
        assert(pool);
        gfx_frame_init(&s_frames[i], pool, GLASS_POOL_PX);
    }
    present_init();
    esp_lcd_touch_handle_t touch = NULL;
    if (orb_board_touch_new(&touch, NULL, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "no touch");
    }
    s_commands = xQueueCreate(4, 96);
    devlink_start(command);
    setenv("TZ", TIMEZONE, 1);
    tzset();
    esp_err_t net = net_start();
    if (net != ESP_OK) {
        ESP_LOGW(TAG, "network: %s", esp_err_to_name(net));
    }
    /* Above the core-1 worker: a late display list costs more than a late band. */
    vTaskPrioritySet(NULL, 11);
    xTaskCreatePinnedToCore(housekeeping, "house", 5120, NULL, 2, &s_house, 0);

    s_shell = heap_caps_calloc(1, sizeof(*s_shell), MALLOC_CAP_SPIRAM);
    if (!s_shell) {
        ESP_LOGE(TAG, "no memory for the shell");
        abort();
    }
    shell_init(s_shell, 0);
    s_shell->on_answer = on_answer;
    s_shell->on_switch = on_switch;
    s_shell->on_music = on_music;
    s_shell->on_voice = on_voice;
    s_shell->on_todo = on_todo;
    s_shell->on_room = on_room;
    s_shell->game = heap_caps_calloc(1, sizeof(game_t), MALLOC_CAP_SPIRAM);
    best_scores(false);
    memcpy(s_shell->best, s_best, sizeof(s_best));
    if (s_best[KEPT_VOLUME]) {
        sound_volume((unsigned)s_best[KEPT_VOLUME] - 1);
    }
    s_shell->timer_left = 0;
    s_shell->timer_length = 15 * 60;
    s_shell->timer_running = false;
    /* The board never shows sample data: offline until the hub says. */
    s_world = heap_caps_calloc(1, sizeof(*s_world), MALLOC_CAP_SPIRAM);
    assert(s_world);
    s_world->live = true;
    s_world->room.current = -1;
    shell_world(s_shell, s_world);
    /* After NVS, before the link: an image on probation gets its deadline. */
    esp_err_t checked = ota_boot_check();
    if (checked != ESP_OK) {
        ESP_LOGW(TAG, "ota: %s", esp_err_to_name(checked));
    }
    link_set_devtools(&(link_devtools_t){ .command = devlink_command, .shot_request = devlink_shot_request,
                                          .shot_take = devlink_shot_take });
    link_set_speaker(&(link_speaker_t){ .begin = sound_speech_begin, .feed = sound_speech_feed,
                                        .end = sound_speech_end, .stop = sound_speech_stop });
    esp_err_t linked = link_start();
    if (linked != ESP_OK) {
        ESP_LOGW(TAG, "hub link: %s", esp_err_to_name(linked));
    }
    int front = 0, brightness = 0;
    bool panel_on = true, testing = false;
    ESP_ERROR_CHECK(power_init());
    bool waking_touch = false, was_moving = false;
    unsigned buttons = 0;
    carry_t carry = { 0 };
    int64_t prev = esp_timer_get_time(), active = prev, report_at = prev, tilt_at = 0;
    uint32_t frames = 0, worst = 0, build = 0, build_worst = 0, draw_worst = 0;
    uint64_t build_sum = 0, draw_sum = 0;
    float owed = 0;      /* real time the animation hasn't had yet */
    char chimed[sizeof(((world_t *)0)->card.id)] = "";
    uint32_t refresh = 0, missed = 0, waited = 0;

    for (;;) {
        int64_t now = esp_timer_get_time();
        float dt = (now - prev) / 1e6f;
        const uint32_t took_us = (uint32_t)(now - prev);    /* measured */
        prev = now;
        s_shell->elapsed = dt;
        /* Frames reach the glass on refresh ticks, so while moving, step in
         * whole refreshes: how long the last send took must not show. */
        if (was_moving) {
            float period = present_period();
            owed += dt;
            dt = period * fmaxf(1, roundf(owed / period));
            owed = clampf(owed - dt, -period, period);
        } else {
            owed = 0;
        }

        int64_t t_start = now;
        esp_lcd_touch_point_data_t p = {0};
        uint8_t count = 0;
        bool down = touch && esp_lcd_touch_read_data(touch) == ESP_OK &&
                    esp_lcd_touch_get_data(touch, &p, &count, 1) == ESP_OK && count;
        int ix, iy;
        if (down) {
            s_injected = false;
        }
        if (devlink_touch(&ix, &iy)) {
            s_injected = true;
            down = true;
            p.x = (uint16_t)ix;
            p.y = (uint16_t)iy;
        }
        if (down) {
            /* A touch on a dimmed or dark panel only wakes it. */
            if (brightness < BRIGHT) {
                waking_touch = true;
            }
            active = now;
        } else {
            waking_touch = false;
        }
        shell_touch(s_shell, down && !waking_touch, p.x, p.y, dt);

        unsigned held = orb_board_buttons(), pressed = held & ~buttons, let_go = buttons & ~held;
        buttons = held;
        /* BOOT is Back, at once; the big button (PWR) is the shell's: a tap goes
         * home, a hold talks (shell_power). A physical button is a real hand. */
        if (pressed) {
            s_injected = false;
            if ((pressed & ORB_BTN_BOOT) && brightness >= BRIGHT) {
                shell_button(s_shell, SHELL_BUTTON_BACK);
            }
            active = now;
        }
        (void)let_go;
        shell_power(s_shell, (held & ORB_BTN_PWR) != 0, brightness >= BRIGHT, dt);
        if (held & ORB_BTN_PWR) {
            active = now;
        }
        int64_t t_touch = esp_timer_get_time();
        if (link_world(s_world)) {
            if (s_world->online != s_shell->world.online && !s_stats_ready) {
                snprintf(s_stats, sizeof(s_stats), "LINK %s at %lld ms\n", s_world->online ? "online" : "offline",
                         now / 1000);
                s_stats_ready = true;
            }
            s_was_online |= s_world->online;
            bool asked = s_world->card.pending &&
                         (!s_shell->world.card.pending || strcmp(s_world->card.id, s_shell->world.card.id));
            const world_job_t *job = &s_world->job;
            if (job->count != s_shell->world.job.count && job->state >= JOB_WAITING) {
                active = now;       /* handed-off work finished or needs you: show the line */
            }
            if (s_world->confirm_count != s_shell->world.confirm_count) {
                sound_chime();      /* the room did what was asked */
            }
            if (s_world->act_count != s_shell->world.act_count &&
                (s_world->act == ACT_VOLUME || s_world->act == ACT_VOLUME_BY)) {
                int is = s_shell->best[KEPT_VOLUME] ? s_shell->best[KEPT_VOLUME] - 1 : 45;
                int to = s_world->act == ACT_VOLUME ? s_world->act_value : is + s_world->act_value;
                to = to < 0 ? 0 : to > 100 ? 100 : to;
                sound_volume((unsigned)to);
                s_shell->best[KEPT_VOLUME] = to + 1;
                s_shell->best_changed = true;
            }
            shell_world(s_shell, s_world);
            if (asked) {
                active = now;    /* wake for a question */
                /* Once per question: a reconnect brings the same one back. */
                if (!quiet_hours() && strcmp(chimed, s_world->card.id)) {
                    snprintf(chimed, sizeof(chimed), "%s", s_world->card.id);
                    sound_chime();
                }
            }
        }
        char line[96];
        while (xQueueReceive(s_commands, line, 0)) {
            if (run(line)) {
                active = now;
            }
        }
        s_shell->battery = s_usb ? -1 : s_battery;     /* charging: nothing to warn about */
        if (s_time_set) {
            s_time_set = false;     /* resynced every few seconds */
            s_shell->clock = local_now();
            s_shell->utc_offset = s_utc_offset;
        }
        s_brightness_now = brightness;
        /* Glass catches the light from above, whichever way the Orb is held. */
        orb_accel_t g;
        if (panel_on && !s_shell->playing && now >= tilt_at) {
            tilt_at = now + 100000;
            if (orb_board_accel(&g) == ESP_OK) {
                if (brightness && fabsf(g.x) + fabsf(g.y) > 0.25f) {
                    float turns = atan2f(-g.x, g.y) / 6.2831853f - 0.125f;
                    /* 32 steps: still hands don't redraw the rims. */
                    s_shell->tilt = roundf(turns * 32) / 32;
                }
                bool was_carried = carry.carried;
                unsigned carried_ms;
                if (carry_step(&carry, &g, now, &carried_ms)) {
                    link_room_moved(carried_ms);
                    printf("ROOM moved after %u ms in hand\n", carried_ms);
                }
                if (carry.carried && !was_carried) {
                    active = now;   /* picked up: wake to the room */
                }
            }
        }

        int64_t t_world = esp_timer_get_time();
        if (s_shell->ringing) {
            active = now;       /* stay lit while it rings */
        }
        /* A timer started from the Mac's test touches rings silently. */
        sound_alarm(s_shell->ringing && !s_injected);
        /* The microphone is on exactly while the screen says it is listening. */
        voice_state_t voice = s_shell->world.voice.state;
        sound_record(voice == VOICE_LISTENING && !s_voice_test, link_voice_audio);
        if (voice != VOICE_OFF) {
            active = now;
            if (s_shell->ringing) {
                link_voice_cancel();    /* the alarm comes first */
            }
        }
        /* A round keeps the screen on; its sounds respect the night. */
        bool round = s_shell->playing && !s_shell->paused && !s_shell->game->over;
        if (round) {
            active = now;
        }
        /* Held only while a round is on screen, plus the end tune: an open
         * speaker keeps the chip from sleeping. */
        bool sounding = s_shell->playing && !s_shell->paused && (!s_shell->game->over || s_shell->game->over_for < 1.5f);
        sound_game(sounding && brightness > 0 && !s_injected && !quiet_hours());
        if (s_shell->cues) {
            sound_effects(s_shell->cues, s_shell->cues & CUE_NOTE ? (const int[]){ 0, 4, 7, 12 }[s_shell->game->note & 3]
                                                          : s_shell->game->combo);
            s_shell->cues = 0;
        }
        if (s_shell->best_changed && !s_injected) {
            s_shell->best_changed = false;
            memcpy(s_best, s_shell->best, sizeof(s_best));
            s_best_waiting = true;
        }
        if (s_rest) {
            s_rest = false;
            active = now - AMBIENT_AFTER_US - 1000000;
        }
        bool busy = shell_busy(s_shell), drew = false;
        uint32_t draw = 0;
        int64_t idle_for = now - active;
        int want = s_usb ? (idle_for > AMBIENT_AFTER_US ? AMBIENT : BRIGHT)
                         : idle_for > OFF_AFTER_US ? 0 : idle_for > DIM_AFTER_US ? DIM : BRIGHT;
        s_shell->ambient = want == AMBIENT;
        power_moving(want && busy);     /* never while dark: it would keep the chip from sleeping */
        static int64_t dark_since;
        if (s_usb || want || s_shell->ringing || voice != VOICE_OFF || s_shell->world.update) {
            dark_since = 0;
        } else if (!dark_since) {
            dark_since = now;
        }
        int64_t rested = dark_since ? now - dark_since - REST_AFTER_US : -1;
        bool rest_test = now < s_rest_test_until;
        radio(rest_test || (rested >= 0 && rested % CHECK_IN_EVERY_US < CHECK_IN_EVERY_US - CHECK_IN_FOR_US));
        static bool rest_tested;
        if (rest_tested && !rest_test) {
            voice_test();
        }
        rest_tested = rest_test;
        bool test = now < s_sleep_test_until;
        if (test) {
            want = 0;
            s_shell->ambient = false;
        } else if (testing) {
            /* The host gave up on a sleeping USB port: show up again. */
            orb_board_usb_reattach();
            printf("SLEEP test over, slept %u ms\n", (unsigned)power_slept_ms());
        }
        testing = test;
        /* Dark: the panel sleeps and the chip may too. */
        if (!want && panel_on) {
            present_brightness(0);
            brightness = 0;
            if (present_power(false)) {
                panel_on = false;
                power_rest(true);
            }
        } else if (want && !panel_on) {
            power_rest(false);
            panel_on = present_power(true);     /* else asked again next time */
            brightness = -1;        /* set again after the next frame */
        }
        if (want) {
            front ^= 1;
            int64_t b0 = esp_timer_get_time();
            shell_frame(s_shell, &s_frames[front], dt);
            build = (uint32_t)(esp_timer_get_time() - b0);
            present_stats_t st;
            present_frame(&s_frames[front], &st);
            waited = st.total_us;
            /* The stats are the last frame's: did it take the next refresh? */
            if (was_moving && st.refresh && refresh && st.refresh - refresh > 1) {
                missed += st.refresh - refresh - 1;
            }
            refresh = st.refresh;
            drew = st.bands > 0;
            draw = st.render_us;
            devlink_poll(&s_frames[front]);
        } else {
            /* Dark: keep time moving, draw nothing. */
            shell_rest(s_shell, dt);
            devlink_poll(&s_frames[front]);
        }
        int64_t t_frame = esp_timer_get_time();
        if (t_frame - t_start > 100000 && !s_stats_ready) {
            snprintf(s_stats, sizeof(s_stats), "STALL ms touch=%lld world=%lld frame=%lld (build=%lu present=%lu)\n",
                     (t_touch - t_start) / 1000, (t_world - t_touch) / 1000, (t_frame - t_world) / 1000,
                     (unsigned long)(build / 1000), (unsigned long)(waited / 1000));
            s_stats_ready = true;
        }
        if (want != brightness) {
            present_brightness(want);
            brightness = want;
        }

        /* A frame after a still one includes the idle wait: not counted. */
        bool count_it = busy && drew && was_moving;
        was_moving = busy && drew;
        if (count_it) {
            uint32_t us = took_us;
            frames++;
            worst = us > worst ? us : worst;
            build_sum += build;
            draw_sum += draw;
            build_worst = build > build_worst ? build : build_worst;
            draw_worst = draw > draw_worst ? draw : draw_worst;
        }
        if (now - report_at > 2000000) {
            if (frames > 10 && !s_stats_ready) {
                snprintf(s_stats, sizeof(s_stats),
                         "BENCH shell moving=%lu missed_refresh=%lu worst_ms=%.1f build_ms=%.1f/%.1f draw_cpu_ms=%.1f/%.1f dropped=%u\n",
                         (unsigned long)frames, (unsigned long)missed, worst / 1e3, build_sum / 1e3 / frames,
                         build_worst / 1e3, draw_sum / 1e3 / frames, draw_worst / 1e3, s_frames[front].dropped);
                s_stats_ready = true;
                frames = missed = worst = build_worst = draw_worst = 0;
                build_sum = draw_sum = 0;
            }
            report_at = now;
        }
        /* The presenter paces frames that change; an unchanged one would spin. */
        /* Resting, touch is sampled often enough to wake without noticeable delay. */
        vTaskDelay(busy && drew ? 0 : pdMS_TO_TICKS(want == AMBIENT || !want ? 60 : busy ? 8 : 16));
    }
}

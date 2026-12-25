#include "orb_devtools_launch.h"

#include <stdio.h>
#include <string.h>

#ifndef ORB_SIM_HOST_TEST
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#endif

#include "orb_apps.h"
#include "orb_app_play.h"
#include "orb_display.h"
#include "orb_fonts.h"
#include "orb_games.h"
#include "orb_open_source.h"
#include "orb_shell.h"
#include "orb_shell_services.h"
#include "orb_ui.h"

typedef struct {
    const char *game;
    orb_game_kind_t kind;
    orb_shell_surface_t saved;
    int stage;
    const char *failure;
    lv_timer_t *timer;
    int64_t started_us;
    int64_t input_us;
    int64_t first_game_frame_us;
    int64_t transition_end_us;
    int64_t back_start_us;
    int64_t back_end_us;
    uint32_t token;
    orb_display_response_t response;
    orb_display_counters_t launch_before, launch_after;
    orb_display_counters_t back_before, back_after;
    orb_fonts_load_stats_t fonts_before, fonts_after;
    orb_glass_build_stats_t glass_before, glass_after;
    size_t min_internal_free;
    size_t min_dma_free;
    size_t min_psram_free;
} launch_bench_t;

static launch_bench_t *s_launch;
static SemaphoreHandle_t s_launch_done;
static orb_shell_t *s_launch_shell;
static orb_devtools_reply_t s_reply;

static bool launch_error(const char *name, const char *reason)
{
    if (s_reply) {
        s_reply("\n@@ORBDEV ERROR bench_launch game=%s reason=%s\n",
                name ? name : "unknown", reason);
    }
    return false;
}

static void launch_finish(void)
{
    launch_bench_t *bench = s_launch;
    if (!bench) return;
    if (bench->timer) {
        lv_timer_delete(bench->timer);
        bench->timer = NULL;
    }
    if (bench->token) {
        orb_display_response_end(bench->token);
        bench->token = 0;
    }
    xSemaphoreGive(s_launch_done);
}

static void launch_service_apps(void)
{
    orb_shell_apps_service();
    orb_app_input_t app_input = {.now_us = esp_timer_get_time()};
    orb_apps_poll_input(&app_input, false, true);
    orb_shell_apps_publish();
}

/* Free memory sampled on each 5 ms tick of this run; the heap's own minimum
 * is a since-boot history and cannot describe one launch. */
static void sample_min(size_t *minimum, uint32_t caps)
{
    size_t now = heap_caps_get_free_size(caps);
    if (!*minimum || now < *minimum) *minimum = now;
}

static void launch_sample_memory(launch_bench_t *bench)
{
    sample_min(&bench->min_internal_free, MALLOC_CAP_INTERNAL);
    sample_min(&bench->min_dma_free, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    sample_min(&bench->min_psram_free, MALLOC_CAP_SPIRAM);
}

static void launch_tick(lv_timer_t *timer)
{
    (void)timer;
    launch_bench_t *bench = s_launch;
    if (!bench) return;
    int64_t now = esp_timer_get_time();

    launch_sample_memory(bench);

    if (now - bench->started_us > 12000000) {
        bench->failure = bench->stage == 0 ? "setup_timeout" :
                         bench->stage == 1 ? "launch_timeout" :
                         bench->stage == 2 ? "exit_timeout" : "restore_timeout";
        launch_finish();
        return;
    }

    if (bench->stage == 0) {
        if (orb_shell_surface(s_launch_shell) != ORB_SHELL_PLAY) {
            orb_shell_navigate(s_launch_shell, ORB_SHELL_PLAY);
            return;
        }
        if (!orb_open_source_settled(s_launch_shell, ORB_SHELL_PLAY)) return;
        if (!orb_app_play_select_current(bench->kind)) return;
        if (!orb_display_drain()) return;

        orb_display_counters(&bench->launch_before);
        orb_fonts_load_stats(&bench->fonts_before);
        orb_glass_build_stats(&bench->glass_before);
        /* Timing starts at activation: the same CLICKED handler a tap reaches,
         * without the touch poll (at most one 10 ms sample) in front of it.
         * Game launches are app starts, not shell admissions, so the whole
         * panel is the response region. */
        bench->input_us = esp_timer_get_time();
        static const lv_area_t screen_area = {0, 0, 465, 465};
        bench->token = orb_display_response_begin(bench->input_us, &screen_area);

        if (!orb_app_play_activate_current()) {
            bench->failure = "activate_failed";
            launch_finish();
            return;
        }
        launch_service_apps();
        bench->stage = 1;
        return;
    }

    if (bench->stage == 1) {
        launch_service_apps();
        if (!bench->first_game_frame_us) {
            int64_t g_first = orb_games_first_frame_us();
            if (g_first > 0) bench->first_game_frame_us = g_first;
        }
        orb_display_response_snapshot(&bench->response);

        if (orb_apps_active() && bench->first_game_frame_us &&
            bench->response.first_frame_us && bench->response.first_band_us) {
            if (!bench->transition_end_us) {
                bench->transition_end_us = esp_timer_get_time();
                orb_display_response_settled(bench->token);
                orb_display_counters(&bench->launch_after);
                orb_fonts_load_stats(&bench->fonts_after);
                orb_glass_build_stats(&bench->glass_after);
                orb_display_response_end(bench->token);
                bench->token = 0;
            }

            if (!orb_display_drain()) return;

            bench->back_start_us = esp_timer_get_time();
            orb_display_counters(&bench->back_before);
            orb_shell_back(s_launch_shell);
            launch_service_apps();
            bench->stage = 2;
        }
        return;
    }

    if (bench->stage == 2) {
        launch_service_apps();
        if (orb_apps_active()) return;
        if (orb_shell_surface(s_launch_shell) != ORB_SHELL_PLAY) return;
        if (!orb_open_source_settled(s_launch_shell, ORB_SHELL_PLAY)) return;
        if (!orb_display_drain()) return;

        bench->back_end_us = esp_timer_get_time();
        orb_display_counters(&bench->back_after);

        if (bench->saved != ORB_SHELL_PLAY) {
            orb_shell_navigate(s_launch_shell, bench->saved);
            bench->stage = 3;
            return;
        }
        launch_finish();
        return;
    }

    if (bench->stage == 3) {
        if (orb_shell_surface(s_launch_shell) != bench->saved) return;
        if (!orb_open_source_settled(s_launch_shell, bench->saved)) return;
        if (!orb_display_drain()) return;
        launch_finish();
        return;
    }
}

static void launch_start(void *ctx)
{
    (void)ctx;
    if (!s_launch) return;
    s_launch->started_us = esp_timer_get_time();
    s_launch->stage = 0;
    s_launch->timer = lv_timer_create(launch_tick, 5, NULL);
    if (!s_launch->timer) {
        s_launch->failure = "timer_allocation";
        launch_finish();
    }
}

bool orb_devtools_benchmark_launch(orb_shell_t *shell, bool shell_busy,
                                   orb_devtools_reply_t reply, const char *name)
{
    orb_game_kind_t kind;
    s_reply = reply;
    if (!orb_game_kind_from_id(name, &kind)) return launch_error(name, "invalid_game");
    if (!s_launch_done) s_launch_done = xSemaphoreCreateBinary();
    if (!s_launch_done) return launch_error(name, "semaphore_allocation");
    lv_lock();
    if (!shell || shell_busy || s_launch || orb_apps_active()) {
        const char *reason = !shell ? "no_shell" : "busy";
        lv_unlock();
        return launch_error(name, reason);
    }
    s_launch = heap_caps_calloc(1, sizeof(*s_launch), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_launch) {
        lv_unlock();
        return launch_error(name, "receipt_allocation");
    }
    s_launch_shell = shell;
    s_launch->game = name;
    s_launch->kind = kind;
    s_launch->saved = orb_shell_surface(shell);
    orb_games_set_benchmark_mode(true);
    xSemaphoreTake(s_launch_done, 0);
    bool queued = lv_async_call(launch_start, NULL) == LV_RESULT_OK;
    if (queued) orb_display_wake_service();
    lv_unlock();

    bool completed = queued && xSemaphoreTake(s_launch_done, pdMS_TO_TICKS(15000)) == pdTRUE;
    if (!completed) {
        lv_lock();
        if (queued) {
            lv_async_call_cancel(launch_start, NULL);
            if (s_launch->timer) lv_timer_delete(s_launch->timer);
            if (orb_apps_active()) orb_shell_back(s_launch_shell);
            orb_shell_apps_service();
            orb_shell_navigate(s_launch_shell, s_launch->saved);
        }
        if (s_launch->token) orb_display_response_end(s_launch->token);
        orb_games_set_benchmark_mode(false);
        if (s_reply) {
            s_reply("\n@@ORBDEV ERROR bench_launch game=%s reason=%s\n",
                    name, queued ? "wait_timeout" : "async_queue");
        }
        heap_caps_free(s_launch);
        s_launch = NULL;
        lv_unlock();
        return false;
    }

    launch_bench_t *bench = s_launch;
    const char *failure = bench->failure;
    bool ok = failure == NULL;
    if (failure) {
        if (s_reply) {
            s_reply("\n@@ORBDEV ERROR bench_launch game=%s reason=%s\n", name, failure);
        }
    } else if (s_reply) {
        uint64_t alloc_failures = (bench->fonts_after.failures - bench->fonts_before.failures) +
                                  (bench->glass_after.failures - bench->glass_before.failures);
        int64_t band_us = bench->response.first_band_us ? (bench->response.first_band_us - bench->input_us) : 0;
        int64_t frame_us = bench->response.first_frame_us ? (bench->response.first_frame_us - bench->input_us) : 0;
        int64_t game_frame_us = bench->first_game_frame_us ? (bench->first_game_frame_us - bench->input_us) : 0;
        int64_t trans_us = bench->transition_end_us ? (bench->transition_end_us - bench->input_us) : 0;

        s_reply("\n@@ORBDEV LAUNCH game=%s input_to_first_changed_band_us=%lld input_to_first_changed_frame_us=%lld input_to_first_game_frame_us=%lld transition_end_us=%lld draw_us=%llu frames=%llu alloc_failures=%llu internal_low=%u dma_low=%u psram_low=%u\n",
                bench->game,
                (long long)band_us,
                (long long)frame_us,
                (long long)game_frame_us,
                (long long)trans_us,
                (unsigned long long)(bench->launch_after.draw_us - bench->launch_before.draw_us),
                (unsigned long long)(bench->launch_after.frames - bench->launch_before.frames),
                (unsigned long long)alloc_failures,
                (unsigned)bench->min_internal_free,
                (unsigned)bench->min_dma_free,
                (unsigned)bench->min_psram_free);

        s_reply("\n@@ORBDEV LAUNCH_BACK game=%s surface=play exit_us=%lld draw_us=%llu frames=%llu internal_low=%u dma_low=%u psram_low=%u\n",
                bench->game,
                (long long)(bench->back_end_us - bench->back_start_us),
                (unsigned long long)(bench->back_after.draw_us - bench->back_before.draw_us),
                (unsigned long long)(bench->back_after.frames - bench->back_before.frames),
                (unsigned)bench->min_internal_free,
                (unsigned)bench->min_dma_free,
                (unsigned)bench->min_psram_free);
    }

    lv_lock();
    orb_games_set_benchmark_mode(false);
    heap_caps_free(s_launch);
    s_launch = NULL;
    lv_unlock();
    return ok;
}

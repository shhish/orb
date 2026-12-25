#include "orb_color_tokens.h"
#include "orb_games.h"
#include "orb_games_presentation.h"
#include "orb_apps.h"
#include "orb_fs.h"
#include "orb_game_logic.h"
#include "orb_game_interpolate.h"
#include "orb_game_view.h"
#include "orb_sound.h"
#include "orb_ui.h"
#include "orb_display.h"
#include "orb_nav_compositor.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "orb_memory.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#endif

#include "orb_game_runtime.h"

static game_runtime_t *s_game;
static const orb_games_presentation_t *s_presentation;
static atomic_int s_save_error;
static atomic_int s_owner; /* 0 idle, 1 game lifecycle, 2 isolated benchmark. */
static atomic_bool s_game_active, s_pause_request, s_back_available, s_motion_active;
static atomic_bool s_motion_pending;
/* The sensor owner publishes warm-up separately from permanent failure. */
void orb_games_motion_pending(bool pending) { atomic_store(&s_motion_pending, pending); }


static bool uses_tilt(orb_game_kind_t kind)
{
    return kind == ORB_GAME_MARBLE || kind == ORB_GAME_BEADS || kind == ORB_GAME_SNAKE;
}

static void feedback(const game_runtime_t *g, orb_sound_cue_t cue)
{
    /* Beads is a silent physical toy, including its lifecycle (owner 10-28).
     * Keep the signed palette assets untouched. */
    if (g->kind != ORB_GAME_BEADS) (void)orb_sound_play(cue);
}

static void resume_motion(game_runtime_t *g)
{
    /* Resume keeps the round's neutral. Only the elapsed sample window is
     * discarded so a pause cannot manufacture stillness or catch-up input. */
    g->tilt_sample_previous = -1;
    g->tilt.still_us = 0;
    g->tilt.observed = g->tilt.gyro_observed = false;
    g->tilt_x = g->tilt_y = 0;
}
static void reset_tilt(game_runtime_t *g)
{
    orb_game_tilt_reset(&g->tilt);
    g->tilt_sample_previous = -1;
    g->tilt_x = g->tilt_y = 0;
}
static void action(int action_id, float x, float y, void *context)
{
    game_runtime_t *g = context;
    if (action_id == ORB_GAME_CLOSE) {
        orb_apps_request_exit(); /* Main consumes this even while paused. */
        return;
    }
    /* UI is the sole producer; physics owns the opposite buffer. Releases
     * cannot be lost behind a full discrete-action queue. */
    if (action_id == ORB_GAME_REWIND_START || action_id == ORB_GAME_REWIND_STOP ||
        action_id == ORB_GAME_STEER_START || action_id == ORB_GAME_STEER_STOP) {
        if (atomic_load(&g->sync->requested_pause)) return;
        if (action_id == ORB_GAME_REWIND_START || action_id == ORB_GAME_REWIND_STOP)
            g->ui_controls.rewind = action_id == ORB_GAME_REWIND_START;
        else {
            g->ui_controls.steer = action_id == ORB_GAME_STEER_START;
            g->ui_controls.x = x; g->ui_controls.y = y;
        }
        g->controls[g->sync->control_exchange.producer] = g->ui_controls;
        game_exchange_publish(&g->sync->control_exchange);
        return;
    }
    unsigned write = atomic_load_explicit(&g->sync->write, memory_order_relaxed);
    unsigned next = (write + 1) % ACTIONS;
    if (!atomic_load(&g->sync->requested_pause) && next != atomic_load_explicit(&g->sync->read, memory_order_acquire)) {
        g->actions[write] = (game_action_t){action_id, x, y};
        atomic_store_explicit(&g->sync->write, next, memory_order_release);
    }
}
static int64_t presentation_now_us(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    /* The simulator and runtime tests advance LVGL's virtual clock. */
    return (int64_t)lv_tick_get() * 1000;
#endif
}
static void presentation_wait(game_runtime_t *g)
{
    int64_t remaining = g->next_present_us - presentation_now_us();
    lv_timer_set_period(g->timer, remaining > 1000 ? (uint32_t)((remaining + 999) / 1000) : 1);
    /* LVGL anchors last_run at callback entry. Reset after view preparation
     * so its elapsed work is not subtracted from this remaining delay twice. */
    lv_timer_reset(g->timer);
}
static void render_latest(game_runtime_t *g)
{
    if (!g->first_frame_us) g->first_frame_us = presentation_now_us();
    unsigned slot = game_exchange_read(&g->sync->pose_exchange);
    const game_pose_t *pose = &g->poses[slot];
    size_t bytes = orb_game_snapshot_bytes(pose->kind);
    memcpy(&g->rendering, pose->state, bytes);
    bool paused = atomic_load(&g->sync->requested_pause), failed = pose->failed;
    uint32_t high_score = pose->high_score;
    atomic_store(&g->sync->reduce_motion, orb_ui_reduce_motion());
    orb_game_view_update(g->view, &g->rendering, high_score, paused, failed);
}
static void refresh_event(lv_event_t *event)
{
    game_runtime_t *g = lv_event_get_user_data(event);
    bool paused = atomic_load(&g->sync->requested_pause);
    if (paused) { g->refresh_had_damage = false; return; }
    if (lv_event_get_code(event) == LV_EVENT_REFR_READY) {
        bool completed = g->refresh_had_damage;
        g->refresh_had_damage = false;
        /* Only a live TE gate can consume early producer credit safely.
         * Without that gate, READY must not turn fast games into a free-running
         * redraw loop. Clean/held-clock refreshes never rearm themselves. */
        if (completed && lv_screen_active() == g->screen && g->timer &&
            orb_display_te_pacing_active()) lv_timer_ready(g->timer);
        return;
    }
    /* Keep producer credit tied to actual TE-admitted damage. */
    g->refresh_had_damage = lv_screen_active() == g->screen && orb_display_refresh_pending();
    /* The producer already prepared this refresh. Sampling here as well
     * doubles UI work and submits a second pose in the same TE slot. */
}
static void render(lv_timer_t *timer)
{
    game_runtime_t *g = lv_timer_get_user_data(timer);
    /* Preparing several intermediate views while the TE gate waits piles up
     * stale damage and can overflow LVGL's region queue. Actual unchanged
     * views still submit no damage, preserving the held clock's zero redraw. */
    if (lv_screen_active() != g->screen) return;
    int64_t now = presentation_now_us();
    bool due = now >= g->next_present_us;
    if (due) {
        /* Absolute fractional-period deadlines avoid accumulating millisecond
         * rounding and never catch up old poses in a burst after a slow frame. */
        uint64_t slots = (uint64_t)(now - g->next_present_us) / g->present_period_us + 1;
        g->next_present_us += (int64_t)(slots * g->present_period_us);
    }
    if ((due || orb_display_te_pacing_active()) && !orb_display_refresh_pending()) render_latest(g);
    presentation_wait(g);
}
static void publish(game_runtime_t *g)
{
    game_pose_t *pose = &g->poses[g->sync->pose_exchange.producer];
    size_t bytes = orb_game_snapshot_bytes(g->model.kind);
    /* Blend the same fixed-step endpoints/alpha before publication. UI needs
     * only one complete pose; history and unused game unions never cross cores. */
    memcpy(&g->blended, &g->model, bytes);
    orb_game_interpolate(&g->previous_model, &g->blended,
                         (float)g->accumulator / (float)ORB_GAME_STEP_US);
    memcpy(pose->state, &g->blended, bytes);
    pose->kind = g->model.kind;
    pose->failed = g->score_error || atomic_load(&g->sync->garden_error);
    pose->high_score = g->high_score;
    game_exchange_publish(&g->sync->pose_exchange);
    atomic_store(&s_back_available, g->paused || g->model.user_paused);
    atomic_store(&s_motion_active, uses_tilt(g->model.kind) && !g->paused &&
        !g->model.user_paused && !g->model.game_over && !g->model.controls &&
        (g->model.kind != ORB_GAME_MARBLE || !g->model.game.marble.stage_cleared));
}

/* The lifecycle builds only the visible play scene under LVGL. */
static bool presentation_create(lv_obj_t *parent, void *context)
{
    game_runtime_t *g = context;
    g->view = orb_game_view_create(parent, g->model.kind, action, g);
    if (g->view) {
        orb_game_view_update(g->view, &g->model, g->high_score, false,
                              g->score_error || atomic_load(&g->sync->garden_error));
        /* The producer retains an absolute panel-rate clock even with TE
         * admission disabled; fixed 60 Hz physics remains independent. */
        g->present_period_us = orb_display_panel_period_us();
        if (!g->present_period_us) g->present_period_us = ORB_GAME_STEP_US;
        g->next_present_us = presentation_now_us() + g->present_period_us;
        g->display = lv_display_get_default();
        g->refresh_registered = g->display && lv_display_add_event_cb(
            g->display, refresh_event, LV_EVENT_REFR_START, g) != NULL;
        if (g->refresh_registered && lv_display_add_event_cb(
            g->display, refresh_event, LV_EVENT_REFR_READY, g))
            g->timer = lv_timer_create(render, (g->present_period_us + 999) / 1000, g);
    }
    return g->view && g->timer;
}

static void presentation_stop(game_runtime_t *g)
{
    if (g->refresh_registered)
        lv_display_remove_event_cb_with_user_data(g->display, refresh_event, g);
    if (g->timer) lv_timer_delete(g->timer);
    g->timer = NULL;
    g->refresh_registered = false;
}

static void presentation_destroy(void *context)
{
    game_runtime_t *g = context;
    presentation_stop(g);
    orb_game_view_destroy(g->view);
    g->view = NULL;
}

bool orb_games_set_presentation(const orb_games_presentation_t *presentation)
{
    /* Main initializes the composition before admission. A live runtime's
     * cleanup port must never be replaced beneath its UI callbacks. */
    if (!presentation || !presentation->open || !presentation->close) return false;
    if (atomic_load(&s_owner)) return s_presentation == presentation;
    s_presentation = presentation;
    return true;
}

static void tick_game(const orb_app_input_t *input);
static void leave_game(void);

static esp_err_t enter_game(orb_game_kind_t kind)
{
    if (!s_presentation) return ESP_ERR_INVALID_STATE;
    int idle = 0;
    if (!atomic_compare_exchange_strong(&s_owner, &idle, 1)) return ESP_ERR_INVALID_STATE;
#ifdef ESP_PLATFORM
    game_runtime_t *g = orb_memory_calloc(ORB_MEMORY_GAMES, 1, sizeof(*g) + 3 * orb_game_snapshot_bytes(kind));
#else
    game_runtime_t *g = calloc(1, sizeof(*g) + 3 * orb_game_snapshot_bytes(kind));
#endif
    if (!g) { atomic_store(&s_owner, 0); return ESP_ERR_NO_MEM; }
    if (!game_sync_init(g)) {
#ifdef ESP_PLATFORM
        orb_memory_free(g);
#else
        free(g);
#endif
        atomic_store(&s_owner, 0);
        return ESP_ERR_NO_MEM;
    }
    g->kind = kind;
    for (unsigned i = 0; i < 3; ++i)
        g->poses[i].state = g->payload + i * orb_game_snapshot_bytes(kind);
    orb_game_init(&g->model, kind, 0x6f726231u);
    memcpy(&g->previous_model, &g->model, orb_game_snapshot_bytes(g->model.kind));
    /* The shell's Play picker is the attract screen; its launch action starts
     * the round without another Play confirmation (HIG §§1/7). */
    g->model.started = true;
    reset_tilt(g);
    g->previous = -1;
    g->last_time_sec = -1;
    game_load_score(g);
    atomic_store(&g->sync->persisted_score, g->saved_score);
    game_load_garden(g);
    publish(g);
    lv_lock();
    atomic_init(&g->sync->reduce_motion, orb_ui_reduce_motion());
    g->saved_screen = lv_screen_active();
    orb_nav_compositor_game_mode(true);
    /* Keep the shell alive on its inactive screen. A top-layer overlay would
     * repaint the whole game whenever the shell clock/status invalidates; an
     * independent screen keeps moving-frame damage confined to game sprites. */
    g->screen = lv_obj_create(NULL);
    if (g->screen) g->presentation = s_presentation->open(g->screen,
        &(orb_games_view_port_t){.context = g, .create = presentation_create, .destroy = presentation_destroy});
    if (g->presentation) lv_screen_load(g->screen);
    lv_unlock();
    if (!g->presentation) {
        atomic_store(&s_motion_active, false);
        lv_lock();
        if (g->screen) lv_obj_delete(g->screen);
        orb_nav_compositor_game_mode(false);
        lv_unlock();
#ifdef ESP_PLATFORM
        game_sync_free(g);
        orb_memory_free(g);
#else
        game_sync_free(g);
        free(g);
#endif
        atomic_store(&s_owner, 0);
        return ESP_ERR_NO_MEM;
    }
    s_game = g;
    if (!game_worker_start(g, tick_game)) {
        /* Reuse normal teardown, including the presentation's partial tree. */
        leave_game();
        return ESP_ERR_NO_MEM;
    }
    atomic_store(&s_pause_request, false);
    atomic_store(&s_game_active, true);
    feedback(g, ORB_SOUND_OPEN);
    return ESP_OK;
}

static void leave_game(void)
{
    game_runtime_t *g = s_game;
    if (!g) return;
    game_worker_stop(g);
    s_game = NULL;
    atomic_store(&s_game_active, false);
    atomic_store(&s_motion_active, false);
    atomic_store(&s_pause_request, false);
    atomic_store(&s_back_available, false);
    lv_lock();
    presentation_stop(g);
    lv_screen_load(g->saved_screen);
    s_presentation->close(g->presentation);
    lv_obj_delete(g->screen);
    orb_nav_compositor_game_mode(false);
    lv_unlock();
    esp_err_t err = game_save_exit(g);
    atomic_store(&s_save_error, err);
    game_refresh_progress(g->model.kind);
    feedback(g, ORB_SOUND_CLOSE);
#ifdef ESP_PLATFORM
    if (err != ESP_OK) ESP_LOGW("orb_games", "game save failed: %s", esp_err_to_name(err));
#endif
#ifdef ESP_PLATFORM
    game_sync_free(g);
    orb_memory_free(g);
#else
    game_sync_free(g);
    free(g);
#endif
    atomic_store(&s_owner, 0);
}
static void pause_game(bool paused)
{
    game_runtime_t *g = s_game;
    if (!g) return;
    bool changed = atomic_exchange(&g->sync->requested_pause, paused) != paused;
#ifndef ESP_PLATFORM
    /* Host app ticks remain explicitly driven by virtual time. */
    g->paused = paused;
    g->rewind_held = g->steer_held = false;
    (void)game_exchange_read(&g->sync->control_exchange);
    atomic_store(&g->sync->read, atomic_load(&g->sync->write));
    if (g->model.kind == ORB_GAME_MARBLE) orb_game_action(&g->model, ORB_GAME_REWIND_STOP, 0, 0);
    if (g->model.kind == ORB_GAME_SNAKE || g->model.kind == ORB_GAME_BEADS)
        orb_game_action(&g->model, ORB_GAME_STEER_STOP, 0, 0);
    g->previous = -1; g->accumulator = 0;
    if (!paused) resume_motion(g);
    publish(g);
#endif
    if (changed) {
        lv_lock();
        if (paused) lv_timer_pause(g->timer);
        else { g->next_present_us = presentation_now_us(); lv_timer_resume(g->timer); lv_timer_ready(g->timer); }
        render_latest(g);
        lv_unlock();
    }
}

static bool tick_motion(game_runtime_t *g, const orb_app_input_t *input,
    bool old_started, bool old_user_paused, bool old_controls, bool restarted,
    float *out_x, float *out_y)
{
    float accel_x = input->accel_x, accel_y = input->accel_y;
    bool calibrating = false;
    if (uses_tilt(g->model.kind)) {
        if (g->model.kind == ORB_GAME_SNAKE && old_user_paused &&
            !g->model.user_paused && g->model.motion_unavailable)
            orb_game_action(&g->model, ORB_GAME_CONTROLS, 0, 0);
        if ((!old_started && g->model.started) || restarted)
            reset_tilt(g);
        else if ((old_user_paused && !g->model.user_paused) ||
                 (old_controls && !g->model.controls)) resume_motion(g);
        bool playing = g->model.started && !g->model.user_paused && !g->model.game_over &&
                       (g->model.kind != ORB_GAME_MARBLE || !g->model.game.marble.stage_cleared);
        g->model.tilt_calibrating = false;
        if (playing && !g->model.controls) {
            float magnitude = sqrtf(input->accel_x * input->accel_x +
                input->accel_y * input->accel_y + input->accel_z * input->accel_z);
            /* The filter rejects finite impacts without changing input mode. */
            bool unavailable = !input->motion_valid || !isfinite(magnitude);
            if (unavailable && atomic_load(&s_motion_pending)) {
                /* Freeze physics while preserving mode and calibrated neutral. */
                resume_motion(g);
                accel_x = accel_y = 0;
                calibrating = true;
            } else if (unavailable) {
                /* Ordinary actions preserve fallback geometry/history rules. */
                orb_game_action(&g->model, ORB_GAME_CONTROLS, 0, 0);
                g->model.motion_unavailable = true;
                if (g->model.kind != ORB_GAME_BEADS && !g->fallback_hint_shown) {
                    g->fallback_hint_shown = true;
                    g->fallback_hint_until = input->now_us + 3000000;
                }
                accel_x = accel_y = 0;
                resume_motion(g);
                /* Touch remains usable without fabricated gravity. */
                calibrating = false;
            } else {
                g->model.motion_unavailable = false;
                int64_t sampled = input->motion_sample_us;
                if (sampled < g->tilt_sample_previous) resume_motion(g);
                bool sample_ok = g->tilt.ready;
                if (g->tilt_sample_previous >= 0 && sampled > g->tilt_sample_previous) {
                    int64_t elapsed = sampled - g->tilt_sample_previous;
                    uint32_t sample_us = elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
                    const float gyro[] = {input->gyro_x, input->gyro_y, input->gyro_z};
                    sample_ok = g->model.kind == ORB_GAME_BEADS ?
                        orb_game_gravity_update_motion(&g->tilt,
                            input->accel_x, input->accel_y, input->accel_z,
                            input->gyro_valid ? gyro : NULL, sample_us, &g->tilt_x, &g->tilt_y) :
                        orb_game_tilt_update_motion(&g->tilt,
                            input->accel_x, input->accel_y, input->accel_z,
                            input->gyro_valid ? gyro : NULL, sample_us, &g->tilt_x, &g->tilt_y);
                }
                g->tilt_sample_previous = sampled;
                accel_x = g->tilt_x;
                accel_y = g->tilt_y;
                /* Impacts cannot latch Beads' clock; Marble/Snake may coast. */
                calibrating = !g->tilt.ready || (g->model.kind == ORB_GAME_BEADS && !sample_ok);
                /* Beads waits for a second timestamp without a "Hold still" flash. */
                g->model.tilt_calibrating = !g->tilt.ready && g->model.kind != ORB_GAME_BEADS;
                orb_game_set_motion(&g->model, &g->tilt);
            }
        }
        g->model.touch_fallback_hint = input->now_us < g->fallback_hint_until;
        if (calibrating) {
            /* Neutral capture consumes no physics time or duplicate samples. */
            g->previous = input->now_us;
            g->accumulator = 0;
        }
    }
    *out_x = accel_x;
    *out_y = accel_y;
    return calibrating;
}

static void tick_clock(game_runtime_t *g, const orb_app_input_t *input)
{
    if (g->model.kind == ORB_GAME_BEADS) {
        /* Beads settles into the wall clock; inject once per second so a minute
         * boundary is noticed without polling libc every fixed step. */
        int64_t sec = input->now_us / 1000000;
        if (sec != g->last_time_sec) {
            g->last_time_sec = sec;
            time_t wall = time(NULL);
            struct tm local;
            /* Before SNTP/retained time is available, stay a quiet fluid toy;
             * never assemble 1970 or the design fixture's clock as real data. */
            if (wall >= 1577836800 && localtime_r(&wall, &local))
                orb_game_beads_set_time(&g->model, (uint8_t)local.tm_hour, (uint8_t)local.tm_min);
        }
    }
}

static unsigned consume_actions(game_runtime_t *g, game_action_t pending[ACTIONS])
{
    unsigned count = 0;
    unsigned read = atomic_load_explicit(&g->sync->read, memory_order_relaxed);
    unsigned write = atomic_load_explicit(&g->sync->write, memory_order_acquire);
    while (read != write) {
        pending[count++] = g->actions[read];
        read = (read + 1) % ACTIONS;
    }
    atomic_store_explicit(&g->sync->read, read, memory_order_release);
    if (game_exchange_pending(&g->sync->control_exchange)) {
        const game_controls_t *controls = &g->controls[game_exchange_read(&g->sync->control_exchange)];
        g->rewind_held = controls->rewind; g->steer_held = controls->steer;
        g->steer_x = controls->x; g->steer_y = controls->y;
    }
    return count;
}

static void tick_game(const orb_app_input_t *input)
{
    game_runtime_t *g = s_game;
    if (!g) return;
    /* The model is exclusively physics-owned. UI owns only a published copy and
     * a bounded action mailbox. Neither frame path allocates or does I/O. */
    game_action_t pending[ACTIONS];
    unsigned count = 0;
    uint32_t old_score = g->model.score;
    uint8_t old_lives = g->model.lives;
    bool old_started = g->model.started, old_over = g->model.game_over;
    bool old_user_paused = g->model.user_paused;
    bool old_controls = g->model.controls;
    uint8_t old_ring = g->model.kind == ORB_GAME_ORBIT ? g->model.game.orbit.ring : 0;
    bool old_stage_cleared = g->model.kind == ORB_GAME_MARBLE && g->model.game.marble.stage_cleared;
    uint8_t old_stage = g->model.kind == ORB_GAME_MARBLE ? g->model.game.marble.stage : 0;
    bool restarted = false, ended = false;
    count = consume_actions(g, pending);
    bool rewind_held = g->rewind_held;
    bool steer_held = g->steer_held;
    float steer_x = g->steer_x, steer_y = g->steer_y;
    bool paused = atomic_load(&g->sync->requested_pause);
    if (paused != g->paused) {
        g->paused = paused;
        g->previous = -1; g->accumulator = 0;
        resume_motion(g);
    }
    if (paused) {
        g->rewind_held = g->steer_held = false;
        if (g->model.kind == ORB_GAME_MARBLE) orb_game_action(&g->model, ORB_GAME_REWIND_STOP, 0, 0);
        if (g->model.kind == ORB_GAME_SNAKE || g->model.kind == ORB_GAME_BEADS)
            orb_game_action(&g->model, ORB_GAME_STEER_STOP, 0, 0);
        publish(g);
        return;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (pending[i].action == ORB_GAME_RESTART) restarted = true;
        bool finish = pending[i].action == ORB_GAME_FINISH &&
            g->model.started && g->model.user_paused && !g->model.game_over;
        ended |= finish;
        orb_game_action(&g->model, (orb_game_action_t)pending[i].action, pending[i].x, pending[i].y);
    }
    if (atomic_exchange(&s_pause_request, false) && g->model.started &&
        !g->model.game_over && !g->model.user_paused)
        orb_game_action(&g->model, ORB_GAME_PAUSE, 0, 0);
    if (g->model.kind == ORB_GAME_MARBLE) {
        if (g->model.user_paused || g->model.game_over || g->model.game.marble.stage_cleared)
            rewind_held = false;
        if (rewind_held != g->model.game.marble.rewind_active)
            orb_game_action(&g->model, rewind_held ? ORB_GAME_REWIND_START : ORB_GAME_REWIND_STOP, 0, 0);
    }
    if (g->model.kind == ORB_GAME_SNAKE) {
        if (g->model.user_paused || g->model.game_over || restarted || old_controls != g->model.controls)
            steer_held = false;
        orb_game_action(&g->model, steer_held ? ORB_GAME_STEER_START : ORB_GAME_STEER_STOP,
                        steer_x, steer_y);
    }
    if (g->model.kind == ORB_GAME_BEADS) {
        if (g->model.user_paused || restarted || old_controls != g->model.controls)
            steer_held = false;
        orb_game_action(&g->model, steer_held ? ORB_GAME_STEER_START : ORB_GAME_STEER_STOP,
                        steer_x, steer_y);
    }
    if (old_started != g->model.started || old_user_paused != g->model.user_paused ||
        restarted) {
        g->previous = -1;
        g->accumulator = 0;
    }
    float accel_x, accel_y;
    bool calibrating = tick_motion(g, input, old_started, old_user_paused, old_controls,
                                   restarted, &accel_x, &accel_y);
    tick_clock(g, input);
    if (g->previous >= 0 && input->now_us > g->previous) {
        int64_t elapsed = input->now_us - g->previous;
        if (elapsed > ORB_GAME_STEP_US * CATCHUP_STEPS) elapsed = ORB_GAME_STEP_US * CATCHUP_STEPS;
        g->accumulator += elapsed;
    }
    g->previous = input->now_us;
    unsigned steps = 0;
    while (!calibrating && g->accumulator >= ORB_GAME_STEP_US && steps++ < CATCHUP_STEPS) {
        memcpy(&g->previous_model, &g->model, orb_game_snapshot_bytes(g->model.kind));
        orb_game_step(&g->model, accel_x, accel_y, input->motion_valid,
                      atomic_load(&g->sync->reduce_motion));
        g->accumulator -= ORB_GAME_STEP_US;
    }
    bool stage_cleared = g->model.kind == ORB_GAME_MARBLE && g->model.game.marble.stage_cleared &&
        (!old_stage_cleared || old_stage != g->model.game.marble.stage);
    if (g->model.kind == ORB_GAME_MARBLE && (g->model.user_paused ||
        g->model.game_over || g->model.game.marble.stage_cleared)) g->rewind_held = false;
    if ((g->model.kind == ORB_GAME_SNAKE || g->model.kind == ORB_GAME_BEADS) &&
        (!steer_held || g->model.user_paused || g->model.game_over)) g->steer_held = false;
    if (g->model.score > g->high_score) g->high_score = g->model.score;
    game_save_event(g, stage_cleared, !old_over && g->model.game_over);
    publish(g);
    /* HIG §8: every cue accompanies a visible event. The shared sound service
     * owns Silent/face-down/capture gates; dropped cues are never retried.
     * Calls stay outside both LVGL and the short model publication lock. */
    if ((!old_started && g->model.started) || restarted) feedback(g, ORB_SOUND_OPEN);
    else if (!old_over && g->model.game_over) {
        /* An explicit End Round is neither a win nor a loss. Pop's timed
         * completion and Marble's final flower are successes; Snake/Orbit
         * collisions are failures. Never celebrate a lost round (§8). */
        bool completed = g->model.kind == ORB_GAME_MARBLE ||
            (g->model.kind == ORB_GAME_SNAKE && g->model.game.snake.won) ||
            (g->model.kind == ORB_GAME_POP && g->model.lives > 0);
        if (!ended || g->model.kind != ORB_GAME_MARBLE)
            feedback(g, ended ? ORB_SOUND_CLOSE : completed ? ORB_SOUND_DONE : ORB_SOUND_FAILED);
    } else if (old_user_paused != g->model.user_paused)
        feedback(g, g->model.user_paused ? ORB_SOUND_OPEN : ORB_SOUND_CLOSE);
    else if (g->model.lives < old_lives) feedback(g, ORB_SOUND_FAILED);
    else if (g->model.kind == ORB_GAME_MARBLE && !old_stage_cleared &&
             g->model.game.marble.stage_cleared) feedback(g, ORB_SOUND_DONE);
    else if (g->model.score > old_score)
        feedback(g, g->model.kind == ORB_GAME_POP ? ORB_SOUND_GAME_POP : ORB_SOUND_GAME_COLLECT);
    else if (g->model.kind == ORB_GAME_ORBIT && g->model.game.orbit.ring != old_ring)
        feedback(g, ORB_SOUND_GAME_SWITCH);
    /* Continuous movement is deliberately silent: no rolling/flow/collision
     * loop can compete with the meaningful collect, hit and outcome cues. */
}

static void app_tick(const orb_app_input_t *input)
{
#ifndef ESP_PLATFORM
    tick_game(input);
#else
    (void)input; /* Device worker owns sampling and fixed-step time. */
#endif
}

static esp_err_t enter_marble(void) { return enter_game(ORB_GAME_MARBLE); }
static esp_err_t enter_beads(void) { return enter_game(ORB_GAME_BEADS); }
static esp_err_t enter_orbit(void) { return enter_game(ORB_GAME_ORBIT); }
static esp_err_t enter_snake(void) { return enter_game(ORB_GAME_SNAKE); }
static esp_err_t enter_pop(void) { return enter_game(ORB_GAME_POP); }
static const orb_app_entry_t s_entries[ORB_GAME_COUNT] = {
    {enter_marble, leave_game, pause_game, app_tick},
    {enter_beads, leave_game, pause_game, app_tick},
    {enter_orbit, leave_game, pause_game, app_tick},
    {enter_snake, leave_game, pause_game, app_tick},
    {enter_pop, leave_game, pause_game, app_tick},
};
static const orb_app_manifest_t s_manifests[ORB_GAME_COUNT] = {
    {"marble", "Marble", ORB_ICON_CIRCLE_FILL, ORB_RGB_GREEN, ORB_APP_NEEDS_STORAGE, &s_entries[0]},
    {"beads", "Beads", ORB_ICON_DOTS_THREE, ORB_RGB_PINK, ORB_APP_NEEDS_IMU, &s_entries[1]},
    {"orbit", "Orbit", ORB_ICON_RECORD, ORB_RGB_LEGACY_INDIGO, ORB_APP_NEEDS_STORAGE, &s_entries[2]},
    {"ring-snake", "Snake", ORB_ICON_ARROWS_CLOCKWISE, ORB_RGB_LEGACY_ORANGE, ORB_APP_NEEDS_STORAGE, &s_entries[3]},
    {"pop", "Pop", ORB_ICON_SPARKLE, ORB_RGB_LEGACY_YELLOW, ORB_APP_NEEDS_STORAGE, &s_entries[4]},
};

bool orb_apps_register_builtins(void)
{
    for (unsigned i = 0; i < ORB_GAME_COUNT; ++i) {
        if (orb_apps_register(&s_manifests[i]) != ESP_OK) return false;
        game_refresh_progress((orb_game_kind_t)i);
    }
    return true;
}

void orb_games_service(int64_t now_us)
{
    esp_err_t result;
    if (s_game && game_save_service(s_game, now_us, &result)) atomic_store(&s_save_error, result);
}

esp_err_t orb_games_last_save_error(void) { return atomic_load(&s_save_error); }

bool orb_games_request_pause(void)
{
    if (!atomic_load(&s_game_active)) return false;
    atomic_store(&s_pause_request, true);
    return true;
}

bool orb_games_request_back(void)
{
    if (!atomic_load(&s_game_active) || !atomic_load(&s_back_available)) return false;
    orb_apps_request_exit();
    return true;
}

bool orb_games_motion_active(void) { return atomic_load(&s_motion_active); }

bool orb_games_benchmark_reserve(void)
{
    int idle = 0;
    return atomic_compare_exchange_strong(&s_owner, &idle, 2);
}

void orb_games_benchmark_release(void)
{
    int benchmark = 2;
    (void)atomic_compare_exchange_strong(&s_owner, &benchmark, 0);
}

bool orb_games_sampled_input(orb_app_input_t *input)
{
    return s_game && game_worker_sample(s_game, input);
}

static atomic_bool s_benchmark_mode;

void orb_games_set_benchmark_mode(bool enable)
{
    atomic_store(&s_benchmark_mode, enable);
}

bool orb_games_is_benchmark_mode(void)
{
    return atomic_load(&s_benchmark_mode);
}

int64_t orb_games_first_frame_us(void)
{
    return s_game ? s_game->first_frame_us : 0;
}

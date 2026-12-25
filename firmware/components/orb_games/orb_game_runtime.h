#pragma once
#include "orb_game_logic.h"
#include "orb_game_view.h"
#include "orb_apps.h"
#include "orb_game_exchange.h"
#include <stdatomic.h>
#include <stddef.h>
#define ACTIONS 16u
#define CATCHUP_STEPS 6u
#define MARBLE_SNAPSHOT_BYTES offsetof(orb_game_state_t, game.marble.history)
#define BEADS_SNAPSHOT_BYTES (offsetof(orb_game_state_t, game) + sizeof(((orb_game_state_t *)0)->game.beads))
#define SNAPSHOT_BYTES (MARBLE_SNAPSHOT_BYTES > BEADS_SNAPSHOT_BYTES ? MARBLE_SNAPSHOT_BYTES : BEADS_SNAPSHOT_BYTES)
_Static_assert(SNAPSHOT_BYTES >= offsetof(orb_game_state_t, game) + sizeof(((orb_game_state_t *)0)->game.orbit),
               "Orbit presentation fits the compact snapshot");
_Static_assert(SNAPSHOT_BYTES >= offsetof(orb_game_state_t, game) + sizeof(((orb_game_state_t *)0)->game.snake),
               "Snake presentation fits the compact snapshot");
_Static_assert(SNAPSHOT_BYTES >= offsetof(orb_game_state_t, game) + sizeof(((orb_game_state_t *)0)->game.pop),
               "Pop presentation fits the compact snapshot");

typedef struct {
    unsigned char *state;
    orb_game_kind_t kind;
    uint32_t high_score;
    bool failed;
} game_pose_t;
typedef struct { bool rewind, steer; float x, y; } game_controls_t;

typedef struct { int action; float x, y; } game_action_t;
typedef struct {
    orb_keepsake_record_t garden;
    uint32_t sequence, garden_generation, high_score;
} game_save_request_t;
typedef struct {
    game_exchange_t pose_exchange, control_exchange, save_exchange;
    atomic_uint persisted_score;
    atomic_bool garden_error;
    atomic_uint read, write;
    atomic_bool requested_pause, reduce_motion;
} game_sync_t;
typedef struct {
    orb_game_kind_t kind;
    orb_game_state_t model, previous_model, rendering, blended;
    game_pose_t poses[3];
    game_controls_t controls[3], ui_controls;
    game_save_request_t saves[3], pending_save;
    uint32_t save_sequence, garden_generation;
    uint32_t seen_save_sequence, saved_garden_generation;
    int64_t save_due_us;
    orb_game_view_t *view;
    lv_obj_t *screen, *saved_screen;
    lv_timer_t *timer;
    void *presentation;
    lv_display_t *display;
    bool refresh_registered, refresh_had_damage;
    game_action_t actions[ACTIONS];
    int64_t previous, accumulator;
    int64_t next_present_us;
    int64_t first_frame_us;
    uint32_t present_period_us;
    uint32_t high_score, saved_score;
    orb_game_tilt_t tilt;
    int64_t tilt_sample_previous;
    float tilt_x, tilt_y;
    int64_t fallback_hint_until;
    int64_t last_time_sec;
    bool fallback_hint_shown;
    bool paused, score_error, rewind_held, steer_held;
    float steer_x, steer_y;
    void *worker;
    game_sync_t *sync;
#ifndef ESP_PLATFORM
    game_sync_t host_sync;
#endif
    unsigned char payload[];
} game_runtime_t;


void game_load_score(game_runtime_t *g);
void game_load_garden(game_runtime_t *g);
/* Physics publishes immutable records; only main services or flushes them. */
void game_save_event(game_runtime_t *g, bool stage_cleared, bool ended);
bool game_save_service(game_runtime_t *g, int64_t now_us, esp_err_t *result);
esp_err_t game_save_exit(game_runtime_t *g);
void game_refresh_progress(orb_game_kind_t kind);
/* Worker stops at a step boundary before lifecycle can save/free its model. */
bool game_worker_start(game_runtime_t *g, void (*tick)(const orb_app_input_t *));
void game_worker_stop(game_runtime_t *g);

bool game_worker_sample(game_runtime_t *g, orb_app_input_t *input);

bool game_sync_init(game_runtime_t *g);
void game_sync_free(game_runtime_t *g);

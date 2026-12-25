#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "orb_game_logic.h"
#include "esp_err.h"
#include "orb_apps.h"

/* Compiled provider for orb_apps. Called by its additive builtins hook, before
 * the display starts. Each manifest is offline and uses a per-game namespace.
 * Shell lists orb_apps_at/count and queues orb_apps_request_enter(id); it never
 * calls main-owned lifecycle callbacks under the LVGL lock. */
bool orb_apps_register_builtins(void);
esp_err_t orb_games_last_save_error(void);
/* Main/lifecycle loop only, outside input delivery and LVGL/frame callbacks.
 * Coalesced event saves run here; physics only publishes record snapshots. */
void orb_games_service(int64_t now_us);

/* UI-thread requests: PWR pauses a playing round; Back/BOOT exits only from
 * its pause sheet. No model mutation or LVGL work happens on the caller. */
bool orb_games_request_pause(void);
bool orb_games_request_back(void);
/* Atomic observation of whether the current game needs tilt input.
 * No lifecycle/model pointer crosses task boundaries. */
bool orb_games_motion_active(void);

/* UI benchmark reservation serializes with main-owned app entry, including an
 * entry waiting for the LVGL lock. No board input or score storage is borrowed. */
bool orb_games_benchmark_reserve(void);
void orb_games_benchmark_release(void);
int64_t orb_games_first_frame_us(void);
void orb_games_set_benchmark_mode(bool enable);
bool orb_games_is_benchmark_mode(void);

/* A bounded, storage-backed progress snapshot. Boot registration and lifecycle
 * exit refresh it outside LVGL; UI reads never touch the filesystem. Unknown
 * or invalid records return an empty line. */
void orb_games_progress(orb_game_kind_t kind, char *text, size_t capacity);

/* Registered at boot. Sampling runs on the internal-stack physics task;
 * lifecycle/UI delivery remains on main. pending preserves tilt warm-up. */
typedef void (*orb_games_input_source_t)(orb_app_input_t *input, bool *pending);
void orb_games_set_input_source(orb_games_input_source_t source);
void orb_games_motion_pending(bool pending);
bool orb_games_sampled_input(orb_app_input_t *input);

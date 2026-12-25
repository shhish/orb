#pragma once

#include "orb_board.h"
#include "orb_apps.h"
#include "orb_idle_policy.h"
#include "orb_shell.h"

typedef enum {
    ORB_MOTION_WARMING, ORB_MOTION_VALID, ORB_MOTION_TRANSIENT_FAULT, ORB_MOTION_UNAVAILABLE,
} orb_motion_status_t;

/* The active sampling owner publishes this before game ticks. Pending motion freezes tilt
 * physics without selecting touch controls. Unavailable follows the existing
 * app input validity path, so this does not change the shared app contract. */
void orb_games_motion_pending(bool pending);

typedef struct {
    orb_accel_t gravity;
    int64_t at_us;
    orb_senses_result_t senses;
    bool motion;
    orb_motion_status_t status;
    uint32_t next_poll_ms;
} orb_input_motion_t;

/* Main delivers shell/lifecycle input at its normal cadence. During games
 * it consumes worker samples instead of acquiring the sensor again. */
orb_input_motion_t orb_input_motion(orb_idle_policy_t policy, bool screen_on, orb_shell_t *shell);

/* Sampling-only hook: no LVGL, app lifecycle, storage or shell delivery. */
void orb_input_game_sample(orb_app_input_t *input, bool *pending);

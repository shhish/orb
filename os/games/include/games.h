#pragma once

/*
 * The Orb's games: four, each for a different mood, each made for a circle.
 *
 *   Vault   think. Turn nested rings until the light gets out.
 *   Echo    remember. Play back a tune that grows, on a wheel that turns.
 *   Tether  time it. Let go of one orbit and catch the next.
 *   Ward    react. Your finger's angle turns a shield around a core.
 *
 * A good player must beat a new one by a wide margin in every game: the bots in
 * host/games_test.c check it. (Drift, the tilt game, failed that and is gone.)
 *
 * Portable and deterministic: a seed and the same inputs give the same game,
 * so the Mac can play them with bots and check that they are fair. Rules run
 * at a fixed 120 Hz whatever the frame rate.
 */

#include <stdbool.h>
#include <stdint.h>

#include "gfx.h"

typedef enum { GAME_VAULT, GAME_ECHO, GAME_TETHER, GAME_WARD, GAME_COUNT } game_id_t;

#define VAULT_RINGS 4           /* each 4 mm wide: any more and a finger can't choose */
#define ECHO_LONGEST 48

/* Bits returned by game_step, for sound. */
#define CUE_HIT     (1u << 0)   /* the ordinary good thing */
#define CUE_PERFECT (1u << 1)   /* done especially well */
#define CUE_BONUS   (1u << 2)   /* the rare good thing */
#define CUE_HURT    (1u << 3)
#define CUE_OVER    (1u << 4)
#define CUE_LAUNCH  (1u << 5)
#define CUE_TICK    (1u << 6)   /* a ring passed a stop */
#define CUE_NOTE    (1u << 7)   /* Echo: game_t.note says which */

typedef struct {
    bool down;                  /* a finger is on the glass */
    bool pressed;               /* it landed this step */
    float x, y;                 /* screen pixels */
    float tilt_x, tilt_y;       /* g, the way a ball would roll on the screen */
} game_input_t;

#define GAME_DOTS 40            /* sparks thrown off by events */
#define GAME_THINGS 24          /* embers or planets */

typedef struct {
    float x, y, vx, vy, life;
    gfx_color_t color;
} game_dot_t;

typedef struct {
    bool live;
    uint8_t kind;
    float x, y, vx, vy;         /* Ward: x is the angle (turns), y the radius */
    float size, age;
} game_thing_t;

typedef struct {
    game_id_t id;
    uint32_t seed;              /* the generator's state */
    float time;                 /* seconds played */
    float carry;                /* time not yet stepped */
    bool press_waiting;         /* a landing no step has seen yet */
    int score, combo, best_combo, lives;
    bool learned;               /* did the thing once: the hint goes */
    bool over;
    float over_for;             /* seconds since it ended */

    /* Feel: what the last events left behind. */
    float shake, flash, pulse;
    gfx_color_t flash_color;
    float pop_for;              /* "Perfect", "Close" */
    const char *pop;

    game_thing_t thing[GAME_THINGS];
    game_dot_t dot[GAME_DOTS];
    int dot_next;

    /* The player. */
    float angle;                /* Ward: shield; Tether: place in orbit (turns) */
    float x, y, vx, vy;         /* Tether */
    float spawn_in;
    float next_arrival;         /* Ward: when the last ember lands */
    float last_angle;           /* Ward: where it lands */
    int pattern_left;           /* Ward: embers left in a sweep */
    float pattern_angle, pattern_step;
    int orbiting;               /* Tether: planet index, -1 in flight */
    float spin;                 /* Tether: +1 or -1 */
    float camera_y;
    float flight;               /* Tether: seconds since letting go */
    int from, reached, laid;    /* Tether: planet left, highest made, highest placed */

    /* Vault. */
    int level;                  /* from 0; the same puzzle for everyone */
    int day;                    /* days since 1970, for the daily one */
    bool daily, daily_done;     /* playing today's; and it was solved */
    int rings, goal, moves, par, held, ticked;
    int link[VAULT_RINGS][VAULT_RINGS];     /* what turning one ring does to another: -1, 0, 1 */
    int pos[VAULT_RINGS];
    float shown[VAULT_RINGS], grip, turned, solved_for, fresh;
    bool was_down;

    /* Echo. */
    uint8_t tune[ECHO_LONGEST];
    int length, at, phase, note;
    float phase_for, lit[4], wheel, wheel_to;
    bool turned_once;
} game_t;

/* What a player brings to a round. */
typedef struct {
    int best;                   /* 0: a first round, so say how to play */
    int day;                    /* Vault: days since 1970 */
    bool daily;                 /* Vault: today's puzzle is still to do */
} game_past_t;

void game_start(game_t *g, game_id_t id, uint32_t seed, const game_past_t *past);
/* The next score worth reaching, and its name ("Silver"); 0 once all are. */
int game_goal(game_id_t id, int score, const char **name);
/* Advances by dt seconds; returns the CUE_ bits that happened. */
unsigned game_step(game_t *g, const game_input_t *in, float dt);
void game_draw(const game_t *g, gfx_frame_t *f);
const char *game_name(game_id_t id);
/* One line that says how to play. */
const char *game_hint(game_id_t id);
gfx_color_t game_color(game_id_t id);

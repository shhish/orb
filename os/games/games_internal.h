#pragma once

#include <math.h>
#include <stddef.h>

#include "games.h"

#define C (GFX_SIZE / 2.0f)
#define TAU 6.2831853f

#define BLACK GFX_GREY(0)
#define WHITE GFX_RGB(255, 255, 255)
#define SOFT GFX_GREY(160)
#define FAINT GFX_GREY(38)
#define PURPLE GFX_RGB(191, 90, 242)
#define MINT GFX_RGB(99, 230, 226)
#define TEAL GFX_RGB(0, 210, 224)
#define YELLOW GFX_RGB(255, 214, 10)
#define RED GFX_RGB(255, 66, 69)
#define BLUE GFX_RGB(0, 145, 255)
#define GREEN GFX_RGB(48, 209, 88)

/* [0, 1) and [lo, hi). */
float game_rnd(game_t *g);
static inline float game_between(game_t *g, float lo, float hi) { return lo + game_rnd(g) * (hi - lo); }

/* Angles are turns, clockwise from 12 o'clock. */
static inline float turn_x(float turns, float radius) { return C + radius * sinf(turns * TAU); }
static inline float turn_y(float turns, float radius) { return C - radius * cosf(turns * TAU); }
/* The shortest way from a to b, in turns: -0.5 to 0.5. */
static inline float turn_to(float a, float b)
{
    float d = b - a;
    return d - roundf(d);
}

void game_burst(game_t *g, float x, float y, gfx_color_t color, int n, float speed);
void game_say(game_t *g, const char *word);
/* Loses a life; true when that was the last one. */
bool game_hurt(game_t *g);
game_thing_t *game_spare(game_t *g);
void game_draw_dots(const game_t *g, gfx_frame_t *f, float dy);
/* Lives as short arcs at the bottom of the rim, where nothing flies. */
void game_draw_lives(const game_t *g, gfx_frame_t *f, gfx_color_t color);

/* The rules of each game, one 120 Hz step at a time. */
void ward_start(game_t *g);
unsigned ward_step(game_t *g, const game_input_t *in, float dt);
void ward_draw(const game_t *g, gfx_frame_t *f);
void vault_start(game_t *g);
unsigned vault_step(game_t *g, const game_input_t *in, float dt);
void vault_draw(const game_t *g, gfx_frame_t *f);
void echo_start(game_t *g);
unsigned echo_step(game_t *g, const game_input_t *in, float dt);
void echo_draw(const game_t *g, gfx_frame_t *f);
void tether_start(game_t *g);
unsigned tether_step(game_t *g, const game_input_t *in, float dt);
void tether_draw(const game_t *g, gfx_frame_t *f);

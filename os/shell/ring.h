#pragma once

/*
 * The ring: 120 ticks around the rim, the one instrument every screen plays.
 * At rest it is a 12 hour dial with the day's events on it; turned, a level;
 * while the owner talks, their voice; for a timer, the time left. Screens say
 * what each tick should be and the ring moves there, so one becomes the next
 * instead of being replaced.
 */

#include <stdbool.h>

#include "gfx.h"

#define RING_TICKS 120
#define RING_R 227.0f           /* the ticks' outer ends; they grow inwards */

typedef struct {
    float len, lit;             /* pixels, 0 to 1 */
    gfx_color_t color;
} tick_t;

typedef struct {
    tick_t now[RING_TICKS], to[RING_TICKS];
    bool moving;
    bool set;                   /* the first frame lands without moving */
} ring_t;

/* Every tick the same: where a screen starts from. */
void ring_fill(ring_t *r, float len, float lit, gfx_color_t c);
/* A 12 hour dial, the hours longer, and the hand at `hour` (0 to 12). */
void ring_dial(ring_t *r, float hour, gfx_color_t hand);
/* A stretch of the dial, in hours, for an event. */
void ring_span(ring_t *r, float from, float to, gfx_color_t c, bool past);
/* A value on 270 degrees from half past seven, over the top, to half past four. */
void ring_level(ring_t *r, float value, gfx_color_t c);
/* Named stops on the same 270 degrees, one of them chosen. */
void ring_stops(ring_t *r, int stops, int chosen, gfx_color_t c);
/* What is left of a whole turn, emptying towards 12 o'clock. */
void ring_left(ring_t *r, float left, gfx_color_t c);
/* A voice: the newest level at the bottom, older ones running up both sides. */
void ring_voice(ring_t *r, const float *history, int n, gfx_color_t c);
/* Thinking: a light going round, `turn` in turns. */
void ring_comet(ring_t *r, float turn, gfx_color_t c);
/* A wave of light from the bottom to the top: done. `at` runs 0 to 1. */
void ring_wave(ring_t *r, float at, gfx_color_t c);

/* Moves towards what was asked. `quick` follows a finger or a voice. */
void ring_step(ring_t *r, float dt, bool quick);
void ring_draw(const ring_t *r, gfx_frame_t *f);

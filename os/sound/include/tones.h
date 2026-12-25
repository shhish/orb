#pragma once

/* The Orb's sounds, made in code: pure, so the Mac can render them too. */

#include <stddef.h>
#include <stdint.h>

#define TONE_RATE 32000

typedef enum {
    TONE_CHIME,     /* a question arrived: two soft bells, once */
    TONE_ALARM,     /* the timer finished: three pips and a rest, repeating */
    TONE_HIT,       /* the games: the ordinary good thing */
    TONE_PERFECT,
    TONE_BONUS,
    TONE_HURT,
    TONE_OVER,
    TONE_LAUNCH,
    TONE_TICK,      /* a detent: felt more than heard */
    TONE_NOTE,      /* Echo: pitch is the note */
    TONE_COUNT,
} tone_t;

/* Mono samples of tone, its notes scaled by pitch, from position at (in
 * samples). Returns how many were written: fewer than n only when a sound
 * that plays once has ended. */
size_t tone_render(tone_t tone, float pitch, size_t at, int16_t *out, size_t n);

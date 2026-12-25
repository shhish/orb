#include "tones.h"

#include <math.h>

#define MS(t) ((size_t)(t) * (TONE_RATE / 1000))

/* One struck note at time t (seconds from its start): a quick attack, an
 * exponential fall, and a little of the octave above for warmth. */
static float note(float t, float hz, float fall)
{
    if (t < 0) {
        return 0;
    }
    float attack = t < 0.004f ? t / 0.004f : 1;
    float w = 6.2831853f * hz * t;
    return attack * expf(-t / fall) * (sinf(w) + 0.18f * sinf(2 * w));
}

/* A short sound, t seconds in: struck notes, or a sweep. */
static float effect(tone_t tone, float pitch, float t)
{
    switch (tone) {
    case TONE_HIT:
        return 0.30f * note(t, 784.0f * pitch, 0.045f);
    case TONE_PERFECT:
        return 0.24f * note(t, 1046.5f * pitch, 0.06f) + 0.26f * note(t - 0.06f, 1568.0f * pitch, 0.09f);
    case TONE_BONUS:
        return 0.2f * note(t, 1046.5f, 0.07f) + 0.2f * note(t - 0.06f, 1318.5f, 0.07f) +
               0.24f * note(t - 0.12f, 1568.0f, 0.13f);
    case TONE_HURT:
        return 0.45f * note(t, 196.0f, 0.09f) + 0.2f * note(t, 207.6f, 0.09f);
    case TONE_OVER:
        return 0.3f * note(t, 659.3f, 0.12f) + 0.3f * note(t - 0.16f, 523.3f, 0.12f) +
               0.32f * note(t - 0.32f, 392.0f, 0.25f);
    case TONE_TICK:
        return 0.22f * note(t, 2400.0f, 0.006f);
    case TONE_NOTE:
        return 0.34f * note(t, 392.0f * pitch, 0.16f);
    default: {      /* launch: a rising breath */
        float w = 6.2831853f * (420.0f * t + 1900.0f * t * t);
        return 0.16f * expf(-t / 0.06f) * sinf(w);
    }
    }
}

static size_t length(tone_t tone)
{
    static const uint16_t MILLIS[TONE_COUNT] = { 900, 0, 160, 300, 420, 320, 800, 160, 40, 420 };
    return tone == TONE_ALARM ? SIZE_MAX : MS(MILLIS[tone]);
}

static float sample(tone_t tone, float pitch, size_t at)
{
    if (tone >= TONE_HIT) {
        return effect(tone, pitch, (float)at / TONE_RATE);
    }
    if (tone == TONE_CHIME) {
        float t = (float)at / TONE_RATE;
        return 0.26f * note(t, 1108.7f, 0.14f) + 0.30f * note(t - 0.11f, 1480.0f, 0.20f);
    }
    /* The alarm comes up over its first three rounds rather than starting loud. */
    size_t round = at / MS(1100), in = at % MS(1100);
    float swell = round >= 2 ? 1 : 0.45f + 0.275f * round;
    if (in >= MS(450)) {
        return 0;
    }
    float t = (float)(in % MS(150)) / TONE_RATE, left = 0.09f - t;
    if (left <= 0) {
        return 0;
    }
    float release = left < 0.012f ? left / 0.012f : 1;
    return 0.42f * swell * release * note(t, 1568.0f, 0.25f);
}

size_t tone_render(tone_t tone, float pitch, size_t at, int16_t *out, size_t n)
{
    const size_t end = length(tone);
    size_t i = 0;
    for (; i < n && at + i < end; i++) {
        float v = sample(tone, pitch, at + i);
        size_t left = end - at - i, tail = tone == TONE_CHIME ? MS(100) : MS(20);
        if (end != SIZE_MAX && left < tail) {
            v *= (float)left / tail;     /* end on silence */
        }
        out[i] = (int16_t)(32767 * (v > 1 ? 1 : v < -1 ? -1 : v));
    }
    return i;
}

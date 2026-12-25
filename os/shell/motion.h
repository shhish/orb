#pragma once

/* Springs, as SwiftUI describes them: response in seconds, damping ratio. */

#include <math.h>
#include <stdbool.h>

typedef struct {
    float x, v, to;
} spring_t;

#define SPRING_SMOOTH 0.42f, 1.00f      /* navigation */
#define SPRING_SNAPPY 0.30f, 0.86f      /* presses, toggles */
#define SPRING_BOUNCY 0.45f, 0.72f      /* arrivals */

static inline void spring_set(spring_t *s, float x)
{
    s->x = s->to = x;
    s->v = 0;
}

static inline void spring_step(spring_t *s, float dt, float response, float damping)
{
    float w = 6.2831853f / response;
    while (dt > 0) {                    /* small steps stay stable after a long frame */
        float h = dt > 0.004f ? 0.004f : dt;
        dt -= h;
        s->v += (w * w * (s->to - s->x) - 2 * damping * w * s->v) * h;
        s->x += s->v * h;
    }
    if (fabsf(s->to - s->x) < 0.0005f && fabsf(s->v) < 0.005f) {
        s->x = s->to;
        s->v = 0;
    }
}

/* Snaps a spring that is close enough, for values bigger than 0 to 1. */
static inline void spring_settle(spring_t *s, float distance, float speed)
{
    if (fabsf(s->to - s->x) < distance && fabsf(s->v) < speed) {
        spring_set(s, s->to);
    }
}

static inline bool spring_at_rest(const spring_t *s) { return s->x == s->to && s->v == 0; }

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

/* Past a limit, a drag moves less and less, as iOS rubber-banding does. */
static inline float rubber(float over, float span) { return span * (1 - 1 / (over * 0.55f / span + 1)); }

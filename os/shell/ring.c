#include "ring.h"

#include <math.h>

#include "motion.h"

#define TAU 6.2831853f
#define TICK_W 3.0f
#define REST GFX_GREY(255)
#define SPAN_FROM 75            /* half past seven */
#define SPAN_TICKS 90           /* 270 degrees */

static tick_t *at(ring_t *r, int i) { return &r->to[((i % RING_TICKS) + RING_TICKS) % RING_TICKS]; }

/* 1 at the peak, falling to 0 a few ticks away: how the ring raises a point. */
static float bump(float distance, float width)
{
    float k = fabsf(distance) / width;
    return k >= 1 ? 0 : (1 - k * k) * (1 - k * k);
}

/* The short way round, in ticks. */
static float apart(float a, float b)
{
    float d = fmodf(a - b, RING_TICKS);
    return d > RING_TICKS / 2 ? d - RING_TICKS : d < -RING_TICKS / 2 ? d + RING_TICKS : d;
}

void ring_fill(ring_t *r, float len, float lit, gfx_color_t c)
{
    for (int i = 0; i < RING_TICKS; i++) {
        r->to[i] = (tick_t){ len, lit, c };
    }
}

void ring_dial(ring_t *r, float hour, gfx_color_t hand)
{
    float point = roundf(hour * RING_TICKS / 12);     /* one hand, never two halves */
    for (int i = 0; i < RING_TICKS; i++) {
        bool on_hour = i % (RING_TICKS / 12) == 0;
        float b = bump(apart(i, point), 1.6f);
        r->to[i] = (tick_t){ lerpf(on_hour ? 14 : 8, 30, b), lerpf(on_hour ? 0.62f : 0.24f, 1, b),
                             b > 0.05f ? hand : REST };
    }
}

void ring_span(ring_t *r, float from, float to, gfx_color_t c, bool past)
{
    int a = (int)lroundf(from * RING_TICKS / 12), b = (int)lroundf(to * RING_TICKS / 12);
    for (int i = a; i <= (b > a ? b : a + 1); i++) {
        tick_t *t = at(r, i);
        if (t->len < 20) {      /* never over the hand */
            *t = (tick_t){ 16, past ? 0.35f : 0.95f, c };
        }
    }
}

void ring_level(ring_t *r, float value, gfx_color_t c)
{
    ring_fill(r, 0, 0, REST);
    float point = clampf(value, 0, 1) * SPAN_TICKS;
    for (int i = 0; i <= SPAN_TICKS; i++) {
        float b = bump(i - point, 3.0f);
        bool on = i <= point && value > 0;
        *at(r, SPAN_FROM + i) = (tick_t){ lerpf(on ? 18 : 9, 32, b), lerpf(on ? 0.92f : 0.2f, 1, b),
                                          on || b > 0.5f ? c : REST };
    }
}

void ring_stops(ring_t *r, int stops, int chosen, gfx_color_t c)
{
    ring_fill(r, 0, 0, REST);
    float gap = (float)SPAN_TICKS / (stops > 1 ? stops - 1 : 1), point = roundf(chosen * gap);
    for (int i = 0; i <= SPAN_TICKS; i++) {
        float b = bump(i - point, 3.4f);
        bool stop = i == (int)roundf(roundf(i / gap) * gap);
        *at(r, SPAN_FROM + i) = (tick_t){ lerpf(stop ? 16 : 6, 32, b), lerpf(stop ? 0.7f : 0.16f, 1, b),
                                          b > 0.2f ? c : REST };
    }
}

void ring_left(ring_t *r, float left, gfx_color_t c)
{
    float point = clampf(left, 0, 1) * RING_TICKS;
    for (int i = 0; i < RING_TICKS; i++) {
        float on = clampf(point - i, 0, 1);
        r->to[i] = (tick_t){ lerpf(8, 20, on), lerpf(0.18f, 0.95f, on), on > 0 ? c : REST };
    }
}

void ring_voice(ring_t *r, const float *history, int n, gfx_color_t c)
{
    for (int i = 0; i <= RING_TICKS / 2; i++) {
        float level = i < n ? history[i] : 0, fade = 1 - (float)i / (RING_TICKS / 2 + 14);
        tick_t t = { 7 + 38 * level * (0.35f + 0.65f * fade), 0.25f + 0.75f * clampf(level * 1.6f, 0, 1), c };
        *at(r, RING_TICKS / 2 + i) = t;
        *at(r, RING_TICKS / 2 - i) = t;
    }
}

void ring_comet(ring_t *r, float turn, gfx_color_t c)
{
    float head = (turn - floorf(turn)) * RING_TICKS;
    for (int i = 0; i < RING_TICKS; i++) {
        float behind = fmodf(head - i + RING_TICKS, RING_TICKS), k = clampf(1 - behind / 42, 0, 1);
        r->to[i] = (tick_t){ 7 + 13 * k * k, 0.18f + 0.82f * k * k, k > 0 ? c : REST };
    }
}

void ring_wave(ring_t *r, float at_, gfx_color_t c)
{
    float front = at_ * (RING_TICKS / 2 + 16);
    for (int i = 0; i <= RING_TICKS / 2; i++) {
        float b = bump(i - front, 14), behind = i < front ? 0.75f : 0.2f;
        tick_t t = { 9 + 20 * b + (i < front ? 4 : 0), lerpf(behind, 1, b), i < front + 8 ? c : REST };
        *at(r, RING_TICKS / 2 + i) = t;
        *at(r, RING_TICKS / 2 - i) = t;
    }
}

static gfx_color_t blend(gfx_color_t a, gfx_color_t b, float k)
{
    int ar = a >> 11, ag = a >> 5 & 63, ab = a & 31, br = b >> 11, bg = b >> 5 & 63, bb = b & 31;
    return (gfx_color_t)((int)lroundf(lerpf(ar, br, k)) << 11 | (int)lroundf(lerpf(ag, bg, k)) << 5 |
                         (int)lroundf(lerpf(ab, bb, k)));
}

void ring_step(ring_t *r, float dt, bool quick)
{
    float k = r->set ? 1 - expf(-dt * (quick ? 34 : 13)) : 1;
    r->set = true;
    r->moving = false;
    for (int i = 0; i < RING_TICKS; i++) {
        tick_t *n = &r->now[i];
        const tick_t *t = &r->to[i];
        if (fabsf(t->len - n->len) < 0.15f && fabsf(t->lit - n->lit) < 0.01f) {
            *n = *t;
            continue;
        }
        /* A tick that was dark takes its new colour at once: no grey on the way. */
        n->color = n->lit < 0.05f ? t->color : blend(n->color, t->color, fmaxf(k, 0.12f));
        n->len += (t->len - n->len) * k;
        n->lit += (t->lit - n->lit) * k;
        r->moving = true;
    }
}

void ring_draw(const ring_t *r, gfx_frame_t *f)
{
    const float c = GFX_SIZE / 2.0f, half = TICK_W / 2;
    for (int i = 0; i < RING_TICKS; i++) {
        const tick_t *t = &r->now[i];
        if (t->len < 1 || t->lit < 0.02f) {
            continue;
        }
        float a = i * TAU / RING_TICKS, s = sinf(a), k = -cosf(a);
        float out = RING_R - half, in = fminf(out, RING_R - t->len + half);
        gfx_line(f, c + s * in, c + k * in, c + s * out, c + k * out, TICK_W, t->color, (uint8_t)(255 * clampf(t->lit, 0, 1)));
    }
}

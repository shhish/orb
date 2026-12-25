/*
 * Rasterising, row by row. Every shape answers "which run of this row is
 * solid, and which pixels are on an edge": solid runs are filled word by
 * word, and only edge pixels pay for a distance.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "gfx_internal.h"

#ifdef GFX_PROFILE
#include "esp_cpu.h"
volatile uint32_t gfx_prof[8];
#define PROF_BEGIN() uint32_t prof_t0 = esp_cpu_get_cycle_count()
#define PROF_END(k) __atomic_fetch_add(&gfx_prof[k], esp_cpu_get_cycle_count() - prof_t0, __ATOMIC_RELAXED)
#else
#define PROF_BEGIN()
#define PROF_END(k)
#endif

static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int imin(int a, int b) { return a < b ? a : b; }

static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* Coverage (0..1) and item alpha (0..255) to the mixer's 0..32. */
static inline uint32_t weight(float coverage, uint32_t alpha)
{
    return ((uint32_t)(coverage * 256.0f) * (alpha + 1)) >> 11;
}

static inline void plot(gfx_color_t *p, gfx_color_t c, uint32_t spread, uint32_t a)
{
    if (a >= 32) {
        *p = c;
    } else if (a) {
        *p = gfx_mix(*p, spread, a);
    }
}

/* Kept out of line: inlined, the compiler hoists the mixing out of the branch
 * and pays it on every pixel. */
static __attribute__((noinline)) GFX_HOT uint32_t mix_pair(uint32_t v, uint32_t spread, uint32_t a)
{
    return gfx_mix((gfx_color_t)v, spread, a) | (uint32_t)gfx_mix((gfx_color_t)(v >> 16), spread, a) << 16;
}

static GFX_HOT void fill_run(gfx_color_t *p, int n, gfx_color_t c, uint32_t spread, uint32_t a)
{
    if (n <= 0 || !a) {
        return;
    }
    if (a >= 32) {
        if ((uintptr_t)p & 2) {
            *p++ = c;
            n--;
        }
        uint32_t two = c | ((uint32_t)c << 16);
        uint32_t *w = (uint32_t *)p;
        int words = n >> 1;
        while (words >= 8) {
            w[0] = two; w[1] = two; w[2] = two; w[3] = two;
            w[4] = two; w[5] = two; w[6] = two; w[7] = two;
            w += 8;
            words -= 8;
        }
        while (words--) {
            *w++ = two;
        }
        if (n & 1) {
            *(gfx_color_t *)w = c;
        }
        return;
    }
    if ((uintptr_t)p & 2) {
        *p = gfx_mix(*p, spread, a);
        p++;
        n--;
    }
    /* Two at a time, remembering the last pair: over a flat colour that is a
     * compare and a store. */
    uint32_t *w = (uint32_t *)p;
    uint32_t under = 0, out = gfx_mix(0, spread, a) * 0x10001u;
    for (int words = n >> 1; words > 0; words--, w++) {
        uint32_t v = *w;
        if (__builtin_expect(v != under, 0)) {
            under = v;
            out = mix_pair(v, spread, a);
        }
        *w = out;
    }
    if (n & 1) {
        gfx_color_t *last = (gfx_color_t *)w;
        *last = gfx_mix(*last, spread, a);
    }
}

/* A rounded box in target space, and the signed distance to its edge. */
typedef struct {
    float cx, cy, hw, hh, r, inv2r;
} box_t;

static inline box_t box_make(float cx, float cy, float hw, float hh, float r)
{
    return (box_t){ cx, cy, hw, hh, r, r > 0 ? 0.5f / r : 0 };
}

static inline float box_distance(const box_t *b, float px, float qy)
{
    float qx = fabsf(px - b->cx) - (b->hw - b->r);
    if (qx > 0 && qy > 0) {
        return b->r > 3 ? (qx * qx + qy * qy - b->r * b->r) * b->inv2r : sqrtf(qx * qx + qy * qy) - b->r;
    }
    return (qx > qy ? qx : qy) - b->r;
}

/*
 * For a row whose centre is at py: the half width that is entirely inside
 * (*solid) and the half width outside which nothing is covered (*reach).
 */
static inline bool box_row(const box_t *b, float py, float *qy, float *solid, float *reach)
{
    float q = fabsf(py - b->cy) - (b->hh - b->r);
    *qy = q;
    float out = b->r + 0.5f, in = b->r - 0.5f;
    if (q >= out) {
        return false;
    }
    if (q <= 0) {
        *reach = b->hw + 0.5f;
        *solid = fabsf(py - b->cy) <= b->hh - 0.5f ? b->hw - 0.5f : 0;
        return true;
    }
    *reach = b->hw - b->r + sqrtf(out * out - q * q);
    *solid = in > q ? b->hw - b->r + sqrtf(in * in - q * q) : 0;
    return true;
}

static GFX_HOT void draw_box(const gfx_target_t *t, const box_t *b, const box_t *hole, gfx_color_t c, uint32_t alpha)
{
    uint32_t spread = gfx_spread(c);
    int y0 = imax(t->y0, (int)floorf(b->cy - b->hh - 0.5f));
    int y1 = imin(t->y1, (int)ceilf(b->cy + b->hh + 0.5f));
    for (int y = y0; y < y1; y++) {
        float qy, solid, reach;
        if (!box_row(b, y + 0.5f, &qy, &solid, &reach)) {
            continue;
        }
        gfx_color_t *row = t->px + (y - t->y0) * t->stride - t->x0;
        int x0 = imax(t->x0, (int)floorf(b->cx - reach));
        int x1 = imin(t->x1, (int)ceilf(b->cx + reach));
        int s0 = solid > 0 ? imax(x0, (int)ceilf(b->cx - solid - 0.5f)) : x1;
        int s1 = solid > 0 ? imin(x1, (int)floorf(b->cx + solid - 0.5f) + 1) : x1;
        if (s1 < s0) {
            s0 = s1 = x1;
        }
        float hqy = 0, hsolid = 0, hreach = 0;
        bool holed = hole && box_row(hole, y + 0.5f, &hqy, &hsolid, &hreach);
        for (int x = x0; x < x1; x++) {
            if (x == s0 && s1 > s0) {
                if (!holed) {
                    fill_run(row + s0, s1 - s0, c, spread, weight(1, alpha));
                } else {
                    /* Fill the solid run around the hole. */
                    int h0 = imax(s0, (int)floorf(hole->cx - hreach));
                    int h1 = imin(s1, (int)ceilf(hole->cx + hreach));
                    fill_run(row + s0, imin(s1, h0) - s0, c, spread, weight(1, alpha));
                    for (int e = h0; e < h1; e++) {
                        float d = fabsf(e + 0.5f - hole->cx);
                        if (d <= hsolid - 0.5f) {
                            continue;
                        }
                        plot(row + e, c, spread, weight(clamp01(0.5f + box_distance(hole, e + 0.5f, hqy)), alpha));
                    }
                    fill_run(row + imax(s0, h1), s1 - imax(s0, h1), c, spread, weight(1, alpha));
                }
                x = s1 - 1;
                continue;
            }
            float cov = clamp01(0.5f - box_distance(b, x + 0.5f, qy));
            if (holed) {
                cov = fminf(cov, clamp01(0.5f + box_distance(hole, x + 0.5f, hqy)));
            }
            plot(row + x, c, spread, weight(cov, alpha));
        }
    }
}

static box_t box_at(const gfx_target_t *t, float x, float y, float w, float h, float r)
{
    float s = t->scale;
    return box_make((x + w / 2) * s, (y + h / 2) * s, w * s / 2, h * s / 2, r * s);
}

#ifdef GFX_ARC_EXACT
/* The reference for test_arc: every pixel in floating point. */
typedef struct {
    float cx, cy, half;
    float sx, sy, ex, ey;               /* unit vectors to both ends, y down */
    float cap0x, cap0y, cap1x, cap1y;
    float ro, ri, ko, ki, solid_lo, solid_hi, cap_out, cap_k;
    bool full, wide;
} arc_t;

/* Coverage of one pixel centre (dx, dy) from the ring's centre. */
static inline float arc_coverage(const arc_t *a, float dx, float dy)
{
    float d2 = dx * dx + dy * dy, cov = 1;
    if (d2 > a->solid_hi) {
        cov = 0.5f - (d2 - a->ro * a->ro) * a->ko;
    } else if (d2 < a->solid_lo && a->ri > 0.5f) {
        cov = 0.5f + (d2 - a->ri * a->ri) * a->ki;
    }
    if (cov <= 0 || a->full) {
        return cov;
    }
    bool after_start = a->sx * dy - a->sy * dx >= 0, before_end = a->ex * dy - a->ey * dx <= 0;
    if (a->wide ? after_start || before_end : after_start && before_end) {
        return cov;
    }
    /* Past an end: only the round cap there. */
    float x = dx + a->cx, y = dy + a->cy;
    float ax = x - a->cap0x, ay = y - a->cap0y, bx = x - a->cap1x, by = y - a->cap1y;
    float c2 = fminf(ax * ax + ay * ay, bx * bx + by * by);
    return c2 >= a->cap_out ? 0 : clamp01(0.5f - (c2 - a->half * a->half) * a->cap_k);
}

static GFX_HOT void draw_arc(const gfx_target_t *t, const gfx_item_t *it)
{
    float s = t->scale;
    float radius = it->arc.radius * s, half = it->arc.width * s / 2;
    float a0 = it->arc.start * 6.28318531f, a1 = (it->arc.start + it->arc.sweep) * 6.28318531f;
    arc_t a = {
        .cx = it->arc.cx * s, .cy = it->arc.cy * s, .half = half,
        .sx = sinf(a0), .sy = -cosf(a0), .ex = sinf(a1), .ey = -cosf(a1),
        .full = it->arc.sweep >= 0.9999f, .wide = it->arc.sweep > 0.5f,
        .ro = radius + half, .ri = radius - half,
        .cap_out = (half + 0.5f) * (half + 0.5f), .cap_k = 0.5f / half,
    };
    a.cap0x = a.cx + a.sx * radius;
    a.cap0y = a.cy + a.sy * radius;
    a.cap1x = a.cx + a.ex * radius;
    a.cap1y = a.cy + a.ey * radius;
    a.ko = 0.5f / a.ro;
    a.ki = a.ri > 0.5f ? 0.5f / a.ri : 0;
    a.solid_lo = (a.ri + 0.5f) * (a.ri + 0.5f);
    a.solid_hi = (a.ro - 0.5f) * (a.ro - 0.5f);
    uint32_t spread = gfx_spread(it->color);
    for (int y = t->y0; y < t->y1; y++) {
        gfx_color_t *row = t->px + (y - t->y0) * t->stride - t->x0;
        for (int x = t->x0; x < t->x1; x++) {
            float cov = arc_coverage(&a, x + 0.5f - a.cx, y + 0.5f - a.cy);
            if (cov > 0) {
                plot(row + x, it->color, spread, weight(fminf(cov, 1), it->alpha));
            }
        }
    }
}
#else
/* How many steps a linearly changing value keeps its side of zero. */
static inline int until_sign(int32_t v, int32_t step)
{
    if (v == 0) {
        return 0;               /* on the line: the next pixel may be either side */
    }
    if (step == 0 || (v > 0) == (step > 0)) {
        return INT32_MAX;
    }
    /* Both ends' tests treat zero as inside or out: stop a pixel short of it. */
    return abs(v) / abs(step);
}

/*
 * Rings in integers. Distances are in 1/16 px, so squares are in 1/256 px^2;
 * along a row the squared distance and both end tests change by a constant (or
 * a linearly growing) step, so a pixel costs a few additions and compares.
 * Coverage near a circle is linear in the squared distance.
 */
static GFX_HOT void draw_arc(const gfx_target_t *t, const gfx_item_t *it)
{
    float s = t->scale;
    float cx = it->arc.cx * s, cy = it->arc.cy * s;
    float radius = it->arc.radius * s, half = it->arc.width * s / 2;
    float ro = radius + half, ri = radius - half > 0 ? radius - half : 0;
    float a0 = it->arc.start * 6.28318531f, a1 = (it->arc.start + it->arc.sweep) * 6.28318531f;
    bool full = it->arc.sweep >= 0.9999f, wide = it->arc.sweep > 0.5f;
    /* Unit vectors to the ends in Q14; screen y grows downwards. */
    float sx = sinf(a0), sy = -cosf(a0), ex = sinf(a1), ey = -cosf(a1);
    int32_t isx = (int32_t)lroundf(sx * 16384), isy = (int32_t)lroundf(sy * 16384);
    int32_t iex = (int32_t)lroundf(ex * 16384), iey = (int32_t)lroundf(ey * 16384);
    int32_t icx = (int32_t)lroundf(cx * 16), icy = (int32_t)lroundf(cy * 16);
    /* Squared radii, and coverage (0..256) per unit of squared distance, Q16. */
    int32_t ro2 = (int32_t)(ro * ro * 256), ri2 = (int32_t)(ri * ri * 256);
    int32_t ko = (int32_t)(65536 / (2 * ro)), ki = ri > 0.5f ? (int32_t)(65536 / (2 * ri)) : 0;
    const int32_t near_hole = (int32_t)((ri + 2) * (ri + 2) * 256);
    /* Round caps, centred on the ring's middle at each end. */
    int32_t c0x = (int32_t)lroundf(sx * radius * 16), c0y = (int32_t)lroundf(sy * radius * 16);
    int32_t c1x = (int32_t)lroundf(ex * radius * 16), c1y = (int32_t)lroundf(ey * radius * 16);
    int32_t half2 = (int32_t)(half * half * 256), cap_reach = (int32_t)((half + 1) * 16);
    int32_t kc = half > 0 ? (int32_t)(65536 / (2 * half)) : 0;

    float outer = ro + 0.5f, inner = ri - 0.5f;
    uint32_t spread = gfx_spread(it->color), alpha = it->alpha + 1u;
    /* The box it can touch: both caps, and the top, right, bottom and left the
     * sweep passes. A quarter ring is not worth a walk round the whole circle. */
    float bx0 = cx - outer, bx1 = cx + outer, by0 = cy - outer, by1 = cy + outer;
    if (!full) {
        float cap = half + 1.5f, lx = radius * fminf(sx, ex) - cap, hx = radius * fmaxf(sx, ex) + cap;
        float ly = radius * fminf(sy, ey) - cap, hy = radius * fmaxf(sy, ey) + cap;
        for (int i = 0; i < 4; i++) {
            float past = i * 0.25f - it->arc.start;
            if (past - floorf(past) <= it->arc.sweep) {
                *(i == 0 ? &ly : i == 1 ? &hx : i == 2 ? &hy : &lx) = i == 0 || i == 3 ? -outer : outer;
            }
        }
        bx0 = fmaxf(bx0, cx + lx);
        bx1 = fminf(bx1, cx + hx);
        by0 = fmaxf(by0, cy + ly);
        by1 = fminf(by1, cy + hy);
    }
    int left = imax(t->x0, (int)floorf(bx0)), right = imin(t->x1, (int)ceilf(bx1));
    int y0 = imax(t->y0, (int)floorf(by0)), y1 = imin(t->y1, (int)ceilf(by1));
    for (int y = y0; y < y1; y++) {
        float fdy = y + 0.5f - cy;
        if (fabsf(fdy) >= outer) {
            continue;
        }
        float xo = sqrtf(outer * outer - fdy * fdy);
        float xi = inner > fabsf(fdy) ? sqrtf(inner * inner - fdy * fdy) : 0;
        int span[2][2] = { { (int)floorf(cx - xo), (int)ceilf(cx - xi) }, { (int)floorf(cx + xi), (int)ceilf(cx + xo) } };
        if (span[1][0] < span[0][1]) {
            span[0][1] = span[1][1];    /* one run across the top or bottom */
            span[1][0] = span[1][1] = 0;
        }
        gfx_color_t *row = t->px + (y - t->y0) * t->stride - t->x0;
        int32_t dy = y * 16 + 8 - icy, dy2 = dy * dy;
        /* Half chords of the ring a pixel in from each edge; clear_in is 0 where the row misses the hole. */
        float out2 = (ro - 1.5f) * (ro - 1.5f) - fdy * fdy, in2 = ri > 0 ? (ri + 1.5f) * (ri + 1.5f) - fdy * fdy : 0;
        float clear_out = out2 > 0 ? sqrtf(out2) : 0, clear_in = in2 > 0 ? sqrtf(in2) : 0;
        for (int k = 0; k < 2; k++) {
            int x = imax(left, span[k][0]), end = imin(right, span[k][1]);
            if (x >= end) {
                continue;
            }
            int32_t dx = x * 16 + 8 - icx;
            int32_t d2 = dx * dx + dy2, step = 32 * dx + 256;
            /* Cross products with the two ends, Q18; both linear in x. */
            int32_t cs = isx * dy - isy * dx, ce = iex * dy - iey * dx;
            int32_t cs_step = -isy * 16, ce_step = -iey * 16;
            /* Where this row is well inside the ring: only its ends can matter there. */
            int s0 = k ? (int)ceilf(cx + clear_in) : (int)ceilf(cx - clear_out);
            int s1 = k || clear_in <= 0 ? (int)floorf(cx + clear_out) : (int)floorf(cx - clear_in);
            for (; x < end; x++, dx += 16, d2 += step, step += 512, cs += cs_step, ce += ce_step) {
                if (x >= s0 && s1 - x >= 8 && (full || (wide ? cs >= 0 || ce <= 0 : cs >= 0 && ce <= 0))) {
                    /* Solid until the ring or one of its ends changes: fill it in one go. */
                    int run = imin(s1, end) - x;
                    if (!full) {
                        run = imin(run, imin(until_sign(cs, cs_step), until_sign(ce, ce_step)));
                    }
                    if (run >= 8) {
                        fill_run(row + x, run, it->color, spread, (256 * alpha) >> 11);
                        x += run - 1;
                        dx += 16 * (run - 1);
                        d2 = dx * dx + dy2;
                        step = 32 * dx + 256;
                        cs += cs_step * (run - 1);
                        ce += ce_step * (run - 1);
                        continue;
                    }
                }
                int32_t cov = 128 + (((ro2 - d2) >> 2) * ko >> 14);
                if (ki && d2 < near_hole) {     /* further out it is 1, and the product would overflow */
                    int32_t in = 128 + (((d2 - ri2) >> 2) * ki >> 14);
                    cov = in < cov ? in : cov;
                }
                if (cov <= 0) {
                    continue;
                }
                if (!full && !(wide ? cs >= 0 || ce <= 0 : cs >= 0 && ce <= 0)) {
                    /* Past an end: only its round cap. */
                    int32_t ax = dx - c0x, ay = dy - c0y, bx = dx - c1x, by = dy - c1y;
                    int32_t c2 = INT32_MAX;
                    if (abs(ax) <= cap_reach && abs(ay) <= cap_reach) {
                        c2 = ax * ax + ay * ay;
                    }
                    if (abs(bx) <= cap_reach && abs(by) <= cap_reach && bx * bx + by * by < c2) {
                        c2 = bx * bx + by * by;
                    }
                    if (c2 == INT32_MAX) {
                        continue;
                    }
                    cov = 128 - (((c2 - half2) >> 2) * kc >> 14);
                    if (cov <= 0) {
                        continue;
                    }
                }
                uint32_t a = ((uint32_t)(cov > 256 ? 256 : cov) * alpha) >> 11;
                plot(row + x, it->color, spread, a);
            }
        }
    }
}
#endif

/* A stroke with round ends. Ticks are small, so every pixel of the box around
 * one pays for its distance. */
static GFX_HOT void draw_line(const gfx_target_t *t, const gfx_item_t *it)
{
    float s = t->scale, half = it->line.width * s / 2;
    float ax = it->line.x0 * s, ay = it->line.y0 * s, bx = it->line.x1 * s - ax, by = it->line.y1 * s - ay;
    float len2 = bx * bx + by * by, inv = len2 > 0 ? 1 / len2 : 0, pad = half + 0.5f;
    int x0 = imax(t->x0, (int)floorf(fminf(ax, ax + bx) - pad)), x1 = imin(t->x1, (int)ceilf(fmaxf(ax, ax + bx) + pad));
    int y0 = imax(t->y0, (int)floorf(fminf(ay, ay + by) - pad)), y1 = imin(t->y1, (int)ceilf(fmaxf(ay, ay + by) + pad));
    float in = half > 0.5f ? (half - 0.5f) * (half - 0.5f) : 0, out = pad * pad;
    uint32_t spread = gfx_spread(it->color);
    for (int y = y0; y < y1; y++) {
        gfx_color_t *row = t->px + (y - t->y0) * t->stride - t->x0;
        float py = y + 0.5f - ay, px = x0 + 0.5f - ax;
        for (int x = x0; x < x1; x++, px += 1) {
            float u = clamp01((px * bx + py * by) * inv);
            float dx = px - bx * u, dy = py - by * u, d2 = dx * dx + dy * dy;
            if (d2 >= out) {
                continue;
            }
            plot(row + x, it->color, spread, weight(d2 <= in ? 1 : clamp01(pad - sqrtf(d2)), it->alpha));
        }
    }
}

static inline const gfx_glyph_t *glyph_of(const gfx_font_t *font, char c)
{
    /* The charset is sorted, so most sets are one contiguous ASCII run. */
    int lo = 0, hi = (int)strlen(font->charset) - 1;
    int guess = (unsigned char)c - (unsigned char)font->charset[0];
    if (guess >= 0 && guess <= hi && font->charset[guess] == c) {
        return &font->glyphs[guess];
    }
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (font->charset[mid] == c) {
            return &font->glyphs[mid];
        }
        if (font->charset[mid] < c) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return NULL;
}

float gfx_text_width(const gfx_font_t *font, const char *s, float scale)
{
    uint32_t w = 0;
    for (; *s; s++) {
        const gfx_glyph_t *g = glyph_of(font, *s);
        w += g ? g->advance : 0;
    }
    return w * scale / 16.0f;
}

/* One glyph with its top-left at (gx, gy) in target space. */
static GFX_HOT void draw_glyph(const gfx_target_t *t, const gfx_font_t *font, const gfx_glyph_t *g, float gx,
                               float gy, float scale, gfx_color_t c, uint32_t spread, uint32_t alpha)
{
    const uint8_t *src = font->coverage + g->offset;
    if (scale > 0.999f && scale < 1.001f) {
        /* Unscaled: snap to whole pixels and copy coverage, no filtering. */
        int ox = (int)lroundf(gx), oy = (int)lroundf(gy);
        int y0 = imax(t->y0, oy), y1 = imin(t->y1, oy + g->h);
        int x0 = imax(t->x0, ox), x1 = imin(t->x1, ox + g->w);
        uint32_t a1 = alpha + 1;
        for (int y = y0; y < y1; y++) {
            gfx_color_t *row = t->px + (y - t->y0) * t->stride - t->x0;
            const uint8_t *cov = src + (y - oy) * g->w - ox;
            for (int x = x0; x < x1; x++) {
                uint32_t a = (cov[x] * a1 + 1024) >> 11;
                if (a) {
                    plot(row + x, c, spread, a);
                }
            }
        }
        return;
    }
    float w = g->w * scale, h = g->h * scale;
    int y0 = imax(t->y0, (int)floorf(gy)), y1 = imin(t->y1, (int)ceilf(gy + h));
    int x0 = imax(t->x0, (int)floorf(gx)), x1 = imin(t->x1, (int)ceilf(gx + w));
    if (y0 >= y1 || x0 >= x1) {
        return;
    }
    /* Sample the bitmap in 16.16 fixed point, bilinearly, so text glides and
     * scales smoothly instead of snapping to whole pixels. */
    int32_t step = (int32_t)(65536.0f / scale);
    int32_t u0 = (int32_t)(((x0 + 0.5f - gx) / scale - 0.5f) * 65536.0f);
    int32_t v = (int32_t)(((y0 + 0.5f - gy) / scale - 0.5f) * 65536.0f);
    uint32_t a1 = alpha + 1;
    /* Blend the two source rows under each screen row once, into a line with a
     * zero either side; each pixel then only blends sideways. */
    uint16_t line[258];
    int gw = g->w;
    for (int y = y0; y < y1; y++, v += step) {
        int iy = v >> 16;
        uint32_t fy = (v >> 8) & 0xFF;
        const uint8_t *top = iy >= 0 && iy < g->h ? src + iy * gw : NULL;
        const uint8_t *bot = iy + 1 >= 0 && iy + 1 < g->h ? src + (iy + 1) * gw : NULL;
        if (top && bot) {
            for (int i = 0; i < gw; i++) {
                line[i + 1] = (uint16_t)(top[i] * (256 - fy) + bot[i] * fy);
            }
        } else if (top || bot) {
            const uint8_t *one = top ? top : bot;
            uint32_t k = top ? 256 - fy : fy;
            for (int i = 0; i < gw; i++) {
                line[i + 1] = (uint16_t)(one[i] * k);
            }
        } else {
            continue;
        }
        line[0] = line[gw + 1] = 0;
        gfx_color_t *row = t->px + (y - t->y0) * t->stride - t->x0;
        int32_t u = u0 + (1 << 16);    /* into line[] */
        for (int x = x0; x < x1; x++, u += step) {
            int ix = u >> 16;
            if ((unsigned)ix > (unsigned)gw) {
                continue;
            }
            uint32_t l = line[ix], r = line[ix + 1];
            if (!(l | r)) {
                continue;
            }
            uint32_t fx = (u >> 8) & 0xFF;
            uint32_t cov = (l * (256 - fx) + r * fx) >> 16;
            uint32_t a = (cov * a1 + 1024) >> 11;
            if (a) {
                plot(row + x, c, spread, a);
            }
        }
    }
}

static GFX_HOT void draw_text(const gfx_frame_t *f, const gfx_target_t *t, const gfx_item_t *it)
{
    const gfx_font_t *font = it->text.font;
    float scale = it->text.scale * t->scale;
    float pen = it->text.x * t->scale, base = it->text.y * t->scale;
    uint32_t spread = gfx_spread(it->color);
    const char *s = f->text + it->text.at;
    for (int i = 0; i < it->text.len; i++) {
        const gfx_glyph_t *g = glyph_of(font, s[i]);
        if (!g) {
            continue;
        }
        if (g->w) {
            if (t->scale < 1) {
                /* In a backdrop that will be blurred, a glyph is a soft block. */
                box_t b = box_make(pen + (g->left + g->w / 2.0f) * scale, base - (g->top - g->h / 2.0f) * scale,
                                   g->w * scale / 2, g->h * scale / 2, 0);
                draw_box(t, &b, NULL, it->color, (uint32_t)it->alpha * 2 / 5);
            } else {
                draw_glyph(t, font, g, pen + g->left * scale, base - g->top * scale, scale, it->color, spread,
                           it->alpha);
            }
        }
        pen += g->advance * scale / 16.0f;
    }
}

/*
 * Glass: the blurred backdrop, upsampled, under a tint, clipped to the rounded
 * shape, with a hairline rim that catches light from the top left and bottom
 * right.
 */
static GFX_HOT void draw_glass(const gfx_frame_t *f, const gfx_target_t *t, const gfx_item_t *it)
{
    const gfx_backdrop_t *bd = &f->backdrop[it->glass.slot];
    box_t b = box_at(t, it->glass.x, it->glass.y, it->glass.w, it->glass.h, it->glass.r);
    uint32_t tint = gfx_spread(it->color), tint_a = (it->alpha * 32u + 127) / 255;
    const uint32_t white = gfx_spread(0xFFFF);
    float lx = it->glass.lx / 64.0f, ly = it->glass.ly / 64.0f;
    int y0 = imax(t->y0, (int)floorf(b.cy - b.hh - 0.5f)), y1 = imin(t->y1, (int)ceilf(b.cy + b.hh + 0.5f));
    for (int y = y0; y < y1; y++) {
        float qy, solid, reach;
        if (!box_row(&b, y + 0.5f, &qy, &solid, &reach)) {
            continue;
        }
        gfx_color_t *row = t->px + (y - t->y0) * t->stride - t->x0;
        int x0 = imax(t->x0, (int)floorf(b.cx - reach)), x1 = imin(t->x1, (int)ceilf(b.cx + reach));
        /* Mix the two backdrop rows under this screen row, and the tint, once
         * at low resolution; each pixel then only blends sideways. */
        int v = (y * 2 + 1) * 16 / GFX_GLASS_DIV - 16 - bd->y0 * 32;
        v = v < 0 ? 0 : v > (bd->h - 1) * 32 ? (bd->h - 1) * 32 : v;
        int iy = v >> 5, fy = v & 31;
        const gfx_color_t *r0 = bd->pixels + iy * bd->w;
        const gfx_color_t *r1 = bd->pixels + imin(iy + 1, bd->h - 1) * bd->w;
        uint32_t low[GFX_SIZE / GFX_GLASS_DIV + 8];
        for (int i = 0; i < bd->w; i++) {
            uint32_t a = gfx_spread(r0[i]);
            uint32_t m = ((((gfx_spread(r1[i]) - a) * fy + GFX_HALF) >> 5) + a) & GFX_FIELDS;
            low[i] = ((((tint - m) * tint_a + GFX_HALF) >> 5) + m) & GFX_FIELDS;
        }
        int u = (x0 * 2 + 1) * 16 / GFX_GLASS_DIV - 16 - bd->x0 * 32;
        int last = (bd->w - 1) * 32;
        /* Rows well inside the shape need no distance until near the ends. */
        int s0 = solid > 3 ? (int)ceilf(b.cx - solid + 2) : x1;
        int s1 = solid > 3 && qy < b.r - 3 ? (int)floorf(b.cx + solid - 2) : s0;
        for (int x = x0; x < x1; x++, u += 32 / GFX_GLASS_DIV) {
            int cu = u < 0 ? 0 : u > last ? last : u;
            int ix = cu >> 5, fx = cu & 31;
            uint32_t a = low[ix];
            uint32_t m = (((low[ix + (cu < last)] - a) * fx + GFX_HALF) >> 5) + a;
            gfx_color_t body = gfx_unspread(m);
            if (x >= s0 && x < s1) {
                row[x] = body;
                continue;
            }
            float d = box_distance(&b, x + 0.5f, qy);
            float cov = clamp01(0.5f - d);
            if (cov <= 0) {
                continue;
            }
            float rim = clamp01(1.8f + d);
            if (rim > 0) {
                /* Brightest where the rim faces the light, and opposite it. */
                float facing = (x + 0.5f - b.cx) / b.hw * lx + (y + 0.5f - b.cy) / b.hh * ly;
                body = gfx_mix(body, white, (uint32_t)(rim * (2 + 9 * fminf(facing * facing, 1))));
            }
            plot(row + x, body, gfx_spread(body), weight(cov, 255));
        }
    }
}

GFX_HOT void gfx_draw_items(const gfx_frame_t *f, int first, int end, const gfx_target_t *t)
{
    float top = t->y0 / t->scale, bottom = t->y1 / t->scale;
    for (int i = first; i < end; i++) {
        const gfx_item_t *it = &f->items[i];
        if (it->bottom <= top || it->top >= bottom) {
            continue;
        }
        PROF_BEGIN();
        switch (it->kind) {
        case GFX_RRECT: {
            box_t b = box_at(t, it->box.x, it->box.y, it->box.w, it->box.h, it->box.r);
            draw_box(t, &b, NULL, it->color, it->alpha);
            break;
        }
        case GFX_STROKE: {
            float w = it->box.width;
            box_t b = box_at(t, it->box.x, it->box.y, it->box.w, it->box.h, it->box.r);
            box_t hole = box_at(t, it->box.x + w, it->box.y + w, it->box.w - 2 * w, it->box.h - 2 * w,
                                fmaxf(it->box.r - w, 0));
            draw_box(t, &b, &hole, it->color, it->alpha);
            break;
        }
        case GFX_ARC:
            draw_arc(t, it);
            break;
        case GFX_LINE:
            draw_line(t, it);
            break;
        case GFX_TEXT:
            draw_text(f, t, it);
            break;
        case GFX_GLASS:
            /* Glass under glass reads as one sheet; never stack it. */
            if (t->scale >= 1) {
                draw_glass(f, t, it);
            }
            break;
        }
        PROF_END(it->kind);
    }
}

/* Byte order for the panel, 16 pixels at a time on the S3 (buf is 16-byte aligned there). */
static GFX_HOT void gfx_swap_bytes(gfx_color_t *buf, size_t px)
{
    size_t done = 0;
#if CONFIG_IDF_TARGET_ESP32S3
    size_t blocks = px / 16;
    gfx_color_t *p = buf;
    done = blocks * 16;
    if (blocks) {
        __asm__ volatile(
            "1:\n"
            "ee.vld.128.ip q0, %[p], 16\n"
            "ee.vld.128.ip q1, %[p], -16\n"
            "ee.vunzip.8 q0, q1\n"       /* q0: low bytes, q1: high bytes */
            "ee.vzip.8 q1, q0\n"         /* interleaved again, high first */
            "ee.vst.128.ip q1, %[p], 16\n"
            "ee.vst.128.ip q0, %[p], 16\n"
            "addi %[n], %[n], -1\n"
            "bnez %[n], 1b\n"
            : [p] "+r"(p), [n] "+r"(blocks)
            :
            : "memory");
    }
#endif
    for (size_t i = done; i < px; i++) {
        buf[i] = (gfx_color_t)(buf[i] << 8 | buf[i] >> 8);
    }
}

GFX_HOT void gfx_draw_band(const gfx_frame_t *f, int band, gfx_color_t *buf)
{
    int x0, x1, y0, y1;
    gfx_band_span(band, &x0, &x1, &y0, &y1);
    gfx_target_t t = { .px = buf, .stride = x1 - x0 + 1, .x0 = x0, .y0 = y0, .x1 = x1 + 1, .y1 = y1 + 1, .scale = 1 };
    size_t px = (size_t)t.stride * (y1 - y0 + 1);
    {
        PROF_BEGIN();
    memset(buf, 0, px * sizeof(gfx_color_t));
        PROF_END(5);
    }
    gfx_draw_items(f, 0, f->count, &t);
    /* The panel takes big-endian RGB565. */
    PROF_BEGIN();
    gfx_swap_bytes(buf, px);
    PROF_END(6);
}

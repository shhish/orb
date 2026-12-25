/*
 * Tether: you circle a planet. Tap to let go and fly straight on; catch the
 * next one to climb. One finger, one decision, and the timing is everything.
 */
#include <stdio.h>

#include "fonts.h"
#include "games_internal.h"

#define FLIGHT 430.0f       /* pixels a second between planets */
#define HOLD_Y 336.0f       /* where the current planet sits on the glass */

static float ramp(const game_t *g) { return fminf(1, g->reached / 30.0f); }
static float beyond(const game_t *g) { return fminf(1.5f, fmaxf(0, g->reached - 30) / 40.0f); }
/* Seconds an orbit holds before the planet lets go of you. */
static float hold(const game_t *g) { return 7 - 3.4f * ramp(g) - 0.8f * beyond(g); }
static game_thing_t *planet(game_t *g, int k) { return &g->thing[k % GAME_THINGS]; }
static const game_thing_t *planet_c(const game_t *g, int k) { return &g->thing[k % GAME_THINGS]; }
static float orbit_of(const game_thing_t *p) { return p->size + 30; }
static float catch_of(const game_t *g, const game_thing_t *p) { return p->size + 46 - 16 * ramp(g) - 7 * beyond(g); }

/* Planets drift sideways once the climb has begun in earnest. */
static float planet_x(const game_t *g, int k)
{
    const game_thing_t *p = planet_c(g, k);
    return p->x + p->vy * sinf(g->time * 1.4f + p->age);
}

/* Lays planet k above the one below it. */
static void lay(game_t *g, int k)
{
    game_thing_t *p = planet(g, k), *below = planet(g, k - 1);
    *p = (game_thing_t){ .live = true, .kind = (uint8_t)(k % 4) };
    p->size = game_between(g, 18, 28) - 6 * fminf(1, k / 30.0f);
    float side = game_between(g, 60, 128) * (game_rnd(g) < 0.5f ? -1 : 1);
    float x = below->x + side;
    if (x < 128 || x > GFX_SIZE - 128) {
        x = below->x - side;
    }
    p->x = fminf(fmaxf(x, 128), GFX_SIZE - 128);
    p->y = below->y - game_between(g, 138, 178);
    p->vy = k > 8 ? game_between(g, 0, 18 + 24 * fminf(1, (k - 8) / 20.0f)) : 0;
    p->age = game_between(g, 0, TAU);
}

void tether_start(game_t *g)
{
    game_thing_t *first = planet(g, 0);
    *first = (game_thing_t){ .live = true, .x = C, .y = HOLD_Y, .size = 26 };
    for (int k = 1; k < 8; k++) {
        lay(g, k);
    }
    g->laid = 7;
    g->orbiting = 0;
    g->spin = 1;
    g->angle = 0.75f;
    g->x = turn_x(g->angle, orbit_of(first)) - C + first->x;
    g->y = turn_y(g->angle, orbit_of(first)) - C + first->y;
    g->vx = orbit_of(first);    /* the current orbit's radius */
}

static void circle(game_t *g, float dt)
{
    const game_thing_t *p = planet_c(g, g->orbiting);
    float speed = 132 + 70 * ramp(g) + 45 * beyond(g), r = g->vx;
    g->angle += g->spin * speed / (TAU * r) * dt;
    g->angle -= floorf(g->angle);
    /* A wide catch settles into the planet's own orbit. */
    g->vx += (orbit_of(p) - g->vx) * fminf(1, dt * 5);
    g->x = planet_x(g, g->orbiting) + r * sinf(g->angle * TAU);
    g->y = p->y - r * cosf(g->angle * TAU);
}

static void launch(game_t *g)
{
    float a = g->angle * TAU;
    g->from = g->orbiting;
    g->vx = g->spin * cosf(a) * FLIGHT;
    g->vy = g->spin * sinf(a) * FLIGHT;
    g->orbiting = -1;
    g->flight = 0;
}

static unsigned catch(game_t *g, int k)
{
    const game_thing_t *p = planet_c(g, k);
    float px = planet_x(g, k), dx = g->x - px, dy = g->y - p->y;
    float d = hypotf(dx, dy), speed = hypotf(g->vx, g->vy);
    /* How close the line of flight would have passed to the centre. */
    float miss = fabsf(dx * g->vy - dy * g->vx) / speed;
    g->spin = dx * g->vy - dy * g->vx > 0 ? 1 : -1;
    g->angle = atan2f(dx, -dy) / TAU;
    g->angle -= floorf(g->angle);
    g->vx = d;
    g->vy = 0;
    g->orbiting = k;
    g->spawn_in = 0.12f;        /* a moment before the next tap counts */
    g->learned = true;
    g->flight = 0;              /* in orbit: time on this planet */
    unsigned cues = CUE_HIT;
    if (k > g->reached) {
        int gained = k - g->reached;
        g->reached = k;
        g->combo = miss < 11 ? g->combo + 1 : 0;
        g->score += gained + (miss < 11 ? 1 + (g->combo > 3 ? 3 : g->combo) : 0);
        if (miss < 11) {
            game_say(g, gained > 1 ? "Skipped one" : "Dead centre");
            cues = CUE_PERFECT;
        } else if (gained > 1) {
            game_say(g, "Skipped one");
            cues = CUE_BONUS;
        }
    }
    game_burst(g, g->x, g->y, game_color(GAME_TETHER), cues == CUE_HIT ? 6 : 14, 150);
    g->pulse = 1;
    while (g->laid < k + 6) {
        lay(g, ++g->laid);
    }
    return cues;
}

unsigned tether_step(game_t *g, const game_input_t *in, float dt)
{
    unsigned cues = 0;
    g->spawn_in = fmaxf(0, g->spawn_in - dt);
    if (g->orbiting >= 0) {
        circle(g, dt);
        /* The first planet waits for you; later ones run out of patience. */
        if (g->reached) {
            g->flight += dt;
        }
        if ((in->pressed && g->spawn_in == 0) || g->flight > hold(g)) {
            launch(g);
            cues |= CUE_LAUNCH;
        }
    } else {
        g->x += g->vx * dt;
        g->y += g->vy * dt;
        g->flight += dt;
        if ((int)(g->flight * 60) != (int)((g->flight - dt) * 60)) {
            game_burst(g, g->x, g->y, WHITE, 1, 10);
        }
        int from = g->from;
        for (int k = from > 0 ? from - 1 : 0; k <= g->laid; k++) {
            const game_thing_t *p = planet_c(g, k);
            if (k != from && p->live && hypotf(g->x - planet_x(g, k), g->y - p->y) <= catch_of(g, p)) {
                return catch(g, k);
            }
        }
        float sy = g->y - g->camera_y;
        if (g->flight > 1.4f || sy < -40 || sy > GFX_SIZE + 20 || g->x < -20 || g->x > GFX_SIZE + 20) {
            /* Lost: back to the planet you left, one life down. */
            cues |= game_hurt(g) ? CUE_HURT | CUE_OVER : CUE_HURT;
            g->orbiting = from;
            g->vx = orbit_of(planet_c(g, from));
            g->spawn_in = 0.35f;
            g->flight = 0;
            circle(g, 0);
        }
    }
    float want = planet_c(g, g->orbiting >= 0 ? g->orbiting : g->from)->y - HOLD_Y;
    g->camera_y += (want - g->camera_y) * fminf(1, dt * 4);
    return cues;
}

void tether_draw(const game_t *g, gfx_frame_t *f)
{
    static const gfx_color_t SKIN[] = { BLUE, GREEN, PURPLE, RED };
    /* A few far stars that move slower than the planets: depth. */
    for (int i = 0; i < 18; i++) {
        float x = (float)((i * 97 + 31) % GFX_SIZE);
        float y = fmodf((float)((i * 173 + 59) % GFX_SIZE) - g->camera_y * 0.25f, GFX_SIZE);
        gfx_circle(f, x, y < 0 ? y + GFX_SIZE : y, i % 3 ? 1.5f : 2.2f, GFX_GREY(90), 255);
    }
    int here = g->orbiting >= 0 ? g->orbiting : g->from;
    for (int k = here > 2 ? here - 2 : 0; k <= g->laid; k++) {
        const game_thing_t *p = planet_c(g, k);
        float x = planet_x(g, k), y = p->y - g->camera_y;
        if (y < -80 || y > GFX_SIZE + 80) {
            continue;
        }
        bool next = k == g->reached + 1;
        /* Far above, under the score: faint. */
        float near = fminf(1, fmaxf(0.25f, (y - 40) / 90));
        float ring = k == g->orbiting ? orbit_of(p) : catch_of(g, p);
        gfx_stroke(f, x - ring, y - ring, ring * 2, ring * 2, ring, 2, next ? WHITE : FAINT, (uint8_t)((next ? 90 : 255) * near));
        gfx_circle(f, x, y, p->size, SKIN[p->kind], (uint8_t)((k < g->reached ? 110 : 255) * near));
        gfx_circle(f, x - p->size * 0.3f, y - p->size * 0.3f, p->size * 0.32f, WHITE, 50);
    }
    float x = g->x, y = g->y - g->camera_y;
    /* For the first few hops, show where a tap would send you. */
    if (g->orbiting >= 0 && g->reached < 3) {
        float a = g->angle * TAU, ux = g->spin * cosf(a), uy = g->spin * sinf(a);
        for (int i = 1; i <= 6; i++) {
            gfx_circle(f, x + ux * 20.0f * i, y + uy * 20.0f * i, 3, SOFT, (uint8_t)(190 - 26 * i));
        }
    }
    if (g->orbiting >= 0 && g->reached) {
        /* How long this orbit still holds. */
        const game_thing_t *p = planet_c(g, g->orbiting);
        float left = fmaxf(0, 1 - g->flight / hold(g)), r = p->size + 9;
        gfx_arc(f, planet_x(g, g->orbiting), p->y - g->camera_y, r, 4, 1 - left, fmaxf(0.004f, left),
                left < 0.3f ? RED : SOFT, 230);
    }
    gfx_circle(f, x, y, 10 + 8 * g->pulse, YELLOW, (uint8_t)(110 * g->pulse));
    gfx_circle(f, x, y, 10, YELLOW, 255);
    game_draw_dots(g, f, -g->camera_y);
    char v[16];
    snprintf(v, sizeof(v), "%d", g->score);
    /* Planets pass behind the score, never through it. */
    float w = gfx_text_width(&font_title, v, 1) + 40;
    gfx_rrect(f, C - w / 2, 22, w, 52, 26, BLACK, 235);
    gfx_text(f, &font_title, v, C, 60, GFX_CENTER, 1, WHITE, 255);
    game_draw_lives(g, f, YELLOW);
}

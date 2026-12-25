/*
 * Ward: embers fall towards a core; the shield turns to wherever your finger
 * is on the glass. Block the red ones. Let the gold ones through: they score
 * more and mend a crack, so every gold is a moment to get out of the way.
 */
#include <stdio.h>

#include "fonts.h"
#include "games_internal.h"

#define CORE 44.0f
#define SHIELD 112.0f
#define SPAWN 236.0f
#define EMBER 9.0f
#define TURN_RATE 2.6f      /* turns a second: quick, but not a teleport */
#define GOLD 1

static float ramp(const game_t *g) { return fminf(1, g->time / 40); }
/* Past the ramp it keeps tightening, so every run ends somewhere. */
static float beyond(const game_t *g) { return fminf(3, fmaxf(0, g->time - 40) / 40); }
static float span(const game_t *g) { return 0.24f - 0.07f * ramp(g) - 0.025f * beyond(g); }
static int multiplier(const game_t *g) { return 1 + (g->combo / 8 > 4 ? 4 : g->combo / 8); }

void ward_start(game_t *g)
{
    g->angle = g->last_angle = 0;
    g->spawn_in = 0.8f;
}

/*
 * The next ember, if the shield could reach it: each one lands no sooner after
 * the last than a hand needs to get there. Hard, never impossible.
 */
static void spawn(game_t *g)
{
    float speed = 74 + 76 * ramp(g) + 60 * beyond(g);
    bool gold = false;
    float angle;
    if (g->pattern_left) {
        angle = g->pattern_angle + g->pattern_step;
    } else {
        gold = g->time > 6 && game_rnd(g) < 0.16f;
        angle = g->last_angle + game_between(g, -0.42f, 0.42f);
    }
    angle -= floorf(angle);
    float lands = g->time + (SPAWN - SHIELD) / speed;
    float needs = fabsf(turn_to(g->last_angle, angle)) / 1.5f + (g->pattern_left ? 0.06f : 0.2f - 0.06f * beyond(g));
    if (lands < g->next_arrival + needs) {
        g->spawn_in = g->next_arrival + needs - lands;
        return;
    }
    game_thing_t *t = game_spare(g);
    if (!t) {
        return;
    }
    t->kind = gold ? GOLD : 0;
    t->x = angle;
    t->y = SPAWN;
    t->vy = speed;
    g->next_arrival = lands;
    g->last_angle = angle;
    if (g->pattern_left) {
        g->pattern_angle = angle;
        g->pattern_left--;
        g->spawn_in = g->pattern_left ? 0.16f : 1.0f;
        return;
    }
    g->spawn_in = (1.15f - 0.68f * ramp(g) - 0.1f * beyond(g)) * game_between(g, 0.8f, 1.2f);
    /* Now and then a run of embers that has to be swept up. */
    if (g->time > 12 && game_rnd(g) < 0.1f) {
        g->pattern_left = 4 + (int)(game_rnd(g) * 4);
        g->pattern_angle = angle;
        g->pattern_step = game_rnd(g) < 0.5f ? -0.065f : 0.065f;
    }
}

unsigned ward_step(game_t *g, const game_input_t *in, float dt)
{
    unsigned cues = 0;
    if (in->down) {
        float want = atan2f(in->x - C, C - in->y) / TAU, d = turn_to(g->angle, want);
        float step = TURN_RATE * dt;
        g->angle += d > step ? step : d < -step ? -step : d;
        g->angle -= floorf(g->angle);
    }
    g->spawn_in -= dt;
    if (g->spawn_in <= 0) {
        spawn(g);
    }
    for (int i = 0; i < GAME_THINGS; i++) {
        game_thing_t *t = &g->thing[i];
        if (!t->live) {
            continue;
        }
        float was = t->y;
        t->y -= t->vy * dt;
        float off = fabsf(turn_to(g->angle, t->x));
        if (was > SHIELD && t->y <= SHIELD && off <= span(g) / 2 + EMBER / (TAU * SHIELD)) {
            t->live = false;
            float px = turn_x(t->x, SHIELD), py = turn_y(t->x, SHIELD);
            if (t->kind == GOLD) {
                g->combo = 0;
                game_burst(g, px, py, YELLOW, 6, 120);
                game_say(g, "Let gold in");
                cues |= CUE_LAUNCH;
                continue;
            }
            g->learned = true;
            g->combo++;
            g->score += multiplier(g);
            g->pulse = 1;
            if (off < 0.022f) {
                g->score += multiplier(g);
                game_say(g, "Perfect");
                game_burst(g, px, py, WHITE, 12, 220);
                cues |= CUE_PERFECT;
            } else {
                game_burst(g, px, py, RED, 7, 160);
                cues |= CUE_HIT;
            }
        } else if (t->y <= CORE + EMBER) {
            t->live = false;
            if (t->kind == GOLD) {
                g->score += 5 * multiplier(g);
                g->lives += g->lives < 3;
                g->flash = 1;
                g->flash_color = YELLOW;
                game_burst(g, C, C, YELLOW, 18, 200);
                cues |= CUE_BONUS;
            } else {
                game_burst(g, turn_x(t->x, CORE), turn_y(t->x, CORE), RED, 16, 240);
                cues |= game_hurt(g) ? CUE_HURT | CUE_OVER : CUE_HURT;
            }
        }
    }
    return cues;
}

void ward_draw(const game_t *g, gfx_frame_t *f)
{
    /* The shield's track. */
    gfx_stroke(f, C - SHIELD, C - SHIELD, SHIELD * 2, SHIELD * 2, SHIELD, 2, FAINT, 170);
    for (int i = 0; i < GAME_THINGS; i++) {
        const game_thing_t *t = &g->thing[i];
        if (!t->live) {
            continue;
        }
        gfx_color_t c = t->kind == GOLD ? YELLOW : RED;
        /* Where it came from, fading: the eye reads speed and direction. */
        for (int k = 2; k > 0; k--) {
            float r = t->y + k * 13.0f;
            gfx_circle(f, turn_x(t->x, r), turn_y(t->x, r), EMBER - 2.5f * k, c, (uint8_t)(150 / (k + 1)));
        }
        gfx_circle(f, turn_x(t->x, t->y), turn_y(t->x, t->y), EMBER, c, 255);
        if (t->kind == GOLD) {
            gfx_stroke(f, turn_x(t->x, t->y) - 15, turn_y(t->x, t->y) - 15, 30, 30, 15, 2.5f, YELLOW, 200);
        }
    }
    float s = span(g);
    gfx_arc(f, C, C, SHIELD, 13 + 7 * g->pulse, g->angle - s / 2 + 1, s, MINT, 255);
    gfx_circle(f, C, C, CORE, PURPLE, 70);
    gfx_circle(f, C, C, CORE - 6, BLACK, 255);
    for (int i = 0; i < 3; i++) {
        gfx_arc(f, C, C, CORE + 10, 6, (float)i / 3 + 0.03f, 0.27f, i < g->lives ? PURPLE : FAINT, 255);
    }
    char v[12];
    snprintf(v, sizeof(v), "%d", g->score);
    gfx_text(f, g->score < 1000 ? &font_title : &font_body, v, C, C + 14, GFX_CENTER, 1, WHITE, 255);
    if (multiplier(g) > 1) {
        snprintf(v, sizeof(v), "x%d", multiplier(g));
        gfx_text(f, &font_headline, v, C, C + 90, GFX_CENTER, 1, MINT, 255);
    }
    game_draw_dots(g, f, 0);
}

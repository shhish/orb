/*
 * Echo: four colours, four notes. Watch the tune, then play it back; it grows
 * by one each time. After a while the wheel turns before you play, so it is
 * the colours that have to be remembered, not the places.
 */
#include <stdio.h>

#include "fonts.h"
#include "games_internal.h"

enum { SHOW, TURN, PLAY, CHEER, MISS };

#define PAD_R 156.0f
#define PAD_W 86.0f
#define TURNS_FROM 5            /* the tune's length when the wheel starts to turn */
#define PATIENCE 6.0f

static const gfx_color_t PAD[4] = { MINT, YELLOW, RED, BLUE };

static float pace(const game_t *g) { return fmaxf(0.27f, 0.58f - 0.03f * g->length); }

static void phase(game_t *g, int which)
{
    g->phase = which;
    g->phase_for = 0;
    g->at = which == SHOW || which == PLAY ? 0 : g->at;
}

static void sing(game_t *g, int pad)
{
    g->lit[pad] = 1;
    g->note = pad;
}

static void grow(game_t *g)
{
    if (g->length < ECHO_LONGEST) {
        /* Never the same note three times running: it reads as a stutter. */
        int next = (int)(game_rnd(g) * 4);
        if (g->length > 1 && g->tune[g->length - 1] == next && g->tune[g->length - 2] == next) {
            next = (next + 1 + (int)(game_rnd(g) * 3)) % 4;
        }
        g->tune[g->length++] = (uint8_t)next;
    }
}

void echo_start(game_t *g)
{
    grow(g);
    grow(g);
    phase(g, SHOW);
}

unsigned echo_step(game_t *g, const game_input_t *in, float dt)
{
    unsigned cues = 0;
    for (int i = 0; i < 4; i++) {
        g->lit[i] = fmaxf(0, g->lit[i] - dt / (g->phase == SHOW ? pace(g) * 0.85f : 0.3f));
    }
    g->phase_for += dt;
    switch (g->phase) {
    case SHOW:
        /* A breath first, then one note a beat. */
        if (g->phase_for > 0.6f + g->at * pace(g)) {
            if (g->at < g->length) {
                sing(g, g->tune[g->at++]);
                cues |= CUE_NOTE;
            } else {
                if (g->length >= TURNS_FROM) {
                    int by = g->length < TURNS_FROM + 4 ? 1 : 1 + (int)(game_rnd(g) * 3);
                    g->wheel_to += 0.25f * by * (game_rnd(g) < 0.5f ? -1 : 1);
                    if (!g->turned_once) {
                        g->turned_once = true;
                        game_say(g, "Colours, not places");
                        g->pop_for = 1.6f;
                    }
                }
                phase(g, TURN);
            }
        }
        break;
    case TURN:
        g->wheel += (g->wheel_to - g->wheel) * fminf(1, dt * 11);
        if (g->phase_for > (g->length >= TURNS_FROM ? 0.55f : 0.05f)) {
            g->wheel = g->wheel_to;
            phase(g, PLAY);
        }
        break;
    case PLAY: {
        int pad = -1;
        float dx = in->x - C, dy = in->y - C;
        if (in->pressed && hypotf(dx, dy) > 58) {
            float a = atan2f(dx, -dy) / TAU - g->wheel;
            pad = (int)((a - floorf(a)) * 4) % 4;
        }
        if (pad < 0 && g->phase_for < PATIENCE) {
            break;
        }
        if (pad == g->tune[g->at]) {
            sing(g, pad);
            cues |= CUE_NOTE;
            g->phase_for = 0;
            g->learned = true;
            if (++g->at == g->length) {
                g->score = g->length;
                g->combo++;
                phase(g, CHEER);
            }
            break;
        }
        /* Wrong, or too long: the right one blinks, then the tune again. */
        g->lit[g->tune[g->at]] = 1;
        g->combo = 0;
        cues |= game_hurt(g) ? CUE_HURT | CUE_OVER : CUE_HURT;
        phase(g, MISS);
        break;
    }
    case CHEER:
        if (g->phase_for > 0.35f) {
            g->pulse = 1;
            grow(g);
            phase(g, SHOW);
        }
        break;
    default:
        if (g->phase_for > 0.9f) {
            phase(g, SHOW);
        }
        break;
    }
    return cues;
}

/* A pad's colour with the light turned down. The table is black, so mixing it
 * here is the same as drawing it see-through, at a fraction of the cost. */
static gfx_color_t lit_by(gfx_color_t c, float k)
{
    return (gfx_color_t)((int)((c >> 11) * k + 0.5f) << 11 | (int)((c >> 5 & 63) * k + 0.5f) << 5 | (int)((c & 31) * k + 0.5f));
}

void echo_draw(const game_t *g, gfx_frame_t *f)
{
    bool yours = g->phase == PLAY;
    for (int i = 0; i < 4; i++) {
        float edge = PAD_W / 2 / (TAU * PAD_R) + 0.007f, lit = g->lit[i];
        float start = g->wheel + i * 0.25f + 1;
        gfx_arc(f, C, C, PAD_R, PAD_W + 4 * lit, start + edge, 0.25f - 2 * edge,
                lit_by(PAD[i], yours ? 0.47f + 0.53f * lit : 0.26f + 0.74f * lit), 255);
        if (lit > 0) {
            gfx_arc(f, C, C, 221, 7, start + 0.03f, 0.19f, PAD[i], (uint8_t)(255 * lit));
        }
    }
    char v[8];
    snprintf(v, sizeof(v), "%d", g->length);
    gfx_text(f, &font_title, v, C, C + 4 - 2 * g->pulse, GFX_CENTER, 1 + 0.15f * g->pulse, WHITE, 255);
    gfx_text(f, &font_caption, yours ? "Your turn" : "Watch", C, C + 34, GFX_CENTER, 1, yours ? WHITE : SOFT, 255);
    for (int i = 0; i < 3; i++) {
        gfx_circle(f, C - 16 + 16.0f * i, C - 42, 4, i < g->lives ? WHITE : FAINT, 255);
    }
    game_draw_dots(g, f, 0);
}

/* What the games share: time, chance, sparks and the score on top. */
#include <stdio.h>
#include <string.h>

#include "fonts.h"
#include "games_internal.h"

#define STEP (1.0f / 120)

float game_rnd(game_t *g)
{
    uint32_t x = g->seed;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g->seed = x;
    return (float)(x >> 8) / 16777216.0f;
}

void game_burst(game_t *g, float x, float y, gfx_color_t color, int n, float speed)
{
    for (int i = 0; i < n; i++) {
        float a = game_between(g, 0, TAU), v = game_between(g, 0.4f, 1) * speed;
        g->dot[g->dot_next] = (game_dot_t){ x, y, v * cosf(a), v * sinf(a), 1, color };
        g->dot_next = (g->dot_next + 1) % GAME_DOTS;
    }
}

void game_say(game_t *g, const char *word)
{
    g->pop = word;
    g->pop_for = 0.7f;
}

bool game_hurt(game_t *g)
{
    g->combo = 0;
    g->shake = 1;
    g->flash = 1;
    g->flash_color = RED;
    if (g->lives > 0) {
        g->lives--;
    }
    return g->lives == 0;
}

game_thing_t *game_spare(game_t *g)
{
    for (int i = 0; i < GAME_THINGS; i++) {
        if (!g->thing[i].live) {
            g->thing[i] = (game_thing_t){ .live = true };
            return &g->thing[i];
        }
    }
    return NULL;
}

void game_draw_dots(const game_t *g, gfx_frame_t *f, float dy)
{
    for (int i = 0; i < GAME_DOTS; i++) {
        const game_dot_t *d = &g->dot[i];
        if (d->life > 0) {
            gfx_circle(f, d->x, d->y + dy, 1.5f + 3 * d->life, d->color, (uint8_t)(255 * d->life));
        }
    }
}

void game_draw_lives(const game_t *g, gfx_frame_t *f, gfx_color_t color)
{
    for (int i = 0; i < 3; i++) {
        gfx_arc(f, C, C, 226, 9, 0.456f + 0.034f * (2 - i), 0.02f, i < g->lives ? color : FAINT, 255);
    }
}

typedef struct {
    void (*start)(game_t *g);
    unsigned (*step)(game_t *g, const game_input_t *in, float dt);
    void (*draw)(const game_t *g, gfx_frame_t *f);
    const char *name, *hint;
    gfx_color_t color;
    int goal[3];                /* bronze, silver, gold: what new, good and expert bots reach */
} rules_t;

static const rules_t RULES[GAME_COUNT] = {
    [GAME_VAULT] = { vault_start, vault_step, vault_draw, "Vault", "Turn a ring", GFX_RGB(255, 196, 112), { 5, 15, 30 } },
    [GAME_ECHO] = { echo_start, echo_step, echo_draw, "Echo", "Watch, then repeat", MINT, { 6, 10, 15 } },
    [GAME_TETHER] = { tether_start, tether_step, tether_draw, "Tether", "Tap to let go", YELLOW, { 50, 90, 140 } },
    [GAME_WARD] = { ward_start, ward_step, ward_draw, "Ward", "Block red. Let gold in", PURPLE, { 80, 500, 2000 } },
};

void game_start(game_t *g, game_id_t id, uint32_t seed, const game_past_t *past)
{
    memset(g, 0, sizeof(*g));
    g->learned = past->best > 0;
    g->level = past->best;
    g->day = past->day;
    g->daily = id == GAME_VAULT && past->daily;
    g->id = id;
    g->seed = seed ? seed : 0x9e3779b9u;
    g->lives = 3;
    RULES[id].start(g);
}

static void settle(game_t *g, float dt)
{
    g->shake = fmaxf(0, g->shake - dt * 3);
    g->flash = fmaxf(0, g->flash - dt * 3.5f);
    g->pulse = fmaxf(0, g->pulse - dt * 4);
    g->pop_for = fmaxf(0, g->pop_for - dt);
    for (int i = 0; i < GAME_DOTS; i++) {
        game_dot_t *d = &g->dot[i];
        if (d->life > 0) {
            d->x += d->vx * dt;
            d->y += d->vy * dt;
            d->vx *= 1 - 2.5f * dt;
            d->vy *= 1 - 2.5f * dt;
            d->life -= dt * 1.8f;
        }
    }
}

unsigned game_step(game_t *g, const game_input_t *in, float dt)
{
    unsigned cues = 0;
    game_input_t once = *in;
    once.pressed = in->pressed || g->press_waiting;
    /* A long stall is not played through in one go. */
    g->carry += dt > 0.1f ? 0.1f : dt;
    while (g->carry >= STEP) {
        g->carry -= STEP;
        settle(g, STEP);
        if (g->over) {
            g->over_for += STEP;
            continue;
        }
        g->time += STEP;
        unsigned now = RULES[g->id].step(g, &once, STEP);
        once.pressed = false;           /* one landing, however many steps */
        if (g->combo > g->best_combo) {
            g->best_combo = g->combo;
        }
        if (now & CUE_OVER) {
            g->over = true;
        }
        cues |= now;
    }
    g->press_waiting = once.pressed;
    return cues;
}

void game_draw(const game_t *g, gfx_frame_t *f)
{
    float k = g->shake * g->shake * 9;
    gfx_push(f, C, C, 1, k * sinf(g->time * 90), k * cosf(g->time * 71), 255);
    if (g->flash > 0) {
        gfx_arc(f, C, C, 226, 14, 0, 1, g->flash_color, (uint8_t)(210 * g->flash));
    }
    RULES[g->id].draw(g, f);
    gfx_pop(f);
    if (!g->learned && !g->over) {
        float w = gfx_text_width(&font_body, game_hint(g->id), 1) + 36;
        gfx_rrect(f, C - w / 2, 368, w, 48, 24, BLACK, 220);
        gfx_text(f, &font_body, game_hint(g->id), C, 401, GFX_CENTER, 1, WHITE, 255);
    }
    if (g->pop_for > 0 && !g->over) {
        float a = fminf(1, g->pop_for * 3);
        float y = 104 - fmaxf(0, 0.7f - g->pop_for) * 18, w = gfx_text_width(&font_headline, g->pop, 1) + 36;
        gfx_rrect(f, C - w / 2, y - 33, w, 46, 23, BLACK, (uint8_t)(200 * a));
        gfx_text(f, &font_headline, g->pop, C, y, GFX_CENTER, 1, WHITE,
                 (uint8_t)(255 * a));
    }
}

const char *game_name(game_id_t id) { return RULES[id].name; }
const char *game_hint(game_id_t id) { return RULES[id].hint; }
gfx_color_t game_color(game_id_t id) { return RULES[id].color; }

int game_goal(game_id_t id, int score, const char **name)
{
    static const char *const NAMES[] = { "Bronze", "Silver", "Gold" };
    for (int i = 0; i < 3; i++) {
        if (score < RULES[id].goal[i]) {
            *name = NAMES[i];
            return RULES[id].goal[i];
        }
    }
    *name = "";
    return 0;
}

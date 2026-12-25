/*
 * Vault: a lamp behind nested rings, each with one gap. Turn a ring with a
 * finger and it drags others with it, some the opposite way. Line every gap up
 * with the mark and the light gets out. Every level can be solved, and always
 * from where it stands: no move is a mistake, only a longer way round.
 */
#include <stdio.h>

#include "fonts.h"
#include "games_internal.h"

#define STEPS 12                /* places a ring can stop */
#define INNER 54.0f
#define OUTER 220.0f
#define SPACE 7.0f
#define LAMP 38.0f
#define GOLD GFX_RGB(255, 196, 112)
#define REST_FOR 1.7f           /* the light shows before the next level */

static float thick(const game_t *g) { return (OUTER - INNER) / g->rings - SPACE; }
static float radius(const game_t *g, int i) { return INNER + (i + 0.5f) * (OUTER - INNER) / g->rings; }
static int wrap(int v) { return ((v % STEPS) + STEPS) % STEPS; }

/* How far rings turn when ring `by` turns one step. */
static int drags(const game_t *g, int by, int ring) { return by == ring ? 1 : g->link[by][ring]; }

/* The fewest rings that need turning: every solution there is, counted. The
 * order of turns never matters, so one turn a ring is always enough. */
static int fewest(const game_t *g)
{
    int turns[VAULT_RINGS] = { 0 }, at[VAULT_RINGS], best = g->rings;
    for (int i = 0; i < g->rings; i++) {
        at[i] = g->pos[i];
    }
    for (;;) {
        bool open = true;
        int used = 0;
        for (int i = 0; i < g->rings; i++) {
            open &= at[i] == g->goal;
            used += turns[i] != 0;
        }
        if (open && used < best) {
            best = used;
        }
        int k = 0;
        for (; k < g->rings; k++) {
            for (int i = 0; i < g->rings; i++) {
                at[i] = wrap(at[i] + drags(g, k, i));
            }
            if (++turns[k] < STEPS) {
                break;
            }
            turns[k] = 0;       /* a full turn puts everything back */
        }
        if (k == g->rings) {
            return best;
        }
    }
}

/* A level is its number: the same one every time, for everyone. */
static void build(game_t *g)
{
    uint32_t keep = g->seed;
    g->seed = 0x51ed270bu ^ ((uint32_t)(g->daily ? 100000 + g->day : g->level) * 2654435761u);
    for (int i = 0; i < 4; i++) {
        game_rnd(g);
    }
    int n = g->daily ? 11 + g->day % 4 : g->level;
    g->rings = n < 1 ? 2 : n < 6 ? 3 : 4;
    int links = n < 2 ? 0 : n < 6 ? n - 1 : 2 + (n - 6) / 4;
    int most = g->rings == 3 ? 4 : 8;
    links = links > most ? most : links;
    for (int tries = 0; tries < 60; tries++) {
        for (int i = 0; i < VAULT_RINGS; i++) {
            for (int k = 0; k < VAULT_RINGS; k++) {
                g->link[i][k] = 0;
            }
        }
        for (int made = 0, guard = 0; made < links && guard < 200; guard++) {
            int a = (int)(game_rnd(g) * g->rings), b = (int)(game_rnd(g) * g->rings);
            if (a != b && !g->link[a][b]) {
                g->link[a][b] = n >= 4 && game_rnd(g) < 0.45f ? -1 : 1;
                made++;
            }
        }
        g->goal = (int)(game_rnd(g) * STEPS);
        for (int i = 0; i < g->rings; i++) {
            g->pos[i] = g->goal;
        }
        for (int k = 0; k < g->rings; k++) {
            int by = 1 + (int)(game_rnd(g) * (STEPS - 1));
            for (int i = 0; i < g->rings; i++) {
                g->pos[i] = wrap(g->pos[i] + by * drags(g, k, i));
            }
        }
        g->par = fewest(g);
        if (g->par >= g->rings - (g->rings > 3)) {
            break;              /* worth solving */
        }
    }
    for (int i = 0; i < g->rings; i++) {
        g->shown[i] = (float)g->pos[i] / STEPS;
    }
    g->seed = keep;
    g->moves = 0;
    g->held = -1;
    g->solved_for = 0;
    g->fresh = 0;
}

void vault_start(game_t *g)
{
    g->lives = 0;
    g->score = g->level;
    build(g);
}

static bool solved(const game_t *g)
{
    for (int i = 0; i < g->rings; i++) {
        if (g->pos[i] != g->goal) {
            return false;
        }
    }
    return true;
}

/* How many rings the light has passed, from the lamp out. */
static int passed(const game_t *g)
{
    int n = 0;
    while (n < g->rings && fabsf(turn_to(g->shown[n], (float)g->goal / STEPS)) < 0.02f) {
        n++;
    }
    return n;
}

unsigned vault_step(game_t *g, const game_input_t *in, float dt)
{
    unsigned cues = 0;
    g->fresh += dt;
    if (g->solved_for > 0) {
        g->solved_for += dt;
        if (g->solved_for > REST_FOR) {
            if (g->daily) {
                g->daily = false;
            } else {
                g->level++;
            }
            build(g);
        }
    } else if (in->down) {
        float dx = in->x - C, dy = in->y - C, r = hypotf(dx, dy), at = atan2f(dx, -dy) / TAU;
        if (in->pressed || (g->held < 0 && !g->was_down)) {
            int k = (int)((r - INNER) / ((OUTER - INNER) / g->rings));
            g->held = r < INNER - 14 ? -1 : k < 0 ? 0 : k >= g->rings ? g->rings - 1 : k;
            g->grip = at;
            g->turned = 0;
            g->ticked = 0;
        } else if (g->held >= 0 && r > 24) {    /* the very middle has no angle to speak of */
            g->turned += turn_to(g->grip, at);
            g->grip = at;
            int step = (int)lroundf(g->turned * STEPS);
            if (step != g->ticked) {
                g->ticked = step;
                cues |= CUE_TICK;
            }
        }
    } else if (g->held >= 0) {
        int by = (int)lroundf(g->turned * STEPS);
        for (int i = 0; i < g->rings; i++) {
            g->pos[i] = wrap(g->pos[i] + by * drags(g, g->held, i));
        }
        if (by % STEPS) {
            g->moves++;
            g->learned = true;
        }
        g->held = -1;
        g->turned = 0;
        if (solved(g)) {
            g->solved_for = dt;
            g->flash = 1;
            g->flash_color = GOLD;
            float mark = (float)g->goal / STEPS;
            game_burst(g, turn_x(mark, 214), turn_y(mark, 214), GOLD, 20, 260);
            if (g->daily) {
                g->daily_done = true;
                game_say(g, g->moves <= g->par ? "Today, perfectly" : "Today's is open");
                cues |= CUE_BONUS;
            } else {
                g->score = g->level + 1;
                game_say(g, g->moves <= g->par ? "Perfect" : "Open");
                cues |= g->moves <= g->par ? CUE_BONUS : CUE_PERFECT;
            }
            g->pop_for = REST_FOR;
        }
    }
    g->was_down = in->down;
    /* Rings follow the finger exactly, and settle into their step when let go. */
    for (int i = 0; i < g->rings; i++) {
        float want = (float)g->pos[i] / STEPS + (g->held >= 0 ? g->turned * drags(g, g->held, i) : 0);
        g->shown[i] += turn_to(g->shown[i], want) * fminf(1, dt * (g->held >= 0 ? 60 : 16));
    }
    return cues;
}

void vault_draw(const game_t *g, gfx_frame_t *f)
{
    float mark = (float)g->goal / STEPS, w = thick(g), in = fminf(1, g->fresh * 3);
    int lit = passed(g);
    bool open = g->solved_for > 0;
    /* The way out: always in sight, bright once it is open. */
    gfx_arc(f, C, C, 226, 8, mark - 0.022f + 1, 0.044f, GOLD, open ? 255 : 170);
    /* The light, as far as it gets. */
    float far = lit ? radius(g, lit - 1) + w / 2 + (lit == g->rings ? 16 : SPACE) : INNER - 4;
    gfx_line(f, C, C, turn_x(mark, far), turn_y(mark, far), 15, GOLD, open ? 255 : 200);
    for (int i = 0; i < g->rings; i++) {
        float r = radius(g, i), cap = w / 2 / (TAU * r), half = 0.036f + 4 / (TAU * r);
        bool held = i == g->held, along = g->held >= 0 && !held && g->link[g->held][i];
        gfx_color_t c = i < lit ? GOLD : held ? GFX_GREY(176) : along ? GFX_GREY(120) : GFX_GREY(62);
        gfx_arc(f, C, C, r, w, g->shown[i] + half + cap, 1 - 2 * (half + cap), c, (uint8_t)((i < lit ? 150 : 255) * in));
    }
    gfx_circle(f, C, C, LAMP + 5 * g->pulse, GOLD, 255);
    char v[12];
    if (g->daily) {
        gfx_text(f, &font_caption, "Today", C, C + 8, GFX_CENTER, 1, BLACK, 255);
    } else {
        snprintf(v, sizeof(v), "%d", g->level + 1);
        gfx_text(f, &font_title, v, C, C + 13, GFX_CENTER, 1, BLACK, 255);
    }
    game_draw_dots(g, f, 0);
}

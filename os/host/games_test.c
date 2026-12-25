/*
 * The games, played by bots on the Mac. A bot sees the screen a reaction time
 * late and aims a little wide, so the numbers say how long people of a given
 * skill might last: idle hands must lose quickly, good ones must be able to
 * go on, and nobody may be killed by something they could not have reached.
 *
 *   games_test [OUTDIR]     also saves a few frames of each game as PPM
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "games.h"

#define C (GFX_SIZE / 2.0f)
#define TAU 6.2831853f
#define DT (1.0f / 60)
#define RUNS 60
#define LIMIT 300.0f

typedef struct {
    const char *name;
    float reaction;     /* seconds behind the screen */
    float slop;         /* how far off it aims */
} skill_t;

static const skill_t IDLE = { "idle", 0, 0 };
static const skill_t NEW = { "new", 0.34f, 1.6f };
static const skill_t GOOD = { "good", 0.22f, 1.0f };
static const skill_t EXPERT = { "expert", 0.13f, 0.4f };

static int failures;
static const char *pictures_dir;
static void save(const game_t *g, const char *dir, const char *name);
static unsigned rng = 1;
static float noise(void)
{
    rng = rng * 1103515245u + 12345u;
    return (float)(rng >> 16 & 0x7fff) / 16383.5f - 1;
}

/* ---- the bots: each sees `seen`, the game a reaction time ago ------------- */

static void ward_bot(const game_t *seen, const skill_t *s, game_input_t *in)
{
    /* Head for the ember that lands first; step aside from a gold that does. */
    float soonest = 1e9f, want = seen->angle;
    for (int i = 0; i < GAME_THINGS; i++) {
        const game_thing_t *t = &seen->thing[i];
        if (!t->live || t->y < 108) {
            continue;
        }
        float lands = (t->y - 112) / t->vy;
        if (lands < soonest) {
            soonest = lands;
            want = t->x;
            if (t->kind == 1) {
                want = t->x + 0.25f;
            }
        }
    }
    static float miss;
    static float last = -1;
    if (fabsf(want - last) > 0.01f) {
        last = want;
        miss = noise() * 0.035f * s->slop;
    }
    in->down = true;
    in->x = C + 190 * sinf((want + miss) * TAU);
    in->y = C - 190 * cosf((want + miss) * TAU);
}

/* People forget: the longer the tune, the likelier a slip. */
static float echo_wait;
static void echo_bot(const game_t *g, const skill_t *s, game_input_t *in)
{
    if (g->phase != 2) {
        echo_wait = 0.25f + s->reaction;
        return;
    }
    echo_wait -= DT;
    if (echo_wait > 0) {
        return;
    }
    echo_wait = 0.25f + s->reaction;
    float slip = (0.002f + 0.0011f * g->length) * s->slop * s->slop * (g->length >= 5 ? 1.6f : 1);
    int pad = g->tune[g->at];
    if ((noise() + 1) / 2 < slip * 4) {
        pad = (pad + 1) % 4;
    }
    float a = (g->wheel + pad * 0.25f + 0.125f) * TAU;
    in->pressed = in->down = true;
    in->x = C + 150 * sinf(a);
    in->y = C - 150 * cosf(a);
}

/* Solves a vault with the finger, ring by ring, and says how many turns it took. */
static int turns_for[VAULT_RINGS];
static bool plan(const game_t *g, int k, int used)
{
    if (k == g->rings) {
        if (used != g->par) {
            return false;
        }
        for (int i = 0; i < g->rings; i++) {
            int at = g->pos[i];
            for (int b = 0; b < g->rings; b++) {
                at += turns_for[b] * (b == i ? 1 : g->link[b][i]);
            }
            if (((at - g->goal) % 12 + 12) % 12) {
                return false;
            }
        }
        return true;
    }
    for (int t = 0; t < 12; t++) {
        turns_for[k] = t;
        if (used + (t != 0) <= g->par && plan(g, k + 1, used + (t != 0))) {
            return true;
        }
    }
    return false;
}

static void vault_check(int upto)
{
    static game_t g;
    game_past_t past = { .best = 0, .day = 20811, .daily = true };
    game_start(&g, GAME_VAULT, 1, &past);
    float hardest = 0;
    for (int level = -1; level < upto; level++) {
        if (g.level != (level < 0 ? 0 : level) || g.daily != (level < 0)) {
            printf("FAIL Vault: at level %d, daily %d, wanted %d\n", g.level, g.daily, level);
            failures++;
            return;
        }
        if (g.par < 1 || !plan(&g, 0, 0)) {
            printf("FAIL Vault level %d has no solution in %d\n", level, g.par);
            failures++;
            return;
        }
        if (level == -1 || level == 0 || level == 3 || level == 9 || level == 20) {
            char name[24];
            snprintf(name, sizeof(name), "Vault-%02d", level + 1);
            for (int i = 0; i < 60; i++) {
                game_step(&g, &(game_input_t){ 0 }, DT);
            }
            save(&g, pictures_dir, name);
        }
        int links = 0;
        for (int i = 0; i < VAULT_RINGS * VAULT_RINGS; i++) {
            links += g.link[i / VAULT_RINGS][i % VAULT_RINGS] != 0;
        }
        hardest = links > hardest ? links : hardest;
        float thick = 166.0f / g.rings;
        for (int k = 0; k < g.rings; k++) {
            int t = turns_for[k];
            if (!t) {
                continue;
            }
            t = t > 6 ? t - 12 : t;     /* the short way round */
            float r = 54 + (k + 0.5f) * thick;
            for (int i = 0; i <= 40; i++) {
                float a = t / 12.0f * fminf(1, i / 36.0f) * TAU;
                game_step(&g, &(game_input_t){ .down = true, .pressed = i == 0, .x = C + r * sinf(a), .y = C - r * cosf(a) }, DT);
            }
            if (level == 9 && k == 1) {
                save(&g, pictures_dir, "Vault-turning");
            }
            game_step(&g, &(game_input_t){ 0 }, DT);
        }
        if (g.solved_for <= 0 || g.moves != g.par) {
            printf("FAIL Vault level %d: solved %.2f in %d, best %d\n", level, g.solved_for, g.moves, g.par);
            failures++;
            return;
        }
        if (level == 9) {
            for (int i = 0; i < 20; i++) {
                game_step(&g, &(game_input_t){ 0 }, DT);
            }
            save(&g, pictures_dir, "Vault-open");
        }
        for (int i = 0; i < 130; i++) {
            game_step(&g, &(game_input_t){ 0 }, DT);
        }
    }
    printf("Vault  today and %d levels solved by finger, each in the fewest turns; up to %.0f links\n", upto, hardest);
}

static float tether_wait;

static void tether_bot(const game_t *g, const skill_t *s, game_input_t *in)
{
    /* A person times this one by eye, ahead of the moment: the bot acts on the
     * true picture but its tap lands early or late by its skill. */
    if (tether_wait > 0) {
        tether_wait -= DT;
        if (tether_wait <= 0) {
            in->pressed = in->down = true;
        }
        return;
    }
    if (g->orbiting < 0 || g->spawn_in > 0) {
        return;
    }
    const game_thing_t *p = &g->thing[(g->reached + 1) % GAME_THINGS];
    float px = p->x + p->vy * sinf((g->time + 0.15f) * 1.4f + p->age);
    float a = g->angle * TAU, ux = g->spin * cosf(a), uy = g->spin * sinf(a);
    float dx = px - g->x, dy = p->y - g->y, ahead = dx * ux + dy * uy;
    float miss = fabsf(dx * uy - dy * ux);
    if (ahead > 0 && miss < 9) {
        float error = noise() * 0.06f * s->slop;
        tether_wait = error > DT ? error : DT;
    }
}

/* ---- running ------------------------------------------------------------- */

typedef struct {
    float time;
    int score;
} result_t;

static result_t play(game_id_t id, const skill_t *s, uint32_t seed)
{
    static game_t g, past[64];
    game_start(&g, id, seed, &(game_past_t){ 0 });
    rng = seed * 7 + 3;
    tether_wait = 0;
    int behind = (int)(s->reaction / DT), at = 0;
    for (int i = 0; i < 64; i++) {
        past[i] = g;
    }
    while (!g.over && g.time < LIMIT) {
        game_input_t in = { 0 };
        past[at % 64] = g;
        const game_t *seen = &past[(at - behind + 64) % 64];
        at++;
        if (s != &IDLE) {
            if (id == GAME_WARD) {
                ward_bot(seen, s, &in);
            } else if (id == GAME_ECHO) {
                echo_bot(&g, s, &in);
            } else {
                tether_bot(&g, s, &in);
            }
        }
        game_step(&g, &in, DT);
    }
    return (result_t){ g.time, g.score };
}

static int by_time(const void *a, const void *b)
{
    float d = ((const result_t *)a)->time - ((const result_t *)b)->time;
    return d < 0 ? -1 : d > 0;
}

static result_t median(game_id_t id, const skill_t *s, result_t *low)
{
    result_t r[RUNS];
    for (int i = 0; i < RUNS; i++) {
        r[i] = play(id, s, 1000u + 77u * (unsigned)i);
    }
    qsort(r, RUNS, sizeof(r[0]), by_time);
    *low = r[RUNS / 10];
    return r[RUNS / 2];
}

/* ---- pictures ------------------------------------------------------------ */

static gfx_frame_t frame;
static gfx_color_t pool[16 * 1024];
static int peak;

static void save(const game_t *g, const char *dir, const char *name)
{
    static uint8_t rgb[GFX_SIZE * GFX_SIZE * 3];
    static gfx_color_t buf[GFX_SIZE * GFX_BAND_ROWS];
    gfx_begin(&frame);
    game_draw(g, &frame);
    gfx_end(&frame);
    peak = frame.count > peak ? frame.count : peak;
    if (frame.dropped) {
        printf("FAIL %s dropped %d draw items\n", name, frame.dropped);
        failures++;
    }
    if (!dir) {
        return;
    }
    memset(rgb, 0, sizeof(rgb));
    for (int band = 0; band < GFX_BANDS; band++) {
        int x0, x1, y0, y1;
        gfx_band_span(band, &x0, &x1, &y0, &y1);
        gfx_draw_band(&frame, band, buf);
        const gfx_color_t *p = buf;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++, p++) {
                uint16_t c = (uint16_t)(*p << 8 | *p >> 8);
                float dx = x + 0.5f - C, dy = y + 0.5f - C;
                if (dx * dx + dy * dy <= C * C) {
                    uint8_t *o = rgb + (y * GFX_SIZE + x) * 3;
                    o[0] = (uint8_t)((c >> 11) * 255 / 31);
                    o[1] = (uint8_t)((c >> 5 & 63) * 255 / 63);
                    o[2] = (uint8_t)((c & 31) * 255 / 31);
                }
            }
        }
    }
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *out = fopen(path, "wb");
    if (out) {
        fprintf(out, "P6\n%d %d\n255\n", GFX_SIZE, GFX_SIZE);
        fwrite(rgb, 1, sizeof(rgb), out);
        fclose(out);
    }
}

static void pictures(game_id_t id, const char *dir)
{
    static game_t g, past[64];
    static const float WHEN[] = { 3, 25, 55 };
    game_start(&g, id, 4242, &(game_past_t){ 0 });
    rng = 99;
    tether_wait = 0;
    int at = 0, shot = 0, behind = (int)(EXPERT.reaction / DT);
    for (int i = 0; i < 64; i++) {
        past[i] = g;
    }
    while (shot < 3 && !g.over && g.time < 80) {
        game_input_t in = { 0 };
        past[at % 64] = g;
        const game_t *seen = &past[(at - behind + 64) % 64];
        at++;
        if (id == GAME_WARD) {
            ward_bot(seen, &EXPERT, &in);
        } else if (id == GAME_ECHO) {
            echo_bot(&g, &EXPERT, &in);
        } else {
            tether_bot(&g, &EXPERT, &in);
        }
        game_step(&g, &in, DT);
        save(&g, NULL, game_name(id));      /* every frame fits the list */
        if (g.time >= WHEN[shot]) {
            char name[32];
            snprintf(name, sizeof(name), "%s-%d", game_name(id), shot++);
            save(&g, dir, name);
        }
    }
}

int main(int argc, char **argv)
{
    gfx_frame_init(&frame, pool, sizeof(pool) / sizeof(pool[0]));
    static const skill_t *const SKILLS[] = { &IDLE, &NEW, &GOOD, &EXPERT };
    pictures_dir = argc > 1 ? argv[1] : NULL;
    vault_check(45);
    for (int id = GAME_ECHO; id < GAME_COUNT; id++) {
        result_t med[4], low[4];
        for (int s = 0; s < 4; s++) {
            med[s] = median((game_id_t)id, SKILLS[s], &low[s]);
            printf("%-6s %-6s median %5.1f s score %5d   worst tenth %5.1f s\n", game_name((game_id_t)id),
                   SKILLS[s]->name, med[s].time, med[s].score, low[s].time);
        }
        result_t a = play((game_id_t)id, &GOOD, 5), b = play((game_id_t)id, &GOOD, 5);
        if (a.time != b.time || a.score != b.score) {
            printf("FAIL %s is not repeatable\n", game_name((game_id_t)id));
            failures++;
        }
        /* A round a newcomer can learn in, room to get better, and no round that outstays its welcome.
         * Skill must show at every step: a game where good and new score alike is luck. */
        if (med[1].time < 15 || med[1].time > 90 || med[2].score < med[1].score * 1.25f ||
            med[3].score < med[2].score * 1.25f || med[2].time > 130 || med[3].time > 250) {
            printf("FAIL %s: the difficulty curve is off\n", game_name((game_id_t)id));
            failures++;
        }
        if (id != GAME_TETHER ? med[0].time > 45 : med[0].score != 0) {
            printf("FAIL %s: idle hands survive\n", game_name((game_id_t)id));
            failures++;
        }
        pictures((game_id_t)id, argc > 1 ? argv[1] : NULL);
    }
    printf("games: peak %d draw items, %d failures\n", peak, failures);
    return failures != 0;
}

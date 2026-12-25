/*
 * Orb in a window, with made-up data: the board's own shell and games.
 *
 *   play                the mouse is your finger
 *                       hold Space: the big button (hold to talk; nothing is recorded)
 *                       Esc: the small button     Q: quit
 *   play --film OUTDIR  the README's clips, as numbered PPM frames
 *
 * Built with -DNO_WINDOW it needs no SDL and only films.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifndef NO_WINDOW
#include <SDL.h>
#endif

#include "shell.h"

#define DT (1.0f / 60)
#define C (GFX_SIZE / 2.0f)

static gfx_frame_t frame;
static gfx_color_t pool[64 * 1024];
static uint8_t rgb[GFX_SIZE * GFX_SIZE * 3];
static shell_t shell;
static game_t game;

/* ---- the pretend Mac: answers the way the hub does ----------------------- */

static float said_for = -1;     /* seconds since the button was let go; -1 when nothing was said */

static void voice(voice_state_t state)
{
    static world_t w;
    w = shell.world;
    w.voice = (world_voice_t){ .state = state, .target = "assistant" };
    if (state == VOICE_WORKING) {
        snprintf(w.voice.text, sizeof(w.voice.text), "Water the plants tomorrow");
    } else if (state == VOICE_REPLY) {
        static const char *const DAYS[] = { "Inbox", "Today", "Tomorrow", "Saturday", "Later" };
        w.voice.final = true;
        w.voice.kind = REPLY_TODO;
        snprintf(w.voice.todo.title, sizeof(w.voice.todo.title), "Water the plants");
        snprintf(w.voice.todo.list, sizeof(w.voice.todo.list), "To-do");
        w.voice.todo.stops = WORLD_STOPS;
        w.voice.todo.stop = 2;
        for (int i = 0; i < WORLD_STOPS; i++) {
            snprintf(w.voice.todo.stop_name[i], sizeof(w.voice.todo.stop_name[i]), "%s", DAYS[i]);
        }
    }
    shell_world(&shell, &w);
}

static void on_voice(void *ctx, shell_voice_cmd_t cmd, const char *target, const char *to)
{
    (void)ctx, (void)target, (void)to;
    if (cmd == SHELL_VOICE_START) {
        voice(VOICE_LISTENING);
    } else if (cmd == SHELL_VOICE_STOP) {
        voice(VOICE_WORKING);
        said_for = 0;
    } else if (cmd == SHELL_VOICE_CANCEL) {
        voice(VOICE_OFF);
        said_for = -1;
    }
}

static void on_room(void *ctx, shell_room_cmd_t cmd, int level, const char *id)
{
    (void)ctx;
    world_t *w = &shell.world;
    if (cmd == SHELL_ROOM_PICK) {
        for (int i = 0; i < w->room.rooms; i++) {
            w->room.current = strcmp(w->room.room[i].id, id) ? w->room.current : i;
        }
    }
    for (int i = 0; i < w->home.lights; i++) {
        bool mine = cmd == SHELL_ROOM_LIGHT ? !strcmp(w->home.light[i].id, id) : cmd == SHELL_ROOM_LEVEL && w->home.light[i].on;
        if (mine && level >= 0 && w->home.light[i].brightness >= 0) {
            w->home.light[i].on = level > 0;
            w->home.light[i].brightness = (int8_t)level;
        }
    }
}

static void on_switch(void *ctx, const char *id, bool on)
{
    (void)ctx;
    for (int i = 0; i < shell.world.home.lights; i++) {
        if (!strcmp(shell.world.home.light[i].id, id)) {
            shell.world.home.light[i].on = on;
        }
    }
}

static void start(double clock)
{
    memset(&shell, 0, sizeof(shell));
    memset(&game, 0, sizeof(game));
    gfx_frame_init(&frame, pool, sizeof(pool) / sizeof(pool[0]));
    shell_init(&shell, clock);
    shell.on_voice = on_voice;
    shell.on_room = on_room;
    shell.on_switch = on_switch;
    shell.battery = 84;
    shell.game = &game;
    world_t *w = &shell.world;
    snprintf(w->home.light[1].name, sizeof(w->home.light[1].name), "Floor Lamp");
    snprintf(w->home.light[3].name, sizeof(w->home.light[3].name), "Shelf");
    w->room.rooms = 3;
    snprintf(w->session[0].title, sizeof(w->session[0].title), "website");
    snprintf(w->session[0].project, sizeof(w->session[0].project), "website");
    snprintf(w->session[0].activity, sizeof(w->session[0].activity), "Editing index.html");
    w->sessions = 1;
    shell.timer_left = 0;
    shell.timer_running = false;
    said_for = -1;
}

/* One frame of everything: the finger, the big button, time. */
static void step(bool down, float x, float y, bool button)
{
    if (shell.world.voice.state == VOICE_LISTENING) {   /* a voice-shaped level */
        static float t;
        t += DT;
        shell.world.voice.level = 0.25f + 0.6f * fabsf(sinf(t * 9)) * fabsf(sinf(t * 23 + 1));
    }
    if (said_for >= 0) {
        said_for += DT;
        if (said_for > 1.3f) {
            voice(VOICE_REPLY);
            said_for = -1;
        }
    }
    shell_power(&shell, button, true, DT);
    shell_touch(&shell, down, x, y, DT);
    shell_frame(&shell, &frame, DT);
}

static void render(void)
{
    static gfx_color_t band_buf[GFX_SIZE * GFX_BAND_ROWS];
    memset(rgb, 0, sizeof(rgb));
    for (int band = 0; band < GFX_BANDS; band++) {
        int x0, x1, y0, y1;
        gfx_band_span(band, &x0, &x1, &y0, &y1);
        gfx_draw_band(&frame, band, band_buf);
        const gfx_color_t *p = band_buf;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++, p++) {
                uint16_t c = (uint16_t)(*p << 8 | *p >> 8);
                if (hypotf(x + 0.5f - C, y + 0.5f - C) <= C) {
                    uint8_t *o = rgb + (y * GFX_SIZE + x) * 3;
                    o[0] = (uint8_t)((c >> 11) * 255 / 31);
                    o[1] = (uint8_t)((c >> 5 & 63) * 255 / 63);
                    o[2] = (uint8_t)((c & 31) * 255 / 31);
                }
            }
        }
    }
}

/* ---- film: the README's clips -------------------------------------------- */

static char dir[1024];
static int tick, shot;

static void film(bool down, float x, float y, bool button)
{
    step(down, x, y, button);
    if (tick++ % 3 == 0) {                              /* 20 frames a second */
        char path[1100];
        render();
        snprintf(path, sizeof(path), "%s/%04d.ppm", dir, shot++);
        FILE *f = fopen(path, "wb");
        if (!f) {
            perror(path);
            exit(1);
        }
        fprintf(f, "P6\n%d %d\n255\n", GFX_SIZE, GFX_SIZE);
        fwrite(rgb, 1, sizeof(rgb), f);
        fclose(f);
    }
}

static void clip(const char *out, const char *name)
{
    snprintf(dir, sizeof(dir), "%s/%s", out, name);
    mkdir(out, 0755);
    mkdir(dir, 0755);
    tick = shot = 0;
    start(1795946940);                                  /* Sun 29 Nov 2026, 10:09 */
    for (int i = 0; i < 60; i++) {
        step(false, 0, 0, false);
    }
}

static void rest(float seconds)
{
    for (int i = 0; i < (int)(seconds / DT); i++) {
        film(false, 0, 0, false);
    }
}

static void tap(float x, float y)
{
    for (int i = 0; i < 6; i++) {
        film(true, x, y, false);
    }
    film(false, x, y, false);
}

static void hold(float seconds)
{
    for (int i = 0; i < (int)(seconds / DT); i++) {
        film(false, 0, 0, true);
    }
}

static float ease(float t)
{
    return t * t * (3 - 2 * t);
}

/* Along the rim (or a ring inside it), from one turn past 12 to another. */
static void turn(float from, float to, float radius, float seconds)
{
    int n = (int)(seconds / DT);
    float x = 0, y = 0;
    for (int i = 0; i <= n; i++) {
        float a = (from + (to - from) * ease((float)i / n)) * 6.2831853f;
        x = C + radius * sinf(a);
        y = C - radius * cosf(a);
        film(true, x, y, false);
    }
    film(false, x, y, false);
}

static bool row(const char *label)                      /* taps the row that says this */
{
    for (int i = 0; i < frame.count; i++) {
        const gfx_item_t *it = &frame.items[i];
        if (it->kind == GFX_TEXT && it->text.len >= strlen(label) && it->text.y > 130 && it->text.y < 392 &&
            !memcmp(frame.text + it->text.at, label, strlen(label))) {
            tap(it->text.x + 30, it->text.y - 8);
            return true;
        }
    }
    return false;
}

static void open_row(const char *label)
{
    for (int tries = 0; tries < 12; tries++) {
        if (row(label)) {
            return;
        }
        for (int i = 0; i <= 14; i++) {
            film(true, 150, 300 - 90.0f * i / 14, false);
        }
        film(false, 150, 210, false);
        rest(0.6f);
    }
    fprintf(stderr, "no row \"%s\"\n", label);
    exit(1);
}

/* The fewest turns that open the vault, tried in order (as games_test.c does). */
static int turns_for[VAULT_RINGS];
static bool plan(int k, int used)
{
    if (k == game.rings) {
        for (int i = 0; i < game.rings; i++) {
            int at = game.pos[i] - game.goal;
            for (int b = 0; b < game.rings; b++) {
                at += turns_for[b] * (b == i ? 1 : game.link[b][i]);
            }
            if (at % 12) {
                return false;
            }
        }
        return used == game.par;
    }
    for (int t = 0; t < 12; t++) {
        turns_for[k] = t;
        if (used + (t != 0) <= game.par && plan(k + 1, used + (t != 0))) {
            return true;
        }
    }
    return false;
}

static void film_all(const char *out)
{
    clip(out, "say");                                   /* hold, speak, one card, turn it to another day */
    rest(0.9f);
    hold(2.2f);
    rest(3.0f);
    turn(0.0f, 0.16f, 214, 0.8f);
    rest(1.6f);

    clip(out, "light");
    rest(0.8f);
    turn(0.66f, 0.92f, 214, 1.5f);
    turn(0.92f, 0.76f, 214, 1.1f);
    rest(2.6f);

    clip(out, "ask");
    rest(0.8f);
    shell_ask(&shell, "Claude", "Publish the website?", "website");
    rest(2.0f);
    tap(317, 354);
    rest(2.4f);

    clip(out, "vault");                                 /* today's puzzle, solved the way the bots do */
    for (int i = 0; i < 12; i++) {
        film(true, C, 380 - 230.0f * i / 11, false);
    }
    film(false, C, 150, false);
    rest(0.6f);
    open_row("Play");
    rest(0.8f);
    open_row("Vault");
    rest(0.8f);
    tick = shot = 0;                                    /* the clip starts here */
    rest(0.6f);
    if (!plan(0, 0)) {
        fprintf(stderr, "today's vault has no solution\n");
        exit(1);
    }
    float thick = 166.0f / game.rings;                  /* rings fill 54 to 220 (vault.c) */
    for (int k = 0; k < game.rings; k++) {
        int t = turns_for[k] > 6 ? turns_for[k] - 12 : turns_for[k];
        if (t) {
            turn(0, t / 12.0f, 54 + (k + 0.5f) * thick, 0.5f + 0.12f * abs(t));
            rest(0.45f);
        }
    }
    rest(1.0f);
}

/* ---- the window ----------------------------------------------------------- */

#ifndef NO_WINDOW
static int window(void)
{
    if (SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("Orb", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, GFX_SIZE, GFX_SIZE, 0);
    SDL_Renderer *r = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, GFX_SIZE, GFX_SIZE);
    if (!win || !r || !t) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    start((double)now + local.tm_gmtoff);
    bool down = false, button = false;
    float x = 0, y = 0, owed = 0;
    Uint32 last = SDL_GetTicks();
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_q)) {
                SDL_Quit();
                return 0;
            }
            if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {
                down = e.type == SDL_MOUSEBUTTONDOWN;
                x = (float)e.button.x, y = (float)e.button.y;
            } else if (e.type == SDL_MOUSEMOTION && down) {
                x = (float)e.motion.x, y = (float)e.motion.y;
            } else if ((e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) && e.key.keysym.sym == SDLK_SPACE) {
                button = e.type == SDL_KEYDOWN;
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_ESCAPE) {
                shell_button(&shell, SHELL_BUTTON_BACK);
            }
        }
        Uint32 tick_now = SDL_GetTicks();
        owed = fminf(owed + (tick_now - last) / 1000.0f, 0.1f);
        last = tick_now;
        for (; owed >= DT; owed -= DT) {
            step(down, x, y, button);
        }
        render();
        SDL_UpdateTexture(t, NULL, rgb, GFX_SIZE * 3);
        SDL_RenderCopy(r, t, NULL, NULL);
        SDL_RenderPresent(r);
    }
}
#endif

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--film")) {
        film_all(argv[2]);
        return 0;
    }
#ifndef NO_WINDOW
    if (argc == 1) {
        return window();
    }
#endif
    fprintf(stderr, "usage: play [--film OUTDIR]\n");
    return 2;
}

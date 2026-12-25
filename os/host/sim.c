/*
 * The shell on the Mac: a scripted walk through every screen with the same
 * touches a finger would make, at 60 frames a second. Snapshots go to OUTDIR
 * as PPM; the script also checks that each step landed where it should.
 *
 *   sim OUTDIR
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "shell.h"

#define DT (1.0f / 60)

static gfx_frame_t frame;
static char answered[33];

static void on_answer(void *ctx, const char *card, const char *option)
{
    (void)ctx;
    (void)card;
    snprintf(answered, sizeof(answered), "%s", option);
}
static char played[16];
static int played_value;
static void on_music(void *ctx, const char *action, int value)
{
    (void)ctx;
    snprintf(played, sizeof(played), "%s", action);
    played_value = value;
}
static int voiced = -1;
static char voice_target[49];
static void on_voice(void *ctx, shell_voice_cmd_t cmd, const char *target, const char *to)
{
    (void)ctx;
    (void)to;
    voiced = cmd;
    if (target[0]) {
        snprintf(voice_target, sizeof(voice_target), "%s", target);
    }
}
static int room_cmd = -1, room_value;
static char room_id[17];
static void on_room(void *ctx, shell_room_cmd_t cmd, int level, const char *id)
{
    (void)ctx;
    room_cmd = cmd;
    room_value = level;
    snprintf(room_id, sizeof(room_id), "%s", id);
}
static int todo_cmd = -1, todo_stop, todo_moves;
static void on_todo(void *ctx, shell_todo_cmd_t cmd, int stop)
{
    (void)ctx;
    todo_cmd = cmd;
    todo_stop = stop;
    todo_moves += cmd == SHELL_TODO_MOVE;
}
static gfx_color_t pool[64 * 1024];
static shell_t shell;
static const char *outdir;
static int shot_count, failures, peak_items;

/* Whether the last frame drew a string containing this. */
static bool drawn(const char *needle)
{
    return memmem(frame.text, frame.text_used, needle, strlen(needle)) != NULL;   /* strings sit end to end */
}

static void step(bool down, float x, float y)
{
    shell_touch(&shell, down, x, y, DT);
    shell_frame(&shell, &frame, DT);
    if (frame.dropped) {
        fprintf(stderr, "dropped %d draw items (glass %d, items %d, depth %d, showing %d, sheet %.2f, detail %.2f, talk %.2f, after snapshot %d)\n",
                frame.dropped, frame.glass_count, frame.count, shell.depth, shell.showing, shell.sheet.x, shell.detail.x,
                shell.talk.x, shot_count);
        failures++;
    }
    peak_items = frame.count > peak_items ? frame.count : peak_items;
}

static void idle(float seconds)
{
    for (int i = 0; i < (int)(seconds / DT); i++) {
        step(false, 0, 0);
    }
}

static void drag(float x0, float y0, float x1, float y1, int frames, bool release)
{
    for (int i = 0; i <= frames; i++) {
        float t = (float)i / frames;
        step(true, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t);
    }
    if (release) {
        step(false, x1, y1);
    }
}

static void tap(float x, float y)
{
    for (int i = 0; i < 6; i++) {
        step(true, x, y);
    }
    step(false, x, y);
    idle(0.9f);
}

static void snapshot(const char *name)
{
    static uint8_t rgb[GFX_SIZE * GFX_SIZE * 3];
    static gfx_color_t buf[GFX_SIZE * GFX_BAND_ROWS];
    memset(rgb, 0, sizeof(rgb));
    for (int band = 0; band < GFX_BANDS; band++) {
        int x0, x1, y0, y1;
        gfx_band_span(band, &x0, &x1, &y0, &y1);
        gfx_draw_band(&frame, band, buf);
        const gfx_color_t *p = buf;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++, p++) {
                uint16_t c = (uint16_t)(*p << 8 | *p >> 8);
                float dx = x + 0.5f - GFX_SIZE / 2.0f, dy = y + 0.5f - GFX_SIZE / 2.0f;
                if (dx * dx + dy * dy <= GFX_SIZE * GFX_SIZE / 4.0f) {
                    uint8_t *o = rgb + (y * GFX_SIZE + x) * 3;
                    o[0] = (uint8_t)((c >> 11) * 255 / 31);
                    o[1] = (uint8_t)((c >> 5 & 63) * 255 / 63);
                    o[2] = (uint8_t)((c & 31) * 255 / 31);
                }
            }
        }
    }
    char path[1024];
    snprintf(path, sizeof(path), "%s/%02d-%s.ppm", outdir, shot_count++, name);
    FILE *out = fopen(path, "wb");
    if (!out) {
        perror(path);
        exit(1);
    }
    fprintf(out, "P6\n%d %d\n255\n", GFX_SIZE, GFX_SIZE);
    fwrite(rgb, 1, sizeof(rgb), out);
    fclose(out);
}

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond);     \
            failures++;                                                 \
        }                                                               \
    } while (0)

/* The big button held for some seconds, then let go. */
static void power(float seconds)
{
    for (int i = 0; i < (int)(seconds / DT); i++) {
        shell_power(&shell, true, true, DT);
        step(false, 0, 0);
    }
    shell_power(&shell, false, true, DT);
    idle(0.5f);
}

static void swipe_up(void)
{
    drag(233, 380, 233, 150, 10, true);
    idle(1);
}

static void back(void)
{
    shell_button(&shell, SHELL_BUTTON_BACK);
    idle(1);
}

static void home(void)
{
    shell_button(&shell, SHELL_BUTTON_FACE);
    idle(1);
}

static void swipe_right(void)
{
    drag(90, 233, 380, 233, 10, true);
    idle(1);
}

static void swipe_down(void)
{
    drag(233, 130, 233, 380, 10, true);
    idle(1);
}

/* Along the rim, clockwise, by some turns, starting at `from` turns past 12. */
static void rim(float from, float turns, bool release)
{
    int n = 6 + (int)(fabsf(turns) * 120);
    for (int i = 0; i <= n; i++) {
        float a = (from + turns * i / n) * 6.2831853f;
        step(true, 233 + 214 * sinf(a), 233 - 214 * cosf(a));
    }
    if (release) {
        step(false, 0, 0);
    }
}

static const hit_t *hit_of(float below)     /* the first control starting under this height */
{
    const hit_t *best = NULL;
    for (int i = 0; i < shell.hit_count; i++) {
        if (shell.hits[i].y >= below && (!best || shell.hits[i].y < best->y)) {
            best = &shell.hits[i];
        }
    }
    return best;
}

/* Scrolls the list until a row says this, then taps it. */
static bool open_row(const char *label)
{
    for (int tries = 0; tries < 12; tries++) {
        for (int i = 0; i < frame.count; i++) {
            const gfx_item_t *it = &frame.items[i];
            if (it->kind == GFX_TEXT && it->text.len >= strlen(label) && it->text.y > 130 && it->text.y < 392 &&
                !memcmp(frame.text + it->text.at, label, strlen(label))) {
                tap(it->text.x + 30, it->text.y - 8);
                return true;
            }
        }
        drag(150, 300, 150, 210, 14, true);
        idle(0.8f);
    }
    fprintf(stderr, "no row \"%s\"\n", label);
    return false;
}

static void say(voice_state_t state, float level)
{
    static world_t w;
    w = shell.world;
    w.voice = (world_voice_t){ .state = state, .target = "assistant", .level = level };
    shell_world(&shell, &w);
}

/*
 * docs/orb3/DESIGN.md, walked the way a finger would: every path on the map,
 * and a check for each rule. Snapshots of every screen on the way.
 */
int main(int argc, char **argv)
{
    if (argc != 2) {
        return 2;
    }
    outdir = argv[1];
    gfx_frame_init(&frame, pool, sizeof(pool) / sizeof(pool[0]));
    shell_init(&shell, 1795950540);     /* Sun 29 Nov 2026, 11:09 */
    shell.on_answer = on_answer;
    shell.on_room = on_room;
    shell.on_voice = on_voice;
    shell.on_music = on_music;
    shell.on_todo = on_todo;
    shell.battery = 84;
    shell.timer_left = 0;
    shell.timer_running = false;
    static game_t game;
    static world_t w;
    shell.game = &game;
    idle(1);
    snapshot("clock");
    CHECK(shell.depth == 0 && drawn("Design review") && drawn("in 25 min"));
    CHECK(!shell_busy(&shell));                     /* a still clock lets the chip rest */

    /* The rim on the clock is the room's light; let go and the clock returns. */
    rim(0.75f, 0.2f, false);
    CHECK(room_cmd == SHELL_ROOM_LEVEL && room_value > 60);
    idle(0);
    for (int i = 0; i < 20; i++) {
        step(true, shell.x, shell.y);
    }
    snapshot("clock-light");
    CHECK(shell.lamp.x > 0.9f && drawn("%"));
    step(false, 0, 0);
    idle(3);
    CHECK(shell.lamp.x == 0 && shell.depth == 0);
    /* A tap while the light shows opens its lights, by name. */
    rim(0.8f, -0.1f, true);
    idle(0.2f);
    tap(233, 250);
    CHECK(shell.depth == 1 && shell.showing == DETAIL_HOME);
    snapshot("lights");
    tap(390, 150);                                  /* the first light's switch */
    CHECK(shell.world.home.light[2].on);
    CHECK(open_row("Bar Cabinet"));
    CHECK(shell.depth == 2 && shell.showing == DETAIL_LIGHT);
    snapshot("light");
    rim(0.7f, 0.15f, true);
    CHECK(room_cmd == SHELL_ROOM_LIGHT && !strcmp(room_id, "a1"));
    swipe_down();                                   /* swipe down puts any screen away, one step */
    CHECK(shell.depth == 1 && shell.showing == DETAIL_HOME);
    CHECK(open_row("Scenes") && shell.showing == DETAIL_SCENES);
    snapshot("scenes");
    CHECK(open_row("Evening") && room_cmd == SHELL_ROOM_SCENE && shell.depth == 0);
    CHECK(drawn("Starting Evening"));                        /* a scene answers at once, on the clock */
    snapshot("scene-ran");
    idle(2);
    rim(0.8f, -0.1f, true);
    idle(0.4f);
    tap(233, 250);
    CHECK(open_row("Another room") && shell.showing == DETAIL_ROOMS);
    snapshot("rooms");
    CHECK(open_row("Office") && shell.depth == 0 && room_cmd == SHELL_ROOM_PICK && !strcmp(room_id, "o1"));
    idle(6);
    CHECK(shell.world.room.current == 0);           /* the hub never answered: its room stands */

    /* Today: a tap on the clock, or a swipe up. */
    tap(233, 250);
    CHECK(shell.depth == 1 && shell.showing == DETAIL_MORE);
    snapshot("today");
    swipe_down();
    CHECK(shell.depth == 0);
    swipe_up();
    CHECK(shell.showing == DETAIL_MORE);
    for (int i = 0; i < shell.hit_count; i++) {
        CHECK(shell.hits[i].id != 0);               /* what looks like a button is one */
    }
    float was = shell.list.x;                       /* clockwise is forward, on either side */
    rim(0.2f, 0.06f, true);
    idle(0.5f);
    CHECK(shell.list.x > was + 30);
    was = shell.list.x;
    rim(0.7f, 0.06f, true);
    idle(0.5f);
    CHECK(shell.list.x > was + 30 || shell.list.x == shell.list.to);
    rim(0.3f, -0.4f, true);
    idle(0.5f);
    CHECK(open_row("Living Room") && shell.depth == 2 && shell.showing == DETAIL_HOME);
    CHECK(open_row("Back Lamp") && shell.depth == 3 && shell.showing == DETAIL_LIGHT);
    back();
    back();
    CHECK(shell.depth == 1 && shell.showing == DETAIL_MORE);
    snapshot("today-scrolled");
    CHECK(open_row("Weather") && shell.showing == DETAIL_WEATHER);
    snapshot("weather");
    back();
    CHECK(open_row("cortex") && shell.showing == DETAIL_AGENT);
    snapshot("agent");
    home();
    CHECK(shell.depth == 0);

    /* A timer by hand: the rim is the dial. */
    swipe_up();
    CHECK(open_row("Timer") && shell.showing == DETAIL_TIMER);
    float before = shell.dial;
    rim(0.75f, 0.25f, true);
    idle(0.4f);
    CHECK(shell.dial > before + 16 && shell.dial < before + 23);
    snapshot("timer-dial");
    tap(233, 346);
    CHECK(shell.timer_running);
    idle(1);
    snapshot("timer");
    home();
    snapshot("clock-timer");
    tap(233, 124);
    CHECK(shell.showing == DETAIL_TIMER);
    home();
    shell.timer_left = 0;
    shell.timer_running = false;

    /* The big button: a tap goes home, a hold talks. */
    voiced = -1;
    power(0.1f);
    CHECK(voiced == -1);
    power(1.5f);
    CHECK(voiced == SHELL_VOICE_STOP && !strcmp(voice_target, "assistant"));
    for (int i = 0; i < 150; i++) {                 /* speech: syllables, a pause, more */
        float t = i / 60.0f, on = t > 0.9f && t < 1.15f ? 0 : 1;
        say(VOICE_LISTENING, on * (0.3f + 0.6f * fabsf(sinf(t * 9)) * fabsf(sinf(t * 23 + 1))));
        step(false, 0, 0);
    }
    snapshot("listening");
    say(VOICE_WORKING, 0);
    snprintf(shell.world.voice.text, sizeof(shell.world.voice.text), "Add water the plants tomorrow");
    idle(0.7f);
    snapshot("working");

    /* A to-do: one card. The rim moves its day, Undo forgets it, leaving keeps it. */
    w = shell.world;
    w.voice = (world_voice_t){ .state = VOICE_REPLY, .target = "assistant", .final = true, .kind = REPLY_TODO };
    snprintf(w.voice.todo.title, sizeof(w.voice.todo.title), "Water the plants");
    snprintf(w.voice.todo.list, sizeof(w.voice.todo.list), "Duet");
    static const char *const STOPS[] = { "Inbox", "Today", "Tomorrow", "Saturday", "Later" };
    w.voice.todo.stops = WORLD_STOPS;
    w.voice.todo.stop = 2;
    for (int i = 0; i < WORLD_STOPS; i++) {
        snprintf(w.voice.todo.stop_name[i], sizeof(w.voice.todo.stop_name[i]), "%s", STOPS[i]);
    }
    shell_world(&shell, &w);
    idle(0.3f);
    snapshot("todo-arrives");
    idle(1);
    snapshot("todo");
    CHECK(drawn("Tomorrow"));
    rim(0.0f, 0.16f, true);
    CHECK(todo_cmd == SHELL_TODO_MOVE && todo_stop == 3 && shell.todo_stop == 3);
    idle(0.6f);
    snapshot("todo-moved");
    CHECK(drawn("Saturday"));
    tap(130, 324);                                  /* the day before, by name */
    CHECK(shell.todo_stop == 2 && todo_stop == 2);
    rim(0.0f, 0.5f, true);
    CHECK(shell.todo_stop == 4);                    /* it stops at the last day */
    /* Whatever the week, the days stay clear of the ring and never touch. */
    static const char *const WEEK[] = { "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday", "Dec 28" };
    static const char *const TIMES[] = { "Dec 28 9:30 AM", "Dec 28 9:45 AM", "Dec 28 10:00 AM", "Dec 28 10:15 AM", "Dec 28 10:30 AM" };
    for (int d = 0; d < 9; d++) {
        for (int i = 0; i < WORLD_STOPS; i++) {     /* last, a reminder a week out: the date is said once */
            snprintf(shell.world.voice.todo.stop_name[i], sizeof(shell.world.voice.todo.stop_name[i]), "%s",
                     d == 8 ? TIMES[i] : i == 3 ? WEEK[d] : STOPS[i]);
        }
        for (int stop = 0; stop < WORLD_STOPS; stop++) {
            shell.todo_stop = stop;
            shell.todo_for = 0;
            step(false, 0, 0);
            float end = 0;
            for (int i = 0; i < frame.count; i++) {
                const gfx_item_t *it = &frame.items[i];
                if (it->kind == GFX_TEXT && it->text.y > 310 && it->text.y < 340) {
                    char word[32];
                    snprintf(word, sizeof(word), "%.*s", it->text.len, frame.text + it->text.at);
                    float x1 = it->text.x + gfx_text_width(it->text.font, word, 1), dy = it->text.y - 233;
                    CHECK(hypotf(fmaxf(fabsf(it->text.x - 233), fabsf(x1 - 233)), dy) < 216);
                    end = x1;
                }
            }
            CHECK(end > 0);
        }
        if (d == 2) {
            shell.todo_stop = 2;
            idle(0.6f);
            snapshot("todo-wednesday");
        } else if (d == 8) {
            shell.todo_stop = 2;
            idle(0.6f);
            snapshot("reminder-dated");
        }
    }
    shell.todo_stop = 4;
    voiced = -1;
    swipe_down();
    CHECK(todo_cmd == SHELL_TODO_KEEP && todo_stop == 4 && voiced == SHELL_VOICE_CANCEL);
    say(VOICE_OFF, 0);
    idle(0.6f);
    snprintf(w.voice.todo.title, sizeof(w.voice.todo.title), "Call the dentist about the invoice and ask for a copy");
    shell_world(&shell, &w);
    idle(1.2f);
    snapshot("todo-long");
    tap(233, 386);
    CHECK(todo_cmd == SHELL_TODO_UNDO && shell.todo_undone && drawn("Forgotten"));
    snapshot("todo-undone");
    todo_cmd = -1;
    idle(2);
    CHECK(todo_cmd == -1);                          /* forgotten is not kept */
    say(VOICE_OFF, 0);
    idle(0.6f);
    snprintf(w.voice.todo.title, sizeof(w.voice.todo.title), "Buy milk");
    shell_world(&shell, &w);
    idle(9);
    CHECK(todo_cmd == SHELL_TODO_KEEP);             /* left alone, it goes to its list */
    say(VOICE_OFF, 0);
    idle(0.6f);

    /* A timer said is a timer seen. */
    w = shell.world;
    w.timer_seconds = 600;
    w.timer_count++;
    w.voice = (world_voice_t){ .state = VOICE_REPLY, .target = "assistant", .final = true, .kind = REPLY_TIMER };
    shell_world(&shell, &w);
    idle(0.1f);
    say(VOICE_OFF, 0);
    idle(1);
    CHECK(shell.showing == DETAIL_TIMER && shell.timer_running);
    home();
    shell.timer_left = 0;
    shell.timer_running = false;

    /* An answer: read, then gone by itself. */
    w = shell.world;
    w.voice = (world_voice_t){ .state = VOICE_REPLY, .target = "assistant", .final = true };
    snprintf(w.voice.text, sizeof(w.voice.text), "How long do I boil an egg?");
    snprintf(w.voice.reply, sizeof(w.voice.reply), "Nine minutes for hard boiled, six for a jammy yolk.");
    shell_world(&shell, &w);
    idle(1);
    snapshot("answer");
    voiced = -1;
    swipe_right();                                  /* right puts a card away, as down does */
    CHECK(voiced == SHELL_VOICE_CANCEL);
    voiced = -1;
    idle(9);
    CHECK(voiced == SHELL_VOICE_CANCEL);            /* left alone, it goes by itself */
    say(VOICE_OFF, 0);
    idle(1);
    swipe_up();
    shell_world(&shell, &w);
    idle(0.5f);
    CHECK(shell.depth == 1);
    power(0.1f);
    CHECK(shell.depth == 0);                        /* the big button: the clock, whatever is up */
    say(VOICE_OFF, 0);
    idle(1);

    /* A question from an agent interrupts; set aside, it waits above the time. */
    shell_ask(&shell, "Claude", "Deploy Cortex to the Mac?", "cortex");
    idle(1);
    snapshot("question");
    swipe_right();
    CHECK(!shell.sheet_open && shell.world.card.pending);
    tap(233, 124);
    CHECK(shell.sheet_open);
    swipe_down();
    CHECK(!shell.sheet_open && shell.world.card.pending);
    snapshot("clock-question");
    tap(233, 124);
    CHECK(shell.sheet_open);
    tap(317, 354);
    CHECK(shell.answer == 1 && !strcmp(answered, "allow"));
    idle(2.5f);
    CHECK(!shell.sheet_open);

    /* Every shape a question takes. */
    w = shell.world;
    w.card = (world_card_t){ .pending = true, .id = "c-approval", .from = "Claude", .project = "cortex", .title = "Approve Bash",
                             .detail = "rm -rf build && xcodebuild -scheme Cortex -destination generic/platform=macOS",
                             .body = "Allow this request and subsequent operations in the current turn?", .options = 2 };
    w.card.option[0] = (__typeof__(w.card.option[0])){ .id = "allow", .label = "Allow for turn" };
    w.card.option[1] = (__typeof__(w.card.option[0])){ .id = "deny", .label = "Deny", .refuses = true };
    shell_world(&shell, &w);
    idle(1);
    snapshot("question-command");
    w.card = (world_card_t){ .pending = true, .id = "c-three", .from = "Claude", .title = "Claude", .body = "Which build?", .options = 3 };
    w.card.option[0] = (__typeof__(w.card.option[0])){ .id = "a", .label = "Release" };
    w.card.option[1] = (__typeof__(w.card.option[0])){ .id = "b", .label = "Beta" };
    w.card.option[2] = (__typeof__(w.card.option[0])){ .id = "c", .label = "Debug" };
    shell_world(&shell, &w);
    idle(1);
    snapshot("question-three");
    w.card.pending = false;
    shell_world(&shell, &w);
    idle(1);

    /* Music's rim is its volume. */
    w = shell.world;
    w.music = (world_music_t){ .shown = true, .playing = true, .volume = 40, .title = "Weightless", .artist = "Marconi Union" };
    shell_world(&shell, &w);
    swipe_up();
    CHECK(open_row("Weightless") && shell.showing == DETAIL_MUSIC);
    snapshot("music");
    rim(0.0f, 0.2f, true);
    CHECK(!strcmp(played, "volume") && played_value > 60);
    home();

    /* The alarm comes first and nothing moves under it. */
    shell.timer_left = 0.2;
    shell.timer_length = 600;
    shell.timer_running = true;
    idle(1);
    CHECK(shell.ringing);
    snapshot("alarm");
    CHECK(drawn("10 minutes"));
    static const struct { double length; const char *says; } LENGTH[] = { { 45, "45 seconds" }, { 60, "1 minute" },
        { 90, "1 min 30 sec" }, { 3600, "1 hour" }, { 5400, "1 hr 30 min" }, { 7200, "2 hours" } };
    for (int i = 0; i < 6; i++) {
        shell.timer_length = LENGTH[i].length;
        idle(0.1f);
        CHECK(drawn(LENGTH[i].says));
    }
    shell.timer_length = 600;
    swipe_up();
    CHECK(shell.ringing && shell.depth == 0);
    power(1.0f);
    CHECK(!shell.ringing);

    /* Play: four games, each saying where you stand; today's puzzle first. */
    swipe_up();
    CHECK(open_row("Play") && shell.depth == 2 && shell.showing == DETAIL_PLAY);
    CHECK(drawn("New today"));
    snapshot("play");
    CHECK(open_row("Vault") && shell.playing && shell.game->daily);
    idle(1);
    snapshot("vault");
    back();
    snapshot("game-paused");
    swipe_down();
    CHECK(!shell.playing && shell.showing == DETAIL_PLAY);      /* back to the games, not to Today */
    game_t *v = shell.game;
    open_row("Vault");
    for (int i = 0; i < v->rings; i++) {
        v->pos[i] = v->goal;                                    /* one step from open: the last ring */
    }
    v->pos[v->rings - 1] = (v->goal + 11) % 12;
    for (int i = 0; i < v->rings; i++) {
        v->link[v->rings - 1][i] = 0;
    }
    float ring_r = 54 + (v->rings - 0.5f) * 166.0f / v->rings;
    for (int i = 0; i <= 20; i++) {
        float a = i / 20.0f * 6.2831853f / 12;
        step(true, 233 + ring_r * sinf(a), 233 - ring_r * cosf(a));
    }
    step(false, 0, 0);
    idle(0.4f);
    snapshot("vault-open");
    CHECK(shell.best[KEPT_RUN] == 1 && shell.best[KEPT_DAY] == (int)(shell.clock / 86400) && shell.best_changed);
    idle(2);
    CHECK(!v->daily && v->level == 0);                          /* then on with the levels */
    back();
    back();
    CHECK(!drawn("New today") && drawn("Level 1"));
    open_row("Echo");
    v->lives = 1;
    idle(9);
    CHECK(v->over);
    idle(1.5f);
    snapshot("game-over");
    CHECK(drawn("Bronze at 6"));
    home();
    CHECK(!shell.playing && shell.depth == 0);

    /* The Orb itself by voice: every screen, and the timer. */
    static const detail_t SCREENS[] = { DETAIL_NONE, DETAIL_MORE, DETAIL_WEATHER, DETAIL_TIMER, DETAIL_HOME, DETAIL_ROOMS, DETAIL_PLAY };
    for (int i = SCREEN_COUNT - 1; i >= 0; i--) {
        w = shell.world;
        w.act = ACT_SHOW;
        w.act_value = i;
        w.act_count++;
        shell_world(&shell, &w);
        idle(0.4f);
        CHECK(shell.depth == (i != SCREEN_CLOCK) && (!i || shell.showing == SCREENS[i]));
    }
    static const struct { act_t act; int value; double left; bool running; } TIMER[] = {
        { ACT_TIMER_ADD, 5400, 5400, true }, { ACT_TIMER_PAUSE, 0, 5400, false }, { ACT_TIMER_RESUME, 0, 5400, true },
        { ACT_TIMER_ADD, 600, 6000, true }, { ACT_TIMER_CANCEL, 0, 0, false } };
    for (int i = 0; i < 5; i++) {
        w = shell.world;
        w.act = TIMER[i].act;
        w.act_value = TIMER[i].value;
        w.act_count++;
        shell_world(&shell, &w);
        idle(0.5f);
        CHECK(fabs(shell.timer_left - TIMER[i].left) < 4 && shell.timer_running == TIMER[i].running);
        if (!i) {
            snapshot("timer-hours");
        }
    }

    /* An hour and a half reads the same in Today as on the clock. */
    shell.timer_length = shell.timer_left = 5400;
    shell.timer_running = true;
    home();
    swipe_up();
    CHECK(!drawn("90:00") && !drawn("89:59"));
    shell.timer_left = 0;
    shell.timer_running = false;
    home();

    /* A best reached in a round that was left still counts, by every way out. */
    for (int way = 0; way < 3; way++) {
        swipe_up();
        CHECK(open_row("Play") && open_row("Echo") && shell.playing);
        idle(0.3f);
        shell.game->score = shell.best[GAME_ECHO] + 1;
        int reached = shell.game->score;
        if (way == 0) {
            home();
        } else if (way == 1) {
            back();
            back();
        } else {
            w = shell.world;
            w.act = ACT_SHOW;
            w.act_value = SCREEN_CLOCK;
            w.act_count++;
            shell_world(&shell, &w);
        }
        CHECK(!shell.playing && shell.best[GAME_ECHO] == reached);
        home();
    }
    /* Before the clock is set there is no puzzle of the day to lose a run to. */
    double set = shell.clock;
    shell.clock = 100;
    swipe_up();
    CHECK(open_row("Play") && open_row("Vault") && !shell.game->daily);
    home();
    shell.clock = set;

    /* "Play Echo": straight into it, running, not paused under the voice screen. */
    w = shell.world;
    w.play = GAME_ECHO;
    w.play_count++;
    w.voice = (world_voice_t){ .state = VOICE_REPLY, .target = "assistant", .final = true, .kind = REPLY_GAME };
    shell_world(&shell, &w);
    idle(0.1f);
    say(VOICE_OFF, 0);
    idle(0.5f);
    CHECK(shell.playing && !shell.paused && shell.game->id == GAME_ECHO);
    home();

    /* A reply over a round, and over a question: the big button still ends at the clock. */
    swipe_up();
    CHECK(open_row("Play") && open_row("Tether") && shell.playing);
    w = shell.world;
    w.voice = (world_voice_t){ .state = VOICE_REPLY, .target = "assistant", .final = true };
    snprintf(w.voice.reply, sizeof(w.voice.reply), "Yes.");
    shell_world(&shell, &w);
    idle(0.5f);
    power(0.1f);
    say(VOICE_OFF, 0);
    idle(1);
    CHECK(!shell.playing && shell.depth == 0 && !shell.sheet_open);
    shell_ask(&shell, "Claude", "Run the tests?", "cortex");
    idle(1);
    w.card = shell.world.card;
    shell_world(&shell, &w);
    idle(0.5f);
    power(0.1f);
    say(VOICE_OFF, 0);
    idle(1);
    CHECK(!shell.sheet_open && shell.depth == 0);
    w = shell.world;
    w.card.pending = false;
    w.job = (world_job_t){ .state = JOB_DONE, .session = "claude:1", .title = "iPlex", .count = 9 };
    shell_world(&shell, &w);
    shell.ambient = true;
    idle(1);
    snapshot("always-on-news");
    CHECK(frame.glass_count == 0 && drawn("iPlex is done"));   /* nothing lit for hours */
    shell.ambient = false;
    shell.job_seen = 9;
    idle(0.5f);

    /* Always On, the Mac offline, and a day with nothing on it. */
    shell.ambient = true;
    idle(1);
    snapshot("always-on");
    shell.ambient = false;
    /* A quarter past one in the morning: a pickup at one is this afternoon's. */
    double real = shell.clock;
    shell.clock = floor(real / 86400) * 86400 + 4500;
    w = shell.world;
    w.agenda.events = 1;
    w.agenda.event[0].start = floor(real / 86400) * 86400 + 46800 - shell.utc_offset;
    w.agenda.event[0].end = w.agenda.event[0].start + 1800;
    shell_world(&shell, &w);
    idle(1);
    snapshot("clock-other-half");
    CHECK(drawn("at 1:00 PM"));
    shell.clock = floor(real / 86400) * 86400 + 45000;
    shell.world.agenda.event[0].start += 7200;
    shell.world.agenda.event[0].end += 7200;
    idle(1);
    CHECK(drawn("at 3:00") && !drawn("3:00 PM"));
    shell.clock = real;
    w = shell.world;
    w.live = true;
    w.online = false;
    w.agenda.events = 0;
    shell_world(&shell, &w);
    idle(1);
    snapshot("clock-offline");
    CHECK(drawn("Mac offline"));
    room_cmd = -1;
    rim(0.75f, 0.2f, true);
    CHECK(room_cmd == -1);
    voiced = -1;
    power(1.0f);                                    /* a hold offline says so, never nothing */
    CHECK(voiced != SHELL_VOICE_START && drawn("Nothing was"));
    snapshot("offline-hold");
    say(VOICE_OFF, 0);
    w = shell.world;
    w.update = 60;
    shell_world(&shell, &w);
    idle(1);
    snapshot("updating");
    idle(2);
    CHECK(hit_of(0) != NULL);

    printf("%d snapshots, peak %d items, %d failures\n", shot_count, peak_items, failures);
    return failures != 0;
}

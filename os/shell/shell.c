#include "shell.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "fonts.h"
#include "icons.h"

#define C (GFX_SIZE / 2.0f)
#define TAU 6.2831853f

#define WHITE GFX_RGB(255, 255, 255)
#define SOFT GFX_GREY(160)
#define DIM GFX_GREY(104)
#define PLATTER GFX_GREY(32)
#define LIFT GFX_GREY(56)
#define GLASS GFX_GREY(64)
#define PURPLE GFX_RGB(191, 90, 242)
#define BLUE GFX_RGB(0, 145, 255)
#define GREEN GFX_RGB(48, 209, 88)
#define MINT GFX_RGB(99, 230, 226)
#define TEAL GFX_RGB(0, 210, 224)
#define YELLOW GFX_RGB(255, 214, 10)
#define RED GFX_RGB(255, 66, 69)
#define PINK GFX_RGB(255, 55, 95)
#define BLACK GFX_GREY(0)

#define WARM GFX_RGB(255, 196, 112)     /* a lamp */
#define GOLD WARM

/* docs/orb3/DESIGN.md is the map these screens follow. */

enum { MODE_NONE, MODE_PENDING, MODE_BACK, MODE_SHEET, MODE_CROWN, MODE_LIST, MODE_IGNORE };

enum { HIT_NONE, HIT_ASK_PILL, HIT_OPTION, HIT_LIGHT = 20, HIT_TIMER_TOGGLE = 40,
       HIT_TIMER_END, HIT_TIMER_START, HIT_REVIEW, HIT_RING_STOP, HIT_RING_AGAIN, HIT_CLOSE,
       HIT_MUSIC_BACK, HIT_MUSIC_PLAY, HIT_MUSIC_NEXT, HIT_GAME, HIT_AGAIN = HIT_GAME + GAME_COUNT, HIT_PAUSED,
       HIT_GAMES, HIT_SCENE = 80, HIT_ROOM = 90, HIT_ROOM_POWER = 99, HIT_REPLY,
       HIT_TOGGLE = 110, HIT_ALL = HIT_TOGGLE + WORLD_LIGHTS, HIT_LIGHT_POWER, HIT_ROOM_NAME, HIT_TIMER_CHIP,
       HIT_SCENES, HIT_MORE_TIMER, HIT_MORE_WEATHER, HIT_MORE_MUSIC, HIT_MORE, HIT_JOB, HIT_TODO_UNDO, HIT_TODO_EARLIER, HIT_TODO_LATER, HIT_NOTICE, HIT_PLAY, HIT_LAST, HIT_SESSION = 160 };
/* The groups must not run into each other: a tap would open its neighbour. */
_Static_assert(HIT_LAST <= HIT_SESSION && HIT_REPLY < HIT_TOGGLE && HIT_ROOM + WORLD_ROOMS <= HIT_ROOM_POWER &&
               HIT_SCENE + WORLD_SCENES <= HIT_ROOM && HIT_GAMES < HIT_SCENE &&
               HIT_LIGHT + WORLD_LIGHTS <= HIT_TIMER_TOGGLE && HIT_OPTION + WORLD_OPTIONS <= HIT_LIGHT, "tap ids overlap");

/* Every slider on the rim: 270 degrees from half past seven, over the top, to
 * half past four. The gap at the bottom is where it starts and ends. */
#define SLIDER_START 0.625f
#define SLIDER_SPAN 0.75f
#define SLIDER_R 210.0f         /* the centreline: the knob stays inside the bezel */

#define PITCH 132.0f
#define ROW 96.0f
#define LIST_H 76.0f        /* a list row: 20 px between rows */

/* A row near the top or bottom fades out before the round edge can cut it. */
static float edge_fade(float y)
{
    float top = (y - 56) / 48, bottom = (GFX_SIZE - (y + LIST_H)) / 44;
    top = top < 0 ? 0 : top > 1 ? 1 : top;
    bottom = bottom < 0 ? 0 : bottom > 1 ? 1 : bottom;
    return top * bottom;
}

/* ---- the world ------------------------------------------------------------ */

static const char *const AGENT_NAMES[] = { "Claude", "Codex", "Dot" };

static gfx_color_t agent_color(agent_t a) { return a == AGENT_CODEX ? BLUE : a == AGENT_DOT ? TEAL : PURPLE; }
static const char *agent_icon(agent_t a) { return a == AGENT_CODEX ? ICON_TERMINAL : ICON_AGENT; }

static const char *const STATE_WORDS[] = { "Idle", "Working", "Waiting for you", "Done", "Failed" };

static const char *state_words(const world_session_t *s)
{
    return s->activity[0] ? s->activity : STATE_WORDS[s->state];
}

static const world_session_t *session_of(const shell_t *s, const char *id)
{
    for (int i = 0; i < s->world.sessions; i++) {
        if (!strcmp(s->world.session[i].id, id)) {
            return &s->world.session[i];
        }
    }
    return NULL;
}

/* How long since it last changed, in UTC. */
static double session_age(const shell_t *s, const world_session_t *a)
{
    double age = s->clock - s->utc_offset - a->since;
    return age > 0 ? age : 0;
}

void shell_sample_world(world_t *w, double clock)
{
    memset(w, 0, sizeof(*w));
    w->online = true;
    w->home = (world_home_t){ .shown = true, .available = true, .lights = 4, .scenes = 3 };
    static const struct {
        const char *name, *room;
        bool on;
        int brightness;
    } SAMPLE[] = { { "Couch Lamp", "Living Room", true, 30 }, { "Bar Cabinet", "Living Room", true, 60 },
                   { "Back Lamp", "Living Room", false, 80 }, { "Living Room Hue filament bulb 2", "Living Room", false, -1 } };
    for (int i = 0; i < 4; i++) {
        __typeof__(w->home.light[0]) *l = &w->home.light[i];
        snprintf(l->id, sizeof(l->id), "a%d", i);
        snprintf(l->name, sizeof(l->name), "%s", SAMPLE[i].name);
        snprintf(l->room, sizeof(l->room), "%s", SAMPLE[i].room);
        l->on = SAMPLE[i].on;
        l->brightness = (int8_t)SAMPLE[i].brightness;
        l->reachable = true;
    }
    static const char *const SCENES[] = { "Evening", "Good Night", "I'm leaving" };
    for (int i = 0; i < 3; i++) {
        snprintf(w->home.scene[i].id, sizeof(w->home.scene[i].id), "s%d", i);
        snprintf(w->home.scene[i].name, sizeof(w->home.scene[i].name), "%s", SCENES[i]);
    }
    static const char *const ROOMS[] = { "Living Room", "Office", "Bedroom", "Bedroom Bathroom", "Office Bathroom" };
    w->room = (world_room_t){ .shown = true, .rooms = 5, .current = 0 };
    for (int i = 0; i < 5; i++) {
        snprintf(w->room.room[i].id, sizeof(w->room.room[i].id), "o%d", i);
        snprintf(w->room.room[i].name, sizeof(w->room.room[i].name), "%s", ROOMS[i]);
    }
    w->sessions = 2;
    w->session[0] = (world_session_t){ .id = "sample-claude", .agent = AGENT_CLAUDE, .state = SESSION_BUSY,
                                       .title = "cortex", .project = "cortex", .activity = "Editing shell.c",
                                       .since = clock - 4 * 60 - 12 };
    w->session[1] = (world_session_t){ .id = "sample-codex", .agent = AGENT_CODEX, .state = SESSION_BUSY,
                                       .title = "switchboard", .project = "switchboard", .activity = "Running tests",
                                       .since = clock - 61 };
    w->agenda = (world_agenda_t){ .available = true, .events = 3 };
    static const struct {
        const char *title;
        int from, minutes;
        uint16_t color;
    } DAY[] = { { "Design review", 25, 45, GFX_RGB(0, 145, 255) }, { "Lunch with Sam", 130, 60, GFX_RGB(255, 146, 48) },
                { "Dentist", 330, 45, GFX_RGB(48, 209, 88) } };
    for (int i = 0; i < 3; i++) {
        snprintf(w->agenda.event[i].title, sizeof(w->agenda.event[i].title), "%s", DAY[i].title);
        w->agenda.event[i].start = clock + DAY[i].from * 60;
        w->agenda.event[i].end = w->agenda.event[i].start + DAY[i].minutes * 60;
        w->agenda.event[i].color = DAY[i].color;
    }
    w->weather = (world_weather_t){ .available = true, .temperature = 41, .high = 44, .low = 31, .label = "Clear",
                                    .sky = SKY_CLEAR, .day = true, .hours = 4 };
    double hour = floor(clock / 3600) * 3600 + 3600;
    static const int TEMPS[] = { 42, 44, 43, 40 };
    for (int i = 0; i < 4; i++) {
        w->weather.hour[i].at = hour + i * 3600;
        w->weather.hour[i].temperature = TEMPS[i];
        w->weather.hour[i].sky = i < 2 ? SKY_CLEAR : i == 2 ? SKY_PARTLY : SKY_RAIN;
        w->weather.hour[i].day = i < 3;
    }
}

/* ---- small drawing parts ------------------------------------------------ */

static void icon(gfx_frame_t *f, const char *which, float cx, float cy, bool big, gfx_color_t c, uint8_t a)
{
    if (!strcmp(which, ICON_PAUSE)) {
        float h = big ? 38 : 24, w = h * 0.27f, gap = h * 0.24f;    /* the glyph's bars all but touch */
        gfx_rrect(f, cx - gap / 2 - w, cy - h / 2, w, h, w * 0.3f, c, a);
        gfx_rrect(f, cx + gap / 2, cy - h / 2, w, h, w * 0.3f, c, a);
        return;
    }
    const gfx_font_t *font = big ? &font_icons52 : &font_icons30;
    gfx_text(f, font, which, cx, cy, GFX_CENTER, 1, c, a);
}

/* The sky as an icon, in its colour: day and night, as Weather draws them. */
static void sky_icon(sky_t sky, bool day, const char **symbol, gfx_color_t *color)
{
    static const struct {
        const char *day, *night;
    } ICONS[] = {
        { ICON_SUN, ICON_MOON },           { ICON_CLOUD_SUN, ICON_CLOUD_MOON },
        { ICON_CLOUD, ICON_CLOUD },        { ICON_CLOUD_FOG, ICON_CLOUD_FOG },
        { ICON_CLOUD_DRIZZLE, ICON_CLOUD_DRIZZLE }, { ICON_CLOUD_RAIN, ICON_CLOUD_RAIN },
        { ICON_CLOUD_SNOW, ICON_CLOUD_SNOW },       { ICON_CLOUD_BOLT, ICON_CLOUD_BOLT },
    };
    *symbol = day ? ICONS[sky].day : ICONS[sky].night;
    bool wet = sky == SKY_DRIZZLE || sky == SKY_RAIN || sky == SKY_THUNDER;
    *color = sky == SKY_CLEAR ? (day ? YELLOW : GFX_RGB(170, 180, 255))
           : sky == SKY_PARTLY ? (day ? YELLOW : GFX_RGB(170, 180, 255))
           : wet ? BLUE : GFX_GREY(200);
}

static void sky_at(gfx_frame_t *f, sky_t sky, bool day, float cx, float cy, bool big)
{
    const char *symbol;
    gfx_color_t color;
    sky_icon(sky, day, &symbol, &color);
    icon(f, symbol, cx, cy, big, color, 255);
}

static void text(gfx_frame_t *f, const gfx_font_t *font, const char *s, float x, float y, gfx_color_t c)
{
    gfx_text(f, font, s, x, y, GFX_CENTER, 1, c, 255);
}

/* The digit fonts have no degree sign: a small ring after the number. */
static void degrees(gfx_frame_t *f, const gfx_font_t *font, int value, float cx, float y, gfx_color_t c)
{
    char s[8];
    snprintf(s, sizeof(s), "%d", value);
    float r = font->size * 0.09f, w = gfx_text_width(font, s, 1);
    gfx_text(f, font, s, cx - w / 2 - r, y, GFX_LEFT, 1, c, 255);
    float d = 2 * r + font->size * 0.03f, thin = font == &font_figure ? 0.85f : 1;
    gfx_stroke(f, cx + w / 2 - r + font->size * 0.03f, y - font->size * 0.72f, d, d, d / 2,
               font->size * 0.065f * thin, c, 255);
}

static void add_hit(shell_t *s, float x, float y, float w, float h, int id)
{
    if (s->hit_count < SHELL_HITS) {
        s->hits[s->hit_count++] = (hit_t){ x, y, w, h, id };
    }
}

/* Controls shrink a little under the finger. */
static float pressed_scale(const shell_t *s, int id) { return s->pressed_id == id ? 1 - 0.06f * s->press.x : 1; }

static void glass_button(shell_t *s, gfx_frame_t *f, float x, float y, float w, float h, int id, const char *label,
                         const char *symbol, bool live)
{
    float k = pressed_scale(s, id);
    gfx_push(f, x + w / 2, y + h / 2, k, 0, 0, 255);
    gfx_glass(f, x, y, w, h, h / 2, GLASS, s->pressed_id == id ? 190 : 140);
    if (label) {
        text(f, &font_headline, label, x + w / 2, y + h / 2 + 10, WHITE);
    } else {
        icon(f, symbol, x + w / 2, y + h / 2, false, WHITE, 255);
    }
    gfx_pop(f);
    if (live) {
        add_hit(s, x, y, w, h, id);
    }
}

/* ---- the face ------------------------------------------------------------ */

static void clock_text(const shell_t *s, char *out, size_t n);
static int wrapped(gfx_frame_t *f, const gfx_font_t *font, const char *s, float top, float width, float leading,
                   int max_lines, gfx_color_t c, bool *cut);
static void fitted(gfx_frame_t *f, const gfx_font_t *font, const char *t, float x, float y, float width,
                   gfx_color_t c);


static const char *room_now(const shell_t *s)
{
    const world_room_t *r = &s->world.room;
    return r->current >= 0 && r->current < r->rooms ? r->room[r->current].name : "";
}

static int lights_on(const shell_t *s)
{
    int on = 0;
    for (int i = 0; i < s->world.home.lights; i++) {
        on += s->world.home.light[i].on && s->world.home.light[i].reachable;
    }
    return on;
}

/* How bright the room is: the lights that are on, averaged; a switch counts as full. */
static int room_level_now(const shell_t *s)
{
    const world_home_t *h = &s->world.home;
    int sum = 0, n = 0;
    for (int i = 0; i < h->lights; i++) {
        if (h->light[i].on && h->light[i].reachable) {
            sum += h->light[i].brightness >= 0 ? h->light[i].brightness : 100;
            n++;
        }
    }
    return n ? (sum + n / 2) / n : 0;
}

static int room_level_shown(const shell_t *s)
{
    return s->room_level >= 0 ? (int)lroundf(s->room_level) : room_level_now(s);
}

/* News of handed-off work that is worth a line: done, failed or waiting. */
static bool job_news(const shell_t *s)
{
    const world_job_t *j = &s->world.job;
    return j->count != s->job_seen && (j->state == JOB_WAITING || j->state == JOB_DONE || j->state == JOB_FAILED);
}

/* True when the room is what the glass shows, so the rim and a hold are its. */
/* True when home is what the glass shows, nothing over it. */
static bool home_on_top(const shell_t *s)
{
    return s->depth == 0 && !s->sheet_open && !s->playing && s->world.voice.state == VOICE_OFF && !s->ringing;
}


/* A control that opens something: text in a glass capsule. */
static void capsule(shell_t *s, gfx_frame_t *f, float cy, int id, const gfx_font_t *font, const char *label,
                    const char *symbol, gfx_color_t symbol_color, bool live)
{
    if (s->ambient) {
        text(f, &font_label, label, C, cy + 8, SOFT);       /* for hours, perhaps: words, not a lit control */
        return;
    }
    float tw = gfx_text_width(font, label, 1), sw = symbol ? 34 : 0;
    float w = fminf(tw + sw + 40, 280), h = font == &font_headline ? 54 : 42;
    float k = pressed_scale(s, id);
    gfx_push(f, C, cy, k, 0, 0, 255);
    if (s->flat) {
        gfx_rrect(f, C - w / 2, cy - h / 2, w, h, h / 2, LIFT, 255);
    } else {
        gfx_glass(f, C - w / 2, cy - h / 2, w, h, h / 2, GLASS, s->pressed_id == id ? 190 : 130);
    }
    float x = C - (tw + sw) / 2;
    if (symbol) {
        gfx_push(f, x + 13, cy, 0.75f, 0, 0, 255);
        icon(f, symbol, x + 13, cy, false, symbol_color, 255);
        gfx_pop(f);
    }
    fitted(f, font, label, x + sw, cy + (font == &font_headline ? 10 : 8), w - 40 - sw, WHITE);
    gfx_pop(f);
    if (live) {
        add_hit(s, C - w / 2, cy - h / 2 - 4, w, h + 8, id);
    }
}


/* What is left of a timer: 4:59, or 1:30:00 from an hour up. */
static void remaining_text(double seconds, char *out, size_t n)
{
    int left = (int)ceil(seconds);
    if (left >= 3600) {
        snprintf(out, n, "%d:%02d:%02d", left / 3600, left / 60 % 60, left % 60);
    } else {
        snprintf(out, n, "%d:%02d", left / 60, left % 60);
    }
}

/* How long a timer was set for, in words. */
static void length_text(double seconds, char *out, size_t n)
{
    int secs = (int)lround(seconds), whole = (int)lround(seconds / 60);
    if (secs < 60 || (secs < 600 && secs % 60)) {
        int m = secs / 60;
        m ? snprintf(out, n, "%d min %d sec", m, secs % 60) : snprintf(out, n, secs == 1 ? "1 second" : "%d seconds", secs);
    } else if (whole < 60) {
        snprintf(out, n, whole == 1 ? "1 minute" : "%d minutes", whole);
    } else if (whole % 60) {
        snprintf(out, n, "%d hr %d min", whole / 60, whole % 60);
    } else {
        snprintf(out, n, whole == 60 ? "1 hour" : "%d hours", whole / 60);
    }
}

/*
 * The one status slot, above the time, most important first: an agent's
 * question, handed-off work, a room that didn't answer, a timer, the Mac
 * offline, the battery. Otherwise it is the date.
 */
static void status_slot(shell_t *s, gfx_frame_t *f, bool live)
{
    const float y = 124;
    char line[48] = "";
    if (s->ran_for < 2) {
        text(f, &font_label, s->ran, C, y + 8, WARM);     /* the scene just run */
        return;
    }
    if (s->world.card.pending) {
        snprintf(line, sizeof(line), "%s needs you", s->world.card.from);
        capsule(s, f, y, HIT_ASK_PILL, &font_caption, line, ICON_AGENT, PURPLE, live);
        return;
    }
    if (job_news(s)) {
        const world_job_t *j = &s->world.job;
        static const char *const SAYS[] = { "", "", "%.20s is waiting", "%.20s is done", "%.20s failed" };
        snprintf(line, sizeof(line), SAYS[j->state], j->title);
        capsule(s, f, y, HIT_JOB, &font_caption, line, ICON_AGENT,
                j->state == JOB_DONE ? GREEN : j->state == JOB_WAITING ? PURPLE : RED, live);
        return;
    }
    if (s->timer_left > 0) {
        remaining_text(s->timer_left, line, sizeof(line));
        capsule(s, f, y, HIT_TIMER_CHIP, &font_caption, line, ICON_TIMER, MINT, live);
        return;
    }
    if (s->world.notice[0] && s->world.notice_count != s->notice_seen) {
        capsule(s, f, y, HIT_NOTICE, &font_caption, s->world.notice, NULL, 0, live);
        return;
    }
    if (s->room_missed_at > 0 && s->clock - s->room_missed_at < 5) {
        snprintf(line, sizeof(line), "Couldn't move to %.24s", s->room_missed);
    } else if (s->world.live && !s->world.online && !s->world.waking) {
        snprintf(line, sizeof(line), "Mac offline");
    } else if (s->battery >= 0 && s->battery < 20) {
        snprintf(line, sizeof(line), "Battery %d%%", s->battery);
    }
    if (line[0]) {
        text(f, &font_label, line, C, y + 8, SOFT);
        return;
    }
    time_t now = (time_t)s->clock;
    struct tm tm;
    gmtime_r(&now, &tm);
    static const char *const DAYS[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    snprintf(line, sizeof(line), "%s %d", DAYS[tm.tm_wday], tm.tm_mday);
    text(f, &font_label, line, C, y + 8, SOFT);
}

/* The event under way, or the next one in the coming twelve hours; -1 none. */
static int next_event(const shell_t *s)
{
    const world_agenda_t *a = &s->world.agenda;
    double now = s->clock - s->utc_offset;
    for (int i = 0; i < a->events; i++) {
        if (a->event[i].end > now && a->event[i].start < now + 12 * 3600) {
            return i;
        }
    }
    return -1;
}

/* As the clock reads, with AM or PM once it is in the other half of the day. */
static void hour_text(const shell_t *s, double at, char *out, size_t n)
{
    time_t t = (time_t)(at + s->utc_offset);
    struct tm tm;
    gmtime_r(&t, &tm);
    bool later = (int64_t)(t / 43200) != (int64_t)(s->clock / 43200);
    snprintf(out, n, "%d:%02d%s", tm.tm_hour % 12 ? tm.tm_hour % 12 : 12, tm.tm_min,
             !later ? "" : tm.tm_hour < 12 ? " AM" : " PM");
}

/* What the line under the time says about when. */
static void event_when(const shell_t *s, int i, char *out, size_t n)
{
    double now = s->clock - s->utc_offset, start = s->world.agenda.event[i].start;
    char at[12];
    if (start <= now) {
        hour_text(s, s->world.agenda.event[i].end, at, sizeof(at));
        snprintf(out, n, "until %s", at);
    } else if (start - now < 3600) {
        snprintf(out, n, "in %d min", (int)ceil((start - now) / 60));
    } else {
        hour_text(s, start, at, sizeof(at));
        snprintf(out, n, "at %s", at);
    }
}

/* True while the room's lights can be shown and changed: a room the hub has
 * confirmed, Home reachable, the Mac online. */
static bool room_live(const shell_t *s)
{
    return s->world.room.shown && s->world.home.available && s->world.home.lights && s->room_wait < 0 &&
           !(s->world.live && !s->world.online);
}


/* The two lines under the time: what is next, or the weather. */
static void next_lines(const shell_t *s, gfx_frame_t *f, bool dim)
{
    int e = next_event(s);
    const world_weather_t *w = &s->world.weather;
    gfx_color_t ink = dim ? SOFT : WHITE;
    if (e >= 0) {
        char when[24];
        event_when(s, e, when, sizeof(when));
        wrapped(f, &font_body, s->world.agenda.event[e].title, 332, 300, 30, 1, ink, NULL);
        text(f, &font_label, when, C, 366, SOFT);
    } else if (w->available) {
        char deg[8];
        snprintf(deg, sizeof(deg), "%d", w->temperature);
        float tw = gfx_text_width(&font_body, w->label, 1), dw = gfx_text_width(&font_body, deg, 1) + 10;
        float x = C - (tw + dw + 14) / 2;
        degrees(f, &font_body, w->temperature, x + dw / 2, 340, ink);
        gfx_text(f, &font_body, w->label, x + dw + 14, 340, GFX_LEFT, 1, SOFT, 255);
    }
}

/*
 * Home: the time, and the one thing that is next. The day is on the ring.
 * Turning the rim makes it the room's light until you let go; a tap or a swipe
 * up opens Today.
 */
static void clock_face(shell_t *s, gfx_frame_t *f, bool live)
{
    /* One leaves before the other comes: two sets of figures never overlap. */
    float lamp = clampf(s->lamp.x, 0, 1), away = clampf(lamp * 2, 0, 1), in = clampf(lamp * 2 - 1, 0, 1);
    if (away < 0.99f) {
        gfx_push(f, C, C, 1 - 0.06f * away, 0, 0, (uint8_t)(255 * (1 - away)));
        status_slot(s, f, live && lamp < 0.5f);
        char clock[16];
        clock_text(s, clock, sizeof(clock));
        text(f, &font_display, clock, C, 280, WHITE);
        next_lines(s, f, false);
        gfx_pop(f);
        if (live && lamp < 0.5f) {
            add_hit(s, 70, 160, GFX_SIZE - 140, 230, HIT_MORE);
        }
    }
    if (in > 0.01f) {
        /* The light, while it is being turned. */
        int level = room_level_shown(s), on = lights_on(s);
        gfx_push(f, C, C, 0.94f + 0.06f * in, 0, 0, (uint8_t)(255 * in));
        text(f, &font_label, room_now(s)[0] ? room_now(s) : "Lights", C, 150, SOFT);
        char v[12];
        snprintf(v, sizeof(v), "%d%%", level);
        text(f, level ? &font_figure : &font_title, level ? v : "Off", C, level ? 270 : 252, WHITE);
        snprintf(v, sizeof(v), "%d on", on);
        text(f, &font_label, on ? v : "", C, 326, SOFT);
        gfx_pop(f);
        if (live && lamp >= 0.5f) {
            add_hit(s, 70, 120, GFX_SIZE - 140, 240, HIT_ROOM_POWER);     /* its lights, by name */
        }
    }
}

/*
 * Always On: the clock itself, dimmer, each line where it was. It moves a few
 * pixels each minute, so no pixel stays lit for hours.
 */
static void ambient_face(shell_t *s, gfx_frame_t *f)
{
    time_t now = (time_t)s->clock;
    struct tm tm;
    gmtime_r(&now, &tm);
    char clock[16], line[48];
    clock_text(s, clock, sizeof(clock));
    gfx_push(f, C, C, 0.96f, (tm.tm_min % 5 - 2) * 3.0f, (tm.tm_min / 5 % 5 - 2) * 3.0f, 255);
    if (s->world.card.pending) {
        snprintf(line, sizeof(line), "%s needs you", s->world.card.from);
        text(f, &font_label, line, C, 132, SOFT);
    } else if (s->timer_left > 0) {
        snprintf(line, sizeof(line), "%d min left", (int)ceil(s->timer_left / 60));    /* no seconds: little light, few redraws */
        text(f, &font_label, line, C, 132, MINT);
    } else {
        status_slot(s, f, false);
    }
    text(f, &font_display, clock, C, 280, SOFT);
    next_lines(s, f, true);
    ring_draw(&s->ring, f);
    gfx_pop(f);
}

/* ---- the Smart Stack ------------------------------------------------------ */

static void clock_text(const shell_t *s, char *out, size_t n)
{
    time_t now = (time_t)s->clock;
    struct tm tm;
    gmtime_r(&now, &tm);    /* the clock is already local */
    snprintf(out, n, "%d:%02d", tm.tm_hour % 12 ? tm.tm_hour % 12 : 12, tm.tm_min);
}

static void left_text(gfx_frame_t *f, const gfx_font_t *font, const char *t, float x, float y, gfx_color_t c)
{
    gfx_text(f, font, t, x, y, GFX_LEFT, 1, c, 255);
}

/* Left-aligned text over two lines, the second ending in "..." if more. */
static void fitted(gfx_frame_t *f, const gfx_font_t *font, const char *t, float x, float y, float width,
                   gfx_color_t c);
static void two_lines(gfx_frame_t *f, const gfx_font_t *font, const char *t, float x, float y, float width,
                      float leading, gfx_color_t c)
{
    char first[72];
    size_t fit = 0, n = strlen(t);
    for (size_t i = 1; i <= n && i < sizeof(first); i++) {
        if (t[i] == ' ' || t[i] == 0) {
            memcpy(first, t, i);
            first[i] = 0;
            if (gfx_text_width(font, first, 1) > width) {
                break;
            }
            fit = i;
        }
    }
    if (!fit) {
        fitted(f, font, t, x, y + leading / 2, width, c);       /* one very long word */
        return;
    }
    memcpy(first, t, fit);
    first[fit] = 0;
    left_text(f, font, first, x, y, c);
    while (t[fit] == ' ') {
        fit++;
    }
    fitted(f, font, t + fit, x, y + leading, width, c);
}

static void disc(gfx_frame_t *f, float cx, float cy, const char *symbol, gfx_color_t accent)
{
    gfx_circle(f, cx, cy, 32, accent, 52);
    icon(f, symbol, cx, cy, false, accent, 255);
}

/* Text that ends inside the card, with an ellipsis when it must. */
static void fitted(gfx_frame_t *f, const gfx_font_t *font, const char *t, float x, float y, float width,
                   gfx_color_t c)
{
    char out[72];
    snprintf(out, sizeof(out), "%.68s", t);
    size_t n = strlen(out);
    while (n > 1 && gfx_text_width(font, out, 1) > width) {
        n--;
        while (n > 1 && out[n - 1] == ' ') {
            n--;
        }
        memcpy(out + n, "...", 4);
    }
    left_text(f, font, out, x, y, c);
}

/* A name too long for its row, cut in the middle so its end survives:
 * "Hue filament bulb 2" and "... bulb 3" must not both read "Hue filament...". */
static void fitted_name(gfx_frame_t *f, const gfx_font_t *font, const char *t, float x, float y, float width,
                        gfx_color_t c)
{
    const char *tail = strrchr(t, ' ');
    if (tail && strlen(tail) <= 3) {
        /* "1" alone says little: keep the word before it too ("bulb 1"). */
        const char *before = tail;
        while (before > t && before[-1] != ' ') {
            before--;
        }
        if (before > t && strlen(before - 1) <= 12) {
            tail = before - 1;
        }
    }
    if (gfx_text_width(font, t, 1) <= width || !tail || strlen(tail) > 12) {
        fitted(f, font, t, x, y, width, c);
        return;
    }
    char out[72];
    for (int keep = (int)(tail - t) - 1; keep > 0; keep--) {
        if (t[keep - 1] == ' ') {
            continue;
        }
        snprintf(out, sizeof(out), "%.*s...%s", keep, t, tail);
        if (gfx_text_width(font, out, 1) <= width) {
            left_text(f, font, out, x, y, c);
            return;
        }
    }
    fitted(f, font, t, x, y, width, c);
}

/* ---- details -------------------------------------------------------------- */

static void agent_detail(shell_t *s, gfx_frame_t *f, bool live)
{
    const world_session_t *a = session_of(s, s->shown_session);
    if (!a) {
        bool offline = s->world.live && !s->world.online;
        icon(f, ICON_AGENT, C, 150, true, offline ? SOFT : PURPLE, 255);
        text(f, &font_title, offline ? "Mac offline" : "No agents", C, 250, WHITE);
        text(f, &font_caption, offline ? "Reconnecting" : "Nothing is running", C, 296, SOFT);
        return;
    }
    gfx_color_t accent = agent_color(a->agent);
    bool asking = s->world.card.pending && !strcmp(s->world.card.from, AGENT_NAMES[a->agent]) &&
                  (!s->world.card.project[0] || !strcmp(s->world.card.project, a->project));
    float down = asking ? 0 : 50;       /* with no button below, it sits in the middle */
    disc(f, C, 74 + down, agent_icon(a->agent), accent);
    char where[64];
    snprintf(where, sizeof(where), "%s%s%.32s", AGENT_NAMES[a->agent], a->project[0] ? ", in " : "", a->project);
    text(f, &font_label, where, C, 138 + down, accent);
    /* What it is doing is the point of the screen. */
    const char *doing = state_words(a);
    bool big = gfx_text_width(&font_title, doing, 1) < 370 * 1.8f;
    wrapped(f, big ? &font_title : &font_body, doing, 200 + down, big ? 380 : 390, big ? 46 : 34, big ? 2 : 3, WHITE, NULL);
    char since[48];
    int minutes = (int)session_age(s, a) / 60;
    char span[24];
    if (minutes < 60) {
        snprintf(span, sizeof(span), "%d min", minutes < 1 ? 1 : minutes);
    } else {
        snprintf(span, sizeof(span), "%d h %d min", minutes / 60, minutes % 60);
    }
    static const char *const SINCE[] = { "Idle for %s", "Working for %s", "Waiting %s", "Done %s ago",
                                         "Failed %s ago" };
    snprintf(since, sizeof(since), SINCE[a->state], span);
    text(f, &font_label, since, C, asking ? 300 : 312, SOFT);
    if (asking) {
        glass_button(s, f, C - 100, 324, 200, 80, HIT_REVIEW, "Review", NULL, live);
    } else if (a->can_message && s->world.online && s->world.room.shown) {
        /* One voice: the big button reaches it, by name. */
        char say[64];
        snprintf(say, sizeof(say), "Hold the big button: \"tell %.20s ...\"", a->project[0] ? a->project : AGENT_NAMES[a->agent]);
        wrapped(f, &font_caption, say, 356, 300, 28, 2, SOFT, NULL);
    }
}

/* "Living Room Lamp" under "Living Room" is just "Lamp", as Home shows it. */
static const char *without_room(const char *name, const char *room)
{
    size_t n = strlen(room);
    return n && !strncasecmp(name, room, n) && name[n] == ' ' && name[n + 1] ? name + n + 1 : name;
}

/* ---- lists -------------------------------------------------------------------- */

/*
 * Rooms, Lights, Scenes and More are one kind of screen: a title, then named
 * rows. A row opens something (and may say a value on its right), switches
 * something, or heads a section. The rim and a drag scroll them the same way.
 */
typedef enum { ROW_HEADER, ROW_EVENT, ROW_ITEM, ROW_SWITCH, ROW_ACTION } row_kind_t;
typedef struct {
    row_kind_t kind;
    const char *label;
    const char *symbol;
    gfx_color_t symbol_color;
    char value[24];             /* right-hand text, or "check" for a check mark */
    bool temperature;           /* the value is degrees: the ring is drawn, the fonts have none */
    float on;                   /* a switch's position */
    bool under;                 /* the value sits under the name, so the name keeps the width */
    bool usable;
    int id;                     /* the row's tap */
    int switch_id;              /* the switch's tap, for ROW_SWITCH */
    float y, h;
} row_t;
#define HEADER_H 44.0f
#define EVENT_H 58.0f
#define ROWS_MAX (WORLD_LIGHTS + WORLD_SESSIONS + GAME_COUNT + 12)
static row_t s_rows[ROWS_MAX];      /* one list is on screen at a time */

static int add_row(int n, row_t row)
{
    if (n >= ROWS_MAX) {
        return n;
    }
    float y = n ? s_rows[n - 1].y + (s_rows[n - 1].kind == ROW_HEADER ? HEADER_H : s_rows[n - 1].kind == ROW_EVENT ? EVENT_H : ROW) : 0;
    if (n && s_rows[n - 1].kind == ROW_EVENT && row.kind != ROW_EVENT) {
        y += 14;        /* what is read, then what is tapped */
    }
    row.y = y;
    row.h = row.kind == ROW_HEADER ? HEADER_H : row.kind == ROW_EVENT ? EVENT_H : LIST_H;
    s_rows[n] = row;
    return n + 1;
}

static row_t header(const char *label)
{
    return (row_t){ .kind = ROW_HEADER, .label = label };
}

static row_t item(const char *label, const char *symbol, gfx_color_t color, int id)
{
    return (row_t){ .kind = ROW_ITEM, .label = label, .symbol = symbol, .symbol_color = color, .usable = id != 0,
                    .id = id };
}

static row_t switch_row(const char *label, gfx_color_t color, float on, bool usable, int id, int switch_id)
{
    return (row_t){ .kind = ROW_SWITCH, .label = label, .symbol = ICON_BULB, .symbol_color = color, .on = on,
                    .usable = usable, .id = id, .switch_id = switch_id };
}

static int rooms_rows(const shell_t *s)
{
    int n = 0;
    for (int i = 0; i < s->world.room.rooms; i++) {
        row_t r = item(s->world.room.room[i].name, ICON_HOUSE, SOFT, HIT_ROOM + i);
        if (i == s->world.room.current) {
            snprintf(r.value, sizeof(r.value), "check");    /* the check alone marks where the Orb is */
        }
        n = add_row(n, r);
    }
    return n;
}

/* A row that does one thing at once: its words centred, no switch, no icon. */
static row_t action(const char *label, int id)
{
    return (row_t){ .kind = ROW_ACTION, .label = label, .usable = true, .id = id };
}

/* The lights first, A to Z by area; then turning them all off or on; then scenes. */
static int lights_rows(const shell_t *s)
{
    const world_home_t *h = &s->world.home;
    int n = 0, on = lights_on(s);
    bool mac = !(s->world.live && !s->world.online);
    bool online = mac && h->available;     /* else nothing could confirm a switch */
    if (!online) {
        n = add_row(n, header(mac ? "Home unavailable" : "Mac offline"));     /* said once, not under every light */
    }
    /* Headings only when the room spans areas: one area is already the title. */
    bool grouped = false;
    for (int i = 1; i < h->lights; i++) {
        grouped |= strcmp(h->light[i].room, h->light[0].room) != 0;
    }
    for (int i = 0; i < h->lights; i++) {
        bool first = true;      /* the first light of its Home room brings the heading */
        for (int k = 0; k < i; k++) {
            first &= strcmp(h->light[k].room, h->light[i].room) != 0;
        }
        if (!first) {
            continue;
        }
        if (grouped) {
            n = add_row(n, header(h->light[i].room));
        }
        /* A to Z within the area, so a light is where you look for it. */
        int group[WORLD_LIGHTS], count = 0;
        for (int k = i; k < h->lights; k++) {
            if (!strcmp(h->light[k].room, h->light[i].room)) {
                int at = count++;
                while (at > 0 && strcasecmp(without_room(h->light[group[at - 1]].name, h->light[i].room),
                                            without_room(h->light[k].name, h->light[i].room)) > 0) {
                    group[at] = group[at - 1];
                    at--;
                }
                group[at] = k;
            }
        }
        for (int g = 0; g < count; g++) {
            int k = group[g];
            bool reachable = h->light[k].reachable && online;
            n = add_row(n, switch_row(without_room(h->light[k].name, h->light[k].room), h->light[k].on ? WARM : DIM,
                                      clampf(s->knob[k].x, 0, 1), reachable, reachable ? HIT_LIGHT + k : 0,
                                      reachable ? HIT_TOGGLE + k : 0));
            if (online && !reachable) {
                snprintf(s_rows[n - 1].value, sizeof(s_rows[0].value), "No response");
            } else if (h->light[k].on && h->light[k].brightness >= 0) {
                /* How bright, as Home shows it: and a hint that the light opens. */
                snprintf(s_rows[n - 1].value, sizeof(s_rows[0].value), "%d%%", h->light[k].brightness);
            } else {
                snprintf(s_rows[n - 1].value, sizeof(s_rows[0].value), h->light[k].on ? "On" : "Off");
            }
        }
    }
    if (h->lights > 1 && online) {
        n = add_row(n, action(on ? "Turn all off" : "Turn all on", HIT_ALL));
    }
    if (h->scenes && online) {
        n = add_row(n, item("Scenes", ICON_PLAY, SOFT, HIT_SCENES));     /* nothing could run one */
    }
    if (s->world.room.rooms > 1) {
        n = add_row(n, item("Another room", ICON_HOUSE, SOFT, HIT_ROOM_NAME));
    }
    return n;
}

static int scenes_rows(const shell_t *s)
{
    int n = 0;
    for (int i = 0; i < s->world.home.scenes; i++) {
        n = add_row(n, item(s->world.home.scene[i].name, ICON_PLAY, SOFT, HIT_SCENE + i));
    }
    return n;
}

static int today_number(const shell_t *s) { return (int)(s->clock / 86400); }     /* the clock is local */
/* One puzzle a day, until it is solved; none before the clock is set. */
static bool vault_waiting(const shell_t *s) { return today_number(s) > 20000 && s->best[KEPT_DAY] != today_number(s); }

/* Today: what is coming, then the few things worth a tap. */
static int more_rows(const shell_t *s)
{
    int n = 0;
    double now = s->clock - s->utc_offset;
    for (int i = 0; i < s->world.agenda.events; i++) {
        if (s->world.agenda.event[i].end > now) {
            /* Read, not opened: no platter, so what has one can be tapped. */
            row_t e = { .kind = ROW_EVENT, .label = s->world.agenda.event[i].title,
                        .symbol_color = s->world.agenda.event[i].color };
            hour_text(s, s->world.agenda.event[i].start, e.value, sizeof(e.value));
            n = add_row(n, e);
        }
    }
    if (s->world.room.shown || s->world.home.lights) {
        row_t lights = item(room_now(s)[0] ? room_now(s) : "Lights", ICON_BULB, lights_on(s) ? WARM : DIM, HIT_ROOM_POWER);
        if (lights_on(s)) {
            snprintf(lights.value, sizeof(lights.value), "%d%%", room_level_now(s));
        } else {
            snprintf(lights.value, sizeof(lights.value), "Off");
        }
        n = add_row(n, lights);
    }
    row_t timer = item("Timer", ICON_TIMER, MINT, HIT_MORE_TIMER);
    if (s->timer_left > 0) {
        remaining_text(s->timer_left, timer.value, sizeof(timer.value));
    }
    n = add_row(n, timer);
    row_t weather = item("Weather", ICON_SUN, YELLOW, HIT_MORE_WEATHER);
    if (s->world.weather.available) {
        sky_icon(s->world.weather.sky, s->world.weather.day, &weather.symbol, &weather.symbol_color);
        snprintf(weather.value, sizeof(weather.value), "%d", s->world.weather.temperature);
        weather.temperature = true;
    }
    n = add_row(n, weather);
    if (s->world.music.shown) {
        n = add_row(n, item(s->world.music.title, ICON_MUSIC_NOTE, PINK, HIT_MORE_MUSIC));
    }
    if (s->world.sessions) {
        n = add_row(n, header("Agents"));
    }
    for (int i = 0; i < s->world.sessions; i++) {
        const world_session_t *a = &s->world.session[i];
        row_t r = item(a->title[0] ? a->title : AGENT_NAMES[a->agent], agent_icon(a->agent), agent_color(a->agent),
                       HIT_SESSION + i);
        static const char *const SHORT[] = { "Idle", "Working", "Needs you", "Done", "Failed" };
        snprintf(r.value, sizeof(r.value), "%s", SHORT[a->state]);
        r.under = true;
        n = add_row(n, r);
    }
    if (s->game) {
        row_t play = item("Play", ICON_GAME, GOLD, HIT_PLAY);
        if (vault_waiting(s)) {
            snprintf(play.value, sizeof(play.value), "New puzzle");
        }
        n = add_row(n, play);
    }
    return n;
}

/* The games, each with where you stand in it. */
static int play_rows(const shell_t *s)
{
    int n = 0;
    for (int i = 0; i < GAME_COUNT; i++) {
        row_t r = item(game_name((game_id_t)i), ICON_GAME, game_color((game_id_t)i), HIT_GAME + i);
        const char *medal;
        int goal = game_goal((game_id_t)i, s->best[i], &medal);
        r.under = true;
        if (i == GAME_VAULT && vault_waiting(s)) {
            snprintf(r.value, sizeof(r.value), "New today");
        } else if (i == GAME_VAULT) {
            snprintf(r.value, sizeof(r.value), "Level %d", s->best[i] + 1);
        } else if (!s->best[i]) {
            snprintf(r.value, sizeof(r.value), "%s at %d", medal, goal);
        } else {
            snprintf(r.value, sizeof(r.value), "Best %d", s->best[i]);
        }
        n = add_row(n, r);
    }
    return n;
}

/* The rows of the list on screen; 0 when the screen is not a list. */
static int list_rows(const shell_t *s, detail_t which)
{
    switch (which) {
    case DETAIL_ROOMS:
        return rooms_rows(s);
    case DETAIL_HOME:
        return lights_rows(s);
    case DETAIL_SCENES:
        return scenes_rows(s);
    case DETAIL_MORE:
        return more_rows(s);
    case DETAIL_PLAY:
        return play_rows(s);
    default:
        return 0;
    }
}

static bool is_list(detail_t which)
{
    return which == DETAIL_ROOMS || which == DETAIL_HOME || which == DETAIL_SCENES || which == DETAIL_MORE ||
           which == DETAIL_PLAY;
}

static float list_max(const shell_t *s)
{
    int n = is_list(s->showing) ? list_rows(s, s->showing) : 0;
    float height = n ? s_rows[n - 1].y + s_rows[n - 1].h : 0;
    return fmaxf(0, height - 3 * ROW);
}

static void toggle_switch(gfx_frame_t *f, float tx, float ty, float on, bool usable)
{
    gfx_rrect(f, tx, ty, 80, 46, 23, LIFT, 255);
    gfx_rrect(f, tx, ty, 80, 46, 23, GREEN, (uint8_t)(255 * on * (usable ? 1 : 0.4f)));
    gfx_circle(f, tx + 23 + 34 * on, ty + 23, 19, usable ? WHITE : SOFT, 255);
}

static void list_screen(shell_t *s, gfx_frame_t *f, bool live, const char *title)
{
    int n = list_rows(s, s->showing);
    float top = 112 - s->list.x;
    text(f, &font_headline, title, C, top - 44, WHITE);
    for (int r = 0; r < n; r++) {
        const row_t *row = &s_rows[r];
        float y = top + row->y, w = 384, x = C - w / 2;
        float fade = row->kind == ROW_HEADER ? edge_fade(y - (LIST_H - HEADER_H)) : edge_fade(y);
        if (fade < 0.02f) {
            continue;       /* a row the edge would cut is not drawn half */
        }
        float cy = y + row->h / 2, d = fminf(fabsf(cy - C) / C, 1), k = 1 - 0.35f * d * d;
        bool whole = cy > 70 && cy < 396;
        if (row->kind >= ROW_ITEM) {
            /* Its round ends stay on the glass: narrower towards the top and
             * bottom, and gone before it is too narrow to read. */
            float r = k * LIST_H / 2, dy = fabsf(cy - C), reach = 218 - r;
            float fits = dy < reach ? 2 * (r + sqrtf(reach * reach - dy * dy)) / k : 0;
            w = fminf(w, fits);
            x = C - w / 2;
            fade *= clampf((fits - 300) / 44, 0, 1);
            if (fade < 0.02f) {
                continue;
            }
        }
        uint8_t a = (uint8_t)(255 * (1 - 0.2f * d * d) * fade);
        if (row->kind == ROW_HEADER) {
            if (whole) {
                gfx_push(f, C, cy, k, 0, 0, a);
                gfx_text(f, &font_caption, row->label, x + 30, cy + 12, GFX_LEFT, 1, SOFT, 255);
                gfx_pop(f);
            }
            continue;
        }
        if (row->kind == ROW_EVENT) {
            if (whole) {
                /* Set by the circle, not the platter: the ends stay clear of the rim. */
                float half = fminf(172, sqrtf(fmaxf(0, 196.0f * 196.0f - (cy - C) * (cy - C))) - 6);
                float vw = gfx_text_width(&font_label, row->value, 1);
                gfx_push(f, C, cy, 1, 0, 0, (uint8_t)(255 * fade));
                gfx_rrect(f, C - half, cy - 16, 5, 32, 2.5f, row->symbol_color, 255);
                fitted(f, &font_body, row->label, C - half + 18, cy + 10, 2 * half - 34 - vw, WHITE);
                gfx_text(f, &font_label, row->value, C + half, cy + 9, GFX_RIGHT, 1, SOFT, 255);
                gfx_pop(f);
            }
            continue;
        }
        if (!whole || fade <= 0.5f) {
            continue;       /* cut by the round edge, or so faint its platter is gone and the text would float */
        }
        gfx_push(f, C, cy, k * pressed_scale(s, row->id), 0, 0, a);
        gfx_rrect(f, x, y, w, LIST_H, LIST_H / 2,
                  s->pressed_id == row->id && row->id && row->kind != ROW_SWITCH ? LIFT : PLATTER, 255);
        if (row->kind == ROW_ACTION) {
            text(f, &font_headline, row->label, C, cy + 10, WHITE);
            gfx_pop(f);
            if (live) {
                add_hit(s, x, y, w, LIST_H, row->id);
            }
            continue;
        }
        icon(f, row->symbol, x + 38, cy, false, row->symbol_color, 255);
        float right = row->kind == ROW_SWITCH ? 120 : 30;
        bool check = !strcmp(row->value, "check");
        if (row->kind == ROW_ITEM && row->value[0] && row->temperature) {
            float vw = gfx_text_width(&font_label, row->value, 1) + 12;
            degrees(f, &font_label, atoi(row->value), x + w - 30 - vw / 2, cy + 9, SOFT);
            right += vw + 12;
        } else if (row->kind == ROW_ITEM && row->value[0] && !check && !row->under) {
            float vw = gfx_text_width(&font_label, row->value, 1);
            gfx_text(f, &font_label, row->value, x + w - 30, cy + 9, GFX_RIGHT, 1, SOFT, 255);
            right += vw + 12;
        } else if (check) {
            icon(f, ICON_CHECK, x + w - 44, cy, false, WHITE, 255);
            right += 40;
        }
        float room = w - 66 - right;
        gfx_color_t ink = row->usable ? WHITE : SOFT;
        if ((row->kind == ROW_SWITCH || row->under) && row->value[0]) {
            /* A light's state sits under its name, so the name keeps the width. */
            fitted_name(f, &font_body, row->label, x + 66, cy - 3, room, ink);
            left_text(f, &font_caption, row->value, x + 66, cy + 28, SOFT);
        } else if (gfx_text_width(&font_body, row->label, 1) <= room) {
            /* One face for every name, so a long one reads as the same kind of row. */
            fitted(f, &font_body, row->label, x + 66, cy + 10, room, ink);
        } else {
            two_lines(f, &font_body, row->label, x + 66, cy - 4, room, 30, ink);    /* two lines before a cut */
        }
        if (row->kind == ROW_SWITCH) {
            toggle_switch(f, x + w - 104, cy - 23, row->on, row->usable);
        }
        gfx_pop(f);
        if (live && row->id) {
            if (row->kind == ROW_SWITCH && row->switch_id != row->id) {
                add_hit(s, x, y, w - 120, LIST_H, row->id);                             /* the light */
                add_hit(s, x + w - 120, y, 120, LIST_H, row->switch_id);                /* its switch */
            } else {
                add_hit(s, x, y, w, LIST_H, row->id);
            }
        }
    }
}

/* One light: the rim sets its brightness, a tap in the middle switches it. */
static void light_detail(shell_t *s, gfx_frame_t *f, bool live)
{
    const world_home_t *h = &s->world.home;
    int i = s->shown_light;
    if (i < 0 || i >= h->lights) {
        text(f, &font_body, "That light is gone", C, C, SOFT);
        return;
    }
    const __typeof__(h->light[0]) *l = &h->light[i];
    bool dims = l->brightness >= 0;
    int level = s->light_level >= 0 ? (int)lroundf(s->light_level) : l->on ? (dims ? l->brightness : 100) : 0;
    text(f, &font_label, without_room(l->name, l->room), C, 150, SOFT);
    gfx_color_t c = l->on ? WHITE : SOFT;
    if (!l->reachable) {
        text(f, &font_title, "No response", C, 252, SOFT);
        return;
    }
    char v[8];
    snprintf(v, sizeof(v), "%d%%", level);
    text(f, l->on && dims ? &font_figure : &font_title, !l->on ? "Off" : dims ? v : "On", C, l->on && dims ? 270 : 252, c);
    text(f, &font_label, l->room, C, 326, SOFT);
    glass_button(s, f, C - 84, 356, 168, 60, HIT_LIGHT_POWER, l->on ? "Turn Off" : "Turn On", NULL, live);
}

static void big_glyph_button(shell_t *s, gfx_frame_t *f, float cx, float cy, int id, const char *symbol, bool live)
{
    float r = 48;
    gfx_push(f, cx, cy, pressed_scale(s, id), 0, 0, 255);
    gfx_glass(f, cx - r, cy - r, 2 * r, 2 * r, r, GLASS, s->pressed_id == id ? 190 : 140);
    gfx_push(f, cx, cy, 0.75f, 0, 0, 255);
    icon(f, symbol, cx, cy, true, WHITE, 255);
    gfx_pop(f);
    gfx_pop(f);
    if (live) {
        add_hit(s, cx - r, cy - r, 2 * r, 2 * r, id);
    }
}

static void timer_detail(shell_t *s, gfx_frame_t *f, bool live)
{
    bool on = s->timer_left > 0;
    if (on) {
        char v[40], of[40];
        remaining_text(s->timer_left, v, sizeof(v));
        length_text(s->timer_length, of, sizeof(of));
        if (s->timer_left > 3599) {
            gfx_text(f, &font_figure, v, C, 224, GFX_CENTER, 0.74f, WHITE, 255);
        } else {
            text(f, &font_figure, v, C, 230, WHITE);
        }
        text(f, &font_body, s->timer_running ? of : "Paused", C, 284, s->timer_running ? SOFT : MINT);
        big_glyph_button(s, f, C - 66, 364, HIT_TIMER_END, ICON_XMARK, live);
        big_glyph_button(s, f, C + 66, 364, HIT_TIMER_TOGGLE, s->timer_running ? ICON_PAUSE : ICON_PLAY, live);
    } else {
        /* The rim is the dial: turn it to set the minutes. */
        int minutes = (int)lroundf(s->dial);
        char v[12];
        snprintf(v, sizeof(v), "%d", minutes);
        text(f, &font_figure, v, C, 218, WHITE);
        text(f, &font_body, minutes == 1 ? "minute" : "minutes", C, 266, SOFT);
        text(f, &font_caption, "Turn the rim", C, 106, SOFT);
        glass_button(s, f, C - 100, 304, 200, 84, HIT_TIMER_START, "Start", NULL, live);
    }
}

static void weather_detail(const shell_t *s, gfx_frame_t *f)
{
    const world_weather_t *w = &s->world.weather;
    if (!w->available) {
        icon(f, ICON_SUN, C, 150, true, SOFT, 255);
        text(f, &font_title, "Weather", C, 250, WHITE);
        text(f, &font_caption, "No forecast yet", C, 296, SOFT);
        return;
    }
    sky_at(f, w->sky, w->day, C, 82, true);
    degrees(f, &font_figure, w->temperature, C, 206, w->stale ? SOFT : WHITE);
    text(f, &font_body, w->stale ? "Out of date" : w->label, C, 246, WHITE);
    gfx_text(f, &font_label, "H", C - 82, 280, GFX_LEFT, 1, SOFT, 255);
    degrees(f, &font_label, w->high, C - 36, 280, SOFT);
    gfx_text(f, &font_label, "L", C + 16, 280, GFX_LEFT, 1, SOFT, 255);
    degrees(f, &font_label, w->low, C + 58, 280, SOFT);
    for (int i = 0; i < w->hours; i++) {
        float x = C + (i - (w->hours - 1) / 2.0f) * 78.0f;
        time_t at = (time_t)(w->hour[i].at + s->utc_offset);
        struct tm tm;
        gmtime_r(&at, &tm);
        char hour[16];
        snprintf(hour, sizeof(hour), "%d%s", tm.tm_hour % 12 ? tm.tm_hour % 12 : 12, tm.tm_hour < 12 ? "AM" : "PM");
        text(f, &font_caption, hour, x, 326, SOFT);
        sky_at(f, w->hour[i].sky, w->hour[i].day, x, 354, false);
        degrees(f, &font_label, w->hour[i].temperature, x, 400, WHITE);
    }
}

/* ---- Now Playing ----------------------------------------------------------- */

static int volume_shown(const shell_t *s)
{
    return s->volume >= 0 ? (int)lroundf(s->volume) : s->world.music.volume;
}

/* What is playing, three controls, and the rim turns the Mac's volume. */
static void music_detail(shell_t *s, gfx_frame_t *f, bool live)
{
    const world_music_t *m = &s->world.music;
    if (!m->shown) {
        icon(f, ICON_MUSIC_NOTE, C, 170, true, SOFT, 255);
        text(f, &font_title, "Not playing", C, 270, WHITE);
        return;
    }
    int lines = wrapped(NULL, &font_title, m->title, 0, 320, 44, 2, WHITE, NULL);
    float top = lines > 1 ? 124 : 150;
    wrapped(f, &font_title, m->title, top, 320, 44, 2, WHITE, NULL);
    wrapped(f, &font_body, m->artist, top + (lines - 1) * 44 + 40, 330, 34, 1, SOFT, NULL);
    glass_button(s, f, C - 160, 266, 84, 84, HIT_MUSIC_BACK, NULL, ICON_BACKWARD, live);
    big_glyph_button(s, f, C, 308, HIT_MUSIC_PLAY, m->playing ? ICON_PAUSE : ICON_PLAY, live);
    glass_button(s, f, C + 76, 266, 84, 84, HIT_MUSIC_NEXT, NULL, ICON_FORWARD, live);
    char v[24];
    snprintf(v, sizeof(v), "%d%%", volume_shown(s));
    gfx_push(f, C - 34, 402, 0.8f, 0, 0, 255);
    icon(f, ICON_SPEAKER, C - 34, 402, false, SOFT, 255);
    gfx_pop(f);
    gfx_text(f, &font_caption, v, C - 10, 411, GFX_LEFT, 1, SOFT, 255);
}

/* ---- voice ------------------------------------------------------------------- */


/* "Wednesday" as "Wed"; Today, Tomorrow, Inbox and dates as they are. */
static void short_day(char *out, size_t n, const char *name)
{
    size_t len = strlen(name);
    bool weekday = len > 5 && !strcmp(name + len - 3, "day");
    const char *clock = strchr(name, ':');
    if (clock) {                /* "Dec 30 9:45 AM": just 9:45, the rest is said beside it */
        while (clock > name && clock[-1] != ' ') {
            clock--;
        }
        snprintf(out, n, "%.*s", (int)strcspn(clock, " "), clock);
        return;
    }
    snprintf(out, n, "%.*s", weekday ? 3 : (int)n - 1, name);
}

/* The answer's own screen, or its words. */
static void todo_card(shell_t *s, gfx_frame_t *f, bool live)
{
    const world_todo_t *d = &s->world.voice.todo;
    text(f, &font_label, s->todo_undone ? "Forgotten" : d->list, C, 128, SOFT);
    int stop = (int)clampf(s->todo_stop, 0, WORLD_STOPS - 1);
    float w = gfx_text_width(&font_title, d->title, 1);
    int lines = w < 330 ? 1 : w < 620 ? 2 : 3;
    wrapped(f, &font_title, d->title, 230 - (lines - 1) * 23, 344, 46, 3, s->todo_undone ? DIM : WHITE, NULL);
    if (s->todo_undone) {
        return;
    }
    /* The day, with the ones the rim would turn to on either side: each a tap.
     * A weekday beside it is short, so any week fits the glass. */
    const char *day = d->stop_name[stop];
    const float row = 324;
    float dw = gfx_text_width(&font_label, day, 1) / 2 + 20;
    text(f, &font_label, day, C, row, WHITE);
    if (stop > 0) {
        char before[17];
        short_day(before, sizeof(before), d->stop_name[stop - 1]);
        gfx_text(f, &font_caption, before, C - dw, row, GFX_RIGHT, 1, SOFT, 255);
        if (live) {
            float bw = gfx_text_width(&font_caption, before, 1);
            add_hit(s, C - dw - bw - 16, row - 40, bw + 32, 60, HIT_TODO_EARLIER);
        }
    }
    if (stop + 1 < d->stops) {
        char after[17];
        short_day(after, sizeof(after), d->stop_name[stop + 1]);
        gfx_text(f, &font_caption, after, C + dw, row, GFX_LEFT, 1, SOFT, 255);
        if (live) {
            add_hit(s, C + dw - 16, row - 40, gfx_text_width(&font_caption, after, 1) + 32, 60, HIT_TODO_LATER);
        }
    }
    glass_button(s, f, C - 66, 356, 132, 60, HIT_TODO_UNDO, "Undo", NULL, live);
}

/* Talking: hold, speak, let go; what comes back is one thing. */
static void voice_screen(shell_t *s, gfx_frame_t *f, bool live)
{
    const world_voice_t *v = &s->world.voice;
    switch (v->state) {
    case VOICE_LISTENING:
        text(f, &font_title, "Listening", C, 246, WHITE);
        break;
    case VOICE_WORKING:
        if (v->text[0]) {
            wrapped(f, &font_title, v->text, 216, 340, 46, 3, WHITE, NULL);
        }
        break;
    case VOICE_REPLY: {
        if (v->kind == REPLY_TODO) {
            todo_card(s, f, live);
            break;
        }
        bool big = gfx_text_width(&font_title, v->reply, 1) < 340 * 2.7f;
        const gfx_font_t *font = big ? &font_title : &font_body;
        float width = big ? 344 : 360, leading = big ? 46 : 35;
        int most = big ? 3 : 7;
        int lines = (int)ceilf(gfx_text_width(font, v->reply, 1) * 1.15f / width);
        lines = lines < 1 ? 1 : lines > most ? most : lines;
        float block = lines * leading + (v->text[0] ? 56 : 0), top = C - block / 2 + leading * 0.7f;
        if (v->text[0]) {
            wrapped(f, &font_caption, v->text, top, 300, 26, 1, SOFT, NULL);
            top += 56;
        }
        wrapped(f, font, v->reply, top, width, leading, most, WHITE, NULL);
        if (live) {
            add_hit(s, 0, 0, GFX_SIZE, GFX_SIZE, HIT_REPLY);
        }
        break;
    }
    case VOICE_FAILED:
        wrapped(f, &font_title, v->text, 246 - (wrapped(NULL, &font_title, v->text, 0, 340, 46, 3, WHITE, NULL) - 1) * 23,
                340, 46, 3, WHITE, NULL);
        if (live) {
            add_hit(s, 0, 0, GFX_SIZE, GFX_SIZE, HIT_REPLY);
        }
        break;
    default:
        break;
    }
}

/* ---- games ------------------------------------------------------------------- */

/* Every way out of a round: what it reached counts, finished or not. */
static void leave_game(shell_t *s)
{
    if (s->playing && s->game->score > s->best[s->game->id]) {
        s->best[s->game->id] = s->game->score;
        s->best_changed = true;
    }
    s->playing = false;
}

static void start_game(shell_t *s, game_id_t id)
{
    leave_game(s);
    /* A new seed each round, so no two climbs are alike. */
    game_past_t past = { .best = s->best[id], .day = today_number(s), .daily = vault_waiting(s) };
    game_start(s->game, id, (uint32_t)s->clock * 2654435761u + ++s->rounds * 40503u, &past);
    s->playing = true;
    s->paused = s->new_best = s->landed = false;
}

static void game_screen(shell_t *s, gfx_frame_t *f)
{
    const game_t *g = s->game;
    float in = g->over ? fminf(1, fmaxf(0, g->over_for - 0.7f) * 4) : 0;
    /* Once the score covers the game, drawing it underneath is waste. */
    if (in < 1) {
        gfx_push(f, C, C, 0.94f + 0.06f * fminf(1, g->time * 5), 0, 0, (uint8_t)(255 * fminf(1, 0.2f + g->time * 5)));
        game_draw(g, f);
        gfx_pop(f);
    }
    if (s->paused) {
        gfx_circle(f, C, C, C, BLACK, 255);
        text(f, &font_headline, game_name(g->id), C, 150, game_color(g->id));
        text(f, &font_title, "Paused", C, 222, WHITE);
        glass_button(s, f, C - 150, 306, 140, 72, HIT_GAMES, "End", NULL, true);
        glass_button(s, f, C + 10, 306, 140, 72, HIT_PAUSED, "Resume", NULL, true);
        return;
    }
    if (!g->over || g->over_for < 0.7f) {
        return;
    }
    gfx_circle(f, C, C, C, BLACK, (uint8_t)(255 * in));
    gfx_push(f, C, C, 0.92f + 0.08f * in, 0, 0, (uint8_t)(255 * in));
    char v[24];
    text(f, &font_headline, game_name(g->id), C, 96, game_color(g->id));
    snprintf(v, sizeof(v), "%d", g->score);
    text(f, &font_figure, v, C, 204, WHITE);
    const char *medal;
    int goal = game_goal(g->id, s->best[g->id], &medal);
    if (s->new_best) {
        text(f, &font_headline, "New best", C, 252, YELLOW);
    } else if (s->best[g->id]) {
        snprintf(v, sizeof(v), "Best %d", s->best[g->id]);
        text(f, &font_body, v, C, 252, SOFT);
    }
    /* Always something to go back for. */
    if (goal) {
        snprintf(v, sizeof(v), "%s at %d", medal, goal);
    } else {
        snprintf(v, sizeof(v), "Gold");
    }
    text(f, &font_label, v, C, 284, goal ? WHITE : GOLD);
    /* Again is one tap, and so is going back. */
    bool ready = in >= 1;
    glass_button(s, f, C - 150, 306, 140, 72, HIT_GAMES, "Done", NULL, ready);
    glass_button(s, f, C + 10, 306, 140, 72, HIT_AGAIN, "Again", NULL, ready);
    gfx_pop(f);
}

static void detail(shell_t *s, gfx_frame_t *f, bool live)
{
    switch (s->showing) {
    case DETAIL_AGENT:
        agent_detail(s, f, live);
        break;
    case DETAIL_HOME:
        list_screen(s, f, live, room_now(s)[0] ? room_now(s) : "Lights");
        break;
    case DETAIL_ROOMS:
        list_screen(s, f, live, "Rooms");
        break;
    case DETAIL_SCENES:
        list_screen(s, f, live, "Scenes");
        break;
    case DETAIL_MORE:
        list_screen(s, f, live, "Today");
        break;
    case DETAIL_PLAY:
        list_screen(s, f, live, "Play");
        break;
    case DETAIL_LIGHT:
        light_detail(s, f, live);
        break;
    case DETAIL_TIMER:
        timer_detail(s, f, live);
        break;
    case DETAIL_WEATHER:
        weather_detail(s, f);
        break;
    case DETAIL_MUSIC:
        music_detail(s, f, live);
        break;
    default:
        break;
    }
}

/* ---- the question ----------------------------------------------------------- */

/* Centred lines broken between words (long words break), at most max_lines,
 * the last ending in "..." if text remains. Returns the lines drawn. */
static int wrap_at(gfx_frame_t *f, const gfx_font_t *font, const char *s, float top, float width, float leading,
                   int max_lines, gfx_color_t c, bool *cut)
{
    const char *p = s;
    int n = 0;
    while (*p && n < max_lines) {
        char line[96];
        size_t fit = 0, i = 0;
        while (p[i] && i < sizeof(line) - 4) {
            i++;
            if (p[i] && p[i] != ' ' && p[i] != '\n') {
                continue;
            }
            memcpy(line, p, i);
            line[i] = 0;
            if (gfx_text_width(font, line, 1) > width) {
                break;
            }
            fit = i;
            if (!p[i] || p[i] == '\n') {
                break;
            }
        }
        if (!fit) {     /* one word wider than the line: break inside it */
            while (p[fit] && fit < sizeof(line) - 4) {
                memcpy(line, p, fit + 1);
                line[fit + 1] = 0;
                if (gfx_text_width(font, line, 1) > width) {
                    break;
                }
                fit++;
            }
            fit = fit ? fit : 1;
        }
        memcpy(line, p, fit);
        line[fit] = 0;
        p += fit;
        while (*p == ' ' || *p == '\n') {
            p++;
        }
        if (*p && n == max_lines - 1) {
            if (cut) {
                *cut = true;
            }
            size_t len = strlen(line);
            do {
                memcpy(line + len, "...", 4);
            } while (len > 1 && gfx_text_width(font, line, 1) > width && --len);
        }
        if (f) {
            text(f, font, line, C, top + n * leading, c);
        }
        n++;
    }
    return n;
}

/* Centred lines, the last one not left with a single word: the narrowest
 * width that takes no more lines than the full one. */
static int wrapped(gfx_frame_t *f, const gfx_font_t *font, const char *s, float top, float width, float leading,
                   int max_lines, gfx_color_t c, bool *cut)
{
    bool over = false;
    int lines = wrap_at(NULL, font, s, top, width, leading, max_lines, c, &over);
    if (lines > 1 && lines <= 3 && !over) {
        for (float w = width - 16; w > width * 0.5f; w -= 16) {
            over = false;
            if (wrap_at(NULL, font, s, top, w, leading, lines, c, &over) > lines || over) {
                break;
            }
            width = w;
        }
    }
    return wrap_at(f, font, s, top, width, leading, max_lines, c, cut);
}

/* A choice; the label steps down a size rather than spill out. */
static void choice(shell_t *s, gfx_frame_t *f, float x, float y, float w, float h, int id, const char *label,
                   bool live)
{
    const gfx_font_t *font = !s->small_choices && gfx_text_width(&font_headline, label, 1) <= w - 28 ? &font_headline
                             : gfx_text_width(&font_label, label, 1) <= w - 28                      ? &font_label
                                                                                                     : &font_caption;
    gfx_push(f, x + w / 2, y + h / 2, pressed_scale(s, id), 0, 0, 255);
    gfx_glass(f, x, y, w, h, h / 2, GLASS, s->pressed_id == id ? 190 : 140);
    text(f, font, label, x + w / 2, y + h / 2 + (font == &font_headline ? 10 : 8), WHITE);
    gfx_pop(f);
    if (live) {
        add_hit(s, x, y, w, h, id);
    }
}

/* A command on a plate, left-aligned as code is read. Returns its lines. */
static int plate(gfx_frame_t *f, const char *s, float top, bool *cut)
{
    char lines[4][64];
    int n = 0;
    const char *p = s;
    while (*p && n < 4) {
        size_t fit = 0, i = 0;
        char line[64];
        while (p[i] && p[i] != '\n' && i < sizeof(line) - 4) {
            i++;
            memcpy(line, p, i);
            line[i] = 0;
            if (gfx_text_width(&font_caption, line, 1) > 352) {
                break;
            }
            fit = i;
        }
        /* Break after a space when there is one; a long word breaks anywhere. */
        size_t end = fit;
        if (p[fit] && p[fit] != '\n' && p[fit] != ' ') {
            while (end && p[end - 1] != ' ') {
                end--;
            }
            end = end ? end : fit;
        }
        if (!end) {
            break;
        }
        snprintf(lines[n++], sizeof(lines[0]), "%.*s", (int)end, p);
        p += end;
        while (*p == ' ' || *p == '\n') {
            p++;
        }
    }
    *cut = *p != 0;
    gfx_rrect(f, C - 196, top - 6, 392, n * 27.0f + 18, 20, PLATTER, 255);
    for (int i = 0; i < n; i++) {
        gfx_text(f, &font_caption, lines[i], C - 176, top + 24 + i * 27.0f, GFX_LEFT, 1, WHITE, 255);
    }
    return n;
}

/* Closing without deciding: quieter than a choice, but plainly a button. */
static void dismiss_button(shell_t *s, gfx_frame_t *f, int option, float top, bool live)
{
    if (option < 0) {
        return;
    }
    gfx_push(f, C, top + 24, pressed_scale(s, HIT_OPTION + option), 0, 0, 255);
    gfx_rrect(f, C - 76, top, 152, 48, 24, PLATTER, 255);
    text(f, &font_caption, s->world.card.option[option].label, C, top + 32, SOFT);
    gfx_pop(f);
    if (live) {
        add_hit(s, C - 90, top - 4, 180, 60, HIT_OPTION + option);
    }
}

static void question(shell_t *s, gfx_frame_t *f, bool live)
{
    if (s->answer) {
        bool yes = s->answer > 0;
        float pop = clampf(s->answered_for * 5, 0, 1);
        gfx_push(f, C, C, 0.7f + 0.3f * pop, 0, 0, (uint8_t)(255 * pop));
        gfx_circle(f, C, 204, 62, yes ? GREEN : LIFT, 255);
        gfx_push(f, C, 204, 1.35f, 0, 0, 255);
        icon(f, yes ? ICON_CHECK : ICON_XMARK, C, 204, true, WHITE, 255);
        gfx_pop(f);
        text(f, &font_title, s->answer_label, C, 330, WHITE);
        gfx_pop(f);
        return;
    }
    const world_card_t *q = &s->world.card;
    s->small_choices = false;
    if (!q->pending) {
        text(f, &font_body, "Answered elsewhere", C, C, SOFT);
        return;
    }
    int primary[WORLD_OPTIONS], n = 0, dismiss = -1;
    for (int i = 0; i < q->options; i++) {
        if (q->option[i].dismisses) {
            dismiss = i;
        } else {
            primary[n++] = i;
        }
    }
    bool stacked = n > 2;
    gfx_color_t accent = !strcmp(q->from, "Codex") ? BLUE : !strcmp(q->from, "Dot") ? TEAL : PURPLE;
    float head = stacked ? 52 : 62;
    if (!q->detail[0] && !stacked) {    /* approvals and long choices need the room */
        gfx_circle(f, C, head, 28, accent, 52);
        gfx_push(f, C, head, 0.8f, 0, 0, 255);
        icon(f, !strcmp(q->from, "Codex") ? ICON_TERMINAL : ICON_AGENT, C, head, false, accent, 255);
        gfx_pop(f);
    }
    char who[64];
    snprintf(who, sizeof(who), "%s%s%.32s", q->from, q->project[0] ? ", in " : "", q->project);
    float y = q->detail[0] ? 62 : stacked ? 56 : head + 60;
    text(f, &font_caption, who, C, y, accent);

    /* A grant shows what it covers: title, command, scope. A plain question
     * is its body, large while it is short. */
    bool titled = q->title[0] && strcmp(q->title, q->from) && strcmp(q->title, "ChatGPT Dot") && q->body[0];
    int room = stacked ? 2 : 3;
    if (q->detail[0]) {
        y += 44;
        /* An approval: as much of what it covers as the glass holds. */
        const char *asks = !strcmp(q->title, "Approve Bash") ? "Run a command?"
                           : !strcmp(q->title, "Approve Edit") || !strcmp(q->title, "Approve Write") ||
                                   !strcmp(q->title, "Approve MultiEdit") ? "Change a file?" : q->title;
        wrapped(f, &font_headline, asks, 96, 360, 36, 1, WHITE, NULL);
        bool cut = false;
        int lines = plate(f, q->detail, 138, &cut);
        float below = 138 + lines * 27.0f + 40;
        if (cut) {
            text(f, &font_caption, "Rest on your Mac", C, below, YELLOW);
            below += 28;
        }
        /* The hub's sentence for it, said plainly; any other scope is shown as it came. */
        const char *scope = !strcmp(q->body, "Allow this request and subsequent operations in the current turn?")
                                ? "Also covers the rest of this turn." : q->body;
        wrapped(f, &font_caption, scope, below, 380, 27, below > 260 ? 1 : 2, SOFT, NULL);
    } else if (titled) {
        y += 44;
        wrapped(f, &font_headline, q->title, y, 370, 36, 1, WHITE, NULL);
        wrapped(f, &font_caption, q->body, y + 34, 380, 28, room, SOFT, NULL);
    } else {
        const char *ask = q->body[0] ? q->body : q->title;
        bool big = gfx_text_width(&font_title, ask, 1) < 370 * 2.6f;
        y += big ? 54 : 44;
        wrapped(f, big ? &font_title : &font_body, ask, y, big ? 380 : 390, big ? 48 : 34, big ? room : room + 1,
                WHITE, NULL);
    }

    if (!n && dismiss < 0) {
        /* Only a typed reply would answer it. */
        text(f, &font_caption, "Answer on your Mac", C, 330, SOFT);
        choice(s, f, C - 80, 348, 160, 66, HIT_CLOSE, "Close", live);
        return;
    }
    if (!n) {
        choice(s, f, C - 110, 318, 220, 76, HIT_OPTION + dismiss, q->option[dismiss].label, live);
        return;
    }
    if (stacked) {
        for (int k = 0; k < n && k < 3; k++) {
            choice(s, f, C - 130, 146 + k * 84.0f, 260, 64, HIT_OPTION + primary[k], q->option[primary[k]].label, live);
        }
        dismiss_button(s, f, dismiss, 392, live);
        return;
    }
    /* What refuses sits left, what accepts sits right; neither is tinted. */
    if (n == 2 && q->option[primary[1]].refuses && !q->option[primary[0]].refuses) {
        int t = primary[0];
        primary[0] = primary[1];
        primary[1] = t;
    }
    float by = q->detail[0] ? 322 : dismiss >= 0 ? 300 : 316, bh = 72;
    for (int k = 0; k < n; k++) {
        s->small_choices |= gfx_text_width(&font_headline, q->option[primary[k]].label, 1) > (n == 1 ? 192 : 112);
    }
    /* Two share the width: 140 each, or more for the longer label. */
    float w0 = 220, w1 = 0;
    if (n == 2) {
        const gfx_font_t *font = s->small_choices ? &font_label : &font_headline;
        w0 = clampf(gfx_text_width(font, q->option[primary[0]].label, 1) + 44, s->small_choices ? 104 : 140, 194);
        w1 = clampf(gfx_text_width(font, q->option[primary[1]].label, 1) + 44, s->small_choices ? 104 : 140, 194);
    }
    float bx = C - (w0 + (n == 2 ? 20 + w1 : 0)) / 2;
    for (int k = 0; k < n; k++) {
        choice(s, f, bx, by, k ? w1 : w0, bh, HIT_OPTION + primary[k], q->option[primary[k]].label, live);
        bx += w0 + 20;
    }
    dismiss_button(s, f, dismiss, 398, live);
}

/* The timer has ended: nothing else until someone says so. */
static void alarm_screen(shell_t *s, gfx_frame_t *f)
{
    icon(f, ICON_TIMER, C, 128, true, MINT, 255);
    text(f, &font_title, "Time's up", C, 226, WHITE);
    char of[24];
    length_text(s->timer_length, of, sizeof(of));
    text(f, &font_body, of, C, 270, SOFT);
    glass_button(s, f, C - 150, 300, 140, 72, HIT_RING_STOP, "Stop", NULL, true);
    glass_button(s, f, C + 10, 300, 140, 72, HIT_RING_AGAIN, "Repeat", NULL, true);
}

/* ---- navigation ---------------------------------------------------------------- */

/*
 * One stack of screens below home, at most two deep. A screen grows from the
 * control that opened it; Back takes exactly one step; the big button goes
 * home. Each level keeps its list position for coming back.
 */
static void push(shell_t *s, detail_t which, int id)
{
    s->origin_x = s->origin_y = C;
    for (int i = 0; i < s->hit_count; i++) {
        if (s->hits[i].id == id) {
            s->origin_x = s->hits[i].x + s->hits[i].w / 2;
            s->origin_y = s->hits[i].y + s->hits[i].h / 2;
        }
    }
    if (s->depth == SHELL_DEPTH) {
        return;         /* the map goes no deeper */
    }
    if (s->depth) {
        s->list_at[s->depth - 1] = s->list.x;
        s->detail.x = 0.55f;        /* the next level grows over this one */
    }
    s->nav[s->depth++] = which;
    s->showing = which;
    spring_set(&s->list, 0);
    s->list_moved_for = 10;
    s->detail.to = 1;
}

static void pop(shell_t *s)
{
    if (s->depth > 1) {
        s->depth--;
        s->showing = s->nav[s->depth - 1];
        spring_set(&s->list, s->list_at[s->depth - 1]);
        spring_set(&s->detail, 1);      /* the level below was already there */
    } else if (s->depth == 1) {
        s->depth = 0;
        s->detail.to = 0;           /* showing stays until it has gone */
    }
}

static void go_home(shell_t *s)
{
    s->depth = 0;
    s->detail.to = 0;
}

static void open_sheet(shell_t *s)
{
    s->sheet_dragged = false;
    s->sheet_open = true;
    s->sheet.to = 1;
    s->answer = 0;
}

static void close_sheet(shell_t *s)
{
    s->sheet_open = false;
    s->sheet.to = 0;
}

static void switch_light(shell_t *s, int l)
{
    world_home_t *h = &s->world.home;
    if (l >= 0 && l < h->lights && h->available && h->light[l].reachable) {
        h->light[l].on = !h->light[l].on;      /* at once; the hub confirms or undoes */
        s->knob[l].to = h->light[l].on;
        if (s->on_switch) {
            s->on_switch(s->answer_ctx, h->light[l].id, h->light[l].on);
        }
    }
}

static void activate(shell_t *s, int id)
{
    if (id == HIT_RING_STOP) {
        s->ringing = false;
    } else if (id == HIT_RING_AGAIN) {
        s->ringing = false;
        s->timer_left = s->timer_length;
        s->timer_running = true;
    } else if (id == HIT_ASK_PILL || id == HIT_REVIEW) {
        open_sheet(s);
    } else if (id == HIT_CLOSE) {
        close_sheet(s);
    } else if (id >= HIT_OPTION && id < HIT_OPTION + WORLD_OPTIONS && !s->answer && s->world.card.pending) {
        world_card_t *q = &s->world.card;
        int i = id - HIT_OPTION;
        if (i >= q->options) {
            return;
        }
        s->answer = q->option[i].refuses || q->option[i].dismisses ? -1 : 1;
        s->answered_for = 0;
        /* Say what was chosen, in the past tense where it reads well. */
        const char *label = q->option[i].label;
        snprintf(s->answer_label, sizeof(s->answer_label), "%s",
                 !strncmp(label, "Allow", 5) ? "Allowed" : !strcmp(label, "Deny") ? "Denied"
                 : q->option[i].dismisses ? "Dismissed" : label);
        q->pending = false;
        if (s->on_answer) {
            s->on_answer(s->answer_ctx, q->id, q->option[i].id);
        }
    } else if (id == HIT_ROOM_NAME) {
        push(s, DETAIL_ROOMS, id);
    } else if (id == HIT_MORE) {
        push(s, DETAIL_MORE, id);
    } else if (id == HIT_JOB) {
        s->job_seen = s->world.job.count;
        const world_session_t *a = session_of(s, s->world.job.session);
        if (a) {
            snprintf(s->shown_session, sizeof(s->shown_session), "%s", a->id);
            push(s, DETAIL_AGENT, id);
        } else {
            push(s, DETAIL_MORE, id);   /* the session has gone: the others are in More */
        }
    } else if (id == HIT_ROOM_POWER) {
        push(s, DETAIL_HOME, id);           /* every light in the room, by name */
    } else if (id == HIT_TIMER_CHIP || id == HIT_MORE_TIMER) {
        push(s, DETAIL_TIMER, id);
    } else if (id == HIT_MORE_WEATHER) {
        push(s, DETAIL_WEATHER, id);
    } else if (id == HIT_MORE_MUSIC) {
        push(s, DETAIL_MUSIC, id);
    } else if (id >= HIT_SESSION && id < HIT_SESSION + WORLD_SESSIONS) {
        int i = id - HIT_SESSION;
        if (i < s->world.sessions) {
            snprintf(s->shown_session, sizeof(s->shown_session), "%s", s->world.session[i].id);
            push(s, DETAIL_AGENT, id);
        }
    } else if (id == HIT_PLAY) {
        push(s, DETAIL_PLAY, id);
    } else if (id == HIT_SCENES) {
        push(s, DETAIL_SCENES, id);
    } else if (id >= HIT_LIGHT && id < HIT_LIGHT + WORLD_LIGHTS) {
        /* By id: the hub may reorder or drop lights while it shows. */
        s->shown_light = id - HIT_LIGHT;
        snprintf(s->shown_light_id, sizeof(s->shown_light_id), "%s", s->world.home.light[s->shown_light].id);
        s->light_level = -1;
        push(s, DETAIL_LIGHT, id);
    } else if (id >= HIT_TOGGLE && id < HIT_TOGGLE + WORLD_LIGHTS) {
        switch_light(s, id - HIT_TOGGLE);
    } else if (id == HIT_LIGHT_POWER) {
        switch_light(s, s->shown_light);
    } else if (id == HIT_ALL) {
        /* All off, or on as they were. */
        bool on = lights_on(s) > 0;
        for (int i = 0; i < s->world.home.lights; i++) {
            if (s->world.home.light[i].reachable) {
                s->world.home.light[i].on = !on;
                s->knob[i].to = !on;
            }
        }
        if (s->on_room) {
            s->on_room(s->answer_ctx, SHELL_ROOM_LEVEL, on ? 0 : -1, "");
        }
    } else if (id >= HIT_SCENE && id < HIT_SCENE + WORLD_SCENES) {
        int i = id - HIT_SCENE;
        if (i < s->world.home.scenes && s->on_room) {
            s->on_room(s->answer_ctx, SHELL_ROOM_SCENE, 0, s->world.home.scene[i].id);
            snprintf(s->ran, sizeof(s->ran), "Starting %.23s", s->world.home.scene[i].name);
            s->ran_for = 0;
        }
        go_home(s);     /* a scene is about the house: see it on the room */
    } else if (id >= HIT_ROOM && id < HIT_ROOM + WORLD_ROOMS) {
        int i = id - HIT_ROOM;
        if (i < s->world.room.rooms) {
            if (i != s->world.room.current) {
                if (s->on_room) {
                    s->on_room(s->answer_ctx, SHELL_ROOM_PICK, 0, s->world.room.room[i].id);
                }
                /* Its lights come with the hub's answer: until then, nothing stale to turn. */
                s->room_wait = i;
                s->room_wait_at = s->clock;
                s->world.room.current = i;
            }
            go_home(s);
        }
    } else if (id >= HIT_GAME && id < HIT_GAME + GAME_COUNT) {
        start_game(s, (game_id_t)(id - HIT_GAME));
    } else if (id == HIT_AGAIN) {
        start_game(s, s->game->id);
    } else if (id == HIT_PAUSED) {
        s->paused = false;
    } else if (id == HIT_GAMES) {
        leave_game(s);          /* back to Play, where it started */
    } else if (id == HIT_MUSIC_BACK || id == HIT_MUSIC_PLAY || id == HIT_MUSIC_NEXT) {
        if (s->on_music) {
            s->on_music(s->answer_ctx, id == HIT_MUSIC_PLAY ? "playpause" : id == HIT_MUSIC_NEXT ? "next" : "previous",
                        0);
        }
        if (id == HIT_MUSIC_PLAY) {
            s->world.music.playing = !s->world.music.playing;   /* the snapshot follows */
        }
    } else if (id == HIT_TIMER_TOGGLE) {
        s->timer_running = !s->timer_running;
    } else if (id == HIT_TIMER_END) {
        s->timer_left = 0;
        s->timer_running = false;
    } else if (id == HIT_TIMER_START) {
        s->timer_length = lroundf(s->dial) * 60.0;
        s->timer_left = s->timer_length;
        s->timer_running = true;
    } else if (id == HIT_NOTICE) {
        s->notice_seen = s->world.notice_count;     /* read */
    } else if (id == HIT_TODO_EARLIER || id == HIT_TODO_LATER) {
        s->todo_stop += id == HIT_TODO_LATER ? 1 : -1;
        s->todo_for = 0;
        if (s->on_todo) {
            s->on_todo(s->answer_ctx, SHELL_TODO_MOVE, s->todo_stop);
        }
    } else if (id == HIT_TODO_UNDO) {
        s->todo_undone = true;
        s->todo_for = 0;
        if (s->on_todo) {
            s->on_todo(s->answer_ctx, SHELL_TODO_UNDO, s->todo_stop);
        }
    } else if (id == HIT_REPLY) {
        if (s->on_voice) {
            s->on_voice(s->answer_ctx, SHELL_VOICE_CANCEL, "", "");
        }
    }
}

void shell_init(shell_t *s, double clock)
{
    memset(s, 0, sizeof(*s));
    s->tilt = -0.125f;
    s->clock = clock;
    s->battery = -1;
    s->timer_length = 15 * 60;
    s->timer_left = 12 * 60 + 40;
    s->timer_running = true;
    s->dial = 15;
    s->volume = -1;
    s->room_level = -1;
    s->light_level = -1;
    s->room_wait = -1;
    s->lamp_for = s->ran_for = 10;
    s->list_moved_for = 10;
    shell_sample_world(&s->world, clock);
    for (int i = 0; i < s->world.home.lights; i++) {
        spring_set(&s->knob[i], s->world.home.light[i].on);
    }
}

void shell_ask(shell_t *s, const char *from, const char *question_text, const char *project)
{
    /* In place: a world is too big for the stack. */
    world_card_t *card = &s->world.card;
    *card = (world_card_t){ .pending = true, .options = 2 };
    static unsigned n;
    snprintf(card->id, sizeof(card->id), "sample-%u", ++n);
    snprintf(card->from, sizeof(card->from), "%s", from);
    snprintf(card->body, sizeof(card->body), "%s", question_text);
    snprintf(card->project, sizeof(card->project), "%s", project);
    card->option[0] = (__typeof__(card->option[0])){ .id = "deny", .label = "Deny", .refuses = true };
    card->option[1] = (__typeof__(card->option[0])){ .id = "allow", .label = "Allow" };
    open_sheet(s);
}

/* The Orb worked by voice: the screen that results is the answer. */
static void do_act(shell_t *s, act_t act, int value)
{
    static const detail_t SCREENS[SCREEN_COUNT] = { DETAIL_NONE, DETAIL_MORE, DETAIL_WEATHER, DETAIL_TIMER, DETAIL_HOME,
                                                    DETAIL_ROOMS, DETAIL_PLAY };
    detail_t to = DETAIL_TIMER;
    switch (act) {
    case ACT_TIMER_CANCEL:
        s->timer_left = 0;
        s->timer_running = s->ringing = false;
        to = DETAIL_NONE;
        break;
    case ACT_TIMER_PAUSE:
        s->timer_running = false;
        break;
    case ACT_TIMER_RESUME:
        s->timer_running = s->timer_left > 0;
        break;
    case ACT_TIMER_ADD:
        /* With none running, the time asked for is the timer. */
        s->timer_length = s->timer_left > 0 ? s->timer_length + value : value;
        s->timer_left += value;
        s->timer_running = true;
        s->ringing = false;
        break;
    case ACT_SHOW:
        to = value >= 0 && value < SCREEN_COUNT ? SCREENS[value] : DETAIL_NONE;
        break;
    default:
        return;                 /* the volume is the board's */
    }
    leave_game(s);
    s->depth = to != DETAIL_NONE;
    s->nav[0] = s->showing = to;
    spring_set(&s->list, 0);
    spring_set(&s->detail, s->depth);
}

void shell_world(shell_t *s, const world_t *world)
{
    bool fresh = world->card.pending && (!s->world.card.pending || strcmp(world->card.id, s->world.card.id));
    bool gone = s->world.card.pending && !world->card.pending;
    if (world->timer_count != s->world.timer_count && world->timer_seconds > 0) {
        s->timer_length = world->timer_seconds;
        s->timer_left = world->timer_seconds;
        s->timer_running = true;
        s->ringing = false;
        s->nav[0] = s->showing = DETAIL_TIMER;      /* a timer said is a timer seen */
        s->depth = 1;
        spring_set(&s->detail, 1);
    }
    if (world->voice.state == VOICE_REPLY && world->voice.kind == REPLY_TODO &&
        (s->world.voice.state != VOICE_REPLY || strcmp(s->world.voice.todo.title, world->voice.todo.title))) {
        s->todo_stop = world->voice.todo.stop;
        s->todo_turn = s->todo_for = 0;
        s->todo_undone = false;
    }
    for (int i = 0; i < world->home.lights; i++) {
        /* A knob already showing this light slides; a new row appears set. */
        bool same = i < s->world.home.lights && !strcmp(s->world.home.light[i].id, world->home.light[i].id);
        s->knob[i].to = world->home.light[i].on;
        if (!same) {
            spring_set(&s->knob[i], world->home.light[i].on);
        }
    }
    bool act = world->act_count != s->world.act_count;
    bool play = world->play_count != s->world.play_count && s->game && world->play >= 0 && world->play < GAME_COUNT;
    int waiting_for = s->room_wait;
    s->world = *world;
    if (act) {
        do_act(s, world->act, world->act_value);
    }
    if (play) {
        start_game(s, (game_id_t)world->play);      /* it waits, paused, until the voice screen has gone */
    }
    s->room_hub = world->room.current;
    if (waiting_for >= 0) {
        if (world->room.current == waiting_for) {
            s->room_wait = -1;          /* the hub agrees: its lights are these */
        } else {
            s->world.room.current = waiting_for;
        }
    }
    s->list.to = clampf(s->list.to, 0, list_max(s));
    if (fresh) {
        open_sheet(s);
    } else if (gone && s->sheet_open && !s->answer) {
        close_sheet(s);
    }
}

static void put_away(shell_t *s);

/* BOOT goes back one step; PWR, tapped, goes home. Either first stops what
 * needs stopping: the alarm, a reply, a round, a question. */
void shell_button(shell_t *s, shell_button_t button)
{
    if (s->ringing) {
        s->ringing = false;
        return;
    }
    if (s->world.voice.state != VOICE_OFF) {
        put_away(s);
        if (button == SHELL_BUTTON_FACE) {      /* the clock, whatever was under the reply */
            leave_game(s);
            close_sheet(s);
            go_home(s);
        }
        return;
    }
    if (s->playing && !s->sheet_open) {
        /* Back pauses a running round; back again ends it. */
        if (button == SHELL_BUTTON_BACK && !s->paused && !s->game->over) {
            s->paused = true;
            return;
        }
        leave_game(s);
        if (button == SHELL_BUTTON_BACK) {
            return;
        }
    }
    if (s->sheet_open) {
        close_sheet(s);
        if (button == SHELL_BUTTON_BACK) {
            return;
        }
    }
    if (button == SHELL_BUTTON_BACK) {
        pop(s);
    } else {
        go_home(s);
    }
}

void shell_power(shell_t *s, bool held, bool awake, float dt)
{
    if (held && s->power_held < 0) {
        return;                         /* already used up: wait for the release */
    }
    if (held && s->power_held == 0) {
        s->power_woke = !awake;         /* a press on a dim or dark screen wakes it; held on, it still talks */
    }
    if (held) {
        if (s->power_held == 0 && s->ringing) {
            s->ringing = false;         /* first, the alarm */
            s->power_held = -1;
            return;
        }
        s->power_held += dt;
        voice_state_t v = s->world.voice.state;
        if (!s->talking && s->power_held > 0.35f && s->world.live && !s->world.online && !s->world.waking) {
            /* Never a silent failure: say that nothing was heard. */
            s->world.voice = (world_voice_t){ .state = VOICE_FAILED, .final = true };
            snprintf(s->world.voice.text, sizeof(s->world.voice.text), "Mac offline. Nothing was recorded.");
            s->power_held = -1;
            return;
        }
        if (!s->talking && s->power_held > 0.35f && s->world.room.shown && v != VOICE_LISTENING &&
            v != VOICE_WORKING && s->on_voice) {
            if (v != VOICE_OFF) {
                put_away(s);            /* saying something new lets the last thing go */
            }
            s->on_voice(s->answer_ctx, SHELL_VOICE_START, "assistant", room_now(s));
            s->talking = true;
        }
        if (s->talking && s->power_held > 9) {
            s->on_voice(s->answer_ctx, SHELL_VOICE_STOP, "", "");          /* before the power chip's 10 s cut */
            s->talking = false;
            s->power_held = -1;
        }
        return;
    }
    if (s->talking) {
        s->on_voice(s->answer_ctx, SHELL_VOICE_STOP, "", "");              /* letting go sends it */
        s->talking = false;
    } else if (s->power_held > 0 && s->power_held <= 0.35f && !s->power_woke) {
        shell_button(s, SHELL_BUTTON_FACE);                                /* a tap: home, unless it only woke the screen */
    }
    s->power_held = 0;
}

/* ---- gestures ---------------------------------------------------------------- */

static int hit_at(const shell_t *s, float x, float y)
{
    for (int i = s->hit_count - 1; i >= 0; i--) {
        const hit_t *h = &s->hits[i];
        if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h) {
            return h->id;
        }
    }
    return HIT_NONE;
}

/* What the rim changes on the screen in front: a value, a list, or nothing. */
typedef enum { RIM_NONE, RIM_TODO, RIM_ROOM, RIM_LIGHT, RIM_DIAL, RIM_VOLUME, RIM_LIST } rim_t;

/* The to-do is on screen and can still be moved. */
static bool todo_open(const shell_t *s)
{
    const world_voice_t *v = &s->world.voice;
    return v->state == VOICE_REPLY && v->kind == REPLY_TODO && v->final && !s->todo_undone && !s->ringing;
}

static rim_t rim_target(const shell_t *s)
{
    if (todo_open(s)) {
        return s->world.voice.todo.stops > 1 ? RIM_TODO : RIM_NONE;
    }
    if (s->sheet_open || s->world.voice.state != VOICE_OFF || s->playing || s->ringing) {
        return RIM_NONE;
    }
    if (s->depth == 0) {
        return room_live(s) ? RIM_ROOM : RIM_NONE;
    }
    switch (s->showing) {
    case DETAIL_LIGHT: {
        const world_home_t *h = &s->world.home;
        int i = s->shown_light;
        return i >= 0 && i < h->lights && h->light[i].brightness >= 0 && h->light[i].reachable ? RIM_LIGHT : RIM_NONE;
    }
    case DETAIL_TIMER:
        return s->timer_left <= 0 ? RIM_DIAL : RIM_NONE;
    case DETAIL_MUSIC:
        return s->world.music.shown ? RIM_VOLUME : RIM_NONE;
    default:
        return is_list(s->showing) ? RIM_LIST : RIM_NONE;
    }
}

/* Whatever was said is done with: a to-do goes to its list. */
static void put_away(shell_t *s)
{
    if (todo_open(s) && s->on_todo) {
        s->on_todo(s->answer_ctx, SHELL_TODO_KEEP, s->todo_stop);
    }
    if (s->on_voice) {
        s->on_voice(s->answer_ctx, SHELL_VOICE_CANCEL, "", "");
    }
}

static void begin_drag(shell_t *s, float dx, float dy)
{
    bool horizontal = fabsf(dx) > fabsf(dy);
    float r = hypotf(s->sx - C, s->sy - C);
    /* A drag along the rim turns it like a crown. */
    float radial = r > 0 ? fabsf((s->sx - C) * dx + (s->sy - C) * dy) / (r * hypotf(dx, dy)) : 1;
    bool on_control = s->pressed_id != HIT_NONE && s->depth == 0;    /* home's capsules reach the rim band */
    s->pressed_id = HIT_NONE;
    bool rim_stroke = r > 170 && radial < 0.6f;
    bool away = horizontal ? dx > 0 : dy > 0;   /* down, or right: put it away, on every screen */
    if (rim_stroke && todo_open(s)) {
        s->mode = MODE_CROWN;           /* another day */
        s->todo_turn = 0;
        s->last_angle = atan2f(s->y - C, s->x - C);
    } else if (s->world.voice.state >= VOICE_REVIEW && !s->ringing && away) {
        put_away(s);
        s->mode = MODE_IGNORE;
    } else if (s->world.voice.state != VOICE_OFF || s->ringing) {
        s->mode = MODE_IGNORE;          /* nothing under the voice or the alarm moves */
    } else if (s->sheet_open) {
        s->mode = !horizontal && dy > 0 && !s->answer ? MODE_SHEET : MODE_IGNORE;
        s->sheet_dragged = s->mode == MODE_SHEET;
        s->start_value = s->sheet.x;
        if (horizontal && dx > 0 && !s->answer) {
            close_sheet(s);
        }
    } else if (rim_stroke && on_control) {
        s->mode = MODE_IGNORE;          /* started on a capsule at home: not a turn, not a swipe */
    } else if (s->playing) {
        if (away) {
            shell_button(s, SHELL_BUTTON_BACK);
        }
        s->mode = MODE_IGNORE;
    } else if (rim_stroke) {
        /* A stroke along the rim is the rim, even where it has nothing to change:
         * it is never mistaken for Back or a scroll. */
        s->mode = rim_target(s) != RIM_NONE ? MODE_CROWN : MODE_IGNORE;
        s->turned = 0;
        s->last_angle = atan2f(s->y - C, s->x - C);
    } else if (s->depth > 0 && horizontal && dx > 0) {
        s->mode = MODE_BACK;            /* swipe right: one step back */
        s->start_value = s->detail.x;
    } else if (s->depth > 0 && is_list(s->showing) && !horizontal) {
        if (dy > 0 && s->list.x < 2) {
            pop(s);                     /* pulled down from its top, a list goes away */
            s->mode = MODE_IGNORE;
        } else {
            s->mode = MODE_LIST;
            s->start_value = s->list.x;
        }
    } else if (s->depth > 0 && !horizontal && dy > 0) {
        pop(s);                         /* swipe down: put it away, on every screen */
        s->mode = MODE_IGNORE;
    } else if (home_on_top(s) && !horizontal && dy < 0) {
        s->origin_x = C;
        s->origin_y = GFX_SIZE;
        push(s, DETAIL_MORE, HIT_NONE);    /* swipe up: everything else */
        s->origin_x = C;
        s->origin_y = GFX_SIZE;
        s->mode = MODE_IGNORE;
    } else {
        s->mode = MODE_IGNORE;
    }
}

static void send_volume(shell_t *s)
{
    s->volume_sent = (int)lroundf(s->volume);
    s->volume_at = s->clock;
    if (s->on_music) {
        s->on_music(s->answer_ctx, "volume", s->volume_sent);
    }
}

/* The room's lights follow the rim a few times a second; 0 is off. */
static void send_room_level(shell_t *s)
{
    s->room_level_sent = (int)lroundf(s->room_level);
    s->room_level_at = s->clock;
    world_home_t *h = &s->world.home;
    bool any_on = lights_on(s) > 0;
    for (int i = 0; i < h->lights; i++) {
        if (!h->light[i].reachable || (any_on && !h->light[i].on && s->room_level_sent > 0)) {
            continue;
        }
        h->light[i].on = s->room_level_sent > 0;
        s->knob[i].to = h->light[i].on;
        if (h->light[i].brightness >= 0 && s->room_level_sent > 0) {
            h->light[i].brightness = (int8_t)s->room_level_sent;
        }
    }
    if (s->on_room) {
        s->on_room(s->answer_ctx, SHELL_ROOM_LEVEL, s->room_level_sent, "");
    }
}

/* One light follows the rim a few times a second; 0 is off. */
static void send_light_level(shell_t *s)
{
    world_home_t *h = &s->world.home;
    int i = s->shown_light, level = (int)lroundf(s->light_level);
    if (i < 0 || i >= h->lights) {
        return;
    }
    s->room_level_sent = level;
    s->room_level_at = s->clock;
    h->light[i].on = level > 0;
    s->knob[i].to = level > 0;
    if (level > 0) {
        h->light[i].brightness = (int8_t)level;
    }
    if (s->on_room) {
        s->on_room(s->answer_ctx, SHELL_ROOM_LIGHT, level, h->light[i].id);
    }
}

static void drag(shell_t *s)
{
    float dx = s->x - s->sx, dy = s->y - s->sy;
    switch (s->mode) {
    case MODE_LIST: {
        float v = s->start_value - dy, max = list_max(s);
        v = v < 0 ? -rubber(-v, 160) : v > max ? max + rubber(v - max, 160) : v;
        s->list.x = s->list.to = v;
        s->list.v = 0;
        s->list_moved_for = 0;
        break;
    }
    case MODE_BACK:
        s->detail.x = clampf(s->start_value - dx / GFX_SIZE, 0, 1);
        s->detail.v = 0;
        break;
    case MODE_SHEET:
        s->sheet.x = clampf(s->start_value - fmaxf(dy, 0) / GFX_SIZE, 0, 1);
        s->sheet.v = 0;
        break;
    case MODE_CROWN: {
        float angle = atan2f(s->y - C, s->x - C), turn = angle - s->last_angle;
        turn = turn > TAU / 2 ? turn - TAU : turn < -TAU / 2 ? turn + TAU : turn;
        s->last_angle = angle;
        s->turned += turn;
        /* The arc is the whole range, so a value follows the finger. */
        float step = turn * 100 / (TAU * SLIDER_SPAN);
        switch (rim_target(s)) {
        case RIM_TODO: {
            /* A detent every fifth of a turn or so: the days sit apart on the ring. */
            const world_todo_t *d = &s->world.voice.todo;
            float gap = TAU * SLIDER_SPAN / (d->stops - 1) * 0.6f;
            s->todo_turn += turn;
            s->todo_for = 0;
            int by = s->todo_turn > gap ? 1 : s->todo_turn < -gap ? -1 : 0;
            if (by) {
                s->todo_turn -= by * gap;
                int stop = s->todo_stop + by;
                if (stop >= 0 && stop < d->stops) {
                    s->todo_stop = stop;
                    if (s->on_todo) {
                        s->on_todo(s->answer_ctx, SHELL_TODO_MOVE, stop);
                    }
                }
            }
            break;
        }
        case RIM_ROOM: {
            s->lamp_for = 0;
            float from = s->room_level >= 0 ? s->room_level : room_level_now(s);
            s->room_level = clampf(from + step, 0, 100);
            if (s->clock - s->room_level_at > 0.2 && (int)lroundf(s->room_level) != s->room_level_sent) {
                send_room_level(s);
            }
            break;
        }
        case RIM_LIGHT: {
            const world_home_t *h = &s->world.home;
            int i = s->shown_light;
            float from = s->light_level >= 0 ? s->light_level : h->light[i].on ? h->light[i].brightness : 0;
            s->light_level = clampf(from + step, 0, 100);
            if (s->clock - s->room_level_at > 0.2 && (int)lroundf(s->light_level) != s->room_level_sent) {
                send_light_level(s);
            }
            break;
        }
        case RIM_VOLUME: {
            float from = s->volume >= 0 ? s->volume : s->world.music.volume;
            s->volume = clampf(from + step, 0, 100);
            /* The Mac hears it as it turns, a few times a second. */
            if (s->clock - s->volume_at > 0.2 && (int)lroundf(s->volume) != s->volume_sent) {
                send_volume(s);
            }
            break;
        }
        case RIM_DIAL:
            s->dial = clampf(s->dial + turn * 60 / (TAU * SLIDER_SPAN), 1, 60);
            break;
        case RIM_LIST:
            /* Clockwise is forward wherever the finger is, as it is "more" on every value. */
            s->list.x = s->list.to = clampf(s->list.x + turn * 214, 0, list_max(s));
            s->list.v = 0;
            s->list_moved_for = 0;
            break;
        default:
            break;
        }
        break;
    }
    default:
        break;
    }
}

static void release(shell_t *s)
{
    switch (s->mode) {
    case MODE_PENDING:
        if (s->held < 0.6f && s->pressed_id && hit_at(s, s->x, s->y) == s->pressed_id) {
            activate(s, s->pressed_id);
        }
        break;
    case MODE_LIST:
        s->list.to = clampf(s->list.x - s->vy * 0.18f, 0, list_max(s));
        s->list.v = -s->vy;
        break;
    case MODE_BACK:
        if (s->detail.x - s->vx / GFX_SIZE * 0.2f > 0.55f) {
            s->detail.to = 1;               /* not far enough: it stays */
            s->detail.v = -s->vx / GFX_SIZE;
        } else {
            pop(s);
        }
        break;
    case MODE_SHEET:
        if (s->sheet.x - s->vy / GFX_SIZE * 0.2f < 0.7f) {
            close_sheet(s);
            s->sheet.v = -s->vy / GFX_SIZE;
        } else {
            s->sheet.to = 1;
        }
        break;
    case MODE_CROWN:
        if (s->light_level >= 0) {
            send_light_level(s);
            s->light_level = -1;
        }
        if (s->room_level >= 0) {
            if ((int)lroundf(s->room_level) != s->room_level_sent || s->clock - s->room_level_at > 0.2) {
                send_room_level(s);
            }
            s->room_level = -1;
        }
        s->dial = roundf(s->dial);    /* click into the detent */
        if (s->volume >= 0) {
            send_volume(s);
            s->world.music.volume = s->volume_sent;
            s->volume = -1;
        }
        break;
    default:
        break;
    }
}

/* While a round runs the whole glass belongs to the game: no swipes. */
static bool game_has_glass(const shell_t *s)
{
    return s->playing && !s->paused && !s->game->over && !s->sheet_open && !s->ringing &&
           s->world.voice.state == VOICE_OFF;
}

void shell_touch(shell_t *s, bool down, float x, float y, float dt)
{
    if (game_has_glass(s)) {
        s->landed |= down && !s->down;
        s->down = down;
        if (down) {
            s->x = x;
            s->y = y;
        }
        s->mode = MODE_NONE;
        s->pressed_id = HIT_NONE;
        return;
    }
    if (down && !s->down) {
        /* A touch elsewhere on home means it has been read; a touch on it opens it. */
        if (job_news(s) && home_on_top(s) && s->job_shown_for > 2 && hit_at(s, x, y) != HIT_JOB) {
            s->job_seen = s->world.job.count;
        }
        s->down = true;
        s->mode = MODE_PENDING;
        s->sx = s->x = x;
        s->sy = s->y = y;
        s->vx = s->vy = s->held = 0;
        s->pressed_id = hit_at(s, x, y);
        /* A touch catches a list in flight, and is not a tap on a row. */
        if (fabsf(s->list.v) > 60) {
            s->pressed_id = HIT_NONE;
        }
        spring_set(&s->list, s->list.x);
        return;
    }
    if (down) {
        if (dt > 0) {
            s->vx = 0.5f * s->vx + 0.5f * (x - s->x) / dt;
            s->vy = 0.5f * s->vy + 0.5f * (y - s->y) / dt;
        }
        s->x = x;
        s->y = y;
        s->held += dt;
        if (s->mode == MODE_PENDING && hypotf(x - s->sx, y - s->sy) > 12) {
            begin_drag(s, x - s->sx, y - s->sy);
        }
        if (s->mode > MODE_PENDING) {
            drag(s);
        }
        return;
    }
    if (s->down) {
        s->down = false;
        release(s);
        s->mode = MODE_NONE;
    }
}

/* ---- the frame ---------------------------------------------------------------- */

/* Twelve hours, with what is on them. */
static void day_ring(shell_t *s)
{
    ring_t *r = &s->ring;
    float hour = (float)fmod(s->clock, 43200) / 3600;
    ring_dial(r, hour, WHITE);
    double now = s->clock - s->utc_offset;
    const world_agenda_t *a = &s->world.agenda;
    for (int i = 0; i < a->events; i++) {
        double from = fmax(a->event[i].start, now), to = fmin(a->event[i].end, now + 11.6 * 3600);
        if (to > from) {
            ring_span(r, hour + (float)((from - now) / 3600), hour + (float)((to - now) / 3600), a->event[i].color, false);
        }
    }
}

/* What the ring is, for the screen in front. One place decides, so a screen
 * never draws its own rim and every change of screen is a change of the ring. */
static bool ring_target(shell_t *s)
{
    ring_t *r = &s->ring;
    const world_voice_t *v = &s->world.voice;
    if (s->ringing) {
        float beat = 0.5f + 0.5f * cosf(s->rung * TAU);
        ring_fill(r, 8 + 12 * beat, 0.45f + 0.55f * beat, MINT);
        return true;
    }
    if (s->ambient) {
        /* The clock's own ring with the minutes gone: little light. */
        day_ring(s);
        for (int i = 0; i < RING_TICKS; i++) {
            r->to[i].lit *= r->to[i].len < 12 ? 0 : 0.6f;
        }
        return false;
    }
    if (v->state != VOICE_OFF) {
        switch (v->state) {
        case VOICE_LISTENING:
            ring_voice(r, s->voice_trail, SHELL_VOICE_TRAIL, WHITE);
            return true;
        case VOICE_WORKING:
        case VOICE_SENDING:
            ring_comet(r, s->stage_for / 1.1f, WHITE);
            return true;
        case VOICE_REPLY:
            if (v->kind == REPLY_TODO && v->final) {
                if (s->todo_undone) {
                    ring_fill(r, 6, 0.14f, WHITE);
                } else if (s->stage_for < 0.55f) {
                    ring_wave(r, s->stage_for / 0.55f, GREEN);
                } else {
                    ring_stops(r, v->todo.stops, s->todo_stop, WHITE);
                }
                return false;
            }
            if (v->kind == REPLY_ROOM && v->final) {
                ring_wave(r, fminf(s->stage_for / 0.55f, 1), WARM);
            } else if (!v->final) {
                ring_comet(r, s->stage_for / 1.1f, WHITE);
                return true;
            } else {
                ring_fill(r, 7, 0.2f, WHITE);
            }
            return false;
        default:
            ring_fill(r, 7, 0.2f, WHITE);
            return false;
        }
    }
    if (s->playing) {
        if (s->game->over && !s->paused) {
            /* How far this round got towards the next goal. */
            const char *medal;
            int goal = game_goal(s->game->id, s->best[s->game->id], &medal);
            ring_level(r, goal ? (float)s->game->score / goal : 1, goal ? game_color(s->game->id) : GOLD);
        } else {
            ring_fill(r, 0, 0, WHITE);
        }
        return false;
    }
    if (s->sheet_open) {
        ring_fill(r, 7, s->answer > 0 ? 0.9f : 0.3f, s->answer > 0 ? GREEN : PURPLE);
        return false;
    }
    if (s->depth) {
        const world_home_t *h = &s->world.home;
        switch (s->showing) {
        case DETAIL_TIMER:
            if (s->timer_left > 0) {
                ring_left(r, (float)(s->timer_left / s->timer_length), MINT);
            } else {
                ring_level(r, s->dial / 60, MINT);
            }
            return s->mode == MODE_CROWN;
        case DETAIL_MUSIC:
            if (s->world.music.shown) {
                ring_level(r, volume_shown(s) / 100.0f, PINK);
                return s->mode == MODE_CROWN;
            }
            break;
        case DETAIL_LIGHT:
            if (s->shown_light >= 0 && h->light[s->shown_light].brightness >= 0 && h->light[s->shown_light].reachable) {
                int i = s->shown_light;
                ring_level(r, (s->light_level >= 0 ? s->light_level : h->light[i].on ? h->light[i].brightness : 0) / 100,
                           WARM);
                return s->mode == MODE_CROWN;
            }
            break;
        default:
            break;
        }
        float max = list_max(s);
        ring_fill(r, is_list(s->showing) ? 0 : 7, is_list(s->showing) ? 0 : 0.2f, WHITE);
        if (max > 0) {
            /* Where you are in a long list, on the right, beside the finger. */
            float at = 23 + clampf(s->list.x / max, 0, 1) * 14;
            for (int i = 20; i <= 40; i++) {
                float d = fabsf(i - at), b = d < 3 ? 1 - d / 3 : 0;
                r->to[i] = (tick_t){ 7 + 13 * b, 0.2f + 0.8f * b, WHITE };
            }
        }
        return s->mode == MODE_CROWN || s->mode == MODE_LIST;
    }
    if (s->lamp.to > 0) {
        ring_level(r, room_level_shown(s) / 100.0f, WARM);
        return s->mode == MODE_CROWN;
    }
    if (s->world.update) {
        ring_left(r, s->world.update / 100.0f, MINT);
        return false;
    }
    if (s->ran_for < 0.8f) {
        ring_wave(r, fminf(s->ran_for / 0.55f, 1), WARM);
        return false;
    }
    day_ring(s);
    return false;
}

static void advance(shell_t *s, float dt)
{
    /* Motion may be stepped to the panel's refreshes; time is not. */
    float wall = s->elapsed > 0 ? s->elapsed : dt;
    s->clock += wall;
    if (s->timer_running && s->timer_left > 0) {
        s->timer_left -= wall;
        if (s->timer_left <= 0) {
            s->timer_left = 0;
            s->timer_running = false;
            s->ringing = true;
            s->rung = 0;
        }
    }
    if (s->ringing) {
        s->rung += wall;
    }
    bool held = s->down && s->mode == MODE_PENDING && s->pressed_id;
    s->press.to = held;
    spring_step(&s->press, dt, SPRING_SNAPPY);
    if (!s->down && s->press.x <= 0.01f) {
        s->pressed_id = HIT_NONE;
    }
    bool dragging = s->down && s->mode > MODE_PENDING;
    if (!(dragging && s->mode == MODE_BACK)) {
        spring_step(&s->detail, dt, SPRING_SMOOTH);
    }
    if (!(dragging && s->mode == MODE_SHEET)) {
        spring_step(&s->sheet, dt, SPRING_SMOOTH);
    }
    for (int i = 0; i < WORLD_LIGHTS; i++) {
        spring_step(&s->knob[i], dt, SPRING_SNAPPY);
    }
    float was = s->list.x;
    if (!(s->down && (s->mode == MODE_LIST || s->mode == MODE_CROWN))) {
        spring_step(&s->list, dt, SPRING_SMOOTH);
        spring_settle(&s->list, 0.3f, 6.0f);
    }
    s->list_moved_for = fabsf(s->list.x - was) > 0.5f ? 0 : s->list_moved_for + dt;
    if (s->answer) {
        s->answered_for += dt;
        if (s->sheet_open && s->answered_for > 1.1f) {
            close_sheet(s);
        } else if (!s->sheet_open && s->sheet.x == 0) {
            s->answer = 0;      /* the result has left the screen */
        }
    }
    if (spring_at_rest(&s->detail) && s->detail.to == 0) {
        s->showing = DETAIL_NONE;
    }
    /* A screen whose subject went away steps back to one that still exists. */
    s->shown_light = -1;
    for (int i = 0; i < s->world.home.lights; i++) {
        if (!strcmp(s->world.home.light[i].id, s->shown_light_id)) {
            s->shown_light = i;
        }
    }
    if (s->depth && ((s->showing == DETAIL_LIGHT && s->shown_light < 0) ||
                     (s->showing == DETAIL_AGENT && !session_of(s, s->shown_session)))) {
        pop(s);
    }
    if (s->room_wait >= 0 && s->clock - s->room_wait_at > 5) {
        /* No answer: say so, and show the room the hub has, not a name over another room's lights. */
        snprintf(s->room_missed, sizeof(s->room_missed), "%s", s->world.room.room[s->room_wait].name);
        s->room_missed_at = s->clock;
        s->world.room.current = s->room_hub;
        s->room_wait = -1;
    }
    if (s->playing && (s->sheet_open || s->ringing || s->world.voice.state != VOICE_OFF) && !s->game->over) {
        s->paused = true;       /* something else needs you: the round waits */
    }
    if (s->paused && s->game->time == 0 && !s->sheet_open && !s->ringing && s->world.voice.state == VOICE_OFF) {
        s->paused = false;      /* asked for by voice: it begins once the voice screen has gone */
    }
    if (s->playing && !s->paused && !s->sheet_open && !s->ringing && !s->ambient) {
        game_input_t in = { .down = s->down, .pressed = s->landed, .x = s->x, .y = s->y };
        s->landed = false;
        unsigned cues = game_step(s->game, &in, wall);
        s->cues |= cues;
        /* Vault never ends: every level opened is kept at once. */
        if ((cues & CUE_OVER || s->game->id == GAME_VAULT) && s->game->score > s->best[s->game->id]) {
            s->best[s->game->id] = s->game->score;
            s->new_best = s->best_changed = true;
        }
        if (s->game->daily_done) {
            s->game->daily_done = false;
            s->best[KEPT_RUN] = s->best[KEPT_DAY] == s->game->day - 1 ? s->best[KEPT_RUN] + 1 : 1;
            s->best[KEPT_DAY] = s->game->day;
            s->best_changed = true;
            if (s->best[KEPT_RUN] > 1) {
                snprintf(s->run, sizeof(s->run), "%u days in a row", (unsigned)s->best[KEPT_RUN] % 10000);
                s->game->pop = s->run;
            }
        }
    }
    s->talk.to = s->world.voice.state != VOICE_OFF;
    spring_step(&s->talk, dt, SPRING_SMOOTH);
    s->level.to = s->world.voice.state == VOICE_LISTENING ? s->world.voice.level : 0;
    spring_step(&s->level, dt, SPRING_SNAPPY);
    if (s->world.voice.state == VOICE_LISTENING) {
        /* Forty steps a second up both sides, whatever the frame rate. */
        for (s->voice_tick += dt; s->voice_tick > 0.025f; s->voice_tick -= 0.025f) {
            memmove(s->voice_trail + 1, s->voice_trail, sizeof(s->voice_trail) - sizeof(s->voice_trail[0]));
            s->voice_trail[0] = clampf(s->level.x, 0, 1);
        }
    } else {
        memset(s->voice_trail, 0, sizeof(s->voice_trail));
    }
    s->lamp_for += wall;
    s->ran_for += wall;
    s->lamp.to = s->depth == 0 && s->lamp_for < 1.6f;
    spring_step(&s->lamp, dt, SPRING_SNAPPY);
    int stage = s->ringing ? 100 : s->world.voice.state * 10 + s->world.voice.kind;
    s->stage_for = stage == s->stage ? s->stage_for + dt : 0;
    s->stage = stage;
    const world_voice_t *v = &s->world.voice;
    if (v->state == VOICE_REPLY && v->final && (v->kind == REPLY_TIMER || v->kind == REPLY_GAME) && s->on_voice) {
        s->on_voice(s->answer_ctx, SHELL_VOICE_CANCEL, "", "");     /* its screen is already up */
    }
    if (v->state == VOICE_REPLY && v->kind == REPLY_TODO && !s->down) {
        s->todo_for += wall;
        if (s->todo_for > (s->todo_undone ? 1.2f : 8)) {
            s->todo_for = 0;
            put_away(s);
        }
    }
    bool done = (v->kind != REPLY_TODO && v->state == VOICE_REPLY && v->final) || v->state == VOICE_FAILED;
    s->replied_for = done ? s->replied_for + wall : 0;
    /* Long enough to read it: three seconds, plus a second for every 15 characters. */
    float read_for = 3 + (float)strlen(v->state == VOICE_FAILED ? v->text : v->reply) / 15;
    if (done && s->replied_for > read_for && s->on_voice) {
        s->on_voice(s->answer_ctx, SHELL_VOICE_CANCEL, "", "");
        s->replied_for = 0;
    }
    ring_step(&s->ring, dt, ring_target(s));
    s->job_shown_for = job_news(s) && home_on_top(s) && !s->ambient ? s->job_shown_for + wall : 0;
}

bool shell_busy(const shell_t *s)
{
    bool moving = !spring_at_rest(&s->detail) || !spring_at_rest(&s->sheet) || !spring_at_rest(&s->press) ||
                  !spring_at_rest(&s->list) || s->answer || s->list_moved_for < 1.3f;
    for (int i = 0; i < WORLD_LIGHTS; i++) {
        moving |= !spring_at_rest(&s->knob[i]);
    }
    moving |= s->ring.moving || !spring_at_rest(&s->lamp) || (s->lamp.to > 0) || !spring_at_rest(&s->talk) || !spring_at_rest(&s->level) ||
              s->world.voice.state == VOICE_LISTENING || s->world.voice.state == VOICE_WORKING ||
              (s->world.voice.state == VOICE_REPLY && !s->world.voice.final) || s->playing;
    return moving || s->down || s->ringing;
}

void shell_rest(shell_t *s, float dt) { advance(s, dt); }

void shell_frame(shell_t *s, gfx_frame_t *f, float dt)
{
    advance(s, dt);
    gfx_begin(f);
    gfx_set_light(f, s->tilt);
    s->hit_count = 0;

    if (s->ambient && !s->ringing) {
        ambient_face(s, f);
        gfx_end(f);
        return;
    }
    if (s->ringing) {
        alarm_screen(s, f);             /* first, even over a question: BOOT and taps stop it */
        ring_draw(&s->ring, f);
        gfx_end(f);
        return;
    }
    if (s->playing && !s->sheet_open && s->sheet.x < 0.01f && s->talk.x < 0.01f) {
        game_screen(s, f);
        if (s->game->over) {
            ring_draw(&s->ring, f);
        }
        gfx_end(f);
        return;
    }
    float sheet = clampf(s->sheet.x, 0, 1), det = clampf(s->detail.x, 0, 1), talk = clampf(s->talk.x, 0, 1);
    if (talk >= 0.999f) {
        voice_screen(s, f, true);       /* nothing behind it shows */
        ring_draw(&s->ring, f);
        gfx_end(f);
        return;
    }
    bool sheet_top = s->sheet_open;
    bool detail_top = !sheet_top && s->depth > 0;

    /* Under a question that has nearly arrived, nothing shows: don't draw it. */
    if (sheet < (s->sheet_dragged ? 0.96f : 0.45f)) {
        float under = s->sheet_dragged ? sheet : clampf(sheet / 0.4f, 0, 1);
        gfx_push(f, C, C, 1 - 0.08f * under, 0, 0, (uint8_t)(255 * (1 - under)));
        if (det < 0.999f) {
            /* Behind a growing screen, the one it came from eases back: home, or its list. */
            gfx_push(f, C, C, 1 - 0.08f * det, 0, 0, (uint8_t)(255 * (1 - det)));
            if (s->depth > 1) {
                detail_t top = s->showing;
                float at = s->list.x;
                s->showing = s->nav[s->depth - 2];
                s->list.x = s->list_at[s->depth - 2];
                gfx_circle(f, C, C, C, GFX_GREY(0), 255);
                detail(s, f, false);
                s->showing = top;
                s->list.x = at;
            } else {
                /* Behind a moving screen home is fading: flat, so the frame's glass budget is the top's. */
                s->flat = det > 0.001f;
                clock_face(s, f, !sheet_top && s->depth == 0);
                s->flat = false;
            }
            gfx_pop(f);
        }
        if (det > 0.001f && s->showing != DETAIL_NONE) {
            /* From the control that opened it out to the whole circle. */
            float k = lerpf(0.30f, 1, det), x = lerpf(s->origin_x, C, det), y = lerpf(s->origin_y, C, det);
            gfx_push(f, C, C, k, x - C, y - C, (uint8_t)(255 * clampf(det * 2.5f, 0, 1)));
            gfx_circle(f, C, C, C, GFX_GREY(0), 255);
            detail(s, f, detail_top);
            gfx_pop(f);
        }
        gfx_pop(f);
    }
    if (sheet > 0.001f) {
        if (s->sheet_dragged) {
            gfx_push(f, C, C, 1, 0, (1 - sheet) * GFX_SIZE, 255);
            gfx_circle(f, C, C, C, GFX_GREY(0), 255);
        } else {
            /* What is behind leaves first, then the question comes forward. */
            float in = clampf((sheet - 0.35f) / 0.65f, 0, 1);
            gfx_circle(f, C, C, C, GFX_GREY(0), (uint8_t)(255 * clampf(sheet / 0.4f, 0, 1)));
            gfx_push(f, C, C, 0.9f + 0.1f * in, 0, 0, (uint8_t)(255 * in));
        }
        question(s, f, sheet_top && sheet > 0.9f);
        gfx_pop(f);
    }
    if (talk > 0.001f) {
        float in = clampf(talk * 2 - 1, 0, 1);
        gfx_circle(f, C, C, C, GFX_GREY(0), (uint8_t)(255 * clampf(talk * 2, 0, 1)));
        gfx_push(f, C, C, 0.92f + 0.08f * in, 0, 0, (uint8_t)(255 * in));
        voice_screen(s, f, false);
        gfx_pop(f);
        s->hit_count = 0;     /* nothing underneath answers */
    }
    ring_draw(&s->ring, f);
    if (s->world.update && !s->depth && sheet < 0.01f) {
        text(f, &font_caption, "Updating", C, 404, MINT);
    }
    gfx_end(f);
}

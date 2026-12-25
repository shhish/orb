#pragma once

/*
 * The Orb shell: the face, the Smart Stack, details and questions. Portable;
 * the board and the Mac simulator feed it the same events and draw the same
 * frames. What comes from outside is in world_t: the hub's on the board, a
 * sample world on the Mac.
 */

#include <stdbool.h>
#include <stdint.h>

#include "games.h"
#include "gfx.h"
#include "motion.h"
#include "ring.h"
#include "world.h"

#define SHELL_HITS 16
#define SHELL_DEPTH 3
/* What the games keep: a best each, then the last daily Vault solved and the days in a row. */
#define KEPT_DAY GAME_COUNT
#define KEPT_RUN (GAME_COUNT + 1)
#define KEPT_VOLUME (GAME_COUNT + 2)    /* of spoken replies; 0 not set, else one more than it is */
#define SHELL_KEPT (GAME_COUNT + 3)
#define SHELL_VOICE_TRAIL 61

/* Screens below home (docs/orb2/STRUCTURE.md). DETAIL_HOME is the room's lights. */
typedef enum { DETAIL_NONE, DETAIL_AGENT, DETAIL_HOME, DETAIL_TIMER, DETAIL_WEATHER, DETAIL_MUSIC,
               DETAIL_ROOMS, DETAIL_LIGHT, DETAIL_SCENES, DETAIL_MORE, DETAIL_PLAY } detail_t;

/* The owner's answer to a card, as it happens. */
typedef void (*shell_answer_t)(void *ctx, const char *card_id, const char *option_id);
/* The owner switched a Home light. */
typedef void (*shell_switch_t)(void *ctx, const char *light_id, bool on);
typedef enum { SHELL_BUTTON_BACK, SHELL_BUTTON_FACE } shell_button_t;
/* Now Playing: "playpause", "next", "previous", or "volume" with a value. */
typedef void (*shell_music_t)(void *ctx, const char *action, int value);
/* A spoken message: start (to target, shown as to), stop, send, cancel. */
typedef enum { SHELL_VOICE_START, SHELL_VOICE_STOP, SHELL_VOICE_SEND, SHELL_VOICE_CANCEL } shell_voice_cmd_t;
typedef void (*shell_voice_t)(void *ctx, shell_voice_cmd_t cmd, const char *target, const char *to);
/* The room: its lights to a level (0 off, -1 on as they were), a scene, or
 * another room picked by hand. */
typedef enum { SHELL_ROOM_LEVEL, SHELL_ROOM_SCENE, SHELL_ROOM_PICK, SHELL_ROOM_LIGHT } shell_room_cmd_t;
/* The to-do on screen: move it to another day, forget it, or let it go. */
typedef enum { SHELL_TODO_MOVE, SHELL_TODO_UNDO, SHELL_TODO_KEEP } shell_todo_cmd_t;
typedef void (*shell_todo_t)(void *ctx, shell_todo_cmd_t cmd, int stop);
typedef void (*shell_room_t)(void *ctx, shell_room_cmd_t cmd, int level, const char *id);

typedef struct {
    float x, y, w, h;
    int id;
} hit_t;

typedef struct {
    /* The world. */
    world_t world;
    double clock;               /* local time, seconds since 1970 */
    double utc_offset;          /* local = UTC + this; for the world's times */
    int battery;                /* percent, -1 unknown */
    shell_answer_t on_answer;
    shell_switch_t on_switch;
    shell_music_t on_music;
    shell_voice_t on_voice;
    shell_room_t on_room;
    shell_todo_t on_todo;
    void *answer_ctx;
    double timer_left;          /* seconds; 0 when cancelled */
    bool timer_running;
    double timer_length;        /* what the running timer was set to */
    float dial;                 /* minutes being set on the rim */
    bool ringing;               /* the timer ended and nobody has said so */
    float rung;                 /* seconds it has been ringing */

    /* Where things are. */
    detail_t nav[SHELL_DEPTH];  /* the screens below home */
    int depth;                  /* 0 home */
    float list_at[SHELL_DEPTH];           /* each level's list position, kept for coming back */
    spring_t detail;            /* the top screen: 0 hidden, 1 shown */
    spring_t sheet;             /* question: 0 hidden, 1 shown */
    spring_t press;             /* 0 to 1 while a control is held */
    spring_t knob[WORLD_LIGHTS];
    spring_t list;              /* the list on screen, scrolled, in pixels */
    float list_moved_for;       /* seconds since it last moved */
    spring_t talk;              /* the voice screen: 0 hidden, 1 shown */
    spring_t level;             /* the microphone, smoothed */
    ring_t ring;                /* the rim, on every screen */
    float voice_trail[SHELL_VOICE_TRAIL];   /* the voice, newest first, for the ring */
    float voice_tick;
    spring_t lamp;              /* 1 while the clock gives way to the room's light */
    float lamp_for;             /* seconds since the rim last changed it */
    int todo_stop;              /* the day chosen on the rim */
    float todo_turn;            /* radians turned towards the next stop */
    float todo_for;             /* seconds the to-do has shown untouched */
    bool todo_undone;
    float stage_for;            /* seconds this voice state and kind has shown */
    int stage;
    float room_level;           /* the room's lights being set on the rim; -1 when not */
    int shown_light;            /* the light detail's light, found by id each frame; -1 gone */
    char shown_light_id[17];
    int room_wait;              /* a room picked here, until the hub says it; -1 none */
    double room_wait_at;
    int room_hub;               /* the room the hub last said the Orb is in */
    double room_missed_at;      /* when a pick got no answer; 0 none */
    char room_missed[33];       /* the room it was */
    char ran[33];               /* the scene just run, and how long ago */
    float ran_for;
    float power_held;           /* seconds the big button has been down; -1 when up or used */
    bool power_woke;            /* this press woke the screen: letting go soon does nothing more */
    bool talking;               /* the big button's hold is recording */
    bool flat;                  /* drawing the screen behind a transition: no glass, it is fading anyway */
    float light_level;          /* its brightness being set on the rim; -1 when not */
    int room_level_sent;
    double room_level_at;
    float replied_for;          /* seconds a finished answer has shown */
    uint32_t notice_seen;
    uint32_t job_seen;          /* the job news the owner has seen */
    float job_shown_for;        /* seconds the job line has been on the glass */
    float volume;               /* being set on the rim; -1 when not */
    int volume_sent;
    double volume_at;


    /* Games. The host gives the room (PSRAM on the board), feeds the tilt,
     * takes the cues for sound and keeps the best scores. */
    game_t *game;
    bool playing, paused, new_best, best_changed;
    int best[SHELL_KEPT];
    char run[24];               /* "3 days in a row" */
    unsigned cues;
    bool landed;                /* a finger touched since the last step */
    uint32_t rounds;
    detail_t showing;
    float origin_x, origin_y;   /* where the detail grew from */
    float tilt;                 /* light direction on glass, turns from 12 o'clock */
    bool sheet_open;
    bool small_choices;         /* this question's buttons share the small type */
    bool ambient;               /* Always On: the quiet face only */
    float elapsed;              /* real seconds this frame, for clocks; 0 means dt */
    bool sheet_dragged;         /* the finger moved the question: slide, not fade */

    char shown_session[49];     /* the agent detail's session */
    int answer;                 /* 0 none, 1 accepted, -1 refused */
    char answer_label[21];
    float answered_for;

    /* The finger. */
    bool down;
    int mode;                   /* gesture in progress */
    float sx, sy, x, y, vx, vy, held;
    float start_value, last_angle, turned;
    int pressed_id;
    hit_t hits[SHELL_HITS];
    int hit_count;
} shell_t;

void shell_init(shell_t *s, double clock);
/* One sample per frame while the panel is awake. */
void shell_touch(shell_t *s, bool down, float x, float y, float dt);
void shell_button(shell_t *s, shell_button_t button);
/* The big button, every frame: held or not. A tap goes home; a hold talks
 * (on_voice START "assistant", then STOP on release or at 9 s, before the
 * power chip's 10 s cut); pressing it while the alarm rings stops the alarm. */
void shell_power(shell_t *s, bool held, bool awake, float dt);
/* A question with Deny and Allow, for the simulator and development. */
void shell_ask(shell_t *s, const char *from, const char *question, const char *project);
/* New data from outside. A new card arrives in front of what is showing. */
void shell_world(shell_t *s, const world_t *world);
/* Fills a world with sample data (clock: local seconds). */
void shell_sample_world(world_t *world, double clock);
/* True while something moves or a finger is down: draw at full rate. */
bool shell_busy(const shell_t *s);
/* Advances time and motion while the panel is dark: nothing is drawn. */
void shell_rest(shell_t *s, float dt);
/* Advances time and motion, then draws. */
void shell_frame(shell_t *s, gfx_frame_t *f, float dt);

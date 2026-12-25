#pragma once

/*
 * Everything the screens show that comes from outside the Orb. The hub link
 * fills it on the board; the Mac simulator fills it with sample data.
 */

#include <stdbool.h>
#include <stdint.h>

#define WORLD_SESSIONS 4
#define WORLD_HOURS 4
#define WORLD_LIGHTS 16
#define WORLD_OPTIONS 4
#define WORLD_ROOMS 8
#define WORLD_SCENES 6
#define WORLD_EVENTS 6
#define WORLD_STOPS 5

typedef enum { AGENT_CLAUDE, AGENT_CODEX, AGENT_DOT } agent_t;
typedef enum { SESSION_IDLE, SESSION_BUSY, SESSION_WAITING, SESSION_DONE, SESSION_ERROR } session_state_t;

typedef struct {
    char id[49];
    agent_t agent;
    session_state_t state;
    char title[65];
    char project[33];
    char activity[65];          /* what it is doing, or why it waits */
    double since;               /* unix seconds of the last change */
    bool can_message;           /* the hub can pass it a spoken message */
} world_session_t;

/* A question from the Mac. Everything it would grant must be shown. */
typedef struct {
    bool pending;
    char id[65];
    char from[16];              /* "Claude" */
    char project[33];
    char title[65];             /* "Approve Bash" */
    char detail[201];           /* the command or file it is about */
    char body[281];             /* the question or the grant's scope */
    int options;                /* none: it can only be answered on the Mac */
    struct {
        char id[33];
        char label[21];
        bool refuses;           /* Deny, Cancel: goes on the left */
        bool dismisses;         /* closes the card without deciding */
    } option[WORLD_OPTIONS];
} world_card_t;

typedef enum { SKY_CLEAR, SKY_PARTLY, SKY_CLOUDY, SKY_FOG, SKY_DRIZZLE, SKY_RAIN, SKY_SNOW, SKY_THUNDER } sky_t;

typedef struct {
    bool available;
    bool stale;
    sky_t sky;
    bool day;
    int temperature, high, low;
    char label[33];             /* "Sunny" */
    int hours;
    struct {
        double at;              /* unix seconds */
        int temperature;
        sky_t sky;
        bool day;
    } hour[WORLD_HOURS];
} world_weather_t;

/* Lights, switches and outlets, in the hub's stable order: with rooms, every
 * one that can be switched; without, the owner's favourites. */
typedef struct {
    bool shown;                 /* the hub offers Home */
    bool available;             /* HomeRelay is reachable: switches work */
    int lights;
    struct {
        char id[17];
        char name[33];
        char room[33];          /* the Home room's name */
        char home_room[17];     /* its alias, to find the Orb room */
        int8_t orb_room;        /* index into world_room_t, -1 none */
        int8_t brightness;      /* 0-100, -1 when it only switches */
        bool on;
        bool reachable;
    } light[WORLD_LIGHTS];
    int scenes;                 /* the owner's favourite scenes */
    struct {
        char id[17];
        char name[33];
    } scene[WORLD_SCENES];
} world_home_t;

/* The Orb is a remote for the room it is in; the hub says which. */
typedef struct {
    bool shown;                 /* the hub offers rooms */
    int rooms;
    int current;                /* index, -1 unknown */
    struct {
        char id[17];
        char name[33];
    } room[WORLD_ROOMS];
} world_room_t;

/* What the Mac is playing. */
typedef struct {
    bool shown;                 /* there is a track */
    bool playing;
    int volume;                 /* the Mac's, 0-100 */
    char title[65];
    char artist[65];
} world_music_t;

typedef enum {
    VOICE_OFF,
    VOICE_LISTENING,            /* the microphone is on */
    VOICE_WORKING,              /* the Mac is writing it down */
    VOICE_REVIEW,               /* read it before it goes */
    VOICE_SENDING,
    VOICE_SENT,
    VOICE_FAILED,
    VOICE_REPLY,                /* the assistant acted or answered */
} voice_state_t;

/* What a voice can do to the Orb itself. */
typedef enum { ACT_NONE, ACT_TIMER_CANCEL, ACT_TIMER_PAUSE, ACT_TIMER_RESUME, ACT_TIMER_ADD, ACT_SHOW, ACT_VOLUME,
               ACT_VOLUME_BY } act_t;
/* ACT_SHOW's value, in the hub's order (controls.py). */
typedef enum { SCREEN_CLOCK, SCREEN_TODAY, SCREEN_WEATHER, SCREEN_TIMER, SCREEN_LIGHTS, SCREEN_ROOMS, SCREEN_PLAY,
               SCREEN_COUNT } screen_t;

/* What an answer is about: some have a screen of their own. */
typedef enum { REPLY_TEXT, REPLY_ROOM, REPLY_TIMER, REPLY_TODO, REPLY_GAME } reply_t;

/* A to-do just said. The Mac holds it until the card is put away, so turning
 * the rim can still move it and Undo leaves no trace. */
typedef struct {
    char title[141];
    char list[25];              /* where it goes: "Duet" */
    int stops, stop;            /* the days it can be for, and the one it is */
    char stop_name[WORLD_STOPS][17];
} world_todo_t;

/* The day ahead, from the calendar. */
typedef struct {
    bool available;
    int events;                 /* in order, all-day ones left out */
    struct {
        char title[49];
        double start, end;      /* unix seconds */
        uint16_t color;         /* RGB565, the calendar's */
    } event[WORLD_EVENTS];
} world_agenda_t;

/* A spoken message on its way to an agent. */
typedef struct {
    voice_state_t state;
    char target[49];            /* a session, "dot", "time" (written down only) or "assistant" */
    char to[33];                /* who the screen names */
    char text[281];             /* what was heard, or why it failed */
    char reply[281];            /* the assistant's answer so far */
    bool final;                 /* the answer is complete */
    reply_t kind;
    world_todo_t todo;          /* REPLY_TODO */
    float level;                /* the microphone, 0-1 */
} world_voice_t;

/* Work handed to an agent on the Mac from this Orb: its latest news. */
typedef enum { JOB_NONE, JOB_RUNNING, JOB_WAITING, JOB_DONE, JOB_FAILED } job_state_t;
typedef struct {
    job_state_t state;
    char session[49];
    char title[65];             /* the project, or the agent's name */
    uint32_t count;             /* changes so far, so each is shown once */
} world_job_t;

typedef struct {
    bool live;                  /* from the hub, not sample data */
    bool online;                /* the hub link is up */
    bool waking;                /* it is not, but was put to rest and is on its way back */
    int sessions;
    world_session_t session[WORLD_SESSIONS];
    int idle_sessions;          /* not listed */
    world_card_t card;
    world_weather_t weather;
    world_agenda_t agenda;
    world_home_t home;
    world_music_t music;
    world_voice_t voice;
    world_room_t room;
    world_job_t job;
    int timer_seconds;          /* the assistant set a timer ... */
    uint32_t timer_count;       /* ... and this counts them, so each starts once */
    act_t act;                  /* the Orb itself, worked by voice ... */
    int act_value;
    uint32_t act_count;         /* ... and this counts them */
    int play;                   /* a game asked for by voice, a game_id_t ... */
    uint32_t play_count;        /* ... and this counts them */
    uint32_t confirm_count;     /* room commands done, each owed one chime */
    char notice[33];            /* something the Mac could not do, until it is tapped */
    uint32_t notice_count;
    int update;                 /* percent of an update arriving; 0 none */
} world_t;

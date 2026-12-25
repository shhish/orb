/*
 * One task owns the connection; the WebSocket's events only assemble messages
 * and hand them to it. Every failure ends in the same place: close, wait with
 * backoff, connect again. Nothing latches.
 */
#include "link.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <strings.h>

#include "cJSON.h"
#include "devlink.h"
#include "esp_rom_crc.h"
#include "mbedtls/base64.h"
#include <inttypes.h>
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_websocket_client.h"
#include "psa/crypto.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "nvs.h"
#include "net.h"
#include "ota.h"

static const char *TAG = "link";

#define MESSAGE_MAX (16 * 1024)

typedef struct {
    char token[65], ip[16], host[64];
    uint16_t port;
    char *pem;
} pairing_t;

typedef struct {
    char *text;             /* NULL: the connection is gone */
} message_t;

static pairing_t s_pair;
static char s_device_id[20];
static QueueHandle_t s_inbox;
static SemaphoreHandle_t s_lock;
static world_t *s_w;           /* PSRAM: internal RAM is for the screen and TLS */
#define CARD_QUEUE 4
static world_card_t s_cards[CARD_QUEUE];     /* oldest first; the first is shown */
static int s_card_count;
/* Home snapshots arrive in chunks; they are kept only whole. Every switchable
 * accessory is kept here, in PSRAM; the world shows the current room's. */
#define ALL_LIGHTS 64
typedef __typeof__(((world_home_t *)0)->light[0]) light_t;
typedef struct {
    light_t light[ALL_LIGHTS];
    bool favourite[ALL_LIGHTS];
    bool outlet[ALL_LIGHTS];         /* plugs power things, not light: never on the room's knob */
    int lights;
    bool available;
    __typeof__(((world_home_t *)0)->scene[0]) scene[WORLD_SCENES];
    int scenes;
} home_all_t;
static home_all_t *s_all, *s_staging;
static char (*s_rooms)[2][33];         /* id, name */
static int s_room_count;
/* Orb rooms: the Home room aliases each one groups. */
#define ROOM_HOMES 4
static char (*s_orb_homes)[ROOM_HOMES][17];
static bool s_room_cap;                /* the hub offers rooms */
/* Requests the screen asked for, sent in order by the link task. */
#define OUTBOX 24
static char *s_outbox[OUTBOX];
static int s_outbox_count;
static char s_switch_id[17];
static bool s_switch_on;
static atomic_bool s_switch_wanted;
static int s_switch_request;
static atomic_bool s_changed, s_online;
static esp_websocket_client_handle_t s_ws;
static link_power_t s_power;
static char s_answer_card[65], s_answer_option[33];
static atomic_bool s_answer_wanted, s_report_wanted;
static int s_next_id = 1;
static char s_status[96] = "not paired";
static uint32_t s_connects, s_messages;
/* Why the last connection ended, and when, for the console. */
static char s_why[64], s_lost[64];
static int64_t s_lost_at;

/* Now Playing: one control waiting to go; volume keeps only the latest. */
static char s_music_action[12];
static int s_music_value;
static atomic_bool s_music_wanted;

/* Voice: audio waits in PSRAM between the microphone and the socket. */
#define VOICE_BUFFER (320 * 1024)        /* ten seconds: a whole hold can wait for the link */
#define WAKE_US 12000000                 /* how long the link may take to come back */
#define VOICE_PAYLOAD 1024
static StreamBufferHandle_t s_audio;
static uint16_t s_stream;
static uint32_t s_sequence;
static int s_begin_request, s_end_request, s_send_request;
static atomic_bool s_writing;     /* the microphone is still adding to the buffer */
static atomic_bool s_resting;
static atomic_bool s_todo_wanted;
static char s_todo_action[6];
static int s_todo_stop, s_todo_request;
static uint16_t s_todo_stream;
static atomic_llong s_woke_at;          /* 0 once the link is back, or has failed to come */
static TaskHandle_t s_task;
static esp_pm_lock_handle_t s_steady;   /* held while connecting */
static bool s_steady_held;
static atomic_bool s_voice_begin, s_voice_finished, s_voice_ending, s_voice_cancel, s_voice_send;

/* Spoken replies: the hub's PCM goes straight to the speaker. */
static link_speaker_t s_speaker;
static atomic_uint s_speak_stream;      /* 0: none playing */
static uint32_t s_speak_seq;            /* only the socket task touches it */
static atomic_uint s_speak_done;        /* stream that ended, for the link task to report */
static const char *volatile s_speak_why;

/* Console lines for the hub's per-device log, kept in PSRAM until sent. */
#define LOG_LINES 64
#define LOG_WIDTH 200
static char (*s_log)[LOG_WIDTH];
static int s_log_head, s_log_count;
static char s_log_partial[LOG_WIDTH];
static size_t s_log_partial_len;
static portMUX_TYPE s_log_lock = portMUX_INITIALIZER_UNLOCKED;
static FILE *s_console;

/* Developer tools over Wi-Fi: one command at a time, for a dev-channel Orb. */
static link_devtools_t s_devtools;
static bool s_devtools_cap;
static struct {
    bool waiting;               /* accepted, not yet run */
    bool shooting;              /* waiting for a screenshot */
    uint32_t stream, seq;
    int64_t started;
    char line[96];              /* the devlink command, or "shot" */
} s_job;

/* Updates: an offer waiting to start, and the outcome the last hello carried. */
static ota_offer_t s_offer;
static bool s_offer_waiting, s_offer_when_idle;
static char s_sent_version[33], s_sent_result[12];
static int s_reported_state, s_reported_percent;

/* Where a connection spends its time, printed by the link task. */
static void phase(const char *what)
{
    printf("LINK step %s %lld ms\n", what, esp_timer_get_time() / 1000);
}

/* ---- pairing ------------------------------------------------------------ */

static esp_err_t load_pairing(void)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open("orb_link", NVS_READONLY, &h), TAG, "never paired");
    size_t n = sizeof(s_pair.token), pem_len = 0;
    esp_err_t err = nvs_get_str(h, "token", s_pair.token, &n);
    n = sizeof(s_pair.ip);
    err = err ? err : nvs_get_str(h, "hub_ip", s_pair.ip, &n);
    n = sizeof(s_pair.host);
    if (nvs_get_str(h, "hub_host", s_pair.host, &n) != ESP_OK) {
        s_pair.host[0] = 0;
    }
    if (nvs_get_u16(h, "hub_port", &s_pair.port) != ESP_OK) {
        s_pair.port = 8443;
    }
    err = err ? err : nvs_get_blob(h, "hub_pem", NULL, &pem_len);
    if (!err && pem_len > 1 && pem_len < 4096) {
        s_pair.pem = heap_caps_calloc(1, pem_len + 1, MALLOC_CAP_SPIRAM);
        err = s_pair.pem ? nvs_get_blob(h, "hub_pem", s_pair.pem, &pem_len) : ESP_ERR_NO_MEM;
    }
    nvs_close(h);
    return err || !s_pair.pem ? ESP_ERR_NOT_FOUND : ESP_OK;
}

/* ---- sending ------------------------------------------------------------ */

static bool send_json(cJSON *message)
{
    char *text = cJSON_PrintUnformatted(message);
    cJSON_Delete(message);
    if (!text) {
        return false;
    }
    bool sent = s_ws && esp_websocket_client_send_text(s_ws, text, (int)strlen(text), pdMS_TO_TICKS(5000)) >= 0;
    free(text);
    return sent;
}

static cJSON *envelope(const char *type, const char *method, cJSON *params)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "t", type);
    if (!strcmp(type, "req")) {
        cJSON_AddNumberToObject(m, "id", s_next_id++);
    }
    cJSON_AddStringToObject(m, "m", method);
    cJSON_AddItemToObject(m, "p", params ? params : cJSON_CreateObject());
    return m;
}

static cJSON *power_json(void)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "battery_pct", s_power.battery_pct);
    cJSON_AddNumberToObject(p, "battery_mv", s_power.battery_mv);
    cJSON_AddBoolToObject(p, "charging", s_power.charging);
    cJSON_AddBoolToObject(p, "usb", s_power.usb);
    cJSON_AddStringToObject(p, "display_state", s_power.dark ? "sleep" : s_power.dimmed ? "dimmed" : "active");
    return p;
}

static bool send_hello(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    char build[9];
    for (int i = 0; i < 4; i++) {
        snprintf(build + 2 * i, 3, "%02x", app->app_elf_sha256[i]);
    }
    build[7] = 0;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "device_id", s_device_id);
    cJSON_AddStringToObject(p, "token", s_pair.token);
    cJSON_AddStringToObject(p, "fw", app->version);
    cJSON_AddStringToObject(p, "build", build);
    cJSON_AddStringToObject(p, "idf", app->idf_ver);
    cJSON_AddStringToObject(p, "boot_slot", esp_ota_get_running_partition()->label);
    s_sent_version[0] = 0;
    if (ota_last_outcome(s_sent_version, sizeof(s_sent_version), s_sent_result, sizeof(s_sent_result))) {
        cJSON *last = cJSON_AddObjectToObject(p, "last_ota");
        cJSON_AddStringToObject(last, "version", s_sent_version);
        cJSON_AddStringToObject(last, "result", s_sent_result);
    }
    cJSON_AddStringToObject(p, "reset_reason", "poweron");
    cJSON_AddNumberToObject(p, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddItemToObject(p, "power", power_json());
    /* devtools last: left out unless this is a dev-channel Orb. */
    const char *const caps[] = { "cards", "weather", "home", "voice", "nowplaying", "room", "say", "devtools" };
    cJSON_AddItemToObject(p, "caps", cJSON_CreateStringArray(caps, sizeof(caps) / sizeof(caps[0]) - !s_devtools.command));
    if (s_speaker.begin) {
        cJSON *speech = cJSON_AddObjectToObject(p, "speech");
        const char *const formats[] = { "pcm_s16le" };
        const int rates[] = { 16000, 24000 };
        cJSON_AddItemToObject(speech, "formats", cJSON_CreateStringArray(formats, 1));
        cJSON_AddItemToObject(speech, "rates", cJSON_CreateIntArray(rates, 2));
        cJSON_AddNumberToObject(speech, "prebuffer_ms", 150);
    }
    return send_json(envelope("req", "hello", p));
}

static void report(void)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddItemToObject(p, "power", power_json());
    cJSON_AddNumberToObject(p, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(p, "heap_internal", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(p, "heap_psram", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    send_json(envelope("evt", "state.report", p));
}

/* ---- the world ---------------------------------------------------------- */

static void copy_string(char *out, size_t n, const cJSON *object, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(object, key);
    snprintf(out, n, "%s", cJSON_IsString(v) ? v->valuestring : "");
}

/* Text that must be cut is cut between words, and says so. */
static void clipped(char *out, size_t n, const char *text)
{
    if (strlen(text) < n) {
        snprintf(out, n, "%s", text);
        return;
    }
    size_t end = n - 4;
    while (end > n / 2 && text[end] != ' ') {
        end--;
    }
    if (text[end] != ' ') {
        end = n - 4;
        while (end && (text[end] & 0xC0) == 0x80) {
            end--;              /* never half a character */
        }
    }
    snprintf(out, n, "%.*s...", (int)end, text);
}

static double number(const cJSON *object, const char *key, double otherwise)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsNumber(v) ? v->valuedouble : otherwise;
}

static bool flag(const cJSON *object, const char *key)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(object, key));
}

static bool parse_session(const cJSON *j, world_session_t *s)
{
    char agent[8], state[10], reason[161], summary[161];
    memset(s, 0, sizeof(*s));
    copy_string(s->id, sizeof(s->id), j, "id");
    copy_string(agent, sizeof(agent), j, "agent");
    copy_string(state, sizeof(state), j, "state");
    copy_string(s->title, sizeof(s->title), j, "title");
    copy_string(s->project, sizeof(s->project), j, "project");
    copy_string(reason, sizeof(reason), j, "reason");
    copy_string(summary, sizeof(summary), j, "summary");
    s->agent = !strcmp(agent, "codex") ? AGENT_CODEX : !strcmp(agent, "dot") ? AGENT_DOT : AGENT_CLAUDE;
    s->state = !strcmp(state, "busy") ? SESSION_BUSY : !strcmp(state, "waiting") ? SESSION_WAITING
             : !strcmp(state, "done") ? SESSION_DONE : !strcmp(state, "error") ? SESSION_ERROR : SESSION_IDLE;
    clipped(s->activity, sizeof(s->activity), reason[0] ? reason : summary);
    s->since = number(j, "updated", 0);
    s->can_message = flag(j, "can_message");
    return s->id[0] != 0;
}

/* A replacement or an upsert; the hub's order is kept. */
static void put_session(const world_session_t *s)
{
    for (int i = 0; i < s_w->sessions; i++) {
        if (!strcmp(s_w->session[i].id, s->id)) {
            s_w->session[i] = *s;
            return;
        }
    }
    if (s_w->sessions < WORLD_SESSIONS) {
        s_w->session[s_w->sessions++] = *s;
    }
}

static void remove_session(const char *id)
{
    for (int i = 0; i < s_w->sessions; i++) {
        if (!strcmp(s_w->session[i].id, id)) {
            memmove(&s_w->session[i], &s_w->session[i + 1],
                    (size_t)(s_w->sessions - i - 1) * sizeof(s_w->session[0]));
            s_w->sessions--;
            return;
        }
    }
}

static void publish_cards(void)
{
    if (s_card_count) {
        s_w->card = s_cards[0];
    } else {
        s_w->card.pending = false;
    }
}

static void drop_card(const char *id)
{
    for (int i = 0; i < s_card_count; i++) {
        if (!strcmp(s_cards[i].id, id)) {
            memmove(&s_cards[i], &s_cards[i + 1], (size_t)(s_card_count - i - 1) * sizeof(s_cards[0]));
            s_card_count--;
            break;
        }
    }
    publish_cards();
}

static void show_card(const cJSON *j)
{
    world_card_t card = { .pending = true };
    char session[49], kind[12], name[65];
    copy_string(card.id, sizeof(card.id), j, "id");
    if (!card.id[0]) {
        return;
    }
    copy_string(kind, sizeof(kind), j, "kind");
    copy_string(card.title, sizeof(card.title), j, "title");
    copy_string(card.detail, sizeof(card.detail), j, "detail");
    copy_string(card.body, sizeof(card.body), j, "body");
    copy_string(session, sizeof(session), j, "session");
    const cJSON *option = NULL;
    cJSON_ArrayForEach(option, cJSON_GetObjectItemCaseSensitive(j, "options")) {
        if (card.options == WORLD_OPTIONS) {
            return;             /* never show a card with choices missing */
        }
        char role[12];
        __typeof__(card.option[0]) *o = &card.option[card.options++];
        copy_string(o->id, sizeof(o->id), option, "id");
        copy_string(o->label, sizeof(o->label), option, "label");
        copy_string(role, sizeof(role), option, "role");
        o->dismisses = !strcmp(o->id, "dismiss");
        o->refuses = !o->dismisses && (!strcmp(role, "cancel") || !strcmp(role, "destructive"));
    }
    /* Who: the session's agent, else the title the hub gave it. */
    snprintf(card.from, sizeof(card.from), "%.15s", card.title[0] ? card.title : "Agent");
    for (int i = 0; i < s_w->sessions; i++) {
        if (!strcmp(s_w->session[i].id, session)) {
            agent_t a = s_w->session[i].agent;
            snprintf(card.from, sizeof(card.from), "%s", a == AGENT_CODEX ? "Codex" : a == AGENT_DOT ? "Dot" : "Claude");
            snprintf(card.project, sizeof(card.project), "%s", s_w->session[i].project);
        }
    }
    copy_string(name, sizeof(name), j, "title");
    if (!strncmp(name, "ChatGPT Dot", 11)) {
        snprintf(card.from, sizeof(card.from), "Dot");
    }
    for (int i = 0; i < s_card_count; i++) {
        if (!strcmp(s_cards[i].id, card.id)) {
            s_cards[i] = card;
            publish_cards();
            return;
        }
    }
    if (s_card_count == CARD_QUEUE) {
        return;                 /* the hub replays them after the next snapshot */
    }
    s_cards[s_card_count++] = card;
    publish_cards();
}

static const char *room_name(const char *id)
{
    for (int i = 0; i < s_room_count; i++) {
        if (!strcmp(s_rooms[i][0], id)) {
            return s_rooms[i][1];
        }
    }
    return "";
}

/* Case-insensitive, without relying on libc extensions. */
static bool mentions(const char *text, const char *word)
{
    size_t n = strlen(word);
    for (; *text; text++) {
        if (!strncasecmp(text, word, n)) {
            return true;
        }
    }
    return false;
}

static bool contains(const cJSON *array, const char *word)
{
    const cJSON *w = NULL;
    cJSON_ArrayForEach(w, array) {
        if (cJSON_IsString(w) && !strcmp(w->valuestring, word)) {
            return true;
        }
    }
    return false;
}

/* The Orb room a Home room belongs to, or -1. */
static int8_t orb_room_of(const char *home_room)
{
    for (int r = 0; r < s_w->room.rooms; r++) {
        for (int k = 0; k < ROOM_HOMES && s_orb_homes[r][k][0]; k++) {
            if (!strcmp(s_orb_homes[r][k], home_room)) {
                return (int8_t)r;
            }
        }
    }
    return -1;
}

/*
 * What the screen shows: with rooms, the lights of the room the Orb is in;
 * without, the favourites. Fans, buttons and outlets switch but are not lights, and
 * the room's light knob must never run a fan.
 */
static void show_home(void)
{
    world_home_t *h = &s_w->home;
    h->lights = 0;
    h->available = s_all->available;
    for (int i = 0; i < s_all->lights && h->lights < WORLD_LIGHTS; i++) {
        light_t *l = &s_all->light[i];
        l->orb_room = orb_room_of(l->home_room);
        bool wanted = s_room_cap ? l->orb_room >= 0 && l->orb_room == s_w->room.current && !s_all->outlet[i] &&
                                       !mentions(l->name, "fan") && !mentions(l->name, "button")
                                 : s_all->favourite[i];
        if (wanted) {
            h->light[h->lights++] = *l;
        }
    }
    h->scenes = s_all->scenes;
    memcpy(h->scene, s_all->scene, sizeof(h->scene));
}

/* Lights, switches and outlets that can be turned on and off. */
static void home_light(const cJSON *a)
{
    char kind[12];
    copy_string(kind, sizeof(kind), a, "kind");
    if (strcmp(kind, "light") && strcmp(kind, "switch") && strcmp(kind, "outlet")) {
        return;
    }
    const cJSON *writable = cJSON_GetObjectItemCaseSensitive(a, "writable");
    if (!contains(writable, "on") || s_staging->lights == ALL_LIGHTS) {
        return;
    }
    light_t *l = &s_staging->light[s_staging->lights];
    memset(l, 0, sizeof(*l));
    copy_string(l->id, sizeof(l->id), a, "id");
    copy_string(l->name, sizeof(l->name), a, "name");
    copy_string(l->home_room, sizeof(l->home_room), a, "room");
    snprintf(l->room, sizeof(l->room), "%s", room_name(l->home_room));
    l->reachable = flag(a, "reachable");
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(a, "state");
    l->on = flag(state, "on");
    l->brightness = contains(writable, "brightness") ? (int8_t)number(state, "brightness", 100) : -1;
    s_staging->favourite[s_staging->lights] = flag(a, "favourite") && strcmp(kind, "outlet");
    s_staging->outlet[s_staging->lights] = !strcmp(kind, "outlet");
    s_staging->lights++;
}

static void home_snapshot(const cJSON *p)
{
    if (flag(p, "reset")) {
        memset(s_staging, 0, sizeof(*s_staging));
        s_room_count = 0;
    }
    const cJSON *j = NULL;
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(p, "rooms")) {
        if (s_rooms && s_room_count < 16) {
            copy_string(s_rooms[s_room_count][0], 33, j, "id");
            copy_string(s_rooms[s_room_count][1], 33, j, "name");
            s_room_count++;
        }
    }
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(p, "accessories")) {
        home_light(j);
    }
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(p, "scenes")) {
        if (flag(j, "favourite") && s_staging->scenes < WORLD_SCENES) {
            copy_string(s_staging->scene[s_staging->scenes].id, 17, j, "id");
            copy_string(s_staging->scene[s_staging->scenes].name, 33, j, "name");
            s_staging->scenes++;
        }
    }
    if (!flag(p, "more")) {
        s_staging->available = flag(p, "available");
        memcpy(s_all, s_staging, sizeof(*s_all));
        s_w->home.shown = true;
        show_home();
    }
}

static void home_state(const char *id, const cJSON *state, const cJSON *reachable)
{
    for (int i = 0; i < s_all->lights; i++) {
        light_t *l = &s_all->light[i];
        if (strcmp(l->id, id)) {
            continue;
        }
        const cJSON *on = cJSON_GetObjectItemCaseSensitive(state, "on");
        if (cJSON_IsBool(on)) {
            l->on = cJSON_IsTrue(on);
        }
        if (l->brightness >= 0) {
            l->brightness = (int8_t)number(state, "brightness", l->brightness);
        }
        if (cJSON_IsBool(reachable)) {
            l->reachable = cJSON_IsTrue(reachable);
        }
    }
    show_home();
}

/* Which room the Orb is in, and the rooms it could be in. */
static void room_state(const cJSON *p)
{
    world_room_t *r = &s_w->room;
    char current[17];
    copy_string(current, sizeof(current), p, "current");
    r->shown = true;
    r->rooms = 0;
    r->current = -1;
    const cJSON *j = NULL;
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(p, "rooms")) {
        if (r->rooms == WORLD_ROOMS) {
            break;
        }
        copy_string(r->room[r->rooms].id, sizeof(r->room[0].id), j, "id");
        copy_string(r->room[r->rooms].name, sizeof(r->room[0].name), j, "name");
        memset(s_orb_homes[r->rooms], 0, sizeof(s_orb_homes[0]));
        int k = 0;
        const cJSON *home = NULL;
        cJSON_ArrayForEach(home, cJSON_GetObjectItemCaseSensitive(j, "home_rooms")) {
            if (k < ROOM_HOMES && cJSON_IsString(home)) {
                snprintf(s_orb_homes[r->rooms][k++], 17, "%s", home->valuestring);
            }
        }
        if (!strcmp(r->room[r->rooms].id, current)) {
            r->current = r->rooms;
        }
        r->rooms++;
    }
    show_home();
}

/* A request for the link task to send once online; dropped when offline. */
static void outbox(const char *method, cJSON *params)
{
    if (!atomic_load(&s_online) || s_outbox_count == OUTBOX) {
        cJSON_Delete(params);
        return;
    }
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "m", method);
    cJSON_AddItemToObject(m, "p", params);
    char *text = cJSON_PrintUnformatted(m);
    cJSON_Delete(m);
    if (text) {
        s_outbox[s_outbox_count++] = text;
    }
}

static sky_t sky(const cJSON *j)
{
    static const char *const NAMES[] = { "clear", "partly_cloudy", "cloudy", "fog", "drizzle", "rain", "snow", "thunder" };
    char c[16];
    copy_string(c, sizeof(c), j, "condition");
    for (int i = 0; i < 8; i++) {
        if (!strcmp(c, NAMES[i])) {
            return (sky_t)i;
        }
    }
    return SKY_CLOUDY;
}

static void weather(const cJSON *j)
{
    world_weather_t w = { .available = flag(j, "available"), .stale = flag(j, "stale") };
    if (w.available) {
        w.temperature = (int)lround(number(j, "temperature", 0));
        w.high = (int)lround(number(j, "high", w.temperature));
        w.low = (int)lround(number(j, "low", w.temperature));
        copy_string(w.label, sizeof(w.label), j, "label");
        w.sky = sky(j);
        w.day = flag(j, "is_day");
        const cJSON *hour = NULL;
        cJSON_ArrayForEach(hour, cJSON_GetObjectItemCaseSensitive(j, "hourly")) {
            if (w.hours < WORLD_HOURS) {
                w.hour[w.hours].at = number(hour, "hour", 0);
                w.hour[w.hours].temperature = (int)lround(number(hour, "temperature", 0));
                w.hour[w.hours].sky = sky(hour);
                w.hour[w.hours].day = flag(hour, "is_day");
                w.hours++;
            }
        }
    }
    s_w->weather = w;
}

static void voice_fail(const char *why)
{
    s_w->voice.state = VOICE_FAILED;
    snprintf(s_w->voice.text, sizeof(s_w->voice.text), "%s", why);
}

static bool voice_event_is_ours(const cJSON *p)
{
    return s_w->voice.state != VOICE_OFF && (uint16_t)number(p, "stream", 0) == s_stream;
}

static void now_playing(const cJSON *p)
{
    world_music_t m = { 0 };
    copy_string(m.title, sizeof(m.title), p, "title");
    copy_string(m.artist, sizeof(m.artist), p, "artist");
    m.shown = m.title[0] != 0;
    m.playing = flag(p, "playing");
    m.volume = (int)lround(number(p, "volume", 0));
    s_w->music = m;
}

/* "#RRGGBB" as the panel's colour; white when it is anything else. */
static uint16_t hex_color(const char *s)
{
    unsigned v;
    if (s[0] != '#' || strlen(s) != 7 || sscanf(s + 1, "%6x", &v) != 1) {
        return 0xFFFF;
    }
    return (uint16_t)((v >> 19 & 31) << 11 | (v >> 10 & 63) << 5 | (v >> 3 & 31));
}

static void agenda(const cJSON *p)
{
    world_agenda_t *a = &s_w->agenda;
    memset(a, 0, sizeof(*a));
    a->available = flag(p, "available");
    const cJSON *e = NULL;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(p, "events")) {
        if (a->events < WORLD_EVENTS) {
            char color[8];
            copy_string(color, sizeof(color), e, "color");
            copy_string(a->event[a->events].title, sizeof(a->event[0].title), e, "title");
            a->event[a->events].start = number(e, "start", 0);
            a->event[a->events].end = number(e, "end", 0);
            a->event[a->events].color = hex_color(color);
            a->events++;
        }
    }
}

/* The card for a to-do; false when it is not one the ring can show. */
static bool todo(const cJSON *j)
{
    world_todo_t *d = &s_w->voice.todo;
    memset(d, 0, sizeof(*d));
    copy_string(d->title, sizeof(d->title), j, "title");
    copy_string(d->list, sizeof(d->list), j, "list");
    const cJSON *name = NULL;
    cJSON_ArrayForEach(name, cJSON_GetObjectItemCaseSensitive(j, "stops")) {
        if (cJSON_IsString(name) && d->stops < WORLD_STOPS) {
            snprintf(d->stop_name[d->stops++], sizeof(d->stop_name[0]), "%s", name->valuestring);
        }
    }
    d->stop = (int)number(j, "stop", -1);
    return d->title[0] && d->stops >= 2 && d->stop >= 0 && d->stop < d->stops;
}

/* An offer from the hub. "ask" needs a person and Orb 2 has no screen for it
 * yet, so such an offer waits on the Mac. */
static void offer(const cJSON *p)
{
    char install[8], url[192];
    copy_string(install, sizeof(install), p, "install");
    if (!flag(p, "available") || (strcmp(install, "now") && strcmp(install, "idle"))) {
        return;
    }
    ota_offer_t o = { .size = (uint32_t)number(p, "size", 0) };
    copy_string(o.version, sizeof(o.version), p, "version");
    copy_string(o.build, sizeof(o.build), p, "build");
    copy_string(o.sha256, sizeof(o.sha256), p, "sha256");
    copy_string(url, sizeof(url), p, "url");
    /* Only the path: the address and certificate stay the paired hub's. */
    const char *path = strstr(url, "/v1/firmware/");
    if (!path) {
        return;
    }
    snprintf(o.path, sizeof(o.path), "%s", path);
    s_offer = o;
    s_offer_when_idle = !strcmp(install, "idle");
    s_offer_waiting = true;
}

/* On the sound task: note it, and the link task tells the hub. */
static void speech_done(const char *why)
{
    s_speak_why = why;
    atomic_store(&s_speak_done, atomic_exchange(&s_speak_stream, 0));
}

static void event(const char *name, const cJSON *p)
{
    world_session_t session;
    char id[65];
    if (!strcmp(name, "sessions.snapshot")) {
        if (flag(p, "reset")) {
            /* A snapshot replaces sessions and cards; live cards follow it. */
            s_w->sessions = 0;
            s_card_count = 0;
            publish_cards();
        }
        const cJSON *j = NULL;
        cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(p, "sessions")) {
            if (parse_session(j, &session)) {
                put_session(&session);
            }
        }
    } else if (!strcmp(name, "session.update")) {
        if (parse_session(cJSON_GetObjectItemCaseSensitive(p, "session"), &session)) {
            put_session(&session);
        }
    } else if (!strcmp(name, "session.remove")) {
        copy_string(id, sizeof(id), p, "id");
        remove_session(id);
    } else if (!strcmp(name, "sessions.summary")) {
        s_w->idle_sessions = (int)number(p, "idle", 0);
    } else if (!strcmp(name, "card.show")) {
        show_card(p);
    } else if (!strcmp(name, "card.cancel")) {
        copy_string(id, sizeof(id), p, "card");
        drop_card(id);
    } else if (!strcmp(name, "home.snapshot")) {
        home_snapshot(p);
    } else if (!strcmp(name, "home.update")) {
        copy_string(id, sizeof(id), p, "id");
        home_state(id, cJSON_GetObjectItemCaseSensitive(p, "state"), cJSON_GetObjectItemCaseSensitive(p, "reachable"));
    } else if (!strcmp(name, "weather.state")) {
        weather(p);
    } else if (!strcmp(name, "agenda.state")) {
        agenda(p);
    } else if (!strcmp(name, "assistant.notice")) {
        copy_string(s_w->notice, sizeof(s_w->notice), p, "text");
        s_w->notice_count++;
    } else if (!strcmp(name, "ota.available")) {
        offer(p);
    } else if (!strcmp(name, "nowplaying.snapshot")) {
        now_playing(p);
    } else if (!strcmp(name, "room.state")) {
        room_state(p);
    } else if (!strcmp(name, "voice.result") && voice_event_is_ours(p)) {
        copy_string(s_w->voice.text, sizeof(s_w->voice.text), p, "text");
        /* The assistant acts on it; everything else is read before it goes. */
        if (strcmp(s_w->voice.target, "assistant")) {
            s_w->voice.state = VOICE_REVIEW;
        }
    } else if (!strcmp(name, "voice.reply") && voice_event_is_ours(p)) {
        char kind[8];
        copy_string(kind, sizeof(kind), p, "kind");
        copy_string(s_w->voice.reply, sizeof(s_w->voice.reply), p, "text");
        s_w->voice.final = flag(p, "final");
        /* A room command or a timer is confirmed by a chime, not a voice. */
        s_w->voice.kind = !strcmp(kind, "room") ? REPLY_ROOM : !strcmp(kind, "timer") ? REPLY_TIMER
                           : !strcmp(kind, "game") ? REPLY_GAME : REPLY_TEXT;
        if (!strcmp(kind, "todo") && todo(cJSON_GetObjectItemCaseSensitive(p, "todo"))) {
            s_w->voice.kind = REPLY_TODO;
        }
        if (s_w->voice.final && s_w->voice.kind != REPLY_TEXT) {
            s_w->confirm_count++;
        }
        s_w->voice.state = !strcmp(kind, "error") && s_w->voice.final ? VOICE_FAILED : VOICE_REPLY;
        if (s_w->voice.state == VOICE_FAILED) {
            snprintf(s_w->voice.text, sizeof(s_w->voice.text), "%s", s_w->voice.reply);
        }
    } else if (!strcmp(name, "voice.speak")) {
        unsigned stream = (unsigned)number(p, "stream", 0), rate = (unsigned)number(p, "rate", 0);
        if (s_speaker.begin && stream && (rate == 16000 || rate == 24000)) {
            atomic_store(&s_speak_stream, 0);
            s_speak_seq = 0;
            if (s_speaker.begin(rate, speech_done)) {
                atomic_store(&s_speak_stream, stream);
            }
        }
        return;
    } else if (!strcmp(name, "voice.speak.end")) {
        if (s_speaker.end && (unsigned)number(p, "stream", 0) == atomic_load(&s_speak_stream)) {
            s_speaker.end();
        }
        return;
    } else if (!strcmp(name, "voice.speak.stop")) {
        if (s_speaker.stop && (unsigned)number(p, "stream", 0) == atomic_load(&s_speak_stream)) {
            s_speaker.stop();
        }
        return;
    } else if (!strcmp(name, "assistant.job")) {
        char state[10];
        copy_string(state, sizeof(state), p, "state");
        world_job_t *job = &s_w->job;
        copy_string(job->session, sizeof(job->session), p, "session");
        copy_string(job->title, sizeof(job->title), p, "title");
        job->state = !strcmp(state, "waiting") ? JOB_WAITING : !strcmp(state, "done") ? JOB_DONE
                   : !strcmp(state, "failed") ? JOB_FAILED : JOB_RUNNING;
        job->count++;
    } else if (!strcmp(name, "assistant.do")) {
        static const char *const ACTS[] = { "", "timer_cancel", "timer_pause", "timer_resume", "timer_add", "show",
                                            "volume", "volume_by" };
        char act[16];
        copy_string(act, sizeof(act), p, "action");
        for (int i = 1; i < 8; i++) {
            if (!strcmp(act, ACTS[i])) {
                s_w->act = (act_t)i;
                s_w->act_value = (int)number(p, "value", 0);
                s_w->act_count++;
            }
        }
    } else if (!strcmp(name, "assistant.play")) {
        static const char *const GAMES[] = { "vault", "echo", "tether", "ward" };
        char game[8];
        copy_string(game, sizeof(game), p, "game");
        for (int i = 0; i < 4; i++) {
            if (!strcmp(game, GAMES[i])) {
                s_w->play = i;
                s_w->play_count++;
            }
        }
    } else if (!strcmp(name, "assistant.timer")) {
        int seconds = (int)number(p, "seconds", 0);
        if (seconds > 0 && seconds <= 86400) {
            s_w->timer_seconds = seconds;
            s_w->timer_count++;
        }
    } else if (!strcmp(name, "voice.error") && voice_event_is_ours(p)) {
        char code[16];
        copy_string(code, sizeof(code), p, "code");
        voice_fail(!strcmp(code, "no_speech") ? "Didn't hear anything" : "Couldn't write it down");
    } else {
        return;
    }
    atomic_store(&s_changed, true);
}

/* The hub's own requests: answer the few that mean something without a reboot. */
static int arg_int(const cJSON *args, int i, int lo, int hi, bool *ok)
{
    const cJSON *v = cJSON_GetArrayItem(args, i);
    if (!cJSON_IsNumber(v) || v->valuedouble != (int)v->valuedouble || v->valuedouble < lo || v->valuedouble > hi) {
        *ok = false;
        return 0;
    }
    return (int)v->valuedouble;
}

/*
 * A developer command from the hub, as the USB line it stands for. Touches
 * are injected, so they can open screens but never answer, switch or record.
 * Returns an error code, or NULL when accepted.
 */
static const char *devtools_request(const char *method, const cJSON *p)
{
    if (!s_devtools_cap) {
        return "unsupported";
    }
    const cJSON *stream = cJSON_GetObjectItemCaseSensitive(p, "stream");
    const cJSON *args = cJSON_GetObjectItemCaseSensitive(p, "args");
    if (!cJSON_IsNumber(stream) || stream->valuedouble < 1 || !cJSON_IsArray(args)) {
        return "bad_request";
    }
    if (s_job.waiting || s_job.shooting) {
        return "busy";
    }
    const char *name = method + strlen("devtools.");
    int n = cJSON_GetArraySize(args);
    bool ok = true;
    char line[96] = "";
    if (!strcmp(name, "shot") && n == 0) {
        snprintf(line, sizeof(line), "shot");
    } else if (!strcmp(name, "tap") && n == 2) {
        int x = arg_int(args, 0, 0, 465, &ok), y = arg_int(args, 1, 0, 465, &ok);
        snprintf(line, sizeof(line), "tap %d %d", x, y);
    } else if (!strcmp(name, "hold") && n == 3) {
        int x = arg_int(args, 0, 0, 465, &ok), y = arg_int(args, 1, 0, 465, &ok);
        int ms = arg_int(args, 2, 1, 5000, &ok);
        snprintf(line, sizeof(line), "swipe %d %d %d %d %d", x, y, x, y, ms);
    } else if (!strcmp(name, "swipe") && n == 5) {
        int a = arg_int(args, 0, 0, 465, &ok), b = arg_int(args, 1, 0, 465, &ok);
        int c = arg_int(args, 2, 0, 465, &ok), d = arg_int(args, 3, 0, 465, &ok);
        int ms = arg_int(args, 4, 1, 5000, &ok);
        snprintf(line, sizeof(line), "swipe %d %d %d %d %d", a, b, c, d, ms);
    } else if (!strcmp(name, "press") && n == 2) {
        const cJSON *button = cJSON_GetArrayItem(args, 0);
        ok = cJSON_IsString(button) && (!strcmp(button->valuestring, "pwr") || !strcmp(button->valuestring, "boot"));
        snprintf(line, sizeof(line), "%s", ok && !strcmp(button->valuestring, "boot") ? "back" : "face");
    } else if ((!strcmp(name, "wake") || !strcmp(name, "usbreattach")) && n == 0) {
        snprintf(line, sizeof(line), "%s", name);
    } else if ((!strcmp(name, "heap") || !strcmp(name, "power") || !strcmp(name, "top")) && n == 0) {
        snprintf(line, sizeof(line), "status");
    } else {
        return strncmp(name, "shot", 4) && strncmp(name, "tap", 3) ? "unknown_method" : "bad_request";
    }
    if (!ok) {
        return "bad_request";
    }
    s_job = (__typeof__(s_job)){ .waiting = true, .stream = (uint32_t)stream->valuedouble,
                                 .started = esp_timer_get_time() };
    snprintf(s_job.line, sizeof(s_job.line), "%s", line);
    return NULL;
}

static void request(int id, const char *method, const cJSON *p)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "t", "res");
    cJSON_AddNumberToObject(r, "id", id);
    const char *error = !strcmp(method, "device.ping") ? NULL
                      : !strncmp(method, "devtools.", 9) ? devtools_request(method, p)
                      : "unknown_method";
    cJSON_AddBoolToObject(r, "ok", error == NULL);
    if (!error) {
        cJSON *result = cJSON_AddObjectToObject(r, "r");
        if (!strcmp(method, "device.ping")) {
            cJSON_AddNumberToObject(result, "uptime_s", (double)(esp_timer_get_time() / 1000000));
        } else {
            cJSON_AddBoolToObject(result, "accepted", true);
        }
    } else {
        cJSON *e = cJSON_AddObjectToObject(r, "e");
        cJSON_AddStringToObject(e, "code", error);
        cJSON_AddStringToObject(e, "msg", "not available");
    }
    send_json(r);
}

/* True while the connection should stay. */
static bool handle(const char *text)
{
    cJSON *m = cJSON_Parse(text);
    if (!m) {
        return true;
    }
    char type[4], method[24];
    copy_string(type, sizeof(type), m, "t");
    copy_string(method, sizeof(method), m, "m");
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(m, "p");
    bool keep = true;
    s_messages++;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!strcmp(type, "evt")) {
        event(method, p);
    } else if (!strcmp(type, "res") && (int)number(m, "id", 0) == 1) {
        if (flag(m, "ok")) {
            const cJSON *caps = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(m, "r"), "caps");
            s_room_cap = contains(caps, "room");
            /* The hub is on the LAN and always answers: its clock beats waiting for SNTP. */
            const cJSON *hub_time = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(m, "r"), "time_ms");
            if (cJSON_IsNumber(hub_time) && hub_time->valuedouble > 1.7e12) {
                net_set_time((int64_t)hub_time->valuedouble);
            }
            s_devtools_cap = s_devtools.command && contains(caps, "devtools");     /* dev channel only */
            atomic_store(&s_online, true);
            s_w->online = true;
            s_w->waking = false;
            int64_t woke = atomic_exchange(&s_woke_at, 0);
            if (woke) {
                printf("LINK back %lld ms after waking\n", (esp_timer_get_time() - woke) / 1000);
            }
            atomic_store(&s_changed, true);
        } else {
            keep = false;       /* unauthorized: try again later, keep the pairing */
        }
    } else if (!strcmp(type, "res") && s_todo_request && (int)number(m, "id", 0) == s_todo_request) {
        s_todo_request = 0;
        if (!flag(m, "ok") && !strcmp(s_todo_action, "undo")) {
            snprintf(s_w->notice, sizeof(s_w->notice), "Too late to undo");
            s_w->notice_count++;
            atomic_store(&s_changed, true);
        }
    } else if (!strcmp(type, "res") && s_switch_request && (int)number(m, "id", 0) == s_switch_request) {
        const cJSON *r = cJSON_GetObjectItemCaseSensitive(m, "r");
        if (flag(m, "ok")) {
            char id[17];
            copy_string(id, sizeof(id), r, "id");
            home_state(id, cJSON_GetObjectItemCaseSensitive(r, "state"), NULL);
        }
        s_switch_request = 0;
        atomic_store(&s_changed, true);    /* a failure undoes the optimistic switch */
    } else if (!strcmp(type, "res") && s_begin_request && (int)number(m, "id", 0) == s_begin_request) {
        s_begin_request = 0;
        if (!flag(m, "ok") && s_w->voice.state != VOICE_OFF) {
            voice_fail("The Mac can't listen now");
            atomic_store(&s_changed, true);
        }
    } else if (!strcmp(type, "res") && s_end_request && (int)number(m, "id", 0) == s_end_request) {
        s_end_request = 0;
        if (!flag(m, "ok") && s_w->voice.state == VOICE_WORKING) {
            voice_fail("Couldn't write it down");
            atomic_store(&s_changed, true);
        }
    } else if (!strcmp(type, "res") && s_send_request && (int)number(m, "id", 0) == s_send_request) {
        s_send_request = 0;
        if (s_w->voice.state == VOICE_SENDING) {
            char status[12];
            copy_string(status, sizeof(status), cJSON_GetObjectItemCaseSensitive(m, "r"), "status");
            if (flag(m, "ok") && strcmp(status, "failed")) {
                s_w->voice.state = VOICE_SENT;
                snprintf(s_w->voice.text, sizeof(s_w->voice.text), "%s",
                         !strcmp(status, "queued") ? "Queued" : "Sent");
            } else {
                voice_fail("It wasn't sent");
            }
            atomic_store(&s_changed, true);
        }
    }
    if (!strcmp(type, "res") && flag(m, "ok")) {
        /* Any accepted Home write says what the accessory now is. */
        const cJSON *r = cJSON_GetObjectItemCaseSensitive(m, "r");
        const cJSON *state = cJSON_GetObjectItemCaseSensitive(r, "state");
        char id[17];
        copy_string(id, sizeof(id), r, "id");
        if (id[0] && cJSON_IsObject(state)) {
            printf("HOME accepted %s\n", id);
            home_state(id, state, NULL);
            atomic_store(&s_changed, true);
        }
        const cJSON *current = cJSON_GetObjectItemCaseSensitive(r, "current");
        if (cJSON_IsString(current)) {
            for (int i = 0; i < s_w->room.rooms; i++) {
                if (!strcmp(s_w->room.room[i].id, current->valuestring)) {
                    s_w->room.current = i;
                }
            }
            show_home();
            atomic_store(&s_changed, true);
        }
    }
    xSemaphoreGive(s_lock);
    if (!strcmp(type, "req")) {
        request((int)number(m, "id", 0), method, p);
    }
    cJSON_Delete(m);
    return keep;
}

/* ---- the connection ----------------------------------------------------- */

static void post(char *text)
{
    message_t msg = { text };
    if (xQueueSend(s_inbox, &msg, pdMS_TO_TICKS(100)) != pdTRUE) {
        free(text);
    }
}

/* The first account of a failure is the one that explains it. */
static void blame(const char *why)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);     /* the socket's task and ours */
    if (!s_why[0]) {
        snprintf(s_why, sizeof(s_why), "%s", why);
    }
    xSemaphoreGive(s_lock);
}

static void note_socket(int32_t id, const esp_websocket_event_data_t *e)
{
    const esp_websocket_error_codes_t *x = &e->error_handle;
    char why[64];
    /* The client raises ERROR before it fills in the cause; DISCONNECTED has it. */
    if (id == WEBSOCKET_EVENT_ERROR && x->error_type == WEBSOCKET_ERROR_TYPE_NONE) {
        return;
    }
    switch (x->error_type) {
    case WEBSOCKET_ERROR_TYPE_PONG_TIMEOUT:
        snprintf(why, sizeof(why), "no pong");
        break;
    case WEBSOCKET_ERROR_TYPE_HANDSHAKE:
        snprintf(why, sizeof(why), "handshake, HTTP %d", x->esp_ws_handshake_status_code);
        break;
    case WEBSOCKET_ERROR_TYPE_SERVER_CLOSE:
        snprintf(why, sizeof(why), "hub closed, code %d", e->close_status_code);
        break;
    case WEBSOCKET_ERROR_TYPE_TCP_TRANSPORT:
        snprintf(why, sizeof(why), "transport: errno %d, %s, tls -0x%x", x->esp_transport_sock_errno,
                 esp_err_to_name(x->esp_tls_last_esp_err), (unsigned)-x->esp_tls_stack_err);
        break;
    default:
        snprintf(why, sizeof(why), id == WEBSOCKET_EVENT_CLOSED ? "closed, code %d" : "disconnected, code %d",
                 e->close_status_code);
    }
    blame(why);
}

static void on_socket(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    static char *buffer;
    static bool skipping;
    const esp_websocket_event_data_t *e = data;
    if (id == WEBSOCKET_EVENT_CONNECTED) {
        post(strdup(""));       /* time to say hello */
    } else if (id == WEBSOCKET_EVENT_DISCONNECTED || id == WEBSOCKET_EVENT_CLOSED || id == WEBSOCKET_EVENT_ERROR) {
        note_socket(id, e);
        post(NULL);
    } else if (id == WEBSOCKET_EVENT_DATA && e->op_code == 2 && e->payload_offset == 0 &&
               e->data_len == e->payload_len && e->data_len > 7 && e->data_len <= 7 + 1024 && !(e->data_len & 1)) {
        /* 0x02, stream and sequence big-endian, then PCM16: straight to the speaker. */
        const uint8_t *b = (const uint8_t *)e->data_ptr;
        unsigned stream = (unsigned)b[1] << 8 | b[2];
        uint32_t seq = (uint32_t)b[3] << 24 | (uint32_t)b[4] << 16 | (uint32_t)b[5] << 8 | b[6];
        if (b[0] == 0x02 && stream && stream == atomic_load(&s_speak_stream)) {
            /* A gap or a full buffer fails the reply closed rather than garble it. */
            if (seq != s_speak_seq++ || !s_speaker.feed((const int16_t *)(b + 7), (e->data_len - 7) / 2)) {
                s_speaker.stop();
            }
        }
    } else if (id == WEBSOCKET_EVENT_DATA && (e->op_code == 1 || e->op_code == 0) && e->payload_len > 0) {
        if (e->payload_offset == 0) {
            free(buffer);
            skipping = e->payload_len > MESSAGE_MAX;
            buffer = skipping ? NULL : heap_caps_malloc(e->payload_len + 1, MALLOC_CAP_SPIRAM);
        }
        if (buffer && !skipping && e->payload_offset + e->data_len <= e->payload_len) {
            memcpy(buffer + e->payload_offset, e->data_ptr, e->data_len);
            if (e->payload_offset + e->data_len == e->payload_len) {
                buffer[e->payload_len] = 0;
                post(buffer);
                buffer = NULL;
            }
        }
    }
}

/* The handshake's arithmetic fails, most times, when the clock changes speed
 * under it: full speed, and no sleep, from the first packet to the hub's yes. */
static void steady(bool on)
{
    if (s_steady && on != s_steady_held && (on ? esp_pm_lock_acquire(s_steady) : esp_pm_lock_release(s_steady)) == ESP_OK) {
        s_steady_held = on;
    }
}

static bool network_up(void)
{
    esp_netif_ip_info_t ip;
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    return sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr;
}

static cJSON *stream_params(void)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "stream", s_stream);
    return p;
}

/* 0x01, stream and sequence big-endian, then PCM16 little-endian. */
static bool send_audio(void)
{
    uint8_t frame[7 + VOICE_PAYLOAD];
    /* A few frames at a time: cards and Cancel must get a turn on a slow link. */
    for (int burst = 0; burst < 8; burst++) {
        size_t waiting = xStreamBufferBytesAvailable(s_audio);
        if (!waiting || (waiting < VOICE_PAYLOAD && !atomic_load(&s_voice_finished))) {
            return true;
        }
        size_t n = xStreamBufferReceive(s_audio, frame + 7, VOICE_PAYLOAD, 0);
        frame[0] = 0x01;
        frame[1] = (uint8_t)(s_stream >> 8);
        frame[2] = (uint8_t)s_stream;
        for (int i = 0; i < 4; i++) {
            frame[3 + i] = (uint8_t)(s_sequence >> (24 - 8 * i));
        }
        s_sequence++;
        if (esp_websocket_client_send_bin(s_ws, (const char *)frame, (int)(7 + n), pdMS_TO_TICKS(2000)) < 0) {
            return false;
        }
    }
    return true;
}

/* Everything voice owes the hub, in order. */
static void voice_step(void)
{
    if (atomic_exchange(&s_voice_cancel, false) && s_stream) {
        send_json(envelope("req", "voice.cancel", stream_params()));
        atomic_store(&s_voice_ending, false);
    }
    if (atomic_exchange(&s_voice_begin, false)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        cJSON *p = stream_params();
        cJSON_AddStringToObject(p, "target", s_w->voice.target);
        xSemaphoreGive(s_lock);
        s_sequence = 0;
        s_begin_request = s_next_id;
        send_json(envelope("req", "voice.begin", p));
        atomic_store(&s_voice_ending, true);
    }
    if (atomic_load(&s_voice_ending)) {
        if (!send_audio()) {
            return;
        }
        if (atomic_load(&s_voice_finished) && !xStreamBufferBytesAvailable(s_audio)) {
            atomic_store(&s_voice_ending, false);
            if (!s_sequence) {
                send_json(envelope("req", "voice.cancel", stream_params()));
                xSemaphoreTake(s_lock, portMAX_DELAY);
                if (s_w->voice.state != VOICE_OFF) {
                    voice_fail("Didn't hear anything");
                    atomic_store(&s_changed, true);
                }
                xSemaphoreGive(s_lock);
                return;
            }
            s_end_request = s_next_id;
            send_json(envelope("req", "voice.end", stream_params()));
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (s_w->voice.state == VOICE_LISTENING) {
                s_w->voice.state = VOICE_WORKING;     /* the minute ran out */
                atomic_store(&s_changed, true);
            }
            xSemaphoreGive(s_lock);
        }
    }
    if (atomic_exchange(&s_voice_send, false)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        cJSON *p = stream_params();
        cJSON_AddStringToObject(p, "target", s_w->voice.target);
        cJSON_AddStringToObject(p, "text", s_w->voice.text);
        xSemaphoreGive(s_lock);
        s_send_request = s_next_id;
        send_json(envelope("req", "message.send", p));
    }
}

/* Up to 50 console lines a second to the hub's per-device log. */
static void log_step(void)
{
    static int64_t sent_at;
    int64_t now = esp_timer_get_time();
    if (!s_log || now - sent_at < 1000000) {
        return;
    }
    sent_at = now;
    cJSON *lines = cJSON_CreateArray();
    portENTER_CRITICAL(&s_log_lock);
    int n = s_log_count < 50 ? s_log_count : 50;
    char (*copy)[LOG_WIDTH] = n ? heap_caps_malloc((size_t)n * LOG_WIDTH, MALLOC_CAP_SPIRAM) : NULL;
    for (int i = 0; copy && i < n; i++) {
        memcpy(copy[i], s_log[(s_log_head + LOG_LINES - s_log_count + i) % LOG_LINES], LOG_WIDTH);
    }
    if (copy) {
        s_log_count -= n;
    }
    portEXIT_CRITICAL(&s_log_lock);
    for (int i = 0; copy && i < n; i++) {
        cJSON_AddItemToArray(lines, cJSON_CreateString(copy[i]));
    }
    free(copy);
    if (!n) {
        cJSON_Delete(lines);
        return;
    }
    cJSON *p = cJSON_CreateObject();
    cJSON_AddItemToObject(p, "lines", lines);
    send_json(envelope("evt", "log.batch", p));
}

static void devtools_output(const char *text)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "stream", s_job.stream);
    cJSON_AddNumberToObject(p, "seq", s_job.seq++);
    cJSON_AddStringToObject(p, "text", text);
    send_json(envelope("evt", "devtools.output", p));
}

static void devtools_done(bool ok, const char *code)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "stream", s_job.stream);
    cJSON_AddBoolToObject(p, "ok", ok);
    if (!ok) {
        cJSON_AddStringToObject(p, "code", code);
    }
    send_json(envelope("evt", "devtools.done", p));
    s_job.waiting = s_job.shooting = false;
}

/* The screenshot as the USB tool frames it: header with CRC32, then 192-byte base64 lines. */
static void devtools_send_shot(uint8_t *image)
{
    char header[80];
    snprintf(header, sizeof(header), "@@ORBSHOT BEGIN %d %d rgb565le 192 %d %08" PRIx32 "\n", GFX_SIZE, GFX_SIZE,
             DEVLINK_SHOT_BYTES, esp_rom_crc32_le(0, image, DEVLINK_SHOT_BYTES));
    devtools_output(header);
    char *text = heap_caps_malloc(2048 + 1, MALLOC_CAP_SPIRAM);
    size_t used = 0;
    bool ok = text != NULL;
    for (int index = 0, at = 0; ok && at < DEVLINK_SHOT_BYTES; index++, at += 192) {
        size_t len = DEVLINK_SHOT_BYTES - at < 192 ? DEVLINK_SHOT_BYTES - at : 192, out = 0;
        unsigned char b64[260];
        mbedtls_base64_encode(b64, sizeof(b64), &out, image + at, len);
        if (used + 7 + out + 1 > 2048) {
            text[used] = 0;
            devtools_output(text);
            used = 0;
        }
        used += (size_t)snprintf(text + used, 2048 + 1 - used, "@@%05x %.*s\n", index, (int)out, b64);
    }
    if (ok && used) {
        text[used] = 0;
        devtools_output(text);
    }
    free(text);
    free(image);
    if (ok) {
        devtools_output("@@ORBSHOT END\n");
    }
    devtools_done(ok, "internal");
}

/* Runs the accepted developer command, and reports when it is done. */
static void devtools_step(void)
{
    if (s_job.shooting) {
        uint8_t *image = s_devtools.shot_take();
        if (image) {
            devtools_send_shot(image);
        } else if (esp_timer_get_time() - s_job.started > 10000000) {
            devtools_output("@@ORBSHOT FAIL no frame\n");
            devtools_done(false, "timeout");
        }
        return;
    }
    if (!s_job.waiting) {
        return;
    }
    s_job.waiting = false;
    if (!strcmp(s_job.line, "shot")) {
        s_devtools.command("wake");     /* a dark panel draws nothing */
        s_devtools.shot_request();
        s_job.shooting = true;
        return;
    }
    s_devtools.command(s_job.line);
    char receipt[128];
    snprintf(receipt, sizeof(receipt), "ok %s\n", s_job.line);
    devtools_output(receipt);
    devtools_done(true, NULL);
}

/* What the screen asked for, oldest first. */
static void outbox_step(void)
{
    for (;;) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        char *text = s_outbox_count ? s_outbox[0] : NULL;
        if (text) {
            memmove(s_outbox, s_outbox + 1, (size_t)(--s_outbox_count) * sizeof(s_outbox[0]));
        }
        xSemaphoreGive(s_lock);
        if (!text) {
            return;
        }
        cJSON *m = cJSON_Parse(text);
        free(text);
        if (m) {
            cJSON *p = cJSON_DetachItemFromObjectCaseSensitive(m, "p");
            char method[24];
            copy_string(method, sizeof(method), m, "m");
            cJSON_Delete(m);
            send_json(envelope("req", method, p));
        }
    }
}

/* Starts a waiting update when allowed, and tells the hub how it goes. */
static void update_step(void)
{
    if (s_offer_waiting && (!s_offer_when_idle || s_power.dark || s_power.dimmed)) {
        const ota_hub_t hub = { .ip = s_pair.ip, .port = s_pair.port, .token = s_pair.token, .cert_pem = s_pair.pem,
                                .common_name = s_pair.host[0] ? s_pair.host : s_pair.ip };
        esp_err_t err = ota_start(&s_offer, &hub, s_power.battery_pct, s_power.charging || s_power.usb);
        if (err == ESP_OK) {
            s_offer_waiting = false;
        } else if (err != ESP_ERR_INVALID_STATE) {
            s_offer_waiting = false;
            ESP_LOGW(TAG, "update not started: %s", esp_err_to_name(err));
        }
    }
    int percent = 0;
    ota_state_t now = ota_state(&percent);
    if (now == OTA_IDLE || ((int)now == s_reported_state && percent < s_reported_percent + 20)) {
        return;
    }
    static const char *const NAMES[] = { "", "downloading", "verifying", "ready", "failed" };
    s_reported_state = (int)now;
    s_reported_percent = percent;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "version", s_offer.version);
    cJSON_AddStringToObject(p, "state", NAMES[now]);
    cJSON_AddNumberToObject(p, "progress", percent);
    send_json(envelope("evt", "ota.report", p));
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_w->update = now == OTA_FAILED ? 0 : percent ? percent : 1;
    xSemaphoreGive(s_lock);
    atomic_store(&s_changed, true);
}

/* One connection, from dial to loss. */
static void session(void)
{
    char uri[64];
    snprintf(uri, sizeof(uri), "wss://%s:%u/v1/link", s_pair.ip, s_pair.port);
    const esp_websocket_client_config_t cfg = {
        .uri = uri,
        .cert_pem = s_pair.pem,
        .cert_common_name = s_pair.host[0] ? s_pair.host : NULL,
        .disable_auto_reconnect = true,
        .task_stack = 6144,
        /* The TLS handshake costs hundreds of milliseconds: run it where the
         * screen loop (11) and its draw worker (10) always come first. */
        .task_prio = 2,
        .task_core_id_set = true,
        .task_core_id = 1,
        .buffer_size = 4096,
        .ping_interval_sec = 15,
        .pingpong_timeout_sec = 30,
        .network_timeout_ms = 8000,
    };
    message_t msg;
    while (xQueueReceive(s_inbox, &msg, 0)) {
        free(msg.text);
    }
    s_ws = esp_websocket_client_init(&cfg);
    if (!s_ws) {
        return;
    }
    s_connects++;
    s_next_id = 1;
    s_why[0] = 0;
    /* Power save delays each of the handshake's round trips: off until online. */
    esp_wifi_set_ps(WIFI_PS_NONE);
    phase("dial");
    snprintf(s_status, sizeof(s_status), "connecting to %s:%u", s_pair.ip, s_pair.port);
    esp_websocket_register_events(s_ws, WEBSOCKET_EVENT_ANY, on_socket, NULL);
    int64_t opened = esp_timer_get_time(), reported = opened;
    if (esp_websocket_client_start(s_ws) == ESP_OK) {
        bool greeted = false;
        for (;;) {
            /* Audio goes out as it arrives: look again soon while recording. */
            if (xQueueReceive(s_inbox, &msg, pdMS_TO_TICKS(atomic_load(&s_voice_ending) ? 20 : 200))) {
                if (!msg.text) {
                    break;
                }
                bool keep = true, was = atomic_load(&s_online);
                if (!msg.text[0]) {
                    phase("connected");
                    greeted = send_hello();
                    keep = greeted;
                } else {
                    keep = handle(msg.text);
                }
                if (!keep) {
                    blame(msg.text[0] ? "hub refused or sent nonsense" : "hello not sent");
                }
                free(msg.text);
                if (!was && atomic_load(&s_online)) {
                    phase("accepted");
                    /* This hello is the health check a new image owes. */
                    if (ota_confirm() == ESP_OK && s_sent_version[0]) {
                        ota_ack_outcome(s_sent_version, s_sent_result);
                    }
                    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
                    steady(false);
                }
                if (!keep) {
                    break;
                }
            }
            int64_t now = esp_timer_get_time();
            if (!atomic_load(&s_online) && now - opened > 15000000) {
                blame("no hello reply");
                break;          /* start over */
            }
            if (atomic_load(&s_online)) {
                snprintf(s_status, sizeof(s_status), "online, %lu messages", (unsigned long)s_messages);
                if (atomic_exchange(&s_report_wanted, false) || now - reported > 60000000) {
                    report();
                    reported = now;
                }
                if (atomic_exchange(&s_switch_wanted, false)) {
                    cJSON *p = cJSON_CreateObject();
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    cJSON_AddStringToObject(p, "id", s_switch_id);
                    cJSON *values = cJSON_AddObjectToObject(p, "values");
                    cJSON_AddBoolToObject(values, "on", s_switch_on);
                    xSemaphoreGive(s_lock);
                    s_switch_request = s_next_id;
                    send_json(envelope("req", "home.set", p));
                }
                unsigned done = atomic_exchange(&s_speak_done, 0);
                if (done) {
                    cJSON *p = cJSON_CreateObject();
                    cJSON_AddNumberToObject(p, "stream", done);
                    cJSON_AddStringToObject(p, "reason", s_speak_why ? s_speak_why : "complete");
                    send_json(envelope("evt", "voice.speak.stopped", p));
                }
                outbox_step();
                if (!s_todo_request && atomic_exchange(&s_todo_wanted, false)) {
                    cJSON *p = cJSON_CreateObject();
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    cJSON_AddNumberToObject(p, "stream", s_todo_stream);
                    cJSON_AddStringToObject(p, "action", s_todo_action);
                    cJSON_AddNumberToObject(p, "stop", s_todo_stop);
                    xSemaphoreGive(s_lock);
                    s_todo_request = s_next_id;
                    send_json(envelope("req", "assistant.todo", p));
                }
                log_step();
                devtools_step();
                voice_step();
                update_step();
                if (atomic_exchange(&s_music_wanted, false)) {
                    cJSON *p = cJSON_CreateObject();
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    cJSON_AddStringToObject(p, "action", s_music_action);
                    if (!strcmp(s_music_action, "volume")) {
                        cJSON_AddNumberToObject(p, "value", s_music_value);
                    }
                    xSemaphoreGive(s_lock);
                    send_json(envelope("req", "nowplaying.control", p));
                }
                if (atomic_exchange(&s_answer_wanted, false)) {
                    cJSON *p = cJSON_CreateObject();
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    cJSON_AddStringToObject(p, "card", s_answer_card);
                    cJSON_AddStringToObject(p, "option", s_answer_option);
                    xSemaphoreGive(s_lock);
                    send_json(envelope("req", "card.answer", p));
                }
            }
        }
    }
    if (!network_up()) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_why[0] = 0;
        xSemaphoreGive(s_lock);
        blame("Wi-Fi lost");
    }
    blame("no reason given");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_lost, sizeof(s_lost), "%s", s_why);
    xSemaphoreGive(s_lock);
    s_lost_at = esp_timer_get_time();
    printf("LINK lost after %lld s: %s\n", (s_lost_at - opened) / 1000000, s_lost);
    esp_websocket_client_destroy(s_ws);
    s_ws = NULL;
    atomic_store(&s_online, false);
    /* A card cannot be answered while offline, so don't offer it. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_w->online = false;
    s_card_count = 0;
    publish_cards();
    s_switch_request = 0;
    for (int i = 0; i < s_outbox_count; i++) {
        free(s_outbox[i]);
    }
    s_outbox_count = 0;
    free(s_devtools.shot_take ? s_devtools.shot_take() : NULL);
    s_job.waiting = s_job.shooting = false;
    s_devtools_cap = false;
    s_all->available = false;
    s_w->home.available = false;
    s_w->music.shown = false;
    /* Speech that has not gone out waits only if the link is on its way back. */
    s_w->waking = atomic_load(&s_resting) || atomic_load(&s_woke_at);
    bool waits = s_w->waking && atomic_load(&s_voice_begin);
    if (!waits) {
        atomic_store(&s_voice_begin, false);
    }
    if (s_w->voice.state != VOICE_OFF && s_w->voice.state != VOICE_SENT && !waits) {
        voice_fail("Lost the Mac");
    }
    s_begin_request = s_end_request = s_send_request = 0;
    if (atomic_exchange(&s_speak_stream, 0) && s_speaker.stop) {
        s_speaker.stop();       /* reconnect cancels buffered audio */
    }
    atomic_store(&s_speak_done, 0);
    if (s_todo_request) {
        s_todo_request = 0;     /* nobody confirmed it: say it again once back */
        atomic_store(&s_todo_wanted, true);
    }
    atomic_store(&s_voice_ending, false);
    atomic_store(&s_voice_send, false);
    atomic_store(&s_voice_cancel, false);
    s_w->weather.stale = true;
    xSemaphoreGive(s_lock);
    atomic_store(&s_changed, true);
}

/* The link had its time to come back and did not: say so, and let go of what waited. */
static void wake_check(void)
{
    int64_t woke = atomic_load(&s_woke_at);
    if (!woke || atomic_load(&s_online) || esp_timer_get_time() - woke < WAKE_US) {
        return;
    }
    atomic_store(&s_woke_at, 0);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_w->waking = false;
    if (atomic_exchange(&s_voice_begin, false) && s_w->voice.state != VOICE_OFF) {
        voice_fail("Mac offline. That wasn't sent.");
    }
    xSemaphoreGive(s_lock);
    atomic_store(&s_changed, true);
}

void link_rest(bool resting)
{
    if (!s_lock || atomic_exchange(&s_resting, resting) == resting) {
        return;
    }
    atomic_store(&s_woke_at, resting ? 0 : esp_timer_get_time());
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_w->waking = true;
    xSemaphoreGive(s_lock);
    atomic_store(&s_changed, true);
    if (s_task) {
        xTaskNotifyGive(s_task);
    }
}

static void link_task(void *arg)
{
    unsigned failures = 0;
    for (;;) {
        wake_check();
        if (!network_up()) {
            /* A network that comes back is a fresh start, not one more failure. */
            failures = 0;
            snprintf(s_status, sizeof(s_status), atomic_load(&s_resting) ? "resting" : "waiting for Wi-Fi");
            /* Coming back, every tenth of a second counts; at rest, none do. */
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(atomic_load(&s_resting) ? 5000 : atomic_load(&s_woke_at) ? 50 : 500));
            continue;
        }
        uint32_t before = s_messages;
        phase("network");
        steady(true);
        session();
        steady(false);
        failures = s_messages > before ? 0 : failures + 1;
        /* The hub is on the same LAN: 1 s doubling to 8 s. */
        uint32_t wait = 1000u << (failures < 3 ? failures : 3);
        snprintf(s_status, sizeof(s_status), "offline, retrying in %lu s", (unsigned long)(wait / 1000));
        ESP_LOGW(TAG, "%s", s_status);
        wait = atomic_load(&s_woke_at) ? 300 : wait;
        for (uint32_t waited = 0; waited < wait && network_up(); waited += 250) {
            vTaskDelay(pdMS_TO_TICKS(250));
        }
    }
}

esp_err_t link_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_inbox = xQueueCreate(16, sizeof(message_t));
    s_audio = xStreamBufferCreateWithCaps(VOICE_BUFFER, 1, MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_audio, ESP_ERR_NO_MEM, TAG, "voice buffer");
    s_rooms = heap_caps_calloc(16, sizeof(*s_rooms), MALLOC_CAP_SPIRAM);
    s_orb_homes = heap_caps_calloc(WORLD_ROOMS, sizeof(*s_orb_homes), MALLOC_CAP_SPIRAM);
    s_w = heap_caps_calloc(1, sizeof(*s_w), MALLOC_CAP_SPIRAM);
    s_all = heap_caps_calloc(1, sizeof(*s_all), MALLOC_CAP_SPIRAM);
    s_staging = heap_caps_calloc(1, sizeof(*s_staging), MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_rooms && s_orb_homes && s_w && s_all && s_staging, ESP_ERR_NO_MEM, TAG, "link world");
    s_w->room.current = -1;
    s_w->live = true;
    atomic_store(&s_changed, true);
    ESP_RETURN_ON_FALSE(s_lock && s_inbox, ESP_ERR_NO_MEM, TAG, "link state");
    /* The hashing hardware takes its DMA channel at first use and keeps it. Take
     * it now: one the sound chips have used and given back makes every TLS
     * handshake fail (seen 2026-12-24, on every start). */
    uint8_t *some = heap_caps_calloc(1, 4096, MALLOC_CAP_SPIRAM), digest[32];
    size_t made = 0;
    if (some && psa_crypto_init() == PSA_SUCCESS) {
        psa_hash_compute(PSA_ALG_SHA_256, some, 4096, digest, sizeof(digest), &made);
    }
    free(some);
    ESP_RETURN_ON_ERROR(load_pairing(), TAG, "pairing");
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), TAG, "mac");
    snprintf(s_device_id, sizeof(s_device_id), "orb-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);
    /* cJSON for 16 KB messages belongs in PSRAM. */
    cJSON_Hooks hooks = { .malloc_fn = malloc, .free_fn = free };
    cJSON_InitHooks(&hooks);
    ESP_RETURN_ON_ERROR(esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "connecting", &s_steady), TAG, "speed lock");
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(link_task, "link", 8192, NULL, 2, &s_task, 1) == pdPASS, ESP_ERR_NO_MEM,
                        TAG, "task");
    return ESP_OK;
}

bool link_world(world_t *out)
{
    if (!s_lock || !atomic_exchange(&s_changed, false)) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = *s_w;
    xSemaphoreGive(s_lock);
    return true;
}

void link_answer(const char *card_id, const char *option_id)
{
    if (!s_lock || !atomic_load(&s_online)) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_answer_card, sizeof(s_answer_card), "%s", card_id);
    snprintf(s_answer_option, sizeof(s_answer_option), "%s", option_id);
    drop_card(card_id);
    xSemaphoreGive(s_lock);
    atomic_store(&s_answer_wanted, true);
    atomic_store(&s_changed, true);
}

void link_switch(const char *light_id, bool on)
{
    if (!s_lock || !atomic_load(&s_online)) {
        atomic_store(&s_changed, true);     /* offline: undo at once */
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_switch_id, sizeof(s_switch_id), "%s", light_id);
    s_switch_on = on;
    xSemaphoreGive(s_lock);
    atomic_store(&s_switch_wanted, true);
}

/* The room's lights to a level: 0 off, -1 on as they were. Dimmable lights
 * take a level; the rest switch. With all of them off, every one comes on. */
void link_room_level(int level)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    world_home_t *h = &s_w->home;
    bool any_on = false;
    for (int i = 0; i < h->lights; i++) {
        any_on |= h->light[i].on && h->light[i].reachable;
    }
    for (int i = 0; i < h->lights; i++) {
        light_t *l = &h->light[i];
        if (!l->reachable || (any_on && !l->on && level > 0)) {
            continue;
        }
        cJSON *p = cJSON_CreateObject();
        cJSON_AddStringToObject(p, "id", l->id);
        cJSON *values = cJSON_AddObjectToObject(p, "values");
        cJSON_AddBoolToObject(values, "on", level != 0);
        if (l->brightness >= 0 && level > 0) {
            cJSON_AddNumberToObject(values, "brightness", level);
        }
        outbox("home.set", p);
    }
    xSemaphoreGive(s_lock);
}

/* One light to a level, 0 off. */
void link_light_level(const char *light_id, int level)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_w->home.lights; i++) {
        light_t *l = &s_w->home.light[i];
        if (strcmp(l->id, light_id) || !l->reachable) {
            continue;
        }
        cJSON *p = cJSON_CreateObject();
        cJSON_AddStringToObject(p, "id", l->id);
        cJSON *values = cJSON_AddObjectToObject(p, "values");
        cJSON_AddBoolToObject(values, "on", level > 0);
        if (l->brightness >= 0 && level > 0) {
            cJSON_AddNumberToObject(values, "brightness", level);
        }
        outbox("home.set", p);
    }
    xSemaphoreGive(s_lock);
}

void link_scene(const char *scene_id)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "id", scene_id);
    outbox("home.scene", p);
    xSemaphoreGive(s_lock);
}

void link_show_samples(void)
{
    if (!s_lock) {
        return;
    }
    double now = (double)time(NULL);
    char day[512], card[320];
    snprintf(day, sizeof(day),
             "{\"available\":true,\"events\":["
             "{\"title\":\"Design review\",\"start\":%.0f,\"end\":%.0f,\"color\":\"#0A91FF\"},"
             "{\"title\":\"Lunch with Sam\",\"start\":%.0f,\"end\":%.0f,\"color\":\"#FF9230\"},"
             "{\"title\":\"Dentist\",\"start\":%.0f,\"end\":%.0f,\"color\":\"#30D158\"}]}",
             now + 1500, now + 4200, now + 7800, now + 11400, now + 19800, now + 22500);
    snprintf(card, sizeof(card),
             "{\"stream\":%u,\"kind\":\"todo\",\"text\":\"To-do\",\"final\":true,\"todo\":{\"title\":\"Water the plants\","
             "\"list\":\"Duet\",\"stop\":2,\"stops\":[\"Inbox\",\"Today\",\"Tomorrow\",\"Saturday\",\"Later\"]}}",
             (unsigned)s_stream);
    cJSON *d = cJSON_Parse(day), *c = cJSON_Parse(card);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (d && c && s_w->voice.state == VOICE_OFF) {
        event("agenda.state", d);
        s_w->voice.state = VOICE_WORKING;
        event("voice.reply", c);
    }
    xSemaphoreGive(s_lock);
    cJSON_Delete(d);
    cJSON_Delete(c);
}

void link_todo(const char *action, int stop)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_todo_action, sizeof(s_todo_action), "%s", action);
    s_todo_stop = stop;
    s_todo_stream = s_stream;
    xSemaphoreGive(s_lock);
    atomic_store(&s_todo_wanted, true);
}

void link_room_pick(const char *room_id)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "id", room_id);
    outbox("room.pick", p);
    xSemaphoreGive(s_lock);
}

void link_room_moved(unsigned carried_ms)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "carried_ms", carried_ms);
    outbox("room.moved", p);
    xSemaphoreGive(s_lock);
}

void link_set_power(const link_power_t *power)
{
    bool changed = power->usb != s_power.usb || power->charging != s_power.charging ||
                   power->battery_pct != s_power.battery_pct;
    s_power = *power;
    if (changed) {
        atomic_store(&s_report_wanted, true);
    }
}

void link_music(const char *action, int value)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_music_action, sizeof(s_music_action), "%s", action);
    s_music_value = value;
    xSemaphoreGive(s_lock);
    atomic_store(&s_music_wanted, true);
}

void link_voice_start(const char *target, const char *to)
{
    /* Not while the last recording still writes to or reads from the buffer:
     * the tap is ignored for that moment. */
    if (atomic_load(&s_writing) || atomic_load(&s_voice_ending) || atomic_load(&s_voice_cancel) ||
        atomic_load(&s_voice_begin)) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if ((s_w->online || atomic_load(&s_woke_at)) && s_w->voice.state != VOICE_LISTENING) {
        s_w->voice = (world_voice_t){ .state = VOICE_LISTENING };
        snprintf(s_w->voice.target, sizeof(s_w->voice.target), "%s", target);
        snprintf(s_w->voice.to, sizeof(s_w->voice.to), "%s", to);
        s_stream = s_stream == UINT16_MAX ? 1 : s_stream + 1;
        xStreamBufferReset(s_audio);
        atomic_store(&s_voice_finished, false);
        atomic_store(&s_voice_begin, true);
        atomic_store(&s_changed, true);
    }
    xSemaphoreGive(s_lock);
}

void link_voice_audio(const int16_t *pcm, size_t samples, float level)
{
    if (!pcm) {
        atomic_store(&s_voice_finished, true);
        atomic_store(&s_writing, false);
        return;
    }
    atomic_store(&s_writing, true);
    /* A full buffer means the network has stalled: drop, don't block the mic. */
    if (xStreamBufferSpacesAvailable(s_audio) >= samples * sizeof(*pcm)) {
        xStreamBufferSend(s_audio, pcm, samples * sizeof(*pcm), 0);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_w->voice.level = level;
    atomic_store(&s_changed, true);
    xSemaphoreGive(s_lock);
}

static void voice_move(voice_state_t from, voice_state_t to, atomic_bool *ask)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_w->voice.state == from) {
        s_w->voice.state = to;
        if (ask) {
            atomic_store(ask, true);
        }
        atomic_store(&s_changed, true);
    }
    xSemaphoreGive(s_lock);
}

void link_voice_stop(void)
{
    voice_move(VOICE_LISTENING, VOICE_WORKING, NULL);
}

void link_voice_send(void)
{
    voice_move(VOICE_REVIEW, VOICE_SENDING, &s_voice_send);
}

void link_voice_cancel(void)
{
    if (atomic_load(&s_speak_stream) && s_speaker.stop) {
        s_speaker.stop();
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    voice_state_t was = s_w->voice.state;
    s_w->voice = (world_voice_t){ .state = VOICE_OFF };
    bool unsent = atomic_exchange(&s_voice_begin, false);   /* it still waited for the link: nothing to take back */
    if (!unsent && (was == VOICE_LISTENING || was == VOICE_WORKING || was == VOICE_REVIEW)) {
        atomic_store(&s_voice_cancel, true);
    }
    atomic_store(&s_changed, true);
    xSemaphoreGive(s_lock);
}

void link_describe(char *out, unsigned size)
{
    int n = snprintf(out, size, "%s (connects %lu)", s_status, (unsigned long)s_connects);
    if (s_lost[0] && n > 0 && (unsigned)n < size) {
        snprintf(out + n, size - n, ", last drop %lld s ago: %s",
                 (esp_timer_get_time() - s_lost_at) / 1000000, s_lost);
    }
}

void link_set_speaker(const link_speaker_t *speaker)
{
    s_speaker = *speaker;
}

void link_set_devtools(const link_devtools_t *tools)
{
    s_devtools = *tools;
}

/* Every console line also goes to the hub's log, except screenshot data. */
static void keep_line(const char *line, size_t n)
{
    if (!n || (n >= 2 && line[0] == '@' && line[1] == '@')) {
        return;
    }
    portENTER_CRITICAL(&s_log_lock);
    char *slot = s_log[s_log_head];
    size_t len = n < LOG_WIDTH - 1 ? n : LOG_WIDTH - 1;
    memcpy(slot, line, len);
    slot[len] = 0;
    s_log_head = (s_log_head + 1) % LOG_LINES;
    s_log_count = s_log_count < LOG_LINES ? s_log_count + 1 : LOG_LINES;     /* the oldest goes */
    portEXIT_CRITICAL(&s_log_lock);
}

static ssize_t tee(void *cookie, const char *buf, size_t n)
{
    (void)cookie;
    fwrite(buf, 1, n, s_console);
    fflush(s_console);
    for (size_t i = 0; i < n; i++) {
        char c = buf[i];
        if (c == '\n') {
            keep_line(s_log_partial, s_log_partial_len);
            s_log_partial_len = 0;
        } else if (c != '\r' && s_log_partial_len < sizeof(s_log_partial) - 1) {
            s_log_partial[s_log_partial_len++] = c;
        }
    }
    return (ssize_t)n;
}

void link_capture_console(void)
{
    s_log = heap_caps_calloc(LOG_LINES, LOG_WIDTH, MALLOC_CAP_SPIRAM);
    if (!s_log) {
        return;
    }
    s_console = stdout;
    FILE *both = fopencookie(NULL, "w", (cookie_io_functions_t){ .write = tee });
    if (!both) {
        return;
    }
    setvbuf(both, NULL, _IOLBF, 256);
    stdout = both;      /* picolibc's stdout is one global: every task prints through it */
}

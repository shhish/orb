#include "link_interest.h"
#include "orb_link_interest.h"
#include "orb_settings.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <string.h>

#define DEBOUNCE_US 150000
#define AGENTS ORB_LINK_FEED_AGENTS
#define USAGE ORB_LINK_FEED_USAGE
#define MEDIA ORB_LINK_FEED_MEDIA
#define WEATHER ORB_LINK_FEED_WEATHER
#define HOME ORB_LINK_FEED_HOME

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static unsigned s_streams, s_sent_streams, s_pending_streams;
static orb_link_surface_t s_surface;
static bool s_explicit_feeds, s_observed;
static unsigned s_visible_feeds;
static bool s_background, s_sent_background, s_pending_background;
static bool s_negotiated, s_dirty, s_pending_valid;
static int64_t s_changed_at;
static const char *const s_names[] = {"agents", "usage", "nowplaying", "weather", "home"};

orb_link_display_state_t orb_link_display_state(orb_power_state_t state)
{
    switch (state) {
    case ORB_POWER_DIMMED: return ORB_LINK_DISPLAY_DIMMED;
    case ORB_POWER_ALWAYS_ON: return ORB_LINK_DISPLAY_ALWAYS_ON;
    case ORB_POWER_SLEEP: return ORB_LINK_DISPLAY_SLEEP;
    default: return ORB_LINK_DISPLAY_ACTIVE;
    }
}

static unsigned face_streams(void)
{
    orb_faces_prefs_t prefs;
    orb_settings_faces_current(&prefs);
    const uint8_t *slots = prefs.face == ORB_FACE_MERIDIAN ? prefs.meridian_slot :
                           prefs.face == ORB_FACE_ACTIVITY ? prefs.activity_slot : prefs.slot;
    unsigned count = prefs.face == ORB_FACE_MERIDIAN ? 4 : 3;
    unsigned streams = WEATHER;
    for (unsigned i = 0; i < count; ++i) {
        if (slots[i] == ORB_FACE_CLAUDE || slots[i] == ORB_FACE_CODEX) streams |= USAGE;
        if (slots[i] == ORB_FACE_HOME) streams |= HOME;
    }
    return streams;
}

void orb_link_observe_surface(orb_link_surface_t surface, orb_link_display_state_t display,
                              uint32_t visible_feeds)
{
    unsigned streams = surface == ORB_LINK_SURFACE_FACE ? face_streams() :
        surface == ORB_LINK_SURFACE_AGENTS ? AGENTS :
        surface == ORB_LINK_SURFACE_USAGE ? USAGE :
        surface == ORB_LINK_SURFACE_WEATHER ? WEATHER :
        surface == ORB_LINK_SURFACE_HOME ? HOME :
        surface == ORB_LINK_SURFACE_STACK ? AGENTS | USAGE | MEDIA : 0;
    bool background = display == ORB_LINK_DISPLAY_SLEEP || display == ORB_LINK_DISPLAY_ALWAYS_ON;
    taskENTER_CRITICAL(&s_lock);
    if (surface != s_surface) s_explicit_feeds = false;
    s_surface = surface;
    s_observed = true;
    if (visible_feeds != ORB_LINK_VISIBLE_DEFAULT) {
        s_explicit_feeds = true;
        s_visible_feeds = visible_feeds & (AGENTS | USAGE | MEDIA | WEATHER | HOME);
    }
    if (s_explicit_feeds) streams = s_visible_feeds;
    if (s_streams != streams || s_background != background) {
        s_streams = streams;
        s_background = background;
        s_changed_at = esp_timer_get_time();
    }
    taskEXIT_CRITICAL(&s_lock);
}

bool link_interest_observed(void)
{
    taskENTER_CRITICAL(&s_lock);
    bool observed = s_observed;
    taskEXIT_CRITICAL(&s_lock);
    return observed;
}

void link_interest_reset(void)
{
    s_negotiated = false;
    s_dirty = false;
    s_pending_valid = false;
}

static bool descriptor(cJSON *parent)
{
    cJSON *value = cJSON_AddObjectToObject(parent, "interest");
    if (!value || !cJSON_AddNumberToObject(value, "version", 1)) return false;
    taskENTER_CRITICAL(&s_lock);
    s_pending_streams = s_streams;
    s_pending_background = s_background;
    taskEXIT_CRITICAL(&s_lock);
    if (!cJSON_AddBoolToObject(value, "background", s_pending_background)) return false;
    cJSON *streams = cJSON_AddArrayToObject(value, "streams");
    if (!streams) return false;
    for (unsigned i = 0; i < sizeof(s_names) / sizeof(s_names[0]); ++i) {
        if (!(s_pending_streams & (1u << i))) continue;
        cJSON *name = cJSON_CreateString(s_names[i]);
        if (!name || !cJSON_AddItemToArray(streams, name)) { cJSON_Delete(name); return false; }
    }
    s_pending_valid = true;
    return true;
}

bool link_interest_hello(cJSON *hello)
{
    cJSON *cap = cJSON_CreateString("interest_v1");
    if (!cap || !cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(hello, "caps"), cap)) {
        cJSON_Delete(cap);
        return false;
    }
    return descriptor(hello);
}

void link_interest_accept(const cJSON *result)
{
    const cJSON *cap, *caps = cJSON_GetObjectItemCaseSensitive(result, "caps");
    s_negotiated = false;
    cJSON_ArrayForEach(cap, caps) {
        const char *name = cJSON_GetStringValue(cap);
        if (name && !strcmp(name, "interest_v1")) s_negotiated = true;
    }
    /* Repeat the latest value after hello: navigation may have won the reply. */
    s_dirty = true;
}

bool link_interest_changed(void)
{
    taskENTER_CRITICAL(&s_lock);
    bool changed = s_dirty || s_sent_streams != s_streams || s_sent_background != s_background;
    bool settled = esp_timer_get_time() - s_changed_at >= DEBOUNCE_US;
    taskEXIT_CRITICAL(&s_lock);
    return s_negotiated && changed && settled;
}

bool link_interest_report(cJSON *report)
{
    s_pending_valid = false;
    if (!s_negotiated) return true;
    taskENTER_CRITICAL(&s_lock);
    bool settled = esp_timer_get_time() - s_changed_at >= DEBOUNCE_US;
    taskEXIT_CRITICAL(&s_lock);
    /* A power/periodic report can coincide with a swipe. Preserve its prompt
     * power hint, but wait for settled interest rather than defeating debounce. */
    return !settled || descriptor(report);
}

void link_interest_sent(void)
{
    taskENTER_CRITICAL(&s_lock);
    if (s_pending_valid) {
        s_sent_streams = s_pending_streams;
        s_sent_background = s_pending_background;
        s_dirty = false;
    }
    taskEXIT_CRITICAL(&s_lock);
}

#include "link_traffic.h"
#include "orb_link_traffic.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <string.h>

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static const char *const s_types[ORB_LINK_TRAFFIC_TYPES] = {
    "agent.stream", "session.update", "sessions.snapshot", "sessions.summary", "session.remove",
    "usage.snapshot", "nowplaying.snapshot", "weather.state", "prefs.update", "home.snapshot",
    "home.update", "card.show", "card.cancel", "state.report", "power.batch", "hello",
    "voice", "ota", "response", "other",
};
/* Samples consume interval counters; boot totals remain in link_radio. */
static struct { uint64_t messages_rx, bytes_rx, messages_tx, bytes_tx; } s_totals[ORB_LINK_TRAFFIC_TYPES];
static uint64_t s_sample_at;

/* Read only the top-level method token. No second JSON parse/allocation on the
 * WebSocket callback, and quoted "m" inside card text cannot spoof the type. */
static unsigned message_type(const char *text, size_t bytes, bool binary)
{
    if (binary) return 16;
    unsigned depth = 0;
    for (size_t i = 0; text && i < bytes; ++i) {
        char c = text[i];
        if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') { if (depth) --depth; }
        else if (c == '"') {
            size_t start = ++i;
            while (i < bytes && text[i] != '"') {
                if (text[i] == '\\' && i + 1 < bytes) ++i;
                ++i;
            }
            if (depth != 1 || i - start != 1 || text[start] != 'm') continue;
            size_t j = i + 1;
            while (j < bytes && (text[j] == ' ' || text[j] == '\t' || text[j] == '\n' || text[j] == '\r')) ++j;
            if (j >= bytes || text[j++] != ':') continue;
            while (j < bytes && (text[j] == ' ' || text[j] == '\t' || text[j] == '\n' || text[j] == '\r')) ++j;
            if (j >= bytes || text[j++] != '"') continue;
            start = j;
            while (j < bytes && text[j] != '"' && text[j] != '\\') ++j;
            if (j == bytes || text[j] != '"') return 19;
            for (unsigned k = 0; k < 16; ++k)
                if (strlen(s_types[k]) == j - start && !memcmp(text + start, s_types[k], j - start)) return k;
            if (j - start >= 6 && !memcmp(text + start, "voice.", 6)) return 16;
            if (j - start >= 4 && !memcmp(text + start, "ota.", 4)) return 17;
            return 19;
        }
    }
    /* No method: response, malformed or unknown envelope. */
    return 18;
}

void link_traffic_record(const char *text, size_t bytes, bool binary, bool tx)
{
    unsigned type = message_type(text, bytes, binary);
    taskENTER_CRITICAL(&s_lock);
    if (tx) { ++s_totals[type].messages_tx; s_totals[type].bytes_tx += bytes; }
    else { ++s_totals[type].messages_rx; s_totals[type].bytes_rx += bytes; }
    taskEXIT_CRITICAL(&s_lock);
}

size_t orb_link_traffic_sample(orb_link_traffic_t *out, size_t capacity, uint64_t *interval_ms)
{
    if (!out || capacity < ORB_LINK_TRAFFIC_TYPES || !interval_ms) return 0;
    uint64_t now = (uint64_t)esp_timer_get_time() / 1000;
    taskENTER_CRITICAL(&s_lock);
    *interval_ms = now > s_sample_at ? now - s_sample_at : 1;
    for (unsigned i = 0; i < ORB_LINK_TRAFFIC_TYPES; ++i) {
        out[i] = (orb_link_traffic_t){.type = s_types[i],
            .messages_rx = s_totals[i].messages_rx,
            .bytes_rx = s_totals[i].bytes_rx,
            .messages_tx = s_totals[i].messages_tx,
            .bytes_tx = s_totals[i].bytes_tx};
        memset(&s_totals[i], 0, sizeof(s_totals[i]));
    }
    s_sample_at = now;
    taskEXIT_CRITICAL(&s_lock);
    return ORB_LINK_TRAFFIC_TYPES;
}

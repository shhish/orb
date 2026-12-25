/* Keys follow presentation projections, never transport revisions or padding
 * in service structs. A dependency belongs here only if it can change pixels. */
#include "orb_neighbour_keys.h"
#include "orb_faces_host.h"
#include "orb_faces_content.h"
#include "stack_screen.h"
#include "control_screen.h"
#include "orb_system_copy.h"
#include "orb_sound.h"
#include "orb_notification_history.h"
#include "orb_usage_copy.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

uint64_t orb_neighbour_key_bytes(uint64_t key, const void *value, size_t size)
{
    const unsigned char *bytes = value;
    while (size--) { key ^= *bytes++; key *= UINT64_C(1099511628211); }
    return key;
}

uint64_t orb_neighbour_face_key(const orb_model_snapshot_t *model, const orb_home_snapshot_t *home,
    const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status, orb_app_host_t *faces_host)
{
    orb_faces_snapshot_t face;
    orb_faces_host_project(&face, model, home, status);
    /* Use the same weather source as orb_faces_update, rather than its wire
     * revision, observation timestamp, or unformatted floating point value. */
    if (!orb_model_weather_snapshot(&face.weather)) face.weather = (orb_weather_snapshot_t){0};
    orb_faces_context_t context = {0};
    orb_faces_current_preferences(&context.prefs);
    if (faces_host) orb_app_faces_content_context(orb_app_host_current(faces_host), &context);
    orb_faces_prefs_t prefs = context.prefs;
    orb_faces_mode_t mode = (orb_faces_mode_t)context.mode;
    uint64_t key = ORB_KEY_INIT;
    KEY(mode); KEY(prefs.face); KEY(prefs.colour); KEY(context.save_error);
    if (mode != ORB_FACES_FACE) {
        KEY(context.slot); KEY(context.browsing); KEY(context.failed_select); KEY(context.dirty);
    }
    orb_settings_snapshot_t settings; orb_settings_snapshot(&settings);
    KEY(settings.saving); KEY(settings.save_error);
    unsigned providers = 0, rings = 0;
    unsigned first = mode == ORB_FACES_GALLERY ? 0 : prefs.face;
    unsigned last = mode == ORB_FACES_GALLERY ? ORB_FACE_COUNT - 1 : prefs.face;
    char weekday[24], day[8], clock[16], activity[48];
    orb_faces_day_parts(&face, weekday, sizeof(weekday), day, sizeof(day), clock, sizeof(clock));
    for (unsigned kind = first; kind <= last; kind++) {
        const uint8_t *slots = kind == ORB_FACE_MERIDIAN ? prefs.meridian_slot :
            kind == ORB_FACE_ACTIVITY ? prefs.activity_slot : prefs.slot;
        unsigned count = kind == ORB_FACE_MERIDIAN ? 4 : 3;
        for (unsigned i = 0; i < count; i++) {
            KEY(slots[i]); providers |= 1u << slots[i];
            if (kind == ORB_FACE_ACTIVITY || slots[i] <= ORB_FACE_CODEX || slots[i] == ORB_FACE_BATTERY)
                rings |= 1u << slots[i];
        }
        if (kind == ORB_FACE_MERIDIAN) { KEY(face.now); KEY(face.online); }
        else {
            TEXT(clock); TEXT(weekday); TEXT(day);
            providers |= 1u << ORB_FACE_WEATHER;
            if (kind == ORB_FACE_ACTIVITY) {
                orb_faces_activity_summary(&face, activity, sizeof(activity)); TEXT(activity);
            } else {
                /* Orb's weather row names provider errors and conditions in
                 * addition to the complication's rounded temperature/glyph. */
                bool available = face.weather.configured && face.weather.available && isfinite(face.weather.temperature);
                const char *label = !face.online ? "Mac offline" : available && face.weather.stale ? "Last known" :
                    available ? face.weather.label[0] ? face.weather.label :
                        orb_weather_condition_label(face.weather.condition, face.weather.is_day) :
                    face.weather.configured ? face.weather.label[0] ? face.weather.label : "Weather unavailable" : "Weather not set";
                if (label) TEXT(label);
            }
        }
    }
    if (mode == ORB_FACES_SLOTS) providers = (1u << ORB_FACE_PROVIDER_COUNT) - 1;
    for (unsigned provider = 0; provider < ORB_FACE_PROVIDER_COUNT; provider++) {
        if (!(providers & (1u << provider))) continue;
        orb_face_complication_t value;
        if (!orb_faces_complication_data(&face, false, provider, &value)) continue;
        TEXT(value.text); TEXT(value.glyph);
        if (rings & (1u << provider)) KEY(value.percent);
        KEY(value.stale); KEY(value.accent);
    }
    (void)time;
    return key;
}

uint64_t orb_neighbour_charging_key(const orb_model_snapshot_t *model, const orb_home_snapshot_t *home,
    const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status, orb_app_host_t *faces_host)
{
    uint64_t key = ORB_KEY_INIT;
    KEY(status->battery_pct); KEY(status->usb); KEY(status->charging);
    return key;
}

uint64_t orb_neighbour_control_key(const orb_model_snapshot_t *model, const orb_home_snapshot_t *home,
    const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status, orb_app_host_t *faces_host)
{
    uint64_t key = ORB_KEY_INIT;
    KEY(status->battery_pct); KEY(status->charging);
    orb_sound_preferences_t sound; orb_sound_preferences(&sound); KEY(sound.silent);
    KEY(status->brightness);
    unsigned volume = orb_sound_volume(); KEY(volume);
    orb_control_model_t control = orb_control_project(status, volume, false, false, false, false);
    orb_control_home_project(&control, home, orb_system_home_hour(status->clock_time));
    KEY(control.home.ready); KEY(control.home.has_scene); KEY(control.home.status);
    if (control.home.has_scene) TEXT(control.home.scene.name);
    for (unsigned i = 0; i < 2; i++) {
        KEY(control.home.present[i]); KEY(control.home.favourite_status[i]);
        if (!control.home.present[i]) continue;
        orb_home_accessory_t favourite = control.home.favourites[i];
        /* Transport identity/time is not drawn by these fixed ordinal tiles. */
        favourite.updated = 0;
        memset(favourite.id, 0, sizeof(favourite.id)); memset(favourite.room, 0, sizeof(favourite.room));
        KEY(favourite);
    }
    return key;
}

uint64_t orb_neighbour_updates_key(const orb_model_snapshot_t *model, const orb_home_snapshot_t *home,
    const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status, orb_app_host_t *faces_host)
{
    uint64_t key = ORB_KEY_INIT;
    bool online = status->net == ORB_SHELL_NET_CONNECTED && status->link == ORB_SHELL_LINK_ONLINE;
    KEY(online); TEXT(status->firmware_version); TEXT(status->update_check_result);
    return key;
}

uint64_t orb_neighbour_stack_key(const orb_model_snapshot_t *model, const orb_home_snapshot_t *home,
    const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status, orb_app_host_t *faces_host)
{
    uint64_t key = ORB_KEY_INIT;
    orb_stack_read_t read = orb_stack_project(model, home, time, status, "", "", 0, ORB_SHELL_STACK);
    orb_stack_entry_t entries[ORB_STACK_MAX];
    unsigned count = orb_stack_screen_entries(&read, entries); KEY(count);
    /* The reader shows its selected entry plus both neighbours. Structural
     * ordering and the fields read by these cards are independent of streams,
     * weather telemetry, RSSI and the PMU's diagnostic ADC values. */
    for (unsigned i = 0; i < count; i++) {
        KEY(entries[i].kind);
        char caption[128];
        orb_stack_preview_copy(model, time, NULL, entries[i], caption, sizeof(caption)); TEXT(caption);
    }
    TEXT(status->clock_time); TEXT(status->clock_date);
    KEY(model->online); KEY(model->synced); KEY(model->prefs.temperature);
    for (unsigned i = 0; i < count; i++) {
        orb_stack_entry_t entry = entries[i];
        if (entry.kind == ORB_STACK_CARD) {
            const orb_card_t *card = &model->cards[entry.index];
            KEY(card->kind); TEXT(card->title); TEXT(card->body);
            const orb_notification_source_t *source = orb_notification_card_source(model, card, NULL);
            TEXT(source->name); TEXT(source->glyph); KEY(source->color);
            if (!card->body[0]) for (unsigned j = 0; j < model->session_count; j++)
                if (!strcmp(card->session, model->sessions[j].id)) TEXT(model->sessions[j].project);
        } else if (entry.kind == ORB_STACK_USAGE) {
            const orb_usage_window_t *window = &model->usage.windows[entry.index];
            char percent[32], name[48];
            snprintf(percent, sizeof(percent), "%.0f%%", window->used_percent); TEXT(percent);
            orb_usage_window_name(name, sizeof(name), window->label); TEXT(name); KEY(window->provider);
            unsigned reset = time->clock_valid && window->resets_at > (uint64_t)time->clock_now &&
                window->resets_at - (uint64_t)time->clock_now <= 1800 ?
                (unsigned)((window->resets_at - (uint64_t)time->clock_now + 59) / 60) : 0;
            KEY(reset);
        } else if (entry.kind == ORB_STACK_NOWPLAYING) {
            TEXT(model->nowplaying.title); TEXT(model->nowplaying.artist); KEY(model->nowplaying.playing);
            KEY(model->nowplaying_pending);
            bool error = model->nowplaying_error[0] != 0; KEY(error);
        }
    }
    KEY(home->online); KEY(home->synced); KEY(home->available);
    KEY(home->room_count); KEY(home->rooms);
    for (unsigned i = 0; i < home->accessory_count; i++) {
        const orb_home_accessory_t *accessory = &home->accessories[i];
        KEY(accessory->kind); KEY(accessory->reachable); TEXT(accessory->room);
        bool on = (accessory->state.present & ORB_HOME_ON) && accessory->state.on;
        bool temperature = (accessory->state.present & ORB_HOME_TEMP) != 0;
        KEY(on); KEY(temperature);
        if (temperature) {
            char value[32];
            snprintf(value, sizeof(value), "%.0f", orb_temperature_display(accessory->state.temp, model->prefs.temperature));
            TEXT(value);
        }
    }
    KEY(home->room_off_pending); KEY(home->room_off_completed); KEY(home->room_off_total); TEXT(home->room_off_id);
    KEY(time->timer_state); KEY(time->timer_duration_us); KEY(time->timer_remaining_us);
    KEY(time->stopwatch_state); KEY(time->stopwatch_elapsed_us);
    KEY(time->alarm_ringing); KEY(time->reminder_due); KEY(time->alarm_hour); KEY(time->alarm_minute);
    return key;
}

/* Derived landing values, not another model snapshot. Membership changes on
 * an authoritative replacement; ordinary accessory updates keep that index.
 * HIG §§1/4/7: unchanged rooms keep their labels, sources and contact geometry. */
#include "orb_home_view_private.h"
#include <stdio.h>
#include <string.h>

static void room_text(const orb_home_view_t *v, const home_room_summary_t *room, char *text, size_t size)
{
    if (room->failed) snprintf(text, size, "%s", orb_home_status_text(ORB_HOME_STATUS_FAILED));
    else if (room->pending) snprintf(text, size, "%s", orb_home_status_text(ORB_HOME_STATUS_UPDATING));
    else if (!room->lights) snprintf(text, size, "Off");
    else snprintf(text, size, "%u %s%s on", room->lights,
        room->mixed ? "device" : "light", room->lights == 1 ? "" : "s");
    if (room->has_temp && !room->failed && !room->pending) {
        char temperature[24];
        orb_home_format_temperature(temperature, sizeof(temperature), room->temp, v->temperature, false);
        size_t used = strlen(text);
        snprintf(text + used, size - used, " · %s", temperature);
    }
}

void orb_home_summary_prepare(orb_home_view_t *v)
{
    home_summary_cache_t *cache = &v->summary;
    const orb_home_snapshot_t *model = v->model;
    bool membership = !cache->valid || cache->generation != model->generation;
    if (!membership && cache->revision == model->revision &&
        cache->failure_active == v->failure_active && cache->temperature == v->temperature) return;
    if (membership) {
        memset(cache->accessory_room, -1, sizeof(cache->accessory_room));
        for (unsigned i = 0; i < model->accessory_count; i++)
            for (unsigned r = 0; r < model->room_count; r++)
                if (!strcmp(model->accessories[i].room, model->rooms[r].id)) {
                    cache->accessory_room[i] = (int8_t)r;
                    break;
                }
    }
    home_room_summary_t rooms[ORB_HOME_MAX_ROOMS] = {0};
    for (unsigned r = 0; r < model->room_count; r++) {
        rooms[r].pending = model->room_off_pending && !strcmp(model->room_off_id, model->rooms[r].id);
        rooms[r].failed = v->failure_active && !strcmp(model->error_id, model->rooms[r].id);
    }
    /* One pass across accessories instead of a full scan for every room.
     * Preserve model order: the last temperature in each room still wins. */
    for (unsigned i = 0; i < model->accessory_count; i++) {
        int r = cache->accessory_room[i];
        if (r < 0) continue;
        home_room_summary_t *room = &rooms[r];
        const orb_home_accessory_t *a = &model->accessories[i];
        room->pending |= a->pending;
        room->failed |= v->failure_active && model->error[0] && !strcmp(model->error_id, a->id);
        if (orb_home_summary_accessory(a)) {
            room->lights += (a->state.present & ORB_HOME_ON) && a->state.on;
            room->mixed |= a->kind != ORB_HOME_LIGHT;
        }
        if (a->state.present & ORB_HOME_TEMP) { room->has_temp = true; room->temp = a->state.temp; }
    }
    for (unsigned r = 0; r < model->room_count; r++) {
        char text[64];
        /* Brightness/hue traffic does not reformat every room's temperature. */
        const home_room_summary_t *old = &cache->rooms[r], *room = &rooms[r];
        bool same = old->lights == room->lights && old->mixed == room->mixed &&
            old->has_temp == room->has_temp && old->temp == room->temp &&
            old->pending == room->pending && old->failed == room->failed;
        if (!membership && same && cache->temperature == v->temperature) continue;
        room_text(v, room, text, sizeof(text));
        if (membership || strcmp(text, cache->text[r]) || old->lights != room->lights)
            cache->changed |= 1u << r;
        snprintf(cache->text[r], sizeof(cache->text[r]), "%s", text);
        cache->rooms[r] = *room;
    }
    cache->valid = true;
    cache->revision = model->revision;
    cache->generation = model->generation;
    cache->temperature = v->temperature;
    cache->failure_active = v->failure_active;
}

static uint64_t hash_text(uint64_t hash, const char *text)
{
    do { hash = (hash ^ (unsigned char)*text) * UINT64_C(1099511628211); } while (*text++);
    return hash;
}
uint64_t orb_home_ui_topology(const orb_home_snapshot_t *model)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (unsigned i = 0; i < model->room_count; i++) {
        hash = hash_text(hash, model->rooms[i].id);
        hash = hash_text(hash, model->rooms[i].name);
    }
    for (unsigned i = 0; i < model->accessory_count; i++) {
        const orb_home_accessory_t *a = &model->accessories[i];
        hash = hash_text(hash_text(hash_text(hash, a->id), a->name), a->room);
        hash = (hash ^ a->kind ^ ((uint64_t)a->favourite << 16) ^
            (a->state.present & (ORB_HOME_TEMP | ORB_HOME_HUMIDITY_VALUE))) * UINT64_C(1099511628211);
    }
    for (unsigned i = 0; i < model->scene_count; i++) {
        const orb_home_scene_t *scene = &model->scenes[i];
        hash = hash_text(hash_text(hash, scene->id), scene->name);
        hash = (hash ^ scene->contains_unlock) * UINT64_C(1099511628211);
    }
    return hash;
}
/* An unrelated room's live traffic must not rebuild the rows under a finger.
 * Hash explicit scalar values, never structure padding or an identity alias. */
uint64_t orb_home_ui_room_content(const orb_home_view_t *v)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (unsigned i = 0; i < v->model->accessory_count; i++) {
        const orb_home_accessory_t *a = &v->model->accessories[i];
        if (strcmp(a->room, v->room)) continue;
        const orb_home_state_t *s = &a->state;
        uint32_t flags = a->reachable | ((uint32_t)a->pending << 1) |
            ((uint32_t)s->on << 2) | ((uint32_t)s->motion << 3) |
            ((uint32_t)s->contact << 4) | ((uint32_t)s->locked << 5);
        hash = (hash ^ flags ^ s->present ^ ((uint64_t)s->mode << 32)) * UINT64_C(1099511628211);
        const float values[] = {s->brightness, s->temp, s->target, s->humidity, s->speed, s->position, s->hue, s->sat, s->ct};
        const unsigned char *bytes = (const unsigned char *)values;
        for (unsigned j = 0; j < sizeof(values); j++) hash = (hash ^ bytes[j]) * UINT64_C(1099511628211);
        if (!strcmp(v->model->error_id, a->id)) hash = hash_text(hash, v->model->error);
    }
    return hash ^ (v->model->room_off_pending && !strcmp(v->model->room_off_id, v->room));
}


uint64_t orb_home_ui_scene_content(const orb_home_view_t *v)
{
    uint64_t hash = hash_text(UINT64_C(1469598103934665603), v->model->error);
    hash = hash_text(hash, v->model->error_id);
    return hash ^ v->model->scene_pending ^ ((uint64_t)v->model->room_off_pending << 1) ^
        ((uint64_t)v->failure_active << 2) ^ ((uint64_t)v->scene_feedback_at << 3);
}

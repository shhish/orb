/* Allocation-free Stack projections shared by admission and value updates. */
#include "stack_screen.h"
#include "orb_system_copy.h"
#include <string.h>

orb_stack_read_t orb_stack_project(const orb_model_snapshot_t *model, const orb_home_snapshot_t *home,
    const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status, const char *card,
    const char *notice, unsigned page_index, orb_shell_surface_t surface)
{
    unsigned hour;
    return (orb_stack_read_t){.model = model, .home = home, .time = time,
        .clock_time = status ? status->clock_time : "", .clock_date = status ? status->clock_date : "",
        .card = card, .notice = notice, .page_index = page_index,
        .stack_surface = surface == ORB_SHELL_STACK, .compact_time = surface == ORB_SHELL_FACE,
        .clock_hour = status && orb_system_clock_parts(status->clock_time, &hour, NULL) ? (int)hour : -1};
}

unsigned orb_stack_screen_entries(const orb_stack_read_t *read, orb_stack_entry_t *entries)
{
    orb_stack_entry_t scratch[ORB_STACK_MAX];
    orb_stack_entry_t *items = entries ? entries : scratch;
    unsigned count = orb_stack_build(read->model, read->time, read->home, read->clock_hour,
        read->clock_date[0] && strcmp(read->clock_date, "--") && strcmp(read->clock_date, "—"), items, ORB_STACK_MAX);
    bool home = false;
    for (unsigned i = 0; i < count; i++) home |= items[i].kind == ORB_STACK_HOME;
    /* Optimistic off must not remove the still-running batch's own status. */
    if (read->home->room_off_pending && !home && count < ORB_STACK_MAX) {
        unsigned slot = LV_MIN(read->page_index, count);
        memmove(items + slot + 1, items + slot, (count - slot) * sizeof(*items));
        items[slot] = (orb_stack_entry_t){ORB_STACK_HOME, 0}; count++;
    }
    return count;
}
static bool home_light_on(const orb_home_accessory_t *a)
{
    return a->kind == ORB_HOME_LIGHT && (a->state.present & ORB_HOME_ON) && a->state.on && a->reachable;
}
const orb_home_room_t *orb_stack_home_room(const orb_home_snapshot_t *home)
{
    const orb_home_room_t *lit = NULL;
    if (home->room_off_pending)
        for (unsigned r = 0; r < home->room_count; r++)
            if (!strcmp(home->rooms[r].id, home->room_off_id)) return &home->rooms[r];
    for (unsigned i = 0; i < home->accessory_count; i++) {
        const orb_home_accessory_t *a = &home->accessories[i];
        if (!home_light_on(a)) continue;
        const orb_home_room_t *room = NULL;
        for (unsigned r = 0; r < home->room_count; r++)
            if (!strcmp(home->rooms[r].id, a->room)) room = &home->rooms[r];
        if (!room || (lit && lit != room)) return NULL;
        lit = room;
    }
    return lit;
}

uint64_t orb_stack_entry_key(const orb_model_snapshot_t *model, const orb_stack_entry_t *entries, unsigned count)
{
    uint64_t key = 1469598103934665603ULL;
    for (unsigned i = 0; i < count; i++) {
        const orb_stack_entry_t *entry = &entries[i];
        const char *identity = "";
        key = (key ^ entry->kind ^ entry->index) * 1099511628211ULL;
        if (entry->kind == ORB_STACK_CARD) {
            const orb_card_t *card = &model->cards[entry->index];
            identity = card->id;
            key = (key ^ card->kind) * 1099511628211ULL;
        } else if (entry->kind == ORB_STACK_USAGE) {
            const orb_usage_window_t *window = &model->usage.windows[entry->index];
            identity = window->label;
            key = (key ^ window->provider) * 1099511628211ULL;
        }
        for (const unsigned char *p = (const unsigned char *)identity; *p; p++) key = (key ^ *p) * 1099511628211ULL;
    }
    return key;
}

uint32_t orb_stack_entries_signature(const orb_stack_read_t *read)
{
    orb_stack_entry_t entries[ORB_STACK_MAX];
    unsigned count = orb_stack_screen_entries(read, entries);
    uint32_t hash = count;
    for (unsigned i = 0; i < count; i++) hash = hash * 33u + entries[i].kind * 17u + entries[i].index;
    return hash;
}

unsigned orb_stack_restore_entry(const orb_stack_read_t *read, orb_stack_entry_t previous)
{
    orb_stack_entry_t entries[ORB_STACK_MAX];
    unsigned count = orb_stack_screen_entries(read, entries);
    for (unsigned i = 0; i < count; i++)
        if (entries[i].kind == previous.kind && entries[i].index == previous.index) return i;
    return read->page_index;
}

orb_stack_entry_t orb_stack_selected_entry(const orb_stack_read_t *read)
{
    orb_stack_entry_t entries[ORB_STACK_MAX];
    unsigned count = orb_stack_screen_entries(read, entries);
    return count && read->page_index < count ? entries[read->page_index] : (orb_stack_entry_t){0};
}

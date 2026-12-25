/* Value-only Stack projection, borrowed for a single UI operation. */
#include "stack_private.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

bool orb_stack_data_stack_date_known(const stack_state_t *w)
{ return w->status.clock_date[0] && strcmp(w->status.clock_date, "--") && strcmp(w->status.clock_date, "—"); }

unsigned orb_stack_data_stack_entries(const stack_state_t *w, orb_stack_entry_t *entries)
{
    return orb_stack_screen_entries(&(orb_stack_read_t){.model = w->model, .home = w->home,
        .time = &w->time, .clock_date = w->status.clock_date, .clock_hour = w->clock_hour,
        .page_index = w->page_index}, entries);
}

unsigned orb_stack_data_stack_count(const stack_state_t *w) { return orb_stack_data_stack_entries(w, NULL); }

orb_stack_entry_t orb_stack_data_stack_selected(const stack_state_t *w)
{
    orb_stack_entry_t entries[ORB_STACK_MAX];
    unsigned count = orb_stack_data_stack_entries(w, entries);
    return count && w->page_index < count ? entries[w->page_index] : (orb_stack_entry_t){0};
}

const orb_card_t *orb_stack_data_selected_card(stack_state_t *w)
{
    if (!w->card[0]) {
        unsigned count = orb_stack_data_stack_count(w);
        if (count) w->page_index = LV_MIN(w->page_index, count - 1);
        orb_stack_entry_t entry = orb_stack_data_stack_selected(w);
        return entry.kind == ORB_STACK_CARD ? &w->model->cards[entry.index] : NULL;
    }
    for (unsigned i = 0; i < w->model->card_count; i++)
        if (!strcmp(w->card, w->model->cards[i].id)) return &w->model->cards[i];
    return NULL;
}

const orb_session_t *orb_stack_data_card_session(stack_state_t *w, const orb_card_t *card)
{
    for (unsigned i = 0; i < w->model->session_count; i++)
        if (!strcmp(card->session, w->model->sessions[i].id)) return &w->model->sessions[i];
    return NULL;
}

bool orb_stack_data_home_light_on(const orb_home_accessory_t *a)
{
    return a->kind == ORB_HOME_LIGHT && (a->state.present & ORB_HOME_ON) && a->state.on && a->reachable;
}

const orb_home_room_t *orb_stack_data_home_lit_room(const stack_state_t *w)
{ return orb_stack_home_room(w->home); }

unsigned orb_stack_data_home_lit_room_count(const stack_state_t *w)
{
    unsigned rooms = 0;
    for (unsigned i = 0; i < w->home->accessory_count; i++) {
        const orb_home_accessory_t *a = &w->home->accessories[i];
        if (!orb_stack_data_home_light_on(a)) continue;
        bool seen = false;
        for (unsigned j = 0; j < i && !seen; j++)
            seen = orb_stack_data_home_light_on(&w->home->accessories[j]) && !strcmp(w->home->accessories[j].room, a->room);
        rooms += !seen;
    }
    return rooms;
}

bool orb_stack_data_home_in_scope(const orb_home_room_t *room, const orb_home_accessory_t *a)
{
    return !room || !strcmp(room->id, a->room);
}

bool orb_stack_data_home_ready(const stack_state_t *w)
{
    return w->home && w->home->online && w->home->synced && w->home->available;
}

void orb_stack_data_time_stack_caption(const stack_state_t *w, char *value, size_t capacity,
                                char *detail, size_t detail_capacity)
{
    orb_stack_entry_t entry = orb_stack_data_stack_selected(w);
    bool alarm = w->time.clock_valid && w->time.alarm_enabled && w->time.alarm_next > w->time.clock_now;
    if (entry.kind == ORB_STACK_TIME_ALARM || (entry.kind == ORB_STACK_TIME_FLOOR && alarm && !orb_stack_alarm_today(&w->time))) {
        struct tm next;
        if (localtime_r(&w->time.alarm_next, &next)) {
            orb_time_format_clock(value, capacity, (unsigned)next.tm_hour, (unsigned)next.tm_min);
            snprintf(detail, detail_capacity, "%s", entry.kind == ORB_STACK_TIME_ALARM ? "Alarm today" : "Next alarm · tomorrow");
            return;
        }
    }
    if (entry.kind == ORB_STACK_TIME_FLOOR) {
        detail[0] = '\0';
        if (orb_stack_data_stack_date_known(w)) {
            const char *comma = strchr(w->status.clock_date, ',');
            if (comma) {
                size_t length = LV_MIN((size_t)(comma - w->status.clock_date), detail_capacity - 1);
                memcpy(detail, w->status.clock_date, length); detail[length] = '\0';
                const char *date = comma + 1;
                while (*date == ' ') date++;
                snprintf(value, capacity, "%s", date);
            } else snprintf(value, capacity, "%s", w->status.clock_date);
        } else {
            struct tm now;
            if (w->time.clock_valid && localtime_r(&w->time.clock_now, &now)) {
                strftime(value, capacity, "%B %d", &now);
                strftime(detail, detail_capacity, "%A", &now);
            } else value[0] = '\0';
        }
        return;
    }
    orb_stack_time_caption(&w->time, value, capacity, false);
    const char *state = w->time.reminder_due ? "Reminder due" :
        w->time.timer_state == ORB_TIME_FINISHED ? "Timer finished" :
        w->time.alarm_ringing ? "Alarm ringing" :
        w->time.timer_state == ORB_TIME_PAUSED ? "Timer paused" :
        w->time.timer_state == ORB_TIME_RUNNING ? "Timer running" :
        w->time.stopwatch_state == ORB_TIME_PAUSED ? "Stopwatch paused" : "Stopwatch running";
    snprintf(detail, detail_capacity, "%s", state);
}

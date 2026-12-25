#include "orb_home_profile.h"
#include "orb_kit_row_lazy.h"
#include "orb_kit_row.h"
#include "orb_round_source.h"
#include "orb_ui_private.h"
#include "src/core/lv_obj_scroll_private.h"
#include <string.h>

typedef struct {
    lv_obj_t *list;
    lv_timer_t *timer;
    orb_kit_lazy_build_t build;
    orb_kit_lazy_measure_t measure;
    uint32_t font_revision;
    void *context;
    unsigned count;
    bool busy, scrolling;
    struct { lv_obj_t *row; bool ready; } slots[];
} kit_lazy_t;

static bool pointer_down(void)
{
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input))
        if (lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED) return true;
    return false;
}

static void build_row(kit_lazy_t *lazy, unsigned i)
{
    if (lazy->slots[i].ready) {
        if (orb_round_list_scroll_active(lazy->list) || lv_obj_is_scrolling(lazy->list))
            (void)orb_round_list_prepare_row(lazy->list, lazy->slots[i].row);
        return;
    }
    int32_t scroll = lv_obj_get_scroll_y(lazy->list);
    lazy->build(lazy->context, i, lazy->slots[i].row);
    orb_home_profile_layout(lazy->list);
    /* Intermediate AX fits must not clamp a retained bottom position before
     * the final, exactly reserved geometry has been restored. Raw correction
     * preserves the pointer/throw owner and its velocity. */
    int32_t current = lv_obj_get_scroll_y(lazy->list);
    if (current != scroll) lv_obj_scroll_by_raw(lazy->list, 0, current - scroll);
    lazy->slots[i].ready = orb_kit_lazy_row_ready(lazy->slots[i].row);
    /* A fresh navigation/restore retains its original source/arrival order.
     * A native or crown throw instead needs this row before the next paint. */
    if (lazy->slots[i].ready && (orb_round_list_scroll_active(lazy->list) || lv_obj_is_scrolling(lazy->list)))
        (void)orb_round_list_prepare_row(lazy->list, lazy->slots[i].row);
    orb_round_list_update(lazy->list);
}

static void build_window(kit_lazy_t *lazy)
{
    if (lazy->busy) return;
    lazy->busy = true;
    orb_home_profile_layout(lazy->list);
    lv_area_t viewport; lv_obj_get_coords(lazy->list, &viewport);
    unsigned first = lazy->count, last = 0;
    for (unsigned i = 0; i < lazy->count; i++) {
        lv_area_t area; lv_obj_get_coords(lazy->slots[i].row, &area);
        if (area.y2 < viewport.y1 || area.y1 > viewport.y2) continue;
        first = LV_MIN(first, i); last = i;
    }
    if (first < lazy->count) {
        if (first) first--;
        if (last + 1 < lazy->count) last++;
        for (unsigned i = first; i <= last; i++) build_row(lazy, i);
    }
    lazy->busy = false;
}

static void quiet_tick(lv_timer_t *timer)
{
    kit_lazy_t *lazy = lv_timer_get_user_data(timer);
    if (lazy->busy || lazy->scrolling || !lv_obj_is_visible(lazy->list) || pointer_down() ||
        lv_obj_is_scrolling(lazy->list) || orb_round_list_scroll_active(lazy->list) ||
        !orb_round_idle()) return;
    lazy->busy = true;
    for (unsigned i = 0; i < lazy->count; i++) {
        if (lazy->slots[i].ready) continue;
        build_row(lazy, i);
        lazy->busy = false;
        return; /* One row per frame; never consume an entire quiet period. */
    }
    lv_timer_pause(timer);
    lazy->busy = false;
}

static void list_event(lv_event_t *e)
{
    kit_lazy_t *lazy = lv_event_get_user_data(e);
    if (lv_event_reclaim(e, orb_ui_reclaim_size(lazy, sizeof(*lazy) + lazy->count * sizeof(lazy->slots[0])) + lv_mem_get_size(lazy->timer))) return;
    if (lv_event_get_target_obj(e) != lazy->list) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DELETE) {
        if (lazy->timer) lv_timer_delete(lazy->timer);
        orb_ui_free(lazy);
    } else if (code == LV_EVENT_SCROLL_BEGIN) {
        lazy->scrolling = true;
    } else if (code == LV_EVENT_SCROLL_END) {
        lazy->scrolling = false;
    } else if (code == LV_EVENT_SCROLL || code == LV_EVENT_SIZE_CHANGED) {
        /* Preprocess precedes the compositor and every overlay callback, so
         * even a direct scroll-to-bottom cannot publish an empty slot. */
        build_window(lazy);
    }
}

static void focus_event(lv_event_t *e)
{
    kit_lazy_t *lazy = lv_event_get_user_data(e);
    if (lv_event_reclaim(e, orb_ui_reclaim_size(lazy, sizeof(*lazy) + lazy->count * sizeof(lazy->slots[0])) + lv_mem_get_size(lazy->timer))) return;
    if (lazy->busy) return;
    lazy->busy = true;
    for (unsigned i = 0; i < lazy->count; i++)
        if (lazy->slots[i].row == lv_event_get_current_target_obj(e)) build_row(lazy, i);
    lazy->busy = false;
}

lv_obj_t *orb_kit_lazy_list_reserve(lv_obj_t *list, int32_t height)
{
    int32_t y = 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        lv_obj_t *child = lv_obj_get_child(list, i);
        if (!lv_obj_is_floating(child)) y = LV_MAX(y, lv_obj_get_style_y(child, 0) +
            lv_obj_get_style_height(child, 0) + 12);
    }
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_user_flag(row, 0, true);
    lv_obj_set_size(row, 418, height);
    lv_obj_set_pos(row, (ORB_SCREEN_D - 418) / 2, y);
    lv_obj_set_event_bubble(row, true);
    return row;
}

static void fonts_changed(lv_observer_t *observer, lv_subject_t *subject)
{
    (void)subject;
    kit_lazy_t *lazy = lv_observer_get_user_data(observer);
    uint32_t revision = orb_fonts_revision();
    if (lazy->font_revision == revision || lazy->busy || !lazy->measure) return;
    lazy->font_revision = revision;
    lazy->busy = true;
    int32_t y = 0;
    for (unsigned i = 0; i < lazy->count; i++) {
        int32_t height = lazy->measure(lazy->context, i);
        lv_obj_set_y(lazy->slots[i].row, y);
        lv_obj_set_height(lazy->slots[i].row, height);
        y += height + 12;
    }
    lazy->busy = false;
    build_window(lazy);
}

bool orb_kit_lazy_list_start(lv_obj_t *list, orb_kit_lazy_build_t build,
                             orb_kit_lazy_measure_t measure, void *context)
{
    unsigned count = 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++)
        count += !lv_obj_is_floating(lv_obj_get_child(list, i));
    kit_lazy_t *lazy = orb_ui_alloc(sizeof(*lazy) + count * sizeof(lazy->slots[0]));
    if (!lazy) return false;
    memset(lazy, 0, sizeof(*lazy) + count * sizeof(lazy->slots[0]));
    lazy->list = list; lazy->count = count; lazy->build = build; lazy->context = context;
    lazy->measure = measure; lazy->font_revision = orb_fonts_revision();
    if (!lv_obj_add_event_cb(list, list_event, LV_EVENT_ALL | LV_EVENT_PREPROCESS, lazy)) {
        orb_ui_free(lazy); return false;
    }
    unsigned slot = 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        lv_obj_t *row = lv_obj_get_child(list, i);
        if (lv_obj_is_floating(row)) continue;
        lazy->slots[slot++].row = row;
        lv_obj_add_event_cb(row, focus_event, LV_EVENT_FOCUSED, lazy);
    }
    build_window(lazy);
    lazy->timer = lv_timer_create(quiet_tick, 16, lazy);
    lv_subject_add_observer_obj(orb_fonts_subject(), fonts_changed, list, lazy);
    return true;
}

bool orb_kit_lazy_row_ready(lv_obj_t *slot)
{
    return orb_kit_row_state(slot) != NULL;
}

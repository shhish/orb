/* HIG §§3/6: recover a retained viewport while its scaffold remains visible.
 * These sources belong to round_list_t, not LVGL's raster LRU. */
#include "orb_round_list_private.h"
static uint32_t s_round_admit_at;
static bool s_round_admit_sliced;

static round_list_t *admit_list(lv_obj_t *obj)
{
    for (unsigned i = 0; i < lv_obj_get_event_count(obj); i++) {
        lv_event_dsc_t *event = lv_obj_get_event_dsc(obj, i);
        if (lv_event_dsc_get_cb(event) == round_list_event) return lv_event_dsc_get_user_data(event);
    }
    return NULL;
}

static void round_admit_mode(lv_obj_t *root, bool enabled)
{
    round_list_t *list = admit_list(root);
    if (list && list->config.chord_fit && list->admitting != enabled) {
        list->admitting = enabled;
        if (enabled && list->prepare_timer) lv_timer_pause(list->prepare_timer);
        if (!enabled) round_list_prepare_restart(list);
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++)
        round_admit_mode(lv_obj_get_child(root, i), enabled);
}

static lv_obj_t *round_admit_missing(lv_obj_t *root, round_list_t **owner)
{
    if (lv_obj_is_hidden(root)) return NULL;
    round_list_t *list = admit_list(root);
    if (list && list->config.chord_fit) {
        for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
            lv_obj_t *row = lv_obj_get_child(root, i);
            if (lv_obj_is_hidden(row) || lv_obj_is_floating(row) || lv_obj_get_style_opa(row, 0) <= LV_OPA_MIN) continue;
            lv_area_t area; lv_obj_get_coords(row, &area);
            lv_area_t viewport; lv_obj_get_coords(root, &viewport);
            if (list->config.visible_cache && (area.y2 < viewport.y1 || area.y1 > viewport.y2)) continue;
            round_chord_row_t *cached = list->rows;
            while (cached && cached->obj != row) cached = cached->next;
            if (!cached || !cached->pixels || cached->count != lv_obj_get_child_count(row)) {
                *owner = list; return row;
            }
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *row = round_admit_missing(lv_obj_get_child(root, i), owner);
        if (row) return row;
    }
    return NULL;
}

bool orb_round_list_admit_begin(lv_obj_t *root)
{
    if (!root) return false;
    round_admit_mode(root, true);
    round_list_t *owner;
    return round_admit_missing(root, &owner) != NULL;
}

static bool admit_step(lv_obj_t *root, bool cadence)
{
    if (!root) return true;
    lv_obj_update_layout(root);
    round_list_t *list = NULL;
    lv_obj_t *row = round_admit_missing(root, &list);
    if (!row) { round_admit_mode(root, false); return true; }
    if (cadence && s_round_admit_sliced && lv_tick_elaps(s_round_admit_at) < 16) return false;
    /* Covered foreground work bypasses idle cadence without postponing the
     * next unrelated production admission at this same tick. */
    if (cadence) { s_round_admit_sliced = true; s_round_admit_at = lv_tick_get(); }
    list->preparing = true;
    (void)orb_round_list_prepare_row(list->obj, row);
    list->preparing = false;
    return false;
}

bool orb_round_list_admit_step(lv_obj_t *root) { return admit_step(root, true); }
bool orb_round_list_admit_step_now(lv_obj_t *root) { return admit_step(root, false); }

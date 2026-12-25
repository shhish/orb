/* Home owns the deadline while a source plane covers its incoming tree.
 * Reuse the kit's row packer, bypassing its ordinary once-per-frame clock.
 * This private adapter leaves orb_ui's public cadence and renderer unchanged. */
#include "orb_home_work.h"
#include "orb_build.h"
#include "orb_round_list_private.h"

static bool round_sources(lv_obj_t *root)
{
    if (lv_obj_is_hidden(root)) return true;
    round_list_t *list = NULL;
    for (unsigned i = 0; i < lv_obj_get_event_count(root); i++) {
        lv_event_dsc_t *event = lv_obj_get_event_dsc(root, i);
        if (lv_event_dsc_get_cb(event) == round_list_event) list = lv_event_dsc_get_user_data(event);
    }
    if (list && list->config.chord_fit) {
        lv_area_t viewport; lv_obj_get_coords(root, &viewport);
        for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
            lv_obj_t *row = lv_obj_get_child(root, i);
            if (lv_obj_is_hidden(row) || lv_obj_is_floating(row) || lv_obj_get_style_opa(row, 0) <= LV_OPA_MIN) continue;
            lv_area_t area; lv_obj_get_coords(row, &area);
            if (list->config.visible_cache && (area.y2 < viewport.y1 || area.y1 > viewport.y2)) continue;
            round_chord_row_t *source = list->rows;
            while (source && source->obj != row) source = source->next;
            if (source && source->pixels && source->count == lv_obj_get_child_count(row)) continue;
            bool preparing = list->preparing;
            list->preparing = true;
            if (orb_build_active()) orb_build_cost(ORB_BUILD_ROW_RASTER);
            (void)orb_round_list_prepare_row(root, row);
            list->preparing = preparing;
            return false;
        }
        if (list->admitting) {
            list->admitting = false;
            round_list_prepare_restart(list);
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++)
        if (!round_sources(lv_obj_get_child(root, i))) return false;
    return true;
}

bool orb_home_sources_step(lv_obj_t *root)
{
    if (!root) return true;
    lv_obj_update_layout(root);
    if (!round_sources(root)) return false;
    bool ready = lv_obj_raster_admit_step_now(root);
    if (orb_build_active()) orb_build_cost(ready ? ORB_BUILD_BOOKKEEP : ORB_BUILD_ROW_RASTER);
    return ready;
}

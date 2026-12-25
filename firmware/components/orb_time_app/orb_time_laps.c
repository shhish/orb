#include "orb_time_view_internal.h"
#include "orb_screen_kit.h"
#include <stdio.h>

/* The newest split labels the Laps capsule; only a new lap touches it. */
static void laps_label(orb_time_view_t *v)
{
    if (!v->laps_link) return;
    lv_obj_set_hidden(v->laps_link, v->model.lap_count == 0);
    if (!v->model.lap_count) return;
    char split[32], label[48], reserve[48];
    tv_stopwatch_text(split, sizeof(split), v->model.laps_us[v->model.lap_count - 1]);
    snprintf(label, sizeof(label), "Lap %u · %s", v->model.lap_total, split);
    /* Reserve this label's own digit shape: the capsule keeps its width
     * between laps and widens only when a split gains a digit. */
    snprintf(reserve, sizeof(reserve), "%s", label);
    for (char *c = reserve; *c; ++c) if (*c >= '0' && *c <= '9') *c = '8';
    orb_kit_button_set_value(v->laps_link, label, reserve);
}

void tv_laps(orb_time_view_t *v)
{
    if (!v->build_plan && v->lap_total == v->model.lap_total) return;
    ORB_BUILD_PART(v->build_plan) {
        laps_label(v);
        for (unsigned i = lv_obj_get_child_count(v->list); i > 0; --i) {
            lv_obj_t *child = lv_obj_get_child(v->list, (int)i - 1);
            if (child != v->summary) lv_obj_delete(child);
        }
    }
    unsigned count = v->model.lap_count, fastest = 0, slowest = 0;
    for (unsigned i = 1; i < count; ++i) {
        if (v->model.laps_us[i] < v->model.laps_us[fastest]) fastest = i;
        if (v->model.laps_us[i] > v->model.laps_us[slowest]) slowest = i;
    }
    for (unsigned i = 0; i < count; ++i) {
        unsigned index = count - i - 1;
        char name[24], split[40];
        snprintf(name, sizeof(name), "Lap %u", v->model.lap_total - i);
        tv_stopwatch_text(split, sizeof(split), v->model.laps_us[index]);
        const char *glyph = ORB_ICON_FLAG;
        if (count > 1 && fastest != slowest && index == fastest) glyph = ORB_ICON_ARROW_UP;
        else if (count > 1 && fastest != slowest && index == slowest) glyph = ORB_ICON_ARROW_DOWN;
        ORB_BUILD_PART(v->build_plan) {
            lv_obj_t *row = orb_kit_row_create(v->list, &(orb_kit_row_config_t){
                .title = name, .subtitle = split, .glyph = glyph,
                .accent = count > 1 && fastest != slowest && index == slowest ? ORB_RED : TV_ACCENT,
            });
            /* Only real lap rows enter the kit's viewport cache. A full-height
             * nested container would incorrectly retain every offscreen lap. */
            lv_obj_set_y(row, TV_LAP_ROWS + (int)i * 84);
            orb_kit_row_set_text_role(row, ORB_KIT_ROW_TEXT_TITLE, ORB_TEXT_TABULAR);
            orb_kit_row_set_text_role(row, ORB_KIT_ROW_TEXT_SUBTITLE, ORB_TEXT_TABULAR);
            lv_obj_set_event_bubble(row, true);
        }
    }
    ORB_BUILD_PART(v->build_plan) {
        /* A short list can still scroll its first row up under the header. */
        int rows_bottom = TV_LAP_ROWS + (int)count * 84 - 12;
        lv_obj_set_style_pad_bottom(v->list, count ? LV_MAX(0, TV_LAP_ANCHOR + (LAP_VIEW_BOTTOM - LAP_VIEW_TOP) - rows_bottom) : 0, 0);
        if (v->contrast) tv_contrast_apply(v->list);
        if (v->build_plan && orb_build_active()) orb_kit_list_apply_deferred(v->list);
        else orb_kit_list_apply(v->list);
        v->lap_total = v->model.lap_total;
    }
    (void)orb_screen_kit_prepare(v->build_plan, v->list, NULL);
}

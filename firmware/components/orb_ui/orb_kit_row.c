#include "orb_home_profile.h"
#include "orb_kit_row.h"
#include "orb_kit_value.h"
#include "orb_kit_effects.h"
#include "orb_ui_private.h"

#include <stdlib.h>
#include <string.h>

#include "src/misc/lv_area_private.h"
#include "src/misc/lv_text_private.h"

/* Kit rows and their lists, split from orb_kit_controls.c for its size guard
 * rail. HIG §§3/4/7: a row is at least 72 px; at the AX3 content size titles
 * and subtitles wrap to two lines and the row grows (watchOS wraps rather
 * than truncating at accessibility sizes), and the list restacks below it. */
#define ROW_LIST_GAP 12

static void row_event(lv_event_t *e);
static void row_list_event(lv_event_t *e);
static void row_overlay_update(kit_row_t *state);

static void *event_state(lv_obj_t *obj, lv_event_cb_t callback)
{
    if (!obj) return NULL;
    for (uint32_t i = 0; i < lv_obj_get_event_count(obj); i++) {
        lv_event_dsc_t *descriptor = lv_obj_get_event_dsc(obj, i);
        if (lv_event_dsc_get_cb(descriptor) == callback) return lv_event_dsc_get_user_data(descriptor);
    }
    return NULL;
}

kit_row_t *orb_kit_row_state(lv_obj_t *row)
{
    return event_state(row, row_event);
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    return obj;
}

/* ---- Rows ----------------------------------------------------------------------------- */

static void row_live_sync(kit_row_t *state)
{
    lv_obj_t *labels[] = {state->title, state->subtitle, state->value};
    for (unsigned i = 0; i < 3; i++) {
        lv_obj_t *live = state->live[i], *anchor = labels[i];
        if (!live || !anchor) continue;
        lv_obj_set_style_text_font(live, lv_obj_get_style_text_font(anchor, 0), 0);
        lv_obj_set_style_text_letter_space(live, lv_obj_get_style_text_letter_space(anchor, 0), 0);
        lv_obj_set_style_text_align(live, lv_obj_get_style_text_align(anchor, 0), 0);
        lv_obj_set_style_max_width(live, lv_obj_get_width(anchor), 0);
        orb_kit_value_set(live, lv_label_get_text(live), NULL);
    }
    row_overlay_update(state);
}

static void row_fonts(lv_observer_t *observer, lv_subject_t *subject)
{
    (void)subject;
    lv_obj_t *row = lv_observer_get_target_obj(observer);
    kit_row_t *state = event_state(row, row_event);
    if (state && !state->building) {
        orb_kit_row_layout(row, state);
        orb_kit_row_restack(state->list);
        row_live_sync(state);
        orb_kit_row_icon_cache(state->live_glyph);
    }
}

static void row_switch_changed(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_user_data(e);
    lv_obj_send_event(row, LV_EVENT_VALUE_CHANGED, NULL);
}

static void row_disc_overlay(kit_row_t *state, const lv_area_t *parent)
{
    if (!state->live_disc) return;
    lv_area_t bounds, row_bounds;
    bool visible = orb_round_list_child_bounds(state->row, state->disc, &bounds) &&
        orb_round_list_row_bounds(state->row, &row_bounds) &&
        bounds.x1 >= row_bounds.x1 && bounds.x2 <= row_bounds.x2 &&
        bounds.y1 >= row_bounds.y1 && bounds.y2 <= row_bounds.y2;
    if (lv_obj_is_hidden(state->live_disc) == visible) lv_obj_set_hidden(state->live_disc, !visible);
    if (!visible) return;
    lv_opa_t opacity = (unsigned)orb_round_list_row_opacity(state->row) * lv_obj_get_style_opa(state->disc, 0) / 255;
    if (lv_obj_get_style_opa(state->live_disc, 0) != opacity)
        lv_obj_set_style_opa(state->live_disc, opacity, 0);
    int32_t width = lv_area_get_width(&bounds), height = lv_area_get_height(&bounds);
    if (lv_obj_get_width(state->live_disc) != width || lv_obj_get_height(state->live_disc) != height)
        lv_obj_set_size(state->live_disc, width, height);
    int32_t x = bounds.x1 - parent->x1, y = bounds.y1 - parent->y1;
    if (lv_obj_get_x(state->live_disc) != x || lv_obj_get_y(state->live_disc) != y)
        lv_obj_set_pos(state->live_disc, x, y);
    int32_t scale = LV_MIN(width, height) * 256 / ORB_KIT_DISC_ROW;
    if (lv_obj_get_style_transform_scale_x(state->live_glyph, 0) != scale)
        lv_obj_set_style_transform_scale(state->live_glyph, scale, 0);
    orb_home_profile_layout(state->live_glyph);
    int32_t pivot_x = lv_obj_get_style_transform_pivot_x(state->live_glyph, 0);
    int32_t pivot_y = lv_obj_get_style_transform_pivot_y(state->live_glyph, 0);
    x = (width - lv_obj_get_width(state->live_glyph) * scale / 256) / 2 - pivot_x * (256 - scale) / 256;
    y = (height - lv_obj_get_height(state->live_glyph) * scale / 256) / 2 - pivot_y * (256 - scale) / 256;
    if (lv_obj_get_x(state->live_glyph) != x || lv_obj_get_y(state->live_glyph) != y)
        lv_obj_set_pos(state->live_glyph, x, y);
    orb_kit_disc_light_up_pose(state->live_disc, scale);
}

static void row_overlay_update(kit_row_t *state)
{
    if (!state->list) return;
    lv_area_t parent;
    lv_obj_get_coords(state->list, &parent);
    /* Floating overlays do not scroll, but LVGL still offsets them by the
     * list's padding. Lists that rest their first row in the focus lane use
     * pad_top; without this, live values and switches landed a row low. */
    int32_t border = lv_obj_get_style_border_width(state->list, LV_PART_MAIN);
    parent.x1 += lv_obj_get_style_pad_left(state->list, LV_PART_MAIN) + border;
    parent.y1 += lv_obj_get_style_pad_top(state->list, LV_PART_MAIN) + border;
    lv_obj_t *labels[] = {state->title, state->subtitle, state->value};
    for (unsigned i = 0; i < 3; i++) {
        lv_obj_t *live = state->live[i], *anchor = labels[i], *clip = state->live_clip[i];
        if (!live || !anchor || !clip) continue;
        lv_area_t bounds, row_bounds;
        bool visible = orb_round_list_child_bounds(state->row, anchor, &bounds) &&
            orb_round_list_row_bounds(state->row, &row_bounds);
        lv_area_t clipped;
        if (!visible || !lv_area_intersect(&clipped, &bounds, &row_bounds)) {
            state->live_resume[i] = false;
            if (!lv_obj_is_hidden(clip)) orb_kit_motion_finish(clip);
            lv_obj_set_hidden(clip, true);
            continue;
        }
        /* Flexible text rails shrink independently of the row's scale. Using
         * their width ratio would shrink readable numbers into invisibility.
         * Match the row height instead and clip native ink to its public lane;
         * AX3 leading may extend past the capsule while glyph ink still fits. */
        int32_t scale = LV_MIN(256, lv_area_get_height(&row_bounds) * 256 / lv_obj_get_height(state->row));
        const lv_font_t *font = lv_obj_get_style_text_font(live, 0);
        if (font->line_height * scale < 20 * 256) {
            state->live_resume[i] = false;
            if (!lv_obj_is_hidden(clip)) orb_kit_motion_finish(clip);
            lv_obj_set_hidden(clip, true); continue;
        }
        /* The immutable chord contains only a transparent lane. Scale native
         * live ink with that lane; no label text/font, raster or row source is
         * rebuilt while the list travels or a value changes. */
        bool resumed = lv_obj_is_hidden(clip);
        lv_obj_set_hidden(clip, false);
        if (lv_obj_get_style_transform_scale_x(live, 0) != scale)
            lv_obj_set_style_transform_scale(live, scale, 0);
        /* The lane can be narrower than the label at the shoulders: end the
         * text there with an ellipsis rather than hard-clipping a glyph. */
        orb_kit_value_fit(live, LV_MIN(lv_obj_get_width(live), lv_area_get_width(&bounds) * 256 / LV_MAX(1, scale)));
        lv_obj_set_pos(clip, clipped.x1 - parent.x1, clipped.y1 - parent.y1);
        lv_obj_set_size(clip, lv_area_get_width(&clipped), lv_area_get_height(&clipped));
        int32_t x = bounds.x1 - clipped.x1, y = bounds.y1 - clipped.y1;
        if (lv_obj_get_style_text_align(live, 0) == LV_TEXT_ALIGN_RIGHT)
            x = bounds.x2 + 1 - lv_obj_get_width(live) * scale / 256 - clipped.x1;
        if (lv_obj_get_x(live) != x || lv_obj_get_y(live) != y) lv_obj_set_pos(live, x, y);
        state->live_resume[i] |= resumed;
        if (state->live_resume[i] && lv_obj_is_visible(live)) {
            state->live_resume[i] = false; orb_kit_breathe_resume(live);
        }
    }
    row_disc_overlay(state, &parent);
    if (!state->toggle) return;
    lv_area_t bounds, row_bounds;
    if (!orb_round_list_child_bounds(state->row, state->anchor, &bounds) ||
        !orb_round_list_row_bounds(state->row, &row_bounds) ||
        bounds.x1 < row_bounds.x1 || bounds.x2 > row_bounds.x2 ||
        bounds.y1 < row_bounds.y1 || bounds.y2 > row_bounds.y2) {
        lv_obj_set_hidden(state->toggle, true);
        return;
    }
    int32_t width = lv_area_get_width(&bounds), height = lv_area_get_height(&bounds);
    lv_obj_set_hidden(state->toggle, false);
    lv_obj_set_size(state->toggle, width, height);
    lv_obj_set_pos(state->toggle, bounds.x1 - parent.x1, bounds.y1 - parent.y1);
    orb_kit_switch_row_present(state->toggle, width,
        lv_obj_has_state(state->toggle, LV_STATE_DISABLED) ? ORB_KIT_DISABLED_OPA :
        width < 72 ? LV_OPA_50 : LV_OPA_COVER);
}

/* Deferred viewport sources can become ready after the final scroll event.
 * Read their published pose at refresh start, before layout/draw, without
 * preparing a source or allocating anything in the refresh callback. */
static void row_overlay_frame(lv_event_t *e)
{
    kit_row_t *state = lv_event_get_user_data(e);
    if (state->list && lv_obj_is_visible(state->list)) row_overlay_update(state);
}

static void row_overlay_observe(kit_row_t *state)
{
    if (state->overlay_display) return;
    lv_display_t *display = lv_obj_get_display(state->row);
    if (lv_display_add_event_cb(display, row_overlay_frame, LV_EVENT_REFR_START, state))
        state->overlay_display = display;
}

static void row_list_event(lv_event_t *e)
{
    kit_row_t *state = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DELETE) {
        state->list = NULL;
    } else if (code == LV_EVENT_SCROLL || code == LV_EVENT_SCROLL_BEGIN ||
               code == LV_EVENT_LAYOUT_CHANGED || code == LV_EVENT_SCROLL_END) {
        if (code == LV_EVENT_SCROLL || code == LV_EVENT_SCROLL_BEGIN) {
            orb_kit_disc_light_up_cancel(state->live_disc);
            for (unsigned i = 0; i < 3; i++) orb_kit_value_roll_finish(state->live[i]);
        }
        if (state->toggle && (code == LV_EVENT_SCROLL || code == LV_EVENT_SCROLL_BEGIN) &&
            !orb_kit_press_is_cancelled(state->toggle)) orb_kit_press_cancel(state->toggle);
        row_overlay_update(state);
    }
}

static void row_toggle_deleted(lv_event_t *e)
{
    kit_row_t *state = lv_event_get_user_data(e);
    state->toggle = NULL;
}

static void row_event(lv_event_t *e)
{
    kit_row_t *state = lv_event_get_user_data(e);
    if (lv_event_reclaim(e, orb_ui_reclaim_size(state, sizeof(*state)) + lv_display_reclaim_callbacks(e, state->overlay_display, state) + lv_mem_get_size(state->live_template[0]) +
        lv_mem_get_size(state->live_template[1]) + lv_mem_get_size(state->live_template[2]))) return;
    lv_obj_t *row = lv_event_get_current_target(e);
    if (lv_event_get_code(e) == LV_EVENT_DELETE) {
        if (state->list) lv_obj_remove_event_cb_with_user_data(state->list, row_list_event, state);
        if (state->overlay_display)
            lv_display_remove_event_cb_with_user_data(state->overlay_display, row_overlay_frame, state);
        if (state->toggle) lv_obj_delete(state->toggle);
        if (state->live_disc) lv_obj_delete(state->live_disc);
        for (unsigned i = 0; i < 3; i++) if (state->live_clip[i]) lv_obj_delete(state->live_clip[i]);
        for (unsigned i = 0; i < 3; i++) lv_free(state->live_template[i]);
        orb_ui_free(state);
    } else if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        orb_kit_disc_light_up_cancel(state->live_disc);
        for (unsigned i = 0; i < 3; i++) orb_kit_value_roll_finish(state->live[i]);
    } else if (lv_event_get_code(e) == LV_EVENT_CLICKED && state->toggle &&
               !lv_obj_has_state(row, LV_STATE_DISABLED)) {
        orb_kit_switch_set_checked(state->toggle, !orb_kit_switch_get_checked(state->toggle), true);
        lv_obj_send_event(row, LV_EVENT_VALUE_CHANGED, NULL);
    }
}

void orb_kit_row_populate_switch(lv_obj_t *row, bool checked)
{
    kit_row_t *state = orb_kit_row_state(row);
    if (!state || state->toggle) return;
    lv_obj_t *list = state->list;
    /* HIG §§1/7: keep immutable row ink in the chord cache; the touched
     * glass/travelling knob lives above it. A transparent aligned anchor
     * participates in the existing trailing-rail geometry and hit map. */
    state->anchor = plain(row);
    lv_obj_set_size(state->anchor, 80, 46);
    lv_obj_align(state->anchor, LV_ALIGN_RIGHT_MID, -28, 0);
    /* List switches use system green; identity stays on the leading disc. */
    state->toggle = orb_kit_switch_create(list, checked, ORB_KIT_PLAY);
    if (state->toggle) {
        /* Reserve floating pose properties before any refresh hook. */
        lv_obj_set_pos(state->toggle, 0, 0);
        /* Lists have two prepared presentation sizes (100% and82%).
         * Standalone switches need only the native glass geometry. */
        orb_kit_switch_row_glass(state->toggle);
        state->trailing = 108;
        lv_obj_set_floating(state->toggle, true);
        lv_obj_set_ignore_layout(state->toggle, true);
        lv_obj_set_hidden(state->toggle, true);
        lv_obj_add_event_cb(state->toggle, row_switch_changed, LV_EVENT_VALUE_CHANGED, row);
        lv_obj_add_event_cb(state->toggle, row_toggle_deleted, LV_EVENT_DELETE, state);
        lv_obj_add_event_cb(list, row_list_event, LV_EVENT_ALL, state);
        row_overlay_observe(state);
    }
    /* Ordinary populate still owns its final layout; a deferred switch
     * arrives after populate and must update that same trailing rail once. */
    if (!state->building) {
        orb_kit_row_layout(row, state);
        orb_kit_row_restack(list);
    }
}

lv_obj_t *orb_kit_row_create(lv_obj_t *list, const orb_kit_row_config_t *config)
{
    if (!list || !config) return NULL;
    int32_t y = orb_kit_row_next_y(list);
    lv_obj_t *row = plain(list);
    lv_obj_set_pos(row, (lv_obj_get_width(list) - 418) / 2, y);
    return orb_kit_row_populate(row, config);
}

lv_obj_t *orb_kit_row_populate(lv_obj_t *row, const orb_kit_row_config_t *config)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_ROW);
    if (!row || !config) return NULL;
    lv_obj_t *list = lv_obj_get_parent(row);
    kit_row_t *state = orb_ui_alloc(sizeof(*state));
    if (!state) return NULL;
    memset(state, 0, sizeof(*state));
    state->fixed = lv_obj_get_user_flag(row, 0);
    state->building = true;

    orb_home_profile_row_built();
    state->row = row;
    state->list = list;
    lv_obj_set_width(row, 418);
    if (!state->fixed) lv_obj_set_height(row, ORB_KIT_ROW_H);
    lv_obj_set_clickable(row, true);
    /* The visible row owns taps, while the shell still sees edge contacts to
     * arbitrate rim/list gestures. Cancellation prevents a scroll from acting. */
    lv_obj_set_event_bubble(row, true);
    static lv_style_t s_style;
    static bool s_style_ready;
    if (!s_style_ready) {
        s_style_ready = true;
        lv_style_init(&s_style);
        lv_style_set_radius(&s_style, ORB_KIT_ROW_H / 2);
        lv_style_set_bg_color(&s_style, ORB_GRAY6);
        lv_style_set_bg_opa(&s_style, LV_OPA_COVER);
    }
    lv_obj_add_style(row, &s_style, 0);
    /* A live disc uses its native sibling for all ink. Its immutable source
     * needs only geometry: no duplicate press state, mask leases or icon
     * raster/decode that would immediately become transparent. */
    lv_obj_t *disc;
    if (config->live_accent) {
        ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_DISC);
        disc = plain(row);
        lv_obj_set_size(disc, ORB_KIT_DISC_ROW, ORB_KIT_DISC_ROW);
        lv_obj_t *glyph = lv_label_create(disc);
        orb_icon_apply(glyph, ORB_TEXT_FOOTNOTE2, ORB_TEXT_EMPHASIZED, 0);
        lv_label_set_text(glyph, config->glyph ? config->glyph : "");
        /* Match the existing transparent raster anchor's visibility contract
         * without preparing/decoding a bitmap that no frame can draw. */
        lv_obj_set_raster(glyph, true);
        lv_obj_set_raster_opa(glyph, LV_OPA_TRANSP);
        lv_obj_center(glyph);
    } else {
        ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_DISC);
        disc = orb_kit_disc_create(row, ORB_KIT_DISC_KIND_ROW, ORB_KIT_ACCENT_FILL,
                                   config->accent, config->glyph ? config->glyph : "");
    }
    lv_obj_set_clickable(disc, false);
    state->disc = disc;
    lv_obj_set_pos(disc, 16, (ORB_KIT_ROW_H - ORB_KIT_DISC_ROW) / 2);
    state->title = lv_label_create(row);
    orb_text_apply(state->title, ORB_TEXT_HEADLINE, ORB_TEXT_REGULAR, 0);
    lv_obj_set_style_text_color(state->title, lv_color_white(), 0);
    lv_label_set_text(state->title, config->title ? config->title : "");
    lv_label_set_long_mode(state->title, LV_LABEL_LONG_MODE_DOTS);
    if (config->subtitle && config->subtitle[0]) {
        state->subtitle = lv_label_create(row);
        orb_text_apply(state->subtitle, ORB_TEXT_CAPTION2, ORB_TEXT_REGULAR, 0);
        lv_obj_set_style_text_color(state->subtitle, ORB_KIT_SECONDARY, 0);
        lv_obj_set_style_text_opa(state->subtitle, ORB_KIT_SECONDARY_OPA, 0);
        lv_label_set_text(state->subtitle, config->subtitle);
        lv_label_set_long_mode(state->subtitle, LV_LABEL_LONG_MODE_DOTS);
    }
    {
        ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_GLASS);
        orb_kit_press_apply(row);
    }
    lv_obj_add_event_cb(row, row_event, LV_EVENT_ALL, state);
    if (config->show_switch) {
        if (!config->deferred) orb_kit_row_populate_switch(row, config->checked);
    } else if (config->value) {
        state->value = lv_label_create(row);
        orb_text_apply(state->value, ORB_TEXT_CAPTION2, ORB_TEXT_REGULAR, 0);
        lv_obj_set_style_text_color(state->value, ORB_KIT_SECONDARY, 0);
        lv_obj_set_style_text_opa(state->value, ORB_KIT_SECONDARY_OPA, 0);
        lv_obj_set_style_text_align(state->value, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(state->value, LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_text(state->value, config->value);
        lv_obj_align(state->value, LV_ALIGN_RIGHT_MID, -28, 0);
    }
    state->building = false;
    orb_kit_row_layout(row, state);
    if (config->full_title) orb_kit_row_show_full_title(row, ORB_TEXT_REGULAR);
    if (config->live_subtitle && !config->deferred)
        orb_kit_row_set_live_text(row, ORB_KIT_ROW_TEXT_SUBTITLE, config->subtitle, config->live_subtitle);
    if (config->live_value && !config->deferred)
        orb_kit_row_set_live_value(row, config->value, config->live_value);
    if (config->live_accent && !config->deferred)
        orb_kit_row_set_live_accent(row, config->accent, orb_kit_accent_ink(config->accent));
    /* Record growth from the ordinary 72 px cadence even when the list is
     * first created at AX3, so reducing text size restores the same rhythm. */
    orb_kit_row_restack(list);
    state->building = true;
    lv_subject_add_observer_obj(orb_fonts_subject(), row_fonts, row, NULL);
    state->building = false;
    return row;
}

void orb_kit_row_set_value(lv_obj_t *row, const char *value)
{
    orb_kit_row_set_text(row, ORB_KIT_ROW_TEXT_VALUE, value);
}

static void row_live_deleted(lv_event_t *e)
{
    kit_row_t *state = lv_event_get_user_data(e);
    lv_obj_t *obj = lv_event_get_current_target(e);
    for (unsigned i = 0; i < 3; i++) if (state->live[i] == obj) state->live[i] = NULL;
}

static void row_live_clip_deleted(lv_event_t *e)
{
    kit_row_t *state = lv_event_get_user_data(e);
    lv_obj_t *obj = lv_event_get_current_target(e);
    for (unsigned i = 0; i < 3; i++) if (state->live_clip[i] == obj) state->live_clip[i] = NULL;
}

static void row_live_text_set(lv_obj_t *row, orb_kit_row_text_role_t role,
                              const char *text, const char *reserve_template, bool rolling)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_TEXT);
    kit_row_t *state = event_state(row, row_event);
    if (!state || !state->list || role > ORB_KIT_ROW_TEXT_VALUE) return;
    lv_obj_t **labels[] = {&state->title, &state->subtitle, &state->value};
    lv_obj_t *anchor = *labels[role];
    if (!anchor) {
        anchor = lv_label_create(row);
        *labels[role] = anchor;
        orb_text_apply(anchor, role == ORB_KIT_ROW_TEXT_TITLE ? ORB_TEXT_HEADLINE : ORB_TEXT_CAPTION2,
                       ORB_TEXT_TABULAR, 0);
        lv_obj_set_style_text_color(anchor, ORB_KIT_SECONDARY, 0);
        lv_obj_set_style_text_align(anchor, role == ORB_KIT_ROW_TEXT_VALUE ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
    }
    bool native_text = text == lv_label_get_text(anchor);
    bool created = !state->live[role];
    if (created) {
        bool observed = state->toggle || state->live_disc || state->live[0] || state->live[1] || state->live[2];
        state->live_clip[role] = plain(state->list);
        lv_obj_set_pos(state->live_clip[role], 0, 0);
        lv_obj_set_size(state->live_clip[role], 1, 1);
        lv_obj_set_floating(state->live_clip[role], true);
        lv_obj_set_ignore_layout(state->live_clip[role], true);
        lv_obj_set_hidden(state->live_clip[role], true);
        lv_obj_add_event_cb(state->live_clip[role], row_live_clip_deleted, LV_EVENT_DELETE, state);
        state->live[role] = lv_label_create(state->live_clip[role]);
        orb_kit_breathe_prepare(state->live[role]);
        orb_kit_value_roll_prepare(state->live[role]);
        lv_obj_set_clickable(state->live[role], false);
        lv_obj_set_pos(state->live[role], 0, 0);
        lv_obj_set_style_transform_scale(state->live[role], 256, 0);
        /* A native live label can cross a render band while scaled at the
         * shoulder. Keep its glyph sampling phase independent of that crop. */
        lv_label_set_stable_transform(state->live[role], true);
        lv_obj_set_style_transform_pivot_x(state->live[role], 0, 0);
        lv_obj_set_style_transform_pivot_y(state->live[role], 0, 0);
        lv_obj_add_event_cb(state->live[role], row_live_deleted, LV_EVENT_DELETE, state);
        if (!observed) lv_obj_add_event_cb(state->list, row_list_event, LV_EVENT_ALL, state);
        row_overlay_observe(state);
        if (role == ORB_KIT_ROW_TEXT_TITLE) state->title_variant |= ORB_TEXT_TABULAR;
        else if (role == ORB_KIT_ROW_TEXT_SUBTITLE) state->subtitle_variant |= ORB_TEXT_TABULAR;
        else state->value_variant |= ORB_TEXT_TABULAR;
    }
    lv_obj_t *live = state->live[role];
    const char *reservation = reserve_template ? reserve_template : state->live_template[role];
    if (!reservation) reservation = text ? text : "";
    bool configured = created || !state->live_template[role] || strcmp(state->live_template[role], reservation);
    if (configured) {
        char *copy = lv_malloc(strlen(reservation) + 1);
        if (!copy) return;
        strcpy(copy, reservation);
        lv_free(state->live_template[role]);
        state->live_template[role] = copy;
        reservation = copy;
        if (native_text) text = copy;
        lv_label_set_text(anchor, reservation);
        if (!state->building) orb_kit_row_layout(row, state);
        lv_obj_set_style_text_font(live, lv_obj_get_style_text_font(anchor, 0), 0);
        lv_obj_set_style_text_letter_space(live, lv_obj_get_style_text_letter_space(anchor, 0), 0);
        lv_obj_set_style_text_color(live, lv_obj_get_style_text_color(anchor, 0), 0);
        lv_obj_set_style_text_opa(live, role == ORB_KIT_ROW_TEXT_TITLE ? LV_OPA_COVER : ORB_KIT_SECONDARY_OPA, 0);
        lv_obj_set_style_text_align(live, lv_obj_get_style_text_align(anchor, 0), 0);
        lv_obj_set_width(live, lv_obj_get_width(anchor));
        lv_obj_set_style_max_width(live, lv_obj_get_width(anchor), 0);
        /* Only this one-time lane change touches the prepared row source. */
        lv_obj_set_style_text_opa(anchor, LV_OPA_TRANSP, 0);
        /* A new reservation can move a trailing value under its title at AX3.
         * Grow the shared flow before publishing this changed row source. */
        if (!state->building) {
            orb_kit_row_restack(state->list);
            orb_round_list_update(state->list);
        }
    }
    if (rolling) orb_kit_value_set_rolling(live, text, reserve_template);
    else orb_kit_value_set(live, text, reserve_template);
    if (configured) row_live_sync(state);
    else row_overlay_update(state);
}

void orb_kit_row_set_live_text(lv_obj_t *row, orb_kit_row_text_role_t role,
                              const char *text, const char *reserve_template)
{
    row_live_text_set(row, role, text, reserve_template, false);
}

void orb_kit_row_set_live_text_rolling(lv_obj_t *row, orb_kit_row_text_role_t role,
                                      const char *text, const char *reserve_template)
{
    row_live_text_set(row, role, text, reserve_template, true);
}

void orb_kit_row_set_live_value(lv_obj_t *row, const char *value, const char *reserve_template)
{
    orb_kit_row_set_live_text(row, ORB_KIT_ROW_TEXT_VALUE, value, reserve_template);
}

void orb_kit_row_set_text(lv_obj_t *row, orb_kit_row_text_role_t role, const char *text)
{
    kit_row_t *state = event_state(row, row_event);
    if (!state || role > ORB_KIT_ROW_TEXT_VALUE) return;
    if (state->live[role]) { orb_kit_row_set_live_text(row, role, text, NULL); return; }
    lv_obj_t *labels[] = {state->title, state->subtitle, state->value};
    if (!labels[role]) return;
    text = text ? text : "";
    if (!strcmp(lv_label_get_text(labels[role]), text)) return;
    lv_label_set_text(labels[role], text);
    orb_kit_row_layout(row, state);
    orb_kit_row_restack(state->list);
    row_live_sync(state);
    orb_round_list_update(state->list);
}

static void row_live_disc_deleted(lv_event_t *e)
{
    kit_row_t *state = lv_event_get_user_data(e);
    state->live_disc = state->live_glyph = NULL;
}

void orb_kit_row_set_live_accent(lv_obj_t *row, lv_color_t fill, lv_color_t ink)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_DISC);
    kit_row_t *state = event_state(row, row_event);
    if (!state || !state->list) return;
    if (!state->live_disc) {
        bool observed = state->toggle || state->live[0] || state->live[1] || state->live[2];
        lv_obj_t *glyph = lv_obj_get_child(state->disc, 0);
        state->live_disc = plain(state->list);
        lv_obj_set_pos(state->live_disc, 0, 0);
        lv_obj_set_size(state->live_disc, ORB_KIT_DISC_ROW, ORB_KIT_DISC_ROW);
        lv_obj_set_style_radius(state->live_disc, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(state->live_disc, fill, 0);
        lv_obj_set_style_bg_opa(state->live_disc, LV_OPA_COVER, 0);
        lv_obj_set_floating(state->live_disc, true);
        lv_obj_set_ignore_layout(state->live_disc, true);
        lv_obj_set_hidden(state->live_disc, true);
        lv_obj_add_event_cb(state->live_disc, row_live_disc_deleted, LV_EVENT_DELETE, state);
        state->live_glyph = lv_label_create(state->live_disc);
        lv_obj_set_clickable(state->live_glyph, false);
        orb_icon_apply(state->live_glyph, ORB_TEXT_FOOTNOTE2, ORB_TEXT_EMPHASIZED, 0);
        lv_label_set_text(state->live_glyph, glyph ? lv_label_get_text(glyph) : "");
        lv_obj_set_style_text_color(state->live_glyph, ink, 0);
        /* Keep glyph replacements in one owned, reserved lane too. All Home
         * state variants are three-byte symbols; a change never allocates. */
        orb_kit_value_set(state->live_glyph, glyph ? lv_label_get_text(glyph) : "", NULL);
        lv_obj_set_style_transform_scale(state->live_glyph, 256, 0);
        lv_obj_set_style_transform_pivot_x(state->live_glyph, 0, 0);
        lv_obj_set_style_transform_pivot_y(state->live_glyph, 0, 0);
        lv_label_set_stable_transform(state->live_glyph, true);
        /* HIG §§1/5: native state ink sits over a transparent immutable
         * anchor, so a light turning on never recaches or restacks its row. */
        lv_obj_set_style_bg_opa(state->disc, LV_OPA_TRANSP, 0);
        orb_kit_disc_set_ink_opa(state->disc, LV_OPA_TRANSP);
        if (!observed) lv_obj_add_event_cb(state->list, row_list_event, LV_EVENT_ALL, state);
        row_overlay_observe(state);
        orb_round_list_update(state->list);
    }
    orb_kit_disc_light_up_prepare(state->live_disc);
    orb_kit_disc_light_up_cancel(state->live_disc);
    if (!lv_color_eq(lv_obj_get_style_bg_color(state->live_disc, 0), fill))
        lv_obj_set_style_bg_color(state->live_disc, fill, 0);
    if (!lv_color_eq(lv_obj_get_style_text_color(state->live_glyph, 0), ink))
        lv_obj_set_style_text_color(state->live_glyph, ink, 0);
    orb_kit_row_icon_cache(state->live_glyph);
    row_overlay_update(state);
}

bool orb_kit_row_set_text_role(lv_obj_t *row, orb_kit_row_text_role_t role,
                                orb_text_variant_t variant)
{
    kit_row_t *state = event_state(row, row_event);
    if (!state || role > ORB_KIT_ROW_TEXT_VALUE) return false;
    if (state->live[role]) variant |= ORB_TEXT_TABULAR;
    if (role == ORB_KIT_ROW_TEXT_TITLE) state->title_variant = variant;
    else if (role == ORB_KIT_ROW_TEXT_SUBTITLE) state->subtitle_variant = variant;
    else state->value_variant = variant;
    orb_kit_row_layout(row, state);
    orb_kit_row_restack(state->list);
    row_live_sync(state);
    orb_round_list_update(lv_obj_get_parent(row));
    return true;
}

void orb_kit_row_wrap_title(lv_obj_t *row, orb_text_variant_t variant)
{
    kit_row_t *state = event_state(row, row_event);
    if (!state) return;
    /* Time's existing opt-in uses the same layout and restacking as automatic
     * AX growth. No second wrapper mutates title text or pushes rows twice. */
    state->wrap_title = true;
    orb_kit_row_set_text_role(row, ORB_KIT_ROW_TEXT_TITLE, variant);
}

void orb_kit_row_show_full_title(lv_obj_t *row, orb_text_variant_t variant)
{
    kit_row_t *state = event_state(row, row_event);
    if (!state) return;
    state->full_title = true;
    orb_kit_row_wrap_title(row, variant);
}

lv_obj_t *orb_kit_row_switch(lv_obj_t *row)
{
    kit_row_t *state = event_state(row, row_event);
    return state ? state->toggle : NULL;
}

void orb_kit_row_set_enabled(lv_obj_t *row, bool enabled)
{
    kit_row_t *state = event_state(row, row_event);
    if (!state) return;
    bool changed = enabled == lv_obj_has_state(row, LV_STATE_DISABLED);
    lv_obj_t *objects[] = {row, state->toggle};
    for (unsigned i = 0; i < sizeof(objects) / sizeof(*objects); i++) {
        lv_obj_t *object = objects[i];
        if (!object) continue;
        if (enabled) lv_obj_remove_state(object, LV_STATE_DISABLED);
        else {
            orb_kit_press_cancel(object);
            lv_obj_add_state(object, LV_STATE_DISABLED);
        }
    }
    if (!changed) return;
    /* HIG §8 / polish review #12: an unavailable row must look unavailable.
     * Dim its ink, identity disc and switch; the row keeps its place. */
    lv_opa_t primary = enabled ? LV_OPA_COVER : ORB_KIT_DISABLED_OPA;
    lv_opa_t secondary = enabled ? ORB_KIT_SECONDARY_OPA : ORB_KIT_DISABLED_OPA;
    lv_obj_set_style_text_opa(state->title, state->live[0] ? LV_OPA_TRANSP : primary, 0);
    if (state->subtitle) lv_obj_set_style_text_opa(state->subtitle, state->live[1] ? LV_OPA_TRANSP : secondary, 0);
    if (state->value) lv_obj_set_style_text_opa(state->value, state->live[2] ? LV_OPA_TRANSP : secondary, 0);
    for (unsigned i = 0; i < 3; i++)
        if (state->live[i]) orb_kit_live_ink_opa(state->live[i], i ? secondary : primary);
    lv_obj_set_style_opa(state->disc, primary, 0);
    if (state->toggle || state->live_disc) row_overlay_update(state);
    /* The chord cache holds the row's ink; rebuild it once while idle. */
    orb_round_list_update(state->list);
}

void orb_kit_list_refresh(lv_obj_t *list)
{
    if (!list) return;
    orb_home_profile_layout(list);
    orb_round_list_update(list);
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        kit_row_t *state = event_state(lv_obj_get_child(list, i), row_event);
        if (state && (state->toggle || state->live_disc || state->live[0] || state->live[1] || state->live[2])) row_overlay_update(state);
    }
    lv_obj_send_event(list, LV_EVENT_REFRESH, NULL);
}

static bool list_apply(lv_obj_t *list, bool deferred)
{
    if (!list) return false;
    orb_kit_row_restack(list);
    bool result = orb_round_list_apply(list, &(orb_round_list_config_t){
        .margin = 24, .fade = 38, .stepped = true, .chord_fit = true, .visible_cache = true, .deferred = deferred,
    });
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        kit_row_t *state = event_state(lv_obj_get_child(list, i), row_event);
        if (state && (state->toggle || state->live_disc || state->live[0] || state->live[1] || state->live[2])) row_overlay_update(state);
    }
    /* Explicit preparation publishes coordinates immediately for hit testing
     * and iris anchors; scroll callbacks only update the prepared styles. */
    orb_home_profile_layout(list);
    return result;
}

void orb_kit_row_set_live_glyph(lv_obj_t *row, const char *glyph)
{
    kit_row_t *state = event_state(row, row_event);
    if (!state || !state->live_glyph) return;
    orb_kit_value_set(state->live_glyph, glyph, NULL);
    orb_kit_row_icon_cache(state->live_glyph);
    row_overlay_update(state);
}

bool orb_kit_list_apply(lv_obj_t *list) { return list_apply(list, false); }
bool orb_kit_list_apply_deferred(lv_obj_t *list) { return list_apply(list, true); }

#include "orb_home_work.h"
#include "orb_home_profile.h"
/* Lazy landing slots preserve HIG §§3/4/7 identity and exact round-list flow. */
#include "orb_home_view_private.h"
#include "orb_kit_row_lazy.h"
#include <stdio.h>
#include <string.h>

enum { ROOMS_LIST_TOP = 66, ROOMS_LIST_BOTTOM = 440, ROOMS_REST_TOP_MIN = 104 };

static void room_event(lv_event_t *e)
{
    orb_home_view_t *v = lv_event_get_user_data(e);
    if (v->fixture || orb_home_ui_dragged(v) || orb_home_view_moving(v)) return;
    const char *semantic = lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    if (semantic) orb_home_view_room(v, semantic + strlen("room:"));
}

static void climate_event(lv_event_t *e)
{
    orb_home_view_t *v = lv_event_get_user_data(e);
    if (v->fixture || orb_home_ui_dragged(v) || orb_home_view_moving(v)) return;
    orb_home_view_select(v, ORB_HOME_CLIMATE);
}

static orb_kit_row_config_t row_config(orb_home_view_t *v, unsigned i, char name[33])
{
    if (i < v->model->room_count) {
        snprintf(name, 33, "%s", v->model->rooms[i].name[0] ? v->model->rooms[i].name : "Unnamed room");
        for (char *c = name; *c; c++)
            if ((unsigned char)*c < 0x20 || (unsigned char)*c == 0x7f) *c = ' ';
        return (orb_kit_row_config_t){.title = name, .subtitle = "Off",
            .glyph = orb_home_room_icon(name), .full_title = true, .live_accent = true,
            .live_subtitle = "64 devices on · −188°",
            .accent = v->summary.rooms[i].lights ? ORB_KIT_HOME : ORB_GRAY4};
    }
    if (i == v->model->room_count && orb_home_rooms_has_climate(v->model)) {
        orb_home_accessory_t identity = {.kind = ORB_HOME_TEMPERATURE};
        return (orb_kit_row_config_t){.title = "Climate", .value = "",
            .glyph = orb_home_accessory_icon(&identity), .accent = ORB_KIT_HOME,
            .live_value = ORB_HOME_TEMPERATURE_TEMPLATE};
    }
    return (orb_kit_row_config_t){.title = "Scenes", .glyph = ORB_ICON_SPARKLE, .accent = ORB_KIT_HOME};
}

static void project_row(orb_home_view_t *v, unsigned i, lv_obj_t *row, orb_kit_row_config_t config)
{
    if (i < v->model->room_count) {
        const home_room_summary_t *summary = &v->summary.rooms[i];
        orb_kit_row_set_live_text(row, ORB_KIT_ROW_TEXT_SUBTITLE, v->summary.text[i], config.live_subtitle);
        orb_kit_row_set_text_colour(row, ORB_KIT_ROW_TEXT_SUBTITLE, summary->failed ? ORB_RED : SECONDARY);
        orb_kit_row_set_waiting_since(row, ORB_KIT_ROW_TEXT_SUBTITLE, summary->pending && !summary->failed,
            orb_home_room_wait_start(v, v->model->rooms[i].id));
        /* Gray4's adaptive ink and Home's legacy label ink are equal today;
         * keep that explicit contract for the native live disc. */
        orb_kit_row_set_live_accent(row, config.accent, summary->lights ? lv_color_black() : ORB_LABEL);
    } else if (row == v->current.climate_value) {
        char temperature[24] = "";
        for (unsigned a = 0; a < v->model->accessory_count; a++) {
            const orb_home_accessory_t *accessory = &v->model->accessories[a];
            if (accessory->kind != ORB_HOME_THERMOSTAT) continue;
            if (accessory->state.present & ORB_HOME_TEMP)
                orb_home_format_temperature(temperature, sizeof(temperature), accessory->state.temp, v->temperature, false);
            break;
        }
        orb_kit_row_set_live_value(row, temperature, ORB_HOME_TEMPERATURE_TEMPLATE);
    }
}

static void populate(void *context, unsigned i, lv_obj_t *row)
{
    /* Admission already prepared the visible window in smaller operations. */
    if (orb_kit_lazy_row_ready(row)) return;
    orb_home_view_t *v = context;
    orb_home_summary_prepare(v);
    char name[33]; orb_kit_row_config_t config = row_config(v, i, name);
    if (orb_kit_row_populate(row, &config)) project_row(v, i, row, config);
}

static int32_t measure(void *context, unsigned i)
{
    orb_home_view_t *v = context;
    char name[33]; orb_kit_row_config_t config = row_config(v, i, name);
    return orb_kit_row_measure(v->current.room_list, &config);
}

static void reserve_row(orb_home_view_t *v, lv_obj_t *list, unsigned i)
{
    char name[33]; orb_kit_row_config_t config = row_config(v, i, name);
    int32_t height = v->build_measure ? orb_kit_row_measure_cached(v->build_measure, &config) :
        orb_kit_row_measure(list, &config);
    lv_obj_t *row = orb_kit_lazy_list_reserve(list, height);
    const char *semantic;
    lv_event_cb_t event;
    if (i < v->model->room_count) {
        snprintf(v->room_semantic[i], sizeof(v->room_semantic[i]), "room:%s", v->model->rooms[i].id);
        semantic = v->room_semantic[i]; event = room_event;
        v->current.room_rows[i] = row;
    } else if (i == v->model->room_count && orb_home_rooms_has_climate(v->model)) {
        semantic = "home:climate"; event = climate_event; v->current.climate_value = row;
    } else { semantic = "scenes:open"; event = orb_home_pages_scenes_event; }
    lv_obj_set_user_data(row, (void *)semantic);
    lv_obj_set_scroll_on_focus(row, false);
    if (!v->fixture) {
        lv_obj_add_event_cb(row, orb_home_ui_guard, LV_EVENT_CLICKED, v);
        lv_obj_add_event_cb(row, event, LV_EVENT_CLICKED, v);
    }
}

static void reserve_rows(orb_home_view_t *v, lv_obj_t *list, unsigned count)
{
    for (unsigned i = 0; i < count; i++) reserve_row(v, list, i);
}

void orb_home_rooms_build(orb_home_view_t *v)
{
    orb_home_ui_header(v, "Home");
    if (!orb_home_ui_ready(v->model) || !v->model->room_count) {
        orb_home_status_t status = orb_home_status_home(v->model);
        if (status == ORB_HOME_STATUS_OFFLINE)
            orb_home_ui_state(v, ORB_ICON_DESKTOP, orb_home_status_text(status), "Connect your Mac to load Home.");
        else if (status == ORB_HOME_STATUS_LOADING) orb_home_ui_state(v, ORB_ICON_HOUSE, orb_home_status_text(status), NULL);
        else if (status == ORB_HOME_STATUS_UNAVAILABLE)
            orb_home_ui_state(v, ORB_ICON_HOUSE, orb_home_status_text(status), "Your Mac can't reach Home right now.");
        else orb_home_ui_state(v, ORB_ICON_HOUSE, "No rooms", "Add rooms in the Home app.");
        return;
    }
    orb_home_summary_prepare(v);
    lv_obj_t *list = orb_home_ui_list(v, ROOMS_LIST_TOP, ROOMS_LIST_BOTTOM);
    lv_obj_set_user_data(list, "rooms:list");
    v->current.landing = true;
    unsigned count = v->model->room_count + orb_home_rooms_has_climate(v->model) + orb_home_rooms_has_scenes(v->model);
    reserve_rows(v, list, count);
    orb_home_profile_layout(list);
    lv_obj_t *first = v->current.room_rows[0], *last = lv_obj_get_child(list, count - 1);
    int height = lv_obj_get_height(first);
    int pad = LV_MAX(0, 233 - ROOMS_LIST_TOP - height / 2);
    lv_obj_set_style_pad_top(list, pad, 0);
    lv_obj_set_style_pad_bottom(list, LV_MAX(0, ROOMS_LIST_BOTTOM - 233 - lv_obj_get_height(last) / 2), 0);
    if (v->model->room_count > 1) {
        int pitch = lv_obj_get_style_y(v->current.room_rows[1], 0) - lv_obj_get_style_y(first, 0);
        int rest_top = LV_MAX(ROOMS_REST_TOP_MIN, 233 - height / 2 - pitch);
        v->current.rooms_rest = LV_MAX(0, ROOMS_LIST_TOP + pad - rest_top);
    }
    int scroll = v->rooms_scroll ? LV_MAX(0, v->rooms_scroll) : v->current.rooms_rest;
    orb_home_profile_layout(list);
    lv_obj_scroll_to_y(list, scroll, LV_ANIM_OFF);
    if (!orb_kit_lazy_list_start(list, populate, measure, v)) {
        /* OOM retains the complete eager fallback, never empty hit targets. */
        for (unsigned i = 0; i < count; i++) populate(v, i, lv_obj_get_child(list, i));
    }
    /* Preserve admission's existing source/arrival order. The fresh resting
     * position is published after list preparation, just as the eager list
     * did, so a held navigation contact keeps the same sampled frames. */
    if (!v->rooms_scroll) lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
    orb_home_ui_list_finish(list, v->rooms_scroll ? scroll : 0);
    if (!v->rooms_scroll) {
        lv_obj_scroll_to_y(list, scroll, LV_ANIM_OFF);
        orb_round_list_update(list);
        lv_obj_send_event(list, LV_EVENT_SCROLL, NULL);
    }
    orb_home_rooms_summary(v);
}

#include "orb_home_rooms_build.inc"

void orb_home_rooms_admitted(orb_home_view_t *v)
{
    if (!v || !v->lazy_pending || v->build_phase) return;
    if (orb_kit_lazy_list_start(v->current.room_list, populate, measure, v)) v->lazy_pending = false;
}

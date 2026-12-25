#include "orb_kit_shell_controls.h"
#include "orb_kit_pages.h"
#include "orb_place_view.h"
#include "orb_fonts.h"
/* Value dispatch is separate from page admission: no page construction here. */
#include "orb_workspace_refresh.h"
#include "orb_system_copy.h"
#include "orb_system_state.h"
#include "orb_sound.h"
#include <string.h>
#include <stdio.h>
#include "control_screen.h"
#include "stack_screen.h"
#include "system/charging_screen.h"

bool orb_workspace_bind_scroll(lv_obj_t *list, lv_event_cb_t callback, void *context)
{
    if (!list) return false;
    for (unsigned i = 0; i < lv_obj_get_event_count(list); i++) {
        lv_event_dsc_t *event = lv_obj_get_event_dsc(list, i);
        if (lv_event_dsc_get_cb(event) == callback && lv_event_dsc_get_user_data(event) == context) return false;
    }
    /* A replacement list can reuse its predecessor's allocation address. */
    lv_obj_add_event_cb(list, callback, LV_EVENT_SCROLL, context);
    return true;
}

static bool refresh_values(const orb_workspace_refresh_t *v)
{
    switch (v->surface) {
    case ORB_SHELL_STACK: return orb_stack_screen_update(orb_app_host_current(v->stack));
    case ORB_SHELL_CONTROL_CENTER: {
        orb_control_model_t model = orb_control_project(v->status, orb_sound_volume(), v->silent,
            v->shell && orb_shell_quiet(v->shell), v->flashlight, v->control_volume);
        if (v->page) {
            orb_control_home_project(&model, v->home, orb_system_home_hour(v->status->clock_time));
            model.home.wait_started = v->home_wait;
        }
        bool retained = orb_control_host_update(v->control, &model);
        if (retained && v->page && v->home_scene_id)
            snprintf(v->home_scene_id, 33, "%s", model.home.has_scene ? model.home.scene.id : "");
        return retained;
    }
    case ORB_SHELL_CHARGING: return true; /* Preserve its existing immediate status hook. */
    case ORB_SHELL_ONBOARDING: return false; /* Tutorial phase changes admit a new layout. */
    case ORB_SHELL_UPDATES:
        return orb_system_views_refresh(v->system, v->surface);
    case ORB_SHELL_ABOUT:
        return orb_settings_host_stage_about(v->settings, NULL, v->status,
            orb_system_connection_summary(v->status, v->model->online, v->model->synced),
            v->model->online && v->model->synced);
    case ORB_SHELL_SETTINGS:
        return orb_settings_host_stage_root(v->settings, NULL, v->status, v->silent);
    case ORB_SHELL_ACCESSIBILITY:
        return orb_settings_host_stage_accessibility(v->settings, NULL, v->contrast, v->notice);
    case ORB_SHELL_UNITS: case ORB_SHELL_TEMPERATURE:
        return orb_settings_host_stage_units(v->settings, NULL, v->surface, v->model, v->notice);
    case ORB_SHELL_SESSION_SETTINGS:
        return orb_settings_host_stage_sources(v->settings, NULL, v->model, v->notice);
    case ORB_SHELL_BATTERY: return orb_settings_host_update_battery(v->settings, v->status);
    case ORB_SHELL_DISPLAY: return orb_settings_host_update_display(v->settings, v->shell, v->status->brightness);
    case ORB_SHELL_SOUND: return orb_settings_host_update_sound(v->settings, v->silent, v->model->speech_voice, v->notice);
    case ORB_SHELL_WEATHER: return orb_settings_host_update_weather(v->settings, v->model);
    case ORB_SHELL_CARD: case ORB_SHELL_VOICE: case ORB_SHELL_NOTIFICATIONS: case ORB_SHELL_NOTIFICATION_DETAIL: return false;
    default: return true; /* No visible values from these domains. */
    }
}

bool orb_workspace_refresh_values(const orb_workspace_refresh_t *v)
{
    orb_settings_host_defer_structure(v->settings, v->defer_structure);
    bool retained = refresh_values(v);
    orb_settings_host_defer_structure(v->settings, false);
    return retained;
}

bool orb_workspace_status_values_changed(orb_shell_surface_t surface,
    const orb_shell_snapshot_t *old, const orb_shell_snapshot_t *next)
{
    bool connection = old->net != next->net || old->link != next->link;
    switch (surface) {
    case ORB_SHELL_AGENTS: case ORB_SHELL_SESSIONS: case ORB_SHELL_SESSION:
    case ORB_SHELL_DOT: case ORB_SHELL_IDLE_SESSIONS: case ORB_SHELL_CARD: return connection;
    case ORB_SHELL_STACK: return strcmp(old->clock_time, next->clock_time) || strcmp(old->clock_date, next->clock_date);
    case ORB_SHELL_ABOUT: return orb_system_about_changed(old, next);
    case ORB_SHELL_UPDATES:
        return connection || old->update_check_revision != next->update_check_revision ||
            strcmp(old->update_check_result, next->update_check_result) || strcmp(old->firmware_version, next->firmware_version);
    case ORB_SHELL_CHARGING: return false; /* Existing immediate status hook owns this cadence. */
    case ORB_SHELL_CONTROL_CENTER:
        return old->battery_pct != next->battery_pct || old->charging != next->charging ||
            old->brightness != next->brightness || old->usb != next->usb || strcmp(old->clock_time, next->clock_time);
    case ORB_SHELL_BATTERY:
        return memcmp(&old->battery_detail, &next->battery_detail, sizeof(old->battery_detail)) ||
            old->desk_charge_limit != next->desk_charge_limit || old->battery_setting_error != next->battery_setting_error || old->usb != next->usb;
    case ORB_SHELL_SETTINGS: return strcmp(old->hub_name, next->hub_name) || strcmp(old->firmware_version, next->firmware_version);
    case ORB_SHELL_DISPLAY: return old->brightness != next->brightness;
    default: return false;
    }
}

static bool idle_route(orb_nav_id_t surface)
{
    return surface == ORB_SHELL_IDLE_SESSIONS || surface == ORB_SHELL_SESSIONS || surface == ORB_SHELL_DOT;
}

bool orb_workspace_idle_retained(orb_shell_surface_t surface, const orb_nav_t *nav)
{
    /* Face is a canonical root: BOOT opens Apps rather than resurrecting a
     * previous pager, even if compatibility route history still contains it. */
    if (surface == ORB_SHELL_FACE || surface == ORB_SHELL_OFFLINE) return false;
    if (idle_route(surface)) return true;
    /* A nested session and temporary sheets still return to this exact pager.
     * Release its generation only after that parent leaves navigation history. */
    for (unsigned i = 0; i < nav->back_count; i++)
        if (idle_route(nav->back[i].id)) return true;
    return false;
}


void orb_workspace_voice_focus(orb_shell_surface_t surface, const orb_session_t *s, const orb_card_t *c)
{
    orb_model_voice_focus(surface == ORB_SHELL_TIME ? "time" :
                          s ? s->id : c && c->reply && c->session[0] ? c->session : "dot",
                          c && c->reply && !c->answered ? c->id : NULL);
}

const orb_session_t *orb_workspace_find_session(const orb_model_snapshot_t *model, const char *id, const orb_session_t *fallback)
{
    for (size_t i = 0; i < model->session_count; i++)
        if (!strcmp(id, model->sessions[i].id)) return &model->sessions[i];
    return fallback && !strcmp(id, fallback->id) ? fallback : NULL;
}

bool orb_workspace_home_doorbell(const orb_card_t *card)
{
    return card && card->kind == ORB_CARD_ATTENTION && !strncmp(card->id, "home-doorbell-", 14);
}

const orb_card_t *orb_workspace_find_card(const orb_model_snapshot_t *model, const char *id,
    const orb_stack_source_t *stack, unsigned *page)
{
    if (stack && stack->read && !id[0]) {
        orb_stack_read_t current = {0}; stack->read(stack->context, &current);
        unsigned count = orb_stack_screen_entries(&current, NULL);
        if (count) *page = LV_MIN(*page, count - 1);
        current.page_index = *page;
        orb_stack_entry_t entry = orb_stack_selected_entry(&current);
        return entry.kind == ORB_STACK_CARD ? &model->cards[entry.index] : NULL;
    }
    for (size_t i = 0; i < model->card_count; i++)
        if (!strcmp(id, model->cards[i].id)) return &model->cards[i];
    return NULL;
}

orb_stack_entry_t orb_workspace_stack_selected(const orb_stack_source_t *source)
{
    orb_stack_read_t read = {0};
    if (!source->read(source->context, &read)) return (orb_stack_entry_t){0};
    return orb_stack_selected_entry(&read);
}

void orb_workspace_compass_compose(lv_obj_t *layer, orb_shell_surface_t surface, const lv_color_t colors[4],
    bool down, lv_point_t origin, lv_event_cb_t clicked, void *context, orb_build_plan_t *plan)
{
    lv_obj_set_size(layer, 466, 466);
    lv_obj_set_style_bg_color(layer, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_COVER, 0);
    const char *names[] = {"Settings", "Agents", "Play", "Home"};
    const int x[] = {233, 384, 233, 82}, y[] = {76, 220, 364, 220};
    const orb_shell_surface_t surfaces[] = {ORB_SHELL_SETTINGS, ORB_SHELL_AGENTS, ORB_SHELL_PLAY, ORB_SHELL_HOME};
    bool ax = orb_fonts_content_size() == ORB_CONTENT_SIZE_AX3;
    /* Navigation only. The former decorative clock crossed the side discs
     * at AX3 (HIG §§3/4); leave the selector's centre clear. */
    for (unsigned i = 0; i < 4; i++) ORB_BUILD_PART(plan) {
        int cx = ax && (i == 1 || i == 3) ? (i == 1 ? 365 : 101) : x[i];
        lv_color_t color = colors[i];
        lv_obj_t *b = orb_kit_disc_create(layer, ORB_KIT_DISC_STANDARD,
            ORB_KIT_ACCENT_FILL, color, orb_system_surface_icon(surfaces[i]));
        lv_obj_set_pos(b, cx - ORB_KIT_DISC / 2, y[i] - ORB_KIT_DISC / 2);
        /* Explicit entry has no held origin and grows from the centre;
         * a held Compass uses the finger. Layout and targets stay fixed. */
        if (surface == ORB_SHELL_COMPASS) orb_kit_pop_in_arrival_from(b,
            down ? (int32_t)origin.x : 233,
            down ? (int32_t)origin.y : 233);
        else orb_kit_pop_in_from(b, (int32_t)origin.x, (int32_t)origin.y);
        lv_obj_set_user_data(b, (void *)(intptr_t)surfaces[i]);
        lv_obj_set_event_bubble(b, true);
        lv_obj_add_event_cb(b, clicked, LV_EVENT_CLICKED, context);
        orb_kit_page_label(layer, names[i], ORB_TEXT_FOOTNOTE2, true, cx, y[i] + ORB_KIT_DISC / 2,
              ax ? 146 : 130, 1, ORB_LABEL);
    }
    ORB_BUILD_PART(plan) {
        lv_obj_t *point = orb_place_layer_create(layer); lv_obj_set_size(point, 24, 24);
        lv_obj_set_pos(point, 221, 221); lv_obj_set_style_radius(point, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(point, ORB_LABEL, 0); lv_obj_set_style_bg_opa(point, LV_OPA_COVER, 0);
    }
}

void orb_workspace_compass_admit(lv_obj_t **layer, lv_obj_t *parent, orb_build_plan_t *plan,
    orb_shell_surface_t surface, const lv_color_t colors[4], bool down, lv_point_t origin,
    lv_event_cb_t clicked, lv_event_cb_t deleted, void *context, bool sliced)
{
    if (*layer && !plan->yielded) return;
    if (sliced) orb_build_slice_begin();
    if (!*layer) {
        *plan = (orb_build_plan_t){0};
        *layer = orb_place_layer_create(parent);
        lv_obj_set_hidden(*layer, true);
        lv_obj_add_event_cb(*layer, deleted, LV_EVENT_DELETE, context);
    }
    orb_build_plan_begin(plan);
    orb_workspace_compass_compose(*layer, surface, colors, down, origin, clicked, context, sliced ? plan : NULL);
    if (!plan->yielded) lv_obj_set_hidden(*layer, false);
    if (sliced) orb_build_end();
}

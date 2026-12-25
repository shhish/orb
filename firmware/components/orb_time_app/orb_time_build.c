/* Time construction shares the screen host's deadline; update/input stay in
 * the presenter. HIG §§3/4/6: admission changes timing, never geometry or ink. */
#include "orb_time_view_internal.h"
#include <string.h>

void tv_build_navigation(orb_time_view_t *v)
{
    v->navigation = orb_kit_page_dots_create(v->content, 4);
    orb_kit_page_dots_set_active(v->navigation, (unsigned)v->page, TV_ACCENT);
    /* The kit paints position; a single nonpainted segmented target supplies
     * the touch alternative without hand-built dot geometry. */
    tv_hit(v->navigation, 233, 419, 208, 46, PAGE_NAV, v);
}

lv_obj_t *tv_sheet_list(orb_time_view_t *v)
{
    lv_obj_t *list = tv_plain(v->content);
    lv_obj_set_size(list, 466, 252); lv_obj_set_pos(list, 0, 140);
    lv_obj_set_scrollable(list, true); lv_obj_set_clickable(list, true);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    orb_scroll_edge_follow(list, 24, 24);
    orb_kit_scroll_arc_attach(list);
    return list;
}

static void build_stopwatch(orb_time_view_t *v)
{
    v->elapsed = tv_text(v->content, "00:00.00", 233, TV_STATUS_Y, 300, ORB_TEXT_HEADLINE,
        ORB_TEXT_EMPHASIZED | ORB_TEXT_TABULAR);
    orb_kit_value_set(v->elapsed, "00:00.00", "88:88:88.88");
    lv_obj_set_hidden(v->elapsed, true);
    v->list = tv_sheet_list(v);
    lv_obj_set_height(v->list, LAP_VIEW_BOTTOM - LAP_VIEW_TOP);
    lv_obj_add_event_cb(v->list, tv_lap_scroll, LV_EVENT_SCROLL, v);
    v->summary = tv_plain(v->list); lv_obj_set_size(v->summary, 466, LAP_VIEW_BOTTOM - LAP_VIEW_TOP);
    lv_obj_set_floating(v->summary, true); lv_obj_set_pos(v->summary, 0, 0);
    /* Review finding 21: the newest split is a centred capsule in the
     * caption's slot, 26 px clear of the controls, that opens the laps. */
    v->laps_link = tv_capsule(v, v->summary, "Laps", false, LAPS_MORE);
    tv_semantic(v->laps_link, "Laps");
    lv_obj_update_layout(v->laps_link);
    lv_obj_align(v->laps_link, LV_ALIGN_TOP_MID, 0, TV_SLOT_Y - LAP_VIEW_TOP - lv_obj_get_height(v->laps_link) / 2);
    lv_obj_set_hidden(v->laps_link, true);
}

static void build_alarm(orb_time_view_t *v)
{
    v->secondary = tv_capsule(v, v->content, "Options", false, FINISH);
    lv_obj_align(v->secondary, LV_ALIGN_TOP_MID, 0, TV_ALARM_ACTION_TOP);
    v->switch_btn = orb_kit_switch_create(v->content, v->model.alarm_enabled, TV_ACCENT);
    lv_obj_align(v->switch_btn, LV_ALIGN_TOP_MID, 0, 356);
    tv_bind(v, v->switch_btn, ALARM_TOGGLE);
    v->sw_sem = tv_text(v->switch_btn, "Set", 40, 23, 1, ORB_TEXT_FOOTNOTE2, 0);
    lv_obj_set_style_opa(v->sw_sem, 0, 0); lv_obj_set_size(v->sw_sem, 1, 1);
}

static void build_page(orb_time_view_t *v)
{
    static const char *const names[] = {"Timer", "Stopwatch", "Alarm"};
    ORB_BUILD_PART(v->build_plan) {
        if (v->page != ORB_TIME_PAGE_ALARM) {
            v->ring = orb_kit_ring_create(v->content, TIMER_RING_RADIUS, TIMER_RING_WIDTH, TV_ACCENT);
            v->ring_percent = -1;
            v->timer_sampled = false;
        }
    }
    ORB_BUILD_PART(v->build_plan) {
        if (v->page == ORB_TIME_PAGE_TIMER) {
            /* Input and display are separate kit objects; the shell remains the
             * sole crown recognizer, so an invisible slider never owns a touch. */
            v->knob = orb_kit_rim_slider_create(v->content, TIMER_RING_RADIUS, TIMER_RING_WIDTH,
                TV_ACCENT, 0, 1000, 0, NULL, NULL);
            orb_kit_rim_slider_set_angles(v->knob, 270, 360);
            lv_obj_set_clickable(v->knob, false); lv_obj_set_hidden(v->knob, true);
        }
    }
    ORB_BUILD_PART(v->build_plan) {
        v->title = tv_rim_title(v, names[v->page]);
    }
    ORB_BUILD_PART(v->build_plan) {
        if (v->page == ORB_TIME_PAGE_STOPWATCH) build_stopwatch(v);
    }
    lv_obj_t *parent = v->summary ? v->summary : v->content;
    tv_digits_build_step(v, parent, v->summary ? TV_STOPWATCH_HERO_Y - LAP_VIEW_TOP : TV_HERO_Y);
    if (v->build_plan && v->build_plan->yielded) return;
    if (v->page == ORB_TIME_PAGE_STOPWATCH) {
        tv_laps(v);
        if (v->build_plan && v->build_plan->yielded) return;
    }
    ORB_BUILD_PART(v->build_plan) {
        if (v->laps_link) lv_obj_move_to_index(v->laps_link, -1);
        v->detail = tv_text(parent, "", 233, TV_CAPTION_Y, 330, ORB_TEXT_FOOTNOTE2, 0);
        if (v->page == ORB_TIME_PAGE_ALARM)
            orb_kit_value_set(v->detail, "", v->size == ORB_CONTENT_SIZE_AX3 ? "Custom days · Off" :
                "Custom days · in 188 h 88 min");
        tv_colour(v, v->detail, TV_SECONDARY);
    }
    ORB_BUILD_PART(v->build_plan) {
        if (v->page == ORB_TIME_PAGE_ALARM) build_alarm(v);
    }
    ORB_BUILD_PART(v->build_plan) {
        if (v->page != ORB_TIME_PAGE_STOPWATCH) {
            v->status = tv_status(v, "Couldn’t save");
            v->hint = tv_capsule(v, v->content, "Retry", false, SAVE_RETRY);
            lv_obj_update_layout(v->hint);
            lv_obj_align(v->hint, LV_ALIGN_TOP_MID, 0, v->page == ORB_TIME_PAGE_ALARM ? TV_ALARM_ACTION_TOP :
                TV_SLOT_Y - lv_obj_get_height(v->hint) / 2);
            lv_obj_set_hidden(v->status, true); lv_obj_set_hidden(v->hint, true);
        }
    }
    ORB_BUILD_PART(v->build_plan) {
        tv_build_navigation(v);
    }
    ORB_BUILD_PART(v->build_plan) {
        v->position = 0; v->detent = -1;
        tv_update(v);
        if (v->page == ORB_TIME_PAGE_TIMER && v->ring) {
            orb_kit_ring_set_presenter(v->ring, tv_digits_project, v);
            if (v->arrival) orb_kit_ring_set_arrival(v->ring, v->ring_percent);
        }
        if (v->list) lv_obj_scroll_to_y(v->list, v->saved_scroll[v->page], LV_ANIM_OFF);
        if (v->ring) lv_obj_move_to_index(v->ring, -1);
        lv_obj_move_to_index(v->title, -1);
        lv_obj_move_to_index(v->navigation, -1);
    }
    return;
}

void tv_build_content(orb_time_view_t *v)
{
    ORB_BUILD_PART(v->build_plan) {
        /* A rebuild preempts any page gesture. An old preview/settle must never
         * outlive an alert or accessibility rebuild and cover the new content. */
        if (v->settle) lv_timer_pause(v->settle);
        if (!v->build_peer_source) tv_peer_delete(v);
        v->paging = v->pressed = v->system_rotary = false;
        v->offset = v->velocity = v->drag_base = 0;
        if (v->content && v->content != v->build_source) lv_obj_delete(v->content);
        v->content = tv_plain(v->root); lv_obj_set_size(v->content, 466, 466);
        lv_obj_set_hidden(v->content, v->build_pending);
        lv_obj_set_event_bubble(v->content, !v->build_pending);
        v->primary = v->secondary = v->list = v->summary = v->laps_link = v->elapsed = v->digits = NULL;
        v->suffix = v->ampm = v->switch_btn = v->hint = v->sw_sem = v->status = v->detail = NULL;
        v->rem_time = v->rem_title = v->rem_snooze = v->rem_done = NULL;
        v->repeat_label = v->snooze_label = v->format_label = NULL;
        v->navigation = v->knob = v->ring = NULL;
        v->primary_name[0] = v->secondary_name[0] = 0;
        v->ringing_view = v->page == ORB_TIME_PAGE_ALARM && v->model.alarm_ringing;
        v->alert = tv_alert_state(v);
        v->lap_total = UINT32_MAX; v->ring_hidden = false; v->drag.active = false;
        v->editing = v->error_shown = false;
        v->size = orb_fonts_content_size(); v->bold = orb_fonts_bold_text();
        v->opaque = orb_ui_reduce_transparency(); v->reduced = orb_ui_reduce_motion();
        v->canvas = tv_plain(v->content); lv_obj_set_size(v->canvas, 466, 466);

    }
    if (v->sheet) {
        tv_build_sheet(v);
        if (v->build_plan && v->build_plan->yielded) return;
        ORB_BUILD_PART(v->build_plan) { tv_update(v); }
        return;
    }
    if (v->page == ORB_TIME_PAGE_REMINDER) {
        if (!v->reminder_detail && !v->due_view) { tv_build_reminders(v); return; }
        orb_reminder_t selected;
        if (!tv_reminder_selected(v, &selected)) {
            v->reminder_detail = v->due_view = v->alert = false;
            tv_build_reminders(v); return;
        }
        tv_build_reminder(v, &selected); return;
    }
    if (v->alert) { tv_build_alert(v); return; }
    build_page(v);
}

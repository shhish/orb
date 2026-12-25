#include "agents_internal.h"

uint64_t agents_idle_hash(const agents_state_t *w)
{
    if (!w->idle) return 0;
    uint64_t hash = 1469598103934665603ULL;
    const unsigned char *bytes = (const unsigned char *)w->idle;
    for (size_t i = 0; i < sizeof(*w->idle); i++) hash = (hash ^ bytes[i]) * 1099511628211ULL;
    return hash;
}

void agents_session_detail(agents_state_t *w, const orb_session_t *s, char *detail, size_t capacity)
{
    const char *state = !agents_ready(w) ? "Last known" : s->reason[0] ? s->reason : agents_state_text(s->state);
    if (s->agent == ORB_AGENT_DOT) snprintf(detail, capacity, "%s", state);
    else snprintf(detail, capacity, "%s · %s", agents_provider(s->agent), state);
}

static void sessions_idle_link(agents_state_t *w)
{
    if (!w->model->idle_count || (w->idle && !w->idle->pending && !w->idle->error[0] && !w->idle->cursor[0])) return;
    const char *detail = !w->idle ? "" : w->idle->pending ? "Loading…" :
        w->idle->error[0] ? "Couldn’t load · Try again" : "Show more";
    orb_kit_row_config_t idle = {.title = "Idle sessions", .subtitle = detail,
        .glyph = ORB_ICON_CLOCK, .accent = ORB_KIT_GREY};
    lv_obj_t *row = orb_kit_row_create(w->list, &idle);
    w->wait_row = row; w->wait_row_role = ORB_KIT_ROW_TEXT_SUBTITLE;
    bool pending = w->idle && w->idle->pending;
    agents_wait(w, NULL, pending ? "Loading…" : "", 0);
    orb_kit_row_set_waiting_since(row, ORB_KIT_ROW_TEXT_SUBTITLE, pending, w->waits[0].started);
    lv_obj_set_user_data(row, (void *)(intptr_t)(w->idle ? ACT_IDLE_MORE : ORB_SHELL_IDLE_SESSIONS));
    lv_obj_add_event_cb(row, agents_clicked, LV_EVENT_CLICKED, w);
}

bool agents_sessions_step(agents_state_t *w)
{
#if defined(CONFIG_ORB_ADMISSION_PROFILE) && CONFIG_ORB_ADMISSION_PROFILE
    static const char *const units[] = {"agents.sessions_list.title", "agents.sessions_list.list_shell", "agents.sessions_list.row", "agents.sessions_list.idle_link", "agents.sessions_list.usage_link", "agents.sessions_list.finish"};
#endif
    ORB_ADMISSION_UNIT(w->surface, units[LV_MIN(w->build_phase, sizeof(units) / sizeof(*units) - 1)]);

    unsigned indices[ORB_MODEL_MAX_SESSIONS];
    unsigned count = agents_order(w->model, indices);
    if (w->build_phase == 0) {
        agents_chrome_clear(w);
        w->heading = agents_title(w, "Sessions", ORB_KIT_SECONDARY);
    } else if (w->build_phase == 1) {
        w->agent_membership = agents_membership(w);
        w->agent_idle_hash = agents_idle_hash(w);
        w->build_index = 0;
        memset(w->session_list_rows, 0, sizeof(w->session_list_rows));
        memset(w->session_list_names, 0, sizeof(w->session_list_names));
        memset(w->session_list_details, 0, sizeof(w->session_list_details));
        if (count || w->model->idle_count) {
            w->list = agents_plain(w->page);
            lv_obj_set_size(w->list, 466, 340); lv_obj_set_pos(w->list, 0, 88);
            lv_obj_set_scrollable(w->list, true); lv_obj_set_clickable(w->list, true);
            lv_obj_set_scroll_dir(w->list, LV_DIR_VER);
            lv_obj_set_scrollbar_mode(w->list, LV_SCROLLBAR_MODE_OFF);
            lv_obj_set_scroll_momentum(w->list, true);
            lv_obj_set_style_pad_top(w->list, ORB_KIT_LIST_INSET, 0);
            w->curved = true;
        }
    } else if (!count && !w->model->idle_count) {
        if (w->build_phase == 2)
            agents_status(w, ORB_ICON_TERMINAL, agents_ready(w) ? "No sessions" : agents_connection_status(w),
                          "Start a session on your Mac", true);
        else {
            agents_action(w, "Usage", ORB_SHELL_USAGE, 233, 380, false, false, ORB_KIT_GREY);
            return true;
        }
    } else if (w->build_phase == 2) {
        if (w->build_index < count) {
            unsigned i = indices[w->build_index++];
            const orb_session_t *s = &w->model->sessions[i];
            char detail[128]; agents_session_detail(w, s, detail, sizeof(detail));
            w->session_list_rows[i] = agents_row(w, s->title, detail, s->agent,
                s->agent == ORB_AGENT_DOT ? ORB_SHELL_DOT : ACT_SESSION + i);
            snprintf(w->session_list_names[i], sizeof(w->session_list_names[i]), "%s", s->title);
            snprintf(w->session_list_details[i], sizeof(w->session_list_details[i]), "%s", detail);
            return false;
        }
        while (w->idle && w->build_index - count < w->idle->count) {
            unsigned i = w->build_index++ - count;
            const orb_session_t *s = &w->idle->sessions[i];
            if (!w->model->prefs.sources[s->agent]) continue;
            char detail[100]; snprintf(detail, sizeof(detail), "%s · %s", agents_provider(s->agent), agents_state_text(s->state));
            agents_row(w, s->title, detail, s->agent, ACT_IDLE_SESSION + i);
            return false;
        }
    } else if (w->build_phase == 3) {
        sessions_idle_link(w);
    } else if (w->build_phase == 4) {
        orb_kit_row_config_t usage = {.title = "Usage", .subtitle = "Claude & Codex limits",
            .glyph = ORB_ICON_HOURGLASS, .accent = ORB_KIT_GREY};
        lv_obj_t *row = orb_kit_row_create(w->list, &usage);
        lv_obj_set_user_data(row, (void *)(intptr_t)ORB_SHELL_USAGE);
        lv_obj_add_event_cb(row, agents_clicked, LV_EVENT_CLICKED, w);
    } else if (w->build_phase == 5) {
        lv_obj_set_style_pad_bottom(w->list, 160, 0);
        if (w->building) orb_kit_list_apply_deferred(w->list);
        else orb_kit_list_apply(w->list);
    } else if (w->build_phase == 6) {
        if (ORB_UI_SOFT_EDGES) orb_scroll_edge_follow(w->list, 38, 38);
        orb_kit_scroll_arc_attach(w->list);
        agents_reading_restore(w, w->list, ORB_SHELL_SESSIONS, "sessions");
    } else {
        return orb_round_list_admit_step_now(w->list);
    }
    w->build_phase++;
    return false;
}

void agents_sessions_list(agents_state_t *w)
{
    ORB_ADMISSION_UNIT(w->surface, "agents.sessions_list.sync");
    w->build_phase = 1;
    while (!agents_sessions_step(w)) {}
}

void agents_sessions(agents_state_t *w)
{
    w->build_phase = 0;
    while (!agents_sessions_step(w)) {}
}

static bool stream_prepare(agents_state_t *w)
{
    const orb_session_t *s = agents_selected_session(w);
    if (!s || !w->list || !w->stream_rows[0]) return false;
    orb_kit_rim_text_set(w->heading, s->title, NULL);
    bool in_focus = false;
    for (unsigned i = 0; i < w->model->session_count; i++)
        if (!strcmp(w->model->sessions[i].id, s->id)) in_focus = true;
    bool talk = agents_talk_available(w, s);
    if (w->agent_talk) orb_kit_control_set_enabled(w->agent_talk, talk);
    if (w->agent_caption) lv_obj_set_hidden(w->agent_caption, !talk);
    const orb_agent_stream_t *stream = agents_stream(w, s->id);
    agents_line(w->agent_status, w->agent_status_text, sizeof(w->agent_status_text),
               !in_focus ? "Outside focus" : !w->model->online ? ORB_KIT_OFFLINE_CAPTION :
               !agents_ready(w) ? ORB_KIT_SYNCING_CAPTION : stream && stream->stale ? "Last known" :
               !s->can_message ? ORB_KIT_READ_ONLY_CAPTION : agents_state_text(s->state));
    agents_wait(w, w->agent_status, w->agent_status_text, 1);
    w->stream_bottom = lv_obj_get_scroll_bottom(w->list) < 4;
    w->stream_top = lv_obj_get_scroll_y(w->list);
    uint64_t revision = w->stream_log->revision;
    if (!orb_model_get_stream_log(s->id, w->stream_log)) memset(w->stream_log, 0, sizeof(*w->stream_log));
    if (w->agent_empty) lv_obj_set_hidden(w->agent_empty, w->stream_log->count != 0);
    agents_wait(w, w->agent_empty, agents_ready(w) && !w->stream_log->count ? "Waiting for activity" : "", 3);
    if (revision == w->stream_log->revision) return false;
    w->stream_y = 0; w->stream_width = lv_obj_get_width(w->list);
    return true;
}

static void stream_row(agents_state_t *w, unsigned i)
{
    ORB_ADMISSION_UNIT(w->surface, "agents.session.stream_row");
    const orb_session_t *s = agents_selected_session(w);
    int width = w->stream_width;
    lv_obj_t *r = w->stream_rows[i], *t = w->stream_text[i];
    if (i >= w->stream_log->count) { lv_obj_set_hidden(r, true); return; }
    const orb_stream_row_t *entry = &w->stream_log->rows[i];
    lv_obj_set_hidden(r, false);
    char value[ORB_MODEL_TEXT_MAX + 32];
    bool step = entry->kind == ORB_STREAM_STEP, user = entry->kind == ORB_STREAM_USER;
    snprintf(value, sizeof(value), "%s", entry->text);
    lv_obj_set_hidden(w->stream_icons[i], !step);
    lv_obj_set_width(r, user ? width - 28 : width);
    lv_obj_set_x(r, user ? 18 : 0);
    int icon_gap = step ? agents_step_gap() : 0;
    lv_obj_set_width(t, user ? width - 60 : step ? width - icon_gap : width - 10);
    lv_obj_set_style_bg_opa(r, user ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    /* Review #31: one component binds step rows in both views. */
    if (step) agents_step_bind(w->stream_icons[i], t, w->stream_buffers[i],
        sizeof(w->stream_buffers[i]), s->agent, entry->state, value, width - icon_gap, true);
    else {
        lv_obj_set_style_text_color(t, ORB_KIT_SECONDARY, 0);
        lv_obj_set_style_text_opa(t, ORB_KIT_SECONDARY_OPA, 0);
        orb_text_apply(t, ORB_TEXT_FOOTNOTE2, ORB_TEXT_REGULAR, 0);
        lv_obj_set_height(t, LV_SIZE_CONTENT);
        lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
        agents_set(t, w->stream_buffers[i], sizeof(w->stream_buffers[i]), value);
    }
    lv_obj_update_layout(t);
    int h = lv_obj_get_height(t) + (user ? 20 : 0);
    lv_obj_set_height(r, h); lv_obj_set_y(r, w->stream_y);
    lv_obj_set_pos(t, user ? 16 : icon_gap, user ? 10 : 0);
    w->stream_y += h + (step ? 12 : 14);
}

static void stream_finish(agents_state_t *w)
{
    ORB_ADMISSION_UNIT(w->surface, "agents.session.stream_finish");
    lv_obj_update_layout(w->list);
    if (w->stream_bottom) lv_obj_scroll_to_y(w->list, LV_COORD_MAX, LV_ANIM_OFF);
    else lv_obj_scroll_to_y(w->list, w->stream_top, LV_ANIM_OFF);
}

void agents_stream_update(agents_state_t *w)
{
    if (!stream_prepare(w)) return;
    for (unsigned i = 0; i < ORB_MODEL_STREAM_ROWS; i++) stream_row(w, i);
    stream_finish(w);
}

bool agents_session_step(agents_state_t *w)
{
#if defined(CONFIG_ORB_ADMISSION_PROFILE) && CONFIG_ORB_ADMISSION_PROFILE
    static const char *const units[] = {"agents.session.title", "agents.session.viewport", "agents.session.stream_slots", "agents.session.stream_prepare", "agents.session.stream_rows", "agents.session.mic", "agents.session.caption", "agents.session.finish"};
#endif
    ORB_ADMISSION_UNIT(w->surface, units[LV_MIN(w->build_phase, sizeof(units) / sizeof(*units) - 1)]);

    const orb_session_t *s = agents_selected_session(w);
    if (!s) {
        if (w->build_phase == 0) {
            agents_chrome_clear(w);
            w->heading = agents_title(w, "Sessions", ORB_KIT_SECONDARY);
        } else if (w->build_phase == 1) {
            agents_status(w, ORB_ICON_TERMINAL, "Session unavailable", "Find it in Sessions on your Mac", true);
        } else {
            agents_action(w, "Sessions", ORB_SHELL_SESSIONS, 233, 380, false, false, ORB_KIT_GREY);
            return true;
        }
    } else if (w->build_phase == 0) {
        agents_chrome_clear(w);
        w->heading = agents_title(w, s->title, agents_colour(s->agent));
    } else if (w->build_phase == 1) {
        lv_obj_t *area = agents_prose(w, 140, 118);
        lv_obj_set_pos(area, 60, 140); lv_obj_set_width(area, 346);
        lv_obj_set_scrollbar_mode(area, LV_SCROLLBAR_MODE_OFF);
        memset(w->stream_buffers, 0, sizeof(w->stream_buffers));
        w->build_index = 0;
    } else if (w->build_phase == 2) {
        lv_obj_t *area = w->list;
        /* Two empty slots stay below the six-object board allowance.
         * Keep this finite so a 24-row log never monopolizes admission. */
        unsigned end = LV_MIN(w->build_index + 2, ORB_MODEL_STREAM_ROWS);
        for (unsigned i = w->build_index; i < end; i++) {
            lv_obj_t *r = agents_plain(area); w->stream_rows[i] = r;
            lv_obj_set_style_radius(r, 20, 0); lv_obj_set_style_bg_color(r, ORB_GRAY6, 0);
            lv_obj_t *t = lv_label_create(r); w->stream_text[i] = t;
            lv_obj_set_style_text_opa(t, ORB_KIT_SECONDARY_OPA, 0);
            orb_text_apply(t, ORB_TEXT_FOOTNOTE2, ORB_TEXT_REGULAR, 0);
            lv_label_set_text_static(t, w->stream_buffers[i]);
            lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_set_height(t, LV_SIZE_CONTENT);
            lv_obj_set_event_bubble(r, true); lv_obj_set_event_bubble(t, true);
            w->stream_icons[i] = lv_label_create(r);
            orb_icon_apply(w->stream_icons[i], ORB_TEXT_FOOTNOTE2, ORB_TEXT_EMPHASIZED, 0);
            lv_obj_set_pos(w->stream_icons[i], 0, 0);
            lv_obj_set_hidden(w->stream_icons[i], true);
            lv_obj_set_hidden(r, true);
        }
        w->build_index = end;
        if (end < ORB_MODEL_STREAM_ROWS) return false;
    } else if (w->build_phase == 3) {
        lv_obj_t *area = w->list;
        w->agent_status_text[0] = '\0';
        w->agent_status = agents_text(w, "", ORB_TEXT_FOOTNOTE2, false, 266, 320, 1, true);
        w->agent_empty = lv_label_create(area);
        orb_text_apply(w->agent_empty, ORB_TEXT_BODY, ORB_TEXT_REGULAR, 0);
        lv_label_set_text(w->agent_empty, "Waiting for activity");
        lv_obj_set_width(w->agent_empty, 336);
        lv_obj_set_style_text_color(w->agent_empty, ORB_KIT_SECONDARY, 0);
        lv_obj_set_style_text_opa(w->agent_empty, ORB_KIT_SECONDARY_OPA, 0);
        w->stream_log->revision = UINT64_MAX;
        (void)stream_prepare(w);
        w->build_index = 0;
    } else if (w->build_phase == 4) {
        if (w->build_index < w->stream_log->count) {
            stream_row(w, w->build_index++);
            return false;
        }
        stream_finish(w);
    } else if (w->build_phase == 5) {
        w->agent_talk = agents_action(w, ORB_ICON_MIC, ACT_REPLY, 233, AGENTS_TALK_Y, false, true, ORB_KIT_GREY);
        if (!agents_talk_available(w, s)) orb_kit_control_set_enabled(w->agent_talk, false);
    } else if (w->build_phase == 6) {
        bool talk = agents_talk_available(w, s);
        /* Review #6/#31: the same talk pair as the Agents glance. */
        w->agent_caption = orb_kit_rim_caption_create(w->page, "Hold BOOT to talk");
        lv_obj_set_hidden(w->agent_caption, !talk);
    } else {
        /* The covered tree has crossed refreshes while its labels were empty.
         * Refit the completed reader at the restored resting anchor (HIG §4). */
        orb_kit_reader_snap(w->list);
        orb_kit_scroll_arc_attach(w->list);
        agents_reading_restore(w, w->list, ORB_SHELL_SESSION, s->id);
        return true;
    }
    w->build_phase++;
    return false;
}

void agents_session(agents_state_t *w)
{
    ORB_ADMISSION_UNIT(w->surface, "agents.session.sync");
    w->build_phase = 0;
    while (!agents_session_step(w)) {}
}

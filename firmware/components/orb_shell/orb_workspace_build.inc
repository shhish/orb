static bool render_geometry(orb_workspace_t *w, int previous_scroll, bool control_open)
{
    bool staged = orb_build_active() && orb_workspace_page_sliced(w->surface, false);
    /* Construction, geometry and binding have separate callback slots: a
     * zero-object layout/raster tail is still foreground work on the S3. */
    if (orb_build_active() && !w->render_phase && (staged || !orb_build_more(18000, 24))) {
        w->render_phase = 1;
        w->rebuilding = false;
        return false;
    }
    if (!staged || w->render_phase == 1) {
        ORB_ADMISSION_UNIT(w->open.surface, "screen.finalize");
        if (orb_build_active()) orb_build_cost(ORB_BUILD_LAYOUT);
        if ((w->opening || control_open) && w->content && w->surface != ORB_SHELL_FACE && w->surface != ORB_SHELL_OFFLINE) {
            orb_workspace_page_body(w->page, w->content, w->heading, w->launch_disc);
        }
        if (w->list && (previous_scroll || w->restore_place)) {
            lv_obj_scroll_to_y(w->list, w->restore_place ? w->restore_scroll : previous_scroll, LV_ANIM_OFF);
            orb_round_list_update(w->list);
        }
        w->restore_place = false;
        /* Reapply contrast to newly built content without changing shared styles. */
        if (w->new_card_at && lv_tick_get()-w->new_card_at < 2000 && !w->notification &&
            w->surface != ORB_SHELL_CARD && w->surface != ORB_SHELL_NOTIFICATIONS &&
            w->surface != ORB_SHELL_FACE && w->surface != ORB_SHELL_OFFLINE) {
            w->notification = agents_arrival(w); /* Review #8: labelled, replaces the bare hand. */
            if (w->notification_sound_pending) {
                orb_sound_play(ORB_SOUND_NOTIFICATION); w->notification_sound_pending = false;
            }
            delight_wake(w); /* The transient did not exist when its arrival was recorded. */
        }
        if (staged) { w->render_phase = 2; w->rebuilding = false; return false; }
    }
    if (!staged || w->render_phase == 2) {
        if (orb_build_active()) orb_build_cost(ORB_BUILD_LAYOUT);
        orb_workspace_page_layout(w->root, w->page, w->list, w->heading, w->notification,
            w->contrast, orb_settings_host_surface(w->surface));
        if (staged) { w->render_phase = 3; w->rebuilding = false; return false; }
    }
    w->rebuilding = false;
    return true;
}

static bool render_compose(orb_workspace_t *w, int previous_scroll, bool control_open)
{
    ORB_ADMISSION_UNIT(w->open.surface, "screen.compose");
    bool complete = true;
    if (w->surface == ORB_SHELL_STACK)
        w->page_index = LV_MIN(w->page_index, LV_MAX(1u, stack_count(w)) - 1);
    if (!w->render_phase) switch (w->surface) {
    case ORB_SHELL_FACE:
    case ORB_SHELL_OFFLINE: if (!w->opening || orb_build_active()) complete = face(w); break;
    case ORB_SHELL_APPS: complete = apps(w); break;
    case ORB_SHELL_AGENTS: complete = agents_adapter(w); break;
    case ORB_SHELL_SESSIONS: complete = agents_adapter(w); break;
    case ORB_SHELL_USAGE: complete = agents_adapter(w); break;
    case ORB_SHELL_IDLE_SESSIONS: complete = agents_adapter(w); break;
    case ORB_SHELL_SESSION_SETTINGS: settings_adapter(w); break;
    case ORB_SHELL_UNITS: settings_adapter(w); break;
    case ORB_SHELL_TEMPERATURE: settings_adapter(w); break;
    case ORB_SHELL_DOT: complete = agents_adapter(w); break;
    case ORB_SHELL_SESSION: complete = agents_adapter(w); break;
    case ORB_SHELL_STACK: complete = stack_page(w); break;
    case ORB_SHELL_CARD: card(w); break;
    case ORB_SHELL_HOME: complete = home_page(w); if (!w->content) w->launch_pending = false; break;
    case ORB_SHELL_NOTIFICATIONS: notifications(w); break;
    case ORB_SHELL_NOTIFICATION_DETAIL: notifications(w); break;
    case ORB_SHELL_CHARGING: charging(w); break;
    case ORB_SHELL_COMPASS: nav_compass_show(w); break;
    case ORB_SHELL_SETTINGS: settings_adapter(w); break;
    case ORB_SHELL_CONTROL_CENTER: complete = control_center(w); break;
    case ORB_SHELL_DISPLAY: settings_adapter(w); break;
    case ORB_SHELL_ACCESSIBILITY: settings_adapter(w); break;
    case ORB_SHELL_SOUND: settings_adapter(w); break;
    case ORB_SHELL_BATTERY: case ORB_SHELL_WEATHER: settings_adapter(w); break;
    case ORB_SHELL_ONBOARDING: complete = system_view(w); break;
    case ORB_SHELL_ABOUT: settings_adapter(w); break;
    case ORB_SHELL_VOICE: voice_adapter(w); break;
    case ORB_SHELL_PLAY:
    case ORB_SHELL_TIME: complete = play(w); break;
    case ORB_SHELL_UPDATES: complete = system_view(w); break;
    }
    if (orb_build_deferred()) { w->rebuilding = false; return false; }
    if (!complete) { w->rebuilding = false; return false; }
    return render_geometry(w, previous_scroll, control_open);
}

static bool render_now_busy(orb_workspace_t *w)
{
    bool navigation = !w->nav_building && (w->nav_pending || w->nav_presenting || w->nav.touch.down || w->nav.rotary.flinging);
    if (w->state_transition || w->opening || w->navigation_pending || (!navigation &&
        !orb_workspace_page_interacting(w->list, workspace_level(w), w->shown, w->nav.touch.down || w->nav.rotary.flinging))) return false;
    w->render_retry = true; lv_timer_resume(w->admit_timer); return true;
}

static void render_receipt(orb_workspace_t *w, int64_t started, bool control_open, bool complete)
{
    if (w->opening) {
        uint64_t elapsed = open_now() - started;
        w->open.object_us += elapsed;
        w->open.max_slice_us = LV_MAX(w->open.max_slice_us, elapsed);
        w->open.build_slices++;
        if (!complete) return;
        w->opening = false;
        w->open.content_ready = true;
        nav_preview_stop(w);
        if (w->preview) { lv_obj_delete(w->preview); w->preview = NULL; }
        open_settled(w);
    } else if (complete) {
        w->navigation_pending = false;
        if (control_open) {
            uint64_t elapsed = open_now() - started;
            w->open.object_us += elapsed;
            w->open.max_slice_us = elapsed;
            w->open.build_slices++;
            w->open.content_ready = true;
            lv_obj_t *feedback = w->heading;
            if (feedback) lv_obj_get_coords(feedback, &w->open.feedback_area);
            animate_page(w);
        }
    }
}

static void render_now_slice(orb_workspace_t *w, const char *caller, unsigned line)
{
    if (!w || w->rebuilding || orb_voice_flow_held(w->voice_flow)) return;
    WORKSPACE_ADMISSION("workspace.render");
    LV_REFR_PROFILE_RENDER(w->root, w->surface, caller, line);
    if (render_now_busy(w)) return;
    if (!w->shown) {
        if (workspace_page_delete(w)) w->page = NULL;
        return;
    }
    if (!w->render_started && (!w->opening || !w->scaffolded) && !settings_prepare(w, w->surface, false)) {
        w->navigation_pending = false;
        return;
    }
    if (!w->navigation_pending && !w->opening && !w->nav_building && !w->render_started &&
        w->surface == ORB_SHELL_HOME && orb_home_host_refresh_active(w->home_host,
            orb_system_home_hour(w->status.clock_time), w->contrast)) return;
    if (orb_build_active() && !w->render_started && orb_settings_host_surface(w->surface) && !orb_build_more(18000, 24)) {
        w->render_retry = true; lv_timer_resume(w->admit_timer); return;
    }
    int64_t started = open_now();
    if (w->opening && !w->scaffolded && w->surface != ORB_SHELL_APPS && orb_build_active() &&
        orb_workspace_page_sliced(w->surface, w->nav_building || w->nav_applying)) {
        if (!workspace_page_replace(w)) return;
        w->scaffolded = true;
        w->first_presented = false;
        w->render_started = true;
        lv_obj_invalidate(w->root);
        return;
    }
    if (w->opening && !w->scaffolded) {
        open_scaffold(w);
        uint64_t elapsed = open_now() - started;
        w->open.object_us += elapsed;
        w->open.max_slice_us = LV_MAX(w->open.max_slice_us, elapsed);
        w->open.build_slices++;
        return;
    }
    if (w->opening && !w->first_presented) return;
    play_sync_selection(w);
    w->rebuilding = true;
    if (w->compass && !w->render_started) {
        lv_obj_delete(w->compass); w->compass = NULL;
    }
    bool control_open = !OPEN_FIXES && w->open.active && !w->open.content_ready;
    int previous_scroll = w->list && !w->navigation_pending && !w->opening ? lv_obj_get_scroll_y(w->list) : 0;
    if (!w->opening && !w->render_started) {
        w->render_scroll = previous_scroll;
        if (!workspace_page_replace(w)) { w->rebuilding = false; return; }
        if (control_open && w->surface != ORB_SHELL_FACE) {
            w->content = orb_place_layer_create(w->page);
            lv_obj_set_size(w->content, 466, 466);
        }
        if (!w->nav_benchmark && !w->fixture && (w->nav_building || w->surface == ORB_SHELL_APPS ||
            (w->surface == ORB_SHELL_HOME && !orb_app_host_current(w->home_host)))) {
            w->rebuilding = false;
            w->render_started = w->render_retry = true;
            lv_timer_resume(w->admit_timer);
            return;
        }
    }
    bool complete = render_compose(w, w->render_started ? w->render_scroll : previous_scroll, control_open);
    if (!complete) {
        w->render_started = true;
        render_receipt(w, started, control_open, false);
        lv_timer_resume(w->admit_timer);
        return;
    }
    bool staged = orb_build_active() && orb_workspace_page_sliced(w->surface, false);
    ORB_ADMISSION_UNIT(w->open.surface, "screen.bind");
    if (!staged || w->render_phase == 3) {
        if (w->opening) orb_glass_open_subtree(w->page);
        if (w->opening) orb_workspace_page_feedback(w->page, w->heading, &w->open.feedback_area);
        if (staged) { w->render_phase = 4; w->render_started = true; render_receipt(w, started, control_open, false); return; }
    }
    if (staged && w->render_phase == 4) {
        /* Native scroll extents depend on visible layout. Keep the complete
         * source above the complete candidate for a refresh before binding. */
        if (w->build_source) {
            lv_obj_set_hidden(w->page, false);
            lv_obj_move_foreground(w->build_source);
        }
        w->render_phase = 5; w->render_started = true; render_receipt(w, started, control_open, false); return;
    }
    if (!staged || w->render_phase == 5) {
        if (orb_build_active()) orb_build_cost(ORB_BUILD_BIND);
        if (w->nav_timer && !w->fixture) nav_bind_rotary(w);
        if (staged) { w->render_phase = 6; w->render_started = true; render_receipt(w, started, control_open, false); return; }
    }
    w->render_started = false; w->render_phase = 0;
    if (!w->nav_building && orb_workspace_page_sliced(w->surface, false)) {
        if (w->surface == ORB_SHELL_APPS) orb_kit_arrival_complete(w->page, false);
        orb_workspace_page_reveal(w->page, false);
        orb_kit_breathe_resume(w->page);
    }
    if (w->build_source) {
        if (workspace_page_dispose(w, w->build_source)) w->build_source = NULL;
    }
    if (w->opening && w->surface != ORB_SHELL_APPS && orb_build_active() &&
        orb_workspace_page_sliced(w->surface, w->nav_building || w->nav_applying)) animate_page(w);
    if (w->nav_timer && !w->fixture) lv_timer_resume(w->nav_timer);
    render_receipt(w, started, control_open, true);
    /* Deferred Back/model rebuilds can create controls after the fence was consumed.
     * Delight §6: restore final ink without replay or a staged hidden pose. */
    if (!w->opening && !w->open.active && !w->nav_applying && !w->nav_presenting && !w->nav_pending && !orb_settings_host_arrive_local(w->settings))
        orb_kit_arrival_complete(w->page, false);
}

static void render_now_impl(orb_workspace_t *w, const char *caller, unsigned line)
{
    bool sliced = w && !w->fixture && !w->nav_benchmark;
    if (sliced) orb_build_slice_begin();
    workspace_projection_t projection = orb_workspace_build_projection(&w->build_snapshots,
        &w->snapshots, &w->model, &w->home, sliced);
    render_now_slice(w, caller, line);
    orb_workspace_build_projection_end(&w->build_snapshots, &w->model, &w->home,
        projection, !w->render_started && !w->render_retry);
    if (sliced) orb_build_end();
}

bool orb_workspace_admission_pending(const orb_workspace_t *w)
{
    return w && w->shown && (w->values_pending || w->values_queued || w->render_pending || w->render_started || w->render_retry || w->nav_pending ||
        orb_agents_host_build_pending(w->agents_host) || !orb_settings_host_ready(w->settings, w->surface) ||
        orb_app_time_admitting(time_screen(w)));
}

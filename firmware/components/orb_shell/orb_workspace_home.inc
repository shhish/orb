static bool home_page(orb_workspace_t *w)
{
    if (w->heading && !w->render_started && !orb_home_host_retained(w->home_host)) { lv_obj_delete(w->heading); w->heading = NULL; }
    orb_home_host_present(&w->home_host, w->fixture, &(orb_home_host_shell_t){
        .transition = home_transition, .nav = &w->nav, .input = &w->nav_input, .context = w}, w->page,
        &(orb_app_home_model_t){.hour = orb_system_home_hour(w->status.clock_time), .contrast = w->contrast,
            .system_navigation = !w->fixture, .deferred = !w->fixture, .fixture = w->fixture ? w->home : NULL}, &w->home_fresh_entry, &w->stack_scenes);
    if (!orb_home_host_build_ready(w->home_host)) return false;
    return w->nav_pending || w->nav_applying || w->nav_benchmark || orb_home_host_present_step(w->home_host, w->page, &w->content, &w->preview, &w->launch_disc, &w->heading, w->compositor);
}


/* A settled non-Home surface offers a background construction window. A contact retires
 * the borrow without deleting work; a foreground open resumes those slices. */
static void home_prewarm_stop(orb_workspace_t *w)
{
    if (!w) return;
    if (w->home_prewarm_timer) lv_timer_pause(w->home_prewarm_timer);
    if (!w->home_prewarming) return;
    orb_home_host_return(w->home_host);
    w->home_prewarming = false;
}

static bool home_prewarm_allowed(orb_workspace_t *w)
{
    return w->shown && w->display_active && !w->always_on && !w->fixture &&
        w->surface != ORB_SHELL_HOME && !w->covered && !w->opening && !w->open.active && !w->render_pending &&
        !w->render_retry && !w->render_started && !structure_busy(w);
}

/* Existing route/power/input/model events arm one idle deadline, not a
 * permanent 60 Hz battery wake. Refusal stays paused until another event. */
static void home_prewarm_schedule(orb_workspace_t *w)
{
    if (w && w->home_prewarm_timer && !orb_home_host_prewarm_schedule(w->home_host,
        w->home_prewarm_timer, w->display, w->home_prewarming, home_prewarm_allowed(w))) home_prewarm_stop(w);
}

static void home_prewarm_tick(lv_timer_t *timer)
{
    orb_workspace_t *w = lv_timer_get_user_data(timer);
    lv_timer_pause(timer);
    if (!home_prewarm_allowed(w)) { home_prewarm_stop(w); return; }
    orb_home_host_prewarm(&w->home_host, w->root, &(orb_home_host_shell_t){
        .transition = home_transition, .nav = &w->nav, .input = &w->nav_input, .context = w},
        &(orb_app_home_model_t){.hour = orb_system_home_hour(w->status.clock_time),
            .contrast = w->contrast, .system_navigation = true, .deferred = true}, &w->home_prewarming);
    if (w->home_prewarming) { lv_timer_set_period(timer, 16); lv_timer_resume(timer); }
    else if (lv_display_get_inactive_time(w->display) < 1000) home_prewarm_schedule(w);
}

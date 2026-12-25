/* Both real public direct opens (the board bench path) and button navigation. */
static void agents_live_admission(orb_workspace_t *w, lv_display_t *display)
{
    static const struct { const char *name; orb_shell_surface_t surface; } routes[] = {
        {"Agents", ORB_SHELL_AGENTS}, {"Sessions", ORB_SHELL_SESSIONS},
        {"Session", ORB_SHELL_SESSION}, {"Dot", ORB_SHELL_DOT}, {"Card", ORB_SHELL_CARD},
    };
    for (unsigned direct = 0; direct < 2; direct++) for (unsigned run = 0; run < 3; run++)
        for (unsigned route = 0; route < 5; route++) {
            orb_workspace_navigate(w, ORB_SHELL_FACE); advance(display, 1600);
            orb_workspace_navigate(w, ORB_SHELL_APPS); advance(display, 1600);
            snprintf(w->session, sizeof(w->session), "live-session-0");
            snprintf(w->card, sizeof(w->card), "live-approval");
            nav_capture_stop(w); orb_nav_compositor_invalidate(w->compositor, 1);
            double begin = wall_ms();
            if (direct) orb_workspace_navigate(w, routes[route].surface);
            else if (!nav_button(w, routes[route].surface, false)) exit(1);
            double maximum = wall_ms() - begin, total = maximum, refresh_maximum = 0;
            unsigned slices = 0;
            if (direct) {
                lv_async_call_cancel(render_async, w);
                begin = wall_ms(); render_async(w);
                double elapsed = wall_ms() - begin;
                maximum = fmax(maximum, elapsed); total += elapsed; slices++;
            } else lv_async_call_cancel(nav_prepare_async, w);
            while ((direct ? !w->open.content_ready : w->nav_pending) && slices < 120) {
                begin = wall_ms();
                if (direct) admit_tick(w->admit_timer); else nav_prepare_async(w);
                double elapsed = wall_ms() - begin;
                maximum = fmax(maximum, elapsed); total += elapsed; slices++;
                lv_timer_pause(w->nav_timer); lv_timer_pause(w->admit_timer);
                begin = wall_ms();
                s_now += 16; lv_timer_handler(); lv_refr_now(display);
                refresh_maximum = fmax(refresh_maximum, wall_ms() - begin);
                lv_timer_pause(w->admit_timer);
            }
            bool complete = direct ? w->open.content_ready : !w->nav_pending;
            printf("live_admission route=%s origin=%s run=%u max_slice_ms=%.3f cpu_ms=%.3f max_refresh_ms=%.3f slices=%u build_slices=%u complete=%d\n",
                routes[route].name, direct ? "direct" : "button", run, maximum, total,
                refresh_maximum, slices, w->open.build_slices, complete);
            if (!complete) exit(1);
#ifdef ORB_REQUIRE_DIRECT_SLICES
            if (direct && route < 4 && w->open.build_slices <= 2) {
                fprintf(stderr, "direct admission bypassed the sliced constructor: %s\n", routes[route].name);
                exit(1);
            }
#endif
            lv_timer_resume(w->nav_timer); lv_timer_resume(w->admit_timer); advance(display, 1600);
        }
#ifdef ORB_REQUIRE_DIRECT_SLICES
    for (unsigned partial = 1; partial <= 4; partial++) {
        orb_workspace_navigate(w, ORB_SHELL_APPS); advance(display, 1600);
        orb_workspace_navigate(w, ORB_SHELL_AGENTS);
        lv_async_call_cancel(render_async, w); render_async(w);
        for (unsigned step = 0; step < partial; step++) {
            s_now += 16; lv_refr_now(display);
            admit_tick(w->admit_timer);
        }
        if (!w->opening || !orb_agents_host_build_pending(w->agents_host)) exit(1);
        /* Cancel the covered tree during shell/left-ink/right-ink/content work. */
        orb_workspace_navigate(w, ORB_SHELL_FACE); advance(display, 1600);
        nav_capture_stop(w);
        if (w->surface != ORB_SHELL_FACE || w->open.active || w->render_started ||
            orb_agents_host_build_pending(w->agents_host)) exit(1);
    }
    puts("direct admission: partial constructor and title cancellation passed");
#endif

}

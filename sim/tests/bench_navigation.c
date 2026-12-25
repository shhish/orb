/* Wall-clock host evidence for the production capture/open callbacks. */
#ifndef ORB_B1_WORKSPACE_SOURCE
#define ORB_B1_WORKSPACE_SOURCE "../../firmware/components/orb_shell/orb_workspace.c"
#endif
#include ORB_B1_WORKSPACE_SOURCE
#include "sim_display.h"
#include "home_scale_fixture.h"
#include "agents_live_fixture.h"
#include <time.h>
#include "navigation_prefix_reference.h"

static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static double wall_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000.0 + now.tv_nsec / 1e6;
}
static void advance(lv_display_t *display, unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) { s_now += 20; lv_timer_handler(); }
    lv_refr_now(display);
}
static void back_latency(orb_workspace_t *w, lv_display_t *display)
{
    static uint8_t before[466 * 466 * 3], after[sizeof(before)];
    for (unsigned run = 0; run < 5; run++) {
        orb_workspace_navigate(w, ORB_SHELL_FACE); advance(display, 1600);
        orb_workspace_navigate(w, ORB_SHELL_APPS); advance(display, 1600);
        orb_workspace_navigate(w, ORB_SHELL_PLAY); advance(display, 1600);
        nav_capture_stop(w);
        sim_display_rgb(before);
        orb_nav_compositor_stats_t stats;
        orb_nav_compositor_stats(w->compositor, &stats);
        uint32_t captures = stats.captures;
        double begin = wall_ms();
        back(w);
        double input = wall_ms() - begin, prepare = 0;
        unsigned frame = 0;
        do {
            s_now += 16;
            begin = wall_ms();
            lv_async_call_cancel(nav_prepare_async, w);
            nav_prepare_async(w);
            prepare = fmax(prepare, wall_ms() - begin);
            lv_timer_handler(); lv_refr_now(display);
            sim_display_rgb(after); frame++;
        } while (!memcmp(before, after, sizeof(before)) && frame < 10);
        orb_nav_compositor_stats(w->compositor, &stats);
        double prefix_begin = wall_ms();
        float reference = reference_reverse_prefix(w->compositor);
        double reference_ms = wall_ms() - prefix_begin;
        prefix_begin = wall_ms();
        float prefix = orb_nav_compositor_reverse_iris_round_start(w->compositor);
        double prefix_ms = wall_ms() - prefix_begin;
        if (prefix != reference) exit(1);
        printf("reverse_prefix run=%u reference_ms=%.3f optimized_ms=%.3f identical=%d\n",
            run, reference_ms, prefix_ms, prefix == reference);
        printf("back_latency run=%u ticks=%u ms=%u input_ms=%.3f max_prepare_ms=%.3f captures_before_motion=%u reverse=%d\n",
            run, frame, frame * 16, input, prepare, stats.captures - captures, w->nav_reverse);
        if (frame != 1 || !memcmp(before, after, sizeof(before))) exit(1);
        advance(display, 1600);
    }
}

static void first_changed_frames(orb_workspace_t *w, lv_display_t *display)
{
    static uint8_t before[466 * 466 * 3], after[sizeof(before)];
    static const struct { const char *name; orb_shell_surface_t source, target; bool back; } routes[] = {
        {"Apps-Agents", ORB_SHELL_APPS, ORB_SHELL_AGENTS, false},
        {"Apps-Play", ORB_SHELL_APPS, ORB_SHELL_PLAY, false},
        {"Face-Apps", ORB_SHELL_FACE, ORB_SHELL_APPS, false},
        {"Back", ORB_SHELL_PLAY, ORB_SHELL_APPS, true},
    };
    for (unsigned i = 0; i < sizeof(routes) / sizeof(*routes); i++) {
        orb_workspace_navigate(w, ORB_SHELL_APPS); advance(display, 1600);
        orb_workspace_navigate(w, routes[i].source); advance(display, 1600);
        sim_display_rgb(before);
        bool started = nav_button(w, routes[i].target, routes[i].back);
        if (!started) { fprintf(stderr, "first motion did not start: %s\n", routes[i].name); exit(1); }
        unsigned frame = 0;
        do {
            s_now += 16; lv_timer_handler(); lv_refr_now(display);
            sim_display_rgb(after); frame++;
        } while (!memcmp(before, after, sizeof(before)) && frame < 188);
        printf("first_changed_frame route=%s frame=%u ms=%u\n", routes[i].name, frame, frame * 16);
        /* C6 holds cold sources while admission prepares a complete target.
         * The all-surface test checks the work and source on every such frame;
         * this probe still requires bounded eventual transition motion. */
        if (frame >= 188 || !memcmp(before, after, sizeof(before))) exit(1);
        advance(display, 1600);
    }
}

static void agents_admission(orb_workspace_t *w, lv_display_t *display)
{
    static const struct { const char *name; orb_shell_surface_t surface; } routes[] = {
        {"Agents", ORB_SHELL_AGENTS}, {"Sessions", ORB_SHELL_SESSIONS},
        {"Session", ORB_SHELL_SESSION}, {"Dot", ORB_SHELL_DOT},
    };
    for (unsigned run = 0; run < 5; run++) for (unsigned route = 0; route < 4; route++) {
        orb_workspace_navigate(w, ORB_SHELL_FACE); advance(display, 1600);
        orb_workspace_navigate(w, ORB_SHELL_APPS); advance(display, 1600);
        snprintf(w->session, sizeof(w->session), "%s", w->model->sessions[0].id);
        nav_capture_stop(w);
        orb_nav_compositor_invalidate(w->compositor, 1);
        if (!nav_button(w, routes[route].surface, false)) exit(1);
        lv_async_call_cancel(nav_prepare_async, w);
        unsigned slices = 0;
        double maximum = 0, object_maximum = 0;
        while (w->nav_pending && slices < 100) {
            uint32_t objects = w->open.build_slices;
            double begin = wall_ms();
            nav_prepare_async(w);
            double elapsed = wall_ms() - begin;
            maximum = fmax(maximum, elapsed);
            if (w->open.build_slices != objects) object_maximum = fmax(object_maximum, elapsed);
            printf("admission_slice route=%s run=%u slice=%u phase=%u build=%u us=%.1f\n",
                routes[route].name, run, slices, w->nav_phase, w->open.build_slices, elapsed * 1000);
            slices++;
            lv_timer_pause(w->nav_timer); lv_timer_pause(w->admit_timer);
            s_now += 16; lv_timer_handler(); lv_refr_now(display);
        }
        printf("agents_admission route=%s run=%u max_slice_ms=%.3f max_object_ms=%.3f slices=%u build_slices=%u complete=%d\n",
            routes[route].name, run, maximum, object_maximum, slices, w->open.build_slices, !w->nav_pending);
        if (w->nav_pending || (route == 0 && w->open.build_slices < 2)) exit(1);
        /* Resume the production spring to exercise arrival and plane swap. */
        lv_timer_resume(w->nav_timer); advance(display, 1600);
    }
}

#include "bench_agents_live.inc"

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_apps_init(ORB_APP_NEEDS_IMU); orb_model_init(); orb_home_init();
    orb_model_load_demo(); orb_home_load_demo();
    if (argc == 2 && !strcmp(argv[1], "--home-scale")) {
        home_scale_publish();
        puts("admission_fixture source=70/9/12 projected=54/7/9");
    }
    if (argc == 2 && !strcmp(argv[1], "--agents-live")) agents_live_publish(8);
    orb_model_set_connection(true, true);
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL);
    orb_workspace_show(w, true);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .brightness = 70, .battery_pct = 80};
    snprintf(status.clock_time, sizeof(status.clock_time), "10:09");
    orb_workspace_update(w, &status); advance(display, 1200);
    if (argc == 2 && !strcmp(argv[1], "--agents-live")) {
        agents_live_admission(w, display);
        orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--agents-admission")) {
        agents_admission(w, display);
        orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--back-latency")) {
        back_latency(w, display);
        orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--first-motion")) {
        first_changed_frames(w, display);
        orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
        return 0;
    }
    for (unsigned i = 0; i < 5; i++) {
        orb_nav_compositor_invalidate_all(w->compositor);
        double begin = wall_ms();
        bool ok = nav_capture(w, ORB_SHELL_AGENTS, 1);
        printf("capture_agents run=%u ok=%d total_ms=%.3f\n", i, ok, wall_ms() - begin);
    }
#ifndef ORB_B1_BASELINE
    for (unsigned i = 0; i < 5; i++) {
        nav_capture_stop(w);
        orb_nav_compositor_invalidate_all(w->compositor);
        double begin = wall_ms();
        nav_capture_warm_begin(w, ORB_SHELL_AGENTS, 1);
        double prepare = wall_ms() - begin, total = prepare, maximum = 0;
        unsigned slices = 0;
        while (w->nav_warm.job) {
            begin = wall_ms();
            nav_capture_warm_step(w);
            double elapsed = wall_ms() - begin;
            total += elapsed; maximum = fmax(maximum, elapsed); slices++;
            lv_refr_now(display);
        }
        printf("warm_agents run=%u prepare_ms=%.3f max_band_ms=%.3f slices=%u cpu_ms=%.3f\n",
            i, prepare, maximum, slices, total);
    }
#endif
    orb_workspace_navigate(w, ORB_SHELL_APPS);
    lv_timer_handler(); lv_refr_now(display);
    double begin = wall_ms(); open_tick(w->open_timer);
    printf("open_tick_apps total_ms=%.3f\n", wall_ms() - begin);
    advance(display, 1600);
    static const struct { const char *name; orb_shell_surface_t surface; } routes[] = {
        {"Apps", ORB_SHELL_APPS}, {"Play", ORB_SHELL_PLAY}, {"Agents", ORB_SHELL_AGENTS},
        {"Settings", ORB_SHELL_SETTINGS}, {"Home", ORB_SHELL_HOME}, {"Time", ORB_SHELL_TIME},
    };
    for (unsigned route = 0; route < sizeof(routes) / sizeof(*routes); route++) {
        orb_workspace_navigate(w, ORB_SHELL_FACE); advance(display, 1600);
        nav_capture_stop(w); orb_nav_compositor_invalidate_all(w->compositor);
        begin = wall_ms();
        if (!nav_start(w, routes[route].surface, ORB_NAV_TRANSITION_SLIDE,
            ORB_NAV_DIRECTION_LEFT, false, NULL, false)) return 1;
        double input_ms = wall_ms() - begin;
        lv_async_call_cancel(nav_prepare_async, w);
        unsigned slices = 0;
        double maximum = 0, total = 0, refresh_maximum = 0;
        while (w->nav_pending && slices < 200) {
            begin = wall_ms(); nav_prepare_async(w);
            double elapsed = wall_ms() - begin;
            total += elapsed; maximum = fmax(maximum, elapsed); slices++;
            /* Pause only the job's dispatchers: real refreshes and B2's
             * worker still run between explicitly measured opportunities. */
            lv_timer_pause(w->nav_timer);
#ifndef ORB_B1_BASELINE
            lv_timer_pause(w->admit_timer);
#endif
            double refresh_started = wall_ms();
            s_now += 16; lv_timer_handler(); lv_refr_now(display);
            refresh_maximum = fmax(refresh_maximum, wall_ms() - refresh_started);
        }
        printf("cold_%s input_ms=%.3f max_slice_ms=%.3f slices=%u max_refresh_ms=%.3f cpu_ms=%.3f complete=%d\n",
            routes[route].name, input_ms, maximum, slices, refresh_maximum, total + input_ms, !w->nav_pending);
        nav_cancel(w); advance(display, 1600);
    }
    first_changed_frames(w, display);
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
    return 0;
}

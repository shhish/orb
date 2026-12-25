/* Real Home/nav timer repro; virtual time controls delivery, CLOCK_MONOTONIC
 * measures host work. --baseline reports the original defect without a gate. */
#ifndef ORB_WARM_WORKSPACE
#define ORB_WARM_WORKSPACE "../../firmware/components/orb_shell/orb_workspace.c"
#endif
#include ORB_WARM_WORKSPACE
#include "sim_display.h"
#include <assert.h>
#include <time.h>

static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static uint64_t micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
static void advance(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) { s_now += 20; lv_timer_handler(); }
}
static unsigned captures(orb_workspace_t *w)
{
    orb_nav_compositor_stats_t stats;
    orb_nav_compositor_stats(w->compositor, &stats);
    return stats.captures;
}
int main(int argc, char **argv)
{
    bool baseline = argc > 1 && !strcmp(argv[1], "--baseline");
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); assert(display);
    orb_ui_init(NULL); orb_apps_init(ORB_APP_NEEDS_IMU);
    assert(orb_model_init() && orb_home_init());
    orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w);
    orb_workspace_show(w, true);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .brightness = 70, .battery_pct = 80, .clock_time = "10:09", .clock_date = "Friday, November 6"};
    orb_workspace_update(w, &status); advance(2000);
    orb_workspace_navigate(w, ORB_SHELL_HOME); advance(2000);
    assert(w->surface == ORB_SHELL_HOME);
    /* Pause ordinary timers so each measured callback is precisely nav_tick,
     * including construction, bands, cleanup and source-key validation. */
    for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) lv_timer_pause(t);
    for (unsigned i = 0; i < 200; i++) { s_now += 20; nav_tick(w->nav_timer); }
    uint64_t worst = 0;
    unsigned before = captures(w), face_starts = 0;
    for (unsigned phase = 0; phase < 3; phase++) {
        before = captures(w); face_starts = 0; worst = 0;
        orb_nav_compositor_stats_t counters_before, counters_after;
        orb_nav_compositor_stats(w->compositor, &counters_before);
        if (phase == 2) snprintf(status.clock_time, sizeof(status.clock_time), "10:10");
        for (unsigned ms = 0; ms < 60000; ms += 10) {
            s_now += 10;
            if (!(ms % 1000)) {
                status.rssi = -40 - (ms / 1000) % 12;
                status.battery_detail.battery_mv = 3900 + (ms / 1000) % 10;
                status.battery_detail.charge_current_ma = (ms / 1000) % 5;
                orb_workspace_update(w, &status);
            }
            if (phase && !(ms % 250)) {
                /* Real service publication and the production Home poll path;
                 * idle metadata changes its wire revision, not Face pixels. */
                uint32_t hidden[3] = {0};
                assert(orb_model_set_summary(1 + phase * 240 + ms / 250, hidden));
                orb_workspace_poll(w);
            }
            bool running = w->nav_warm.job != NULL;
            uint64_t start = micros(); nav_tick(w->nav_timer);
            uint64_t elapsed = micros() - start;
            if (elapsed > worst) worst = elapsed;
            if (!running && w->nav_warm.job && w->nav_warm.surface == ORB_SHELL_FACE) face_starts++;
        }
        unsigned jitter = captures(w) - before;
        printf("WARM_CHURN baseline=%d phase=%u seconds=60 status_hz=1 model_hz=%u captures=%u face_starts=%u worst_nav_tick_us=%llu\n",
            baseline, phase, phase ? 4 : 0, jitter, face_starts, (unsigned long long)worst);
        orb_nav_compositor_stats(w->compositor, &counters_after);
        if (!baseline) printf("WARM_REASONS phase=%u face_key_changed=%u face_structural=%u face_first_fill=%u\n", phase,
            counters_after.warm_captures[ORB_SHELL_FACE][ORB_NAV_WARM_KEY_CHANGED] - counters_before.warm_captures[ORB_SHELL_FACE][ORB_NAV_WARM_KEY_CHANGED],
            counters_after.warm_captures[ORB_SHELL_FACE][ORB_NAV_WARM_STRUCTURAL] - counters_before.warm_captures[ORB_SHELL_FACE][ORB_NAV_WARM_STRUCTURAL],
            counters_after.warm_captures[ORB_SHELL_FACE][ORB_NAV_WARM_FIRST_FILL] - counters_before.warm_captures[ORB_SHELL_FACE][ORB_NAV_WARM_FIRST_FILL]);
        fflush(stdout);
        if (!baseline) { assert(jitter == (phase == 2)); assert(face_starts == (phase == 2)); assert(worst < 8000); }
    }
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
    return 0;
}

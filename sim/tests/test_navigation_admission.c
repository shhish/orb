/* Exercise production warm capture ownership across actual refreshes, input
 * cancellation and model generations; no host timing threshold claims DMA. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "sim_display.h"
#include <assert.h>

static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static lv_display_t *s_display;
static void advance(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) { s_now += 20; lv_timer_handler(); }
    lv_refr_now(s_display);
}
static orb_nav_compositor_stats_t stats(orb_workspace_t *w)
{
    orb_nav_compositor_stats_t value;
    orb_nav_compositor_stats(w->compositor, &value);
    return value;
}
static void incremental(orb_workspace_t *w)
{
    nav_capture_stop(w);
    orb_nav_compositor_invalidate_all(w->compositor);
    memset(w->nav_warm.history, 0, sizeof(w->nav_warm.history));
    orb_nav_compositor_stats_t before = stats(w);
    nav_warm_tick(w, w->nav_timer, s_now + 399);
    assert(!w->nav_warm.job);
    nav_warm_tick(w, w->nav_timer, s_now + 400);
    assert(w->nav_warm.job && !nav_cache_valid(w, 0));
    nav_capture_warm_step(w);
    assert(w->nav_warm.job && !nav_cache_valid(w, 0));
    assert(stats(w).captures == before.captures);
    unsigned steps = 1;
    while (w->nav_warm.job && steps++ < 100) {
        /* The display overwrites the borrowed scratch between job slices. */
        lv_obj_invalidate(w->page);
        lv_refr_now(s_display);
        nav_capture_warm_step(w);
    }
    assert(steps > 2 && steps < 100 && nav_cache_valid(w, 0));
    assert(stats(w).captures == before.captures + 1);
    static uint16_t reference[466 * 466];
    lv_draw_buf_t draw;
    assert(lv_draw_buf_init(&draw, 466, 466, LV_COLOR_FORMAT_RGB565, 932,
        reference, sizeof(reference)) == LV_RESULT_OK);
    assert(orb_display_capture_snapshot(w->page, &draw));
    assert(!memcmp(reference, orb_nav_compositor_pixels(w->compositor, 0), sizeof(reference)));
    printf("navigation admission: %u interleaved slices match synchronous pixels\n", steps);
}
static void neighbour_equal(orb_workspace_t *w)
{
    static uint16_t reference[466 * 466];
    assert(nav_capture(w, ORB_SHELL_AGENTS, 1));
    memcpy(reference, orb_nav_compositor_pixels(w->compositor, 1), sizeof(reference));
    nav_capture_warm_begin(w, ORB_SHELL_AGENTS, 1);
    assert(w->nav_warm.job);
    unsigned steps = 0;
    while (w->nav_warm.job && steps++ < 100) {
        lv_obj_invalidate(w->page); lv_refr_now(s_display);
        nav_capture_warm_step(w);
    }
    assert(steps > 2 && steps < 100 && nav_cache_valid(w, 1));
    assert(!memcmp(reference, orb_nav_compositor_pixels(w->compositor, 1), sizeof(reference)));
    assert(w->snapshots.model->references == 1 && w->snapshots.home->references == 1);
}
static void cancellation(orb_workspace_t *w)
{
    for (unsigned pass = 0; pass < 3; pass++) {
        nav_capture_warm_begin(w, ORB_SHELL_AGENTS, 1);
        assert(w->nav_warm.job && w->snapshots.model->references == 2 && w->snapshots.home->references == 2);
        nav_capture_warm_step(w);
        assert(w->nav_warm.job && !nav_cache_valid(w, 1));
        if (!pass) nav_capture_stop(w);
        else if (pass == 1) { w->nav_surface_revision[ORB_SHELL_AGENTS]++; nav_capture_warm_step(w); }
        else { w->status.net = ORB_SHELL_NET_FAILED; nav_capture_warm_step(w); }
        assert(!w->nav_warm.job && !nav_cache_valid(w, 1));
        assert(w->snapshots.model->references == 1 && w->snapshots.home->references == 1);
    }
    w->status.net = ORB_SHELL_NET_CONNECTED;
    nav_capture_warm_begin(w, ORB_SHELL_AGENTS, 1);
    assert(w->nav_warm.job);
    assert(nav_start(w, ORB_SHELL_PLAY, ORB_NAV_TRANSITION_SLIDE, ORB_NAV_DIRECTION_LEFT, false, NULL, false));
    assert(!w->nav_warm.job && !nav_cache_valid(w, 1));
    nav_prepare_async(w);
    assert(w->nav_pending); /* Cold admission must yield before rasterizing. */
    unsigned admissions = 0;
    while (w->nav_pending && admissions++ < 100) advance(20);
    assert(admissions > 2 && admissions < 100);
    assert(w->nav_live && w->surface == ORB_SHELL_PLAY);
    unsigned builds = w->open.build_slices;
    nav_build_live(w);
    assert(w->open.build_slices == builds); /* Captured destination is the live owner. */
    nav_cancel(w);
}
static void surface_generations(orb_workspace_t *w)
{
    orb_model_snapshot_t *copy = malloc(sizeof(*copy));
    assert(copy);
    *copy = *w->model;
    const unsigned routes[] = {ORB_SHELL_APPS, ORB_SHELL_PLAY, ORB_SHELL_HOME,
        ORB_SHELL_TIME, ORB_SHELL_USAGE, ORB_SHELL_AGENTS, ORB_SHELL_DOT};
    uint64_t keys[sizeof(routes) / sizeof(*routes)];
    for (unsigned i = 0; i < sizeof(routes) / sizeof(*routes); i++)
        keys[i] = orb_neighbour_content_revision(routes[i], copy, w->home, &w->time, &w->status);
    copy->revision++; copy->weather.temperature += 3; copy->weather.revision++;
    for (unsigned i = 0; i < sizeof(routes) / sizeof(*routes); i++)
        assert(keys[i] == orb_neighbour_content_revision(routes[i], copy, w->home, &w->time, &w->status));
    copy->usage.unknown[0] = !copy->usage.unknown[0];
    assert(keys[4] != orb_neighbour_content_revision(ORB_SHELL_USAGE, copy, w->home, &w->time, &w->status));
    assert(keys[5] == orb_neighbour_content_revision(ORB_SHELL_AGENTS, copy, w->home, &w->time, &w->status));
    copy->sessions[0].title[0] ^= 1;
    assert(keys[5] != orb_neighbour_content_revision(ORB_SHELL_AGENTS, copy, w->home, &w->time, &w->status));
    free(copy);
}
int main(void)
{
    lv_init(); lv_tick_set_cb(tick); s_display = sim_display_create(); assert(s_display);
    orb_ui_init(NULL); orb_apps_init(ORB_APP_NEEDS_IMU);
    assert(orb_model_init() && orb_home_init());
    orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    unsigned children = lv_obj_get_child_count(lv_screen_active());
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w);
    orb_workspace_show(w, true);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .brightness = 70, .battery_pct = 80, .clock_time = "10:09"};
    orb_workspace_update(w, &status); advance(2400);
    lv_timer_pause(w->nav_timer);
    incremental(w); neighbour_equal(w); cancellation(w); surface_generations(w);
    nav_capture_warm_begin(w, ORB_SHELL_AGENTS, 1);
    assert(w->nav_warm.job);
    orb_workspace_destroy(w);
    assert(lv_obj_get_child_count(lv_screen_active()) == children);
    lv_display_delete(s_display); lv_deinit();
    puts("navigation admission: cancellation, generation isolation and single live destination passed");
    return 0;
}

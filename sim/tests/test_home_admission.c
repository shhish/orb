/* Cold construction and speculative warming share a deterministic work bound.
 * Wall time on a desktop is not an ESP32 latency measurement. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "sim_display.h"
#include "home_scale_fixture.h"
#include <assert.h>
#include <time.h>
static uint32_t s_now = 1000;
static uint32_t tick(void) { return s_now; }
#if defined(CONFIG_ORB_ADMISSION_PROFILE) && CONFIG_ORB_ADMISSION_PROFILE
#define created_count lv_obj_get_created_count
#else
/* The production counter is compiled out. Profiler-off tests still exercise
 * scheduling, input, lifecycle and exact pixels; the on build checks objects. */
static uint32_t created_count(void) { return 0; }
#endif
static unsigned s_peak, s_slices;
static double s_peak_ms;
static double milliseconds(void)
{
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000.0 + now.tv_nsec / 1e6;
}
static void step(orb_app_host_t *host)
{
    bool building = orb_app_home_build_pending(orb_app_host_current(host));
    lv_obj_raster_stats_t raster_before, raster_after;
    lv_obj_raster_get_stats(&raster_before);
    uint32_t before = created_count();
    double started = milliseconds();
    (void)orb_home_host_prepare_step(host);
    lv_obj_raster_get_stats(&raster_after);
    if (!building) assert(raster_after.builds - raster_before.builds <= 5);
    s_peak_ms = fmax(s_peak_ms, milliseconds() - started);
    unsigned objects = created_count() - before;
    s_peak = LV_MAX(s_peak, objects); s_slices++;
    if (objects > 50) fprintf(stderr, "Home slice created %u objects\n", objects);
    assert(objects <= 50);
    s_now += 16;
}
static void prewarm_step(lv_timer_t *timer)
{
    uint32_t before = created_count();
    double started = milliseconds();
    home_prewarm_tick(timer);
    unsigned objects = created_count() - before;
    s_peak = LV_MAX(s_peak, objects); s_slices++;
    s_peak_ms = fmax(s_peak_ms, milliseconds() - started);
    assert(objects <= 50);
}
static void settle(lv_display_t *display, lv_obj_t *page)
{
    for (unsigned i = 0; i < 125; i++) { s_now += 16; lv_timer_handler(); }
    orb_kit_arrival_complete(page, false); orb_kit_material_finish(page);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
}
static void settle_workspace(lv_display_t *display, orb_workspace_t *w)
{
    for (unsigned i = 0; i < 160; i++) { s_now += 16; lv_timer_handler(); }
    orb_kit_arrival_complete(w->page, false); orb_kit_material_finish(w->page);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
}
static void cold(orb_app_host_t *host, lv_obj_t *page, const orb_app_home_model_t *model)
{
    unsigned before = created_count();
    assert(orb_home_host_attach(host, page, model));
    assert(created_count() - before <= 6);
    assert(orb_app_home_build_pending(orb_app_host_current(host)));
    for (unsigned i = 0; i < 200 && orb_app_home_build_pending(orb_app_host_current(host)); i++) step(host);
    assert(!orb_app_home_build_pending(orb_app_host_current(host)));
    for (unsigned i = 0; i < 40; i++) step(host);
    orb_home_host_hold(host, false);
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (argc > 1 && !strcmp(argv[1], "ax3")) {
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
    }
    orb_ui_set_reduce_transparency(argc > 1 && !strcmp(argv[1], "rt"));
    orb_ui_set_reduce_motion(argc > 1 && !strcmp(argv[1], "rm"));
    orb_model_init(); orb_home_init(); orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    if (argc > 2 && !strcmp(argv[2], "scale")) home_scale_publish();
    if (argc > 2 && !strcmp(argv[2], "offline")) orb_home_set_connection(false, false);
    lv_obj_t *parking = lv_screen_active(), *page = lv_obj_create(parking);
    lv_obj_remove_style_all(page); lv_obj_set_size(page, 466, 466);
    orb_app_home_model_t model = {.hour = 19, .system_navigation = true};
    orb_app_host_t *host = orb_home_host_create(false, NULL); assert(host);
    assert(orb_home_host_attach(host, page, &model)); settle(display, page);
    static uint8_t expected[466 * 466 * 3], actual[sizeof(expected)]; sim_display_rgb(expected); sim_display_save_png("/tmp/c2-home-expected.png");
    orb_app_host_destroy(host);
    host = orb_home_host_create(false, NULL); model.deferred = true;
    cold(host, page, &model); settle(display, page); sim_display_rgb(actual);
    if (memcmp(expected, actual, sizeof(actual))) sim_display_save_png("/tmp/c2-home-actual.png");
    assert(!memcmp(expected, actual, sizeof(actual)));
    orb_app_home_show_scenes(orb_app_host_current(host)); settle(display, page);
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    assert(orb_home_host_release(host));
    model.fresh_entry = true;
    cold(host, page, &model); settle(display, page); sim_display_rgb(actual);
    assert(!memcmp(expected, actual, sizeof(actual)));
    orb_app_host_destroy(host); lv_obj_delete(page);
    orb_model_snapshot_t *snapshot = calloc(1, sizeof(*snapshot));
    orb_home_snapshot_t *home = calloc(1, sizeof(*home));
    assert(snapshot && home && orb_model_snapshot(snapshot) && orb_home_snapshot(home));
    orb_workspace_t *w = orb_workspace_create_fixture(parking, snapshot, home); assert(w);
    w->fixture = false;
    orb_workspace_navigate(w, ORB_SHELL_FACE); settle_workspace(display, w);
    lv_timer_t *timer = lv_timer_create(home_prewarm_tick, 16, w); lv_timer_pause(timer);
    lv_display_trigger_activity(display); prewarm_step(timer); assert(!w->home_prewarming);
    s_now += 1000; assert(home_prewarm_allowed(w)); prewarm_step(timer);
    assert(w->home_prewarming && orb_home_host_retained(w->home_host));
    step(w->home_host);
    lv_obj_t *canonical = orb_screen_root(orb_app_host_current(w->home_host)); assert(canonical);
    if (home->online) assert(orb_app_home_build_pending(orb_app_host_current(w->home_host)));
    /* A real DOWN path returns the borrow before navigation can attach it. */
    lv_obj_send_event(w->root, LV_EVENT_PRESSED, NULL);
    assert(!w->home_prewarming);
    unsigned before = created_count();
    w->nav.touch.down = true; prewarm_step(timer);
    assert(before == created_count() && !w->home_prewarming);
    w->nav.touch.down = false;
    assert(orb_memory_reserve(ORB_MEMORY_GAMES, 1));
    prewarm_step(timer); assert(!w->home_prewarming);
    assert(before == created_count()); orb_memory_release(ORB_MEMORY_GAMES, 1);
    orb_workspace_navigate(w, ORB_SHELL_HOME); settle_workspace(display, w);
    assert(orb_screen_root(orb_app_host_current(w->home_host)) == canonical);
    sim_display_rgb(actual); assert(!memcmp(expected, actual, sizeof(actual)));
    orb_workspace_navigate(w, ORB_SHELL_FACE); settle_workspace(display, w);
    assert(orb_home_host_release(w->home_host));
    s_now += 1000;
    sim_display_take_changed();
    for (unsigned i = 0; i < 240; i++) { prewarm_step(timer); s_now += 16; lv_timer_handler(); }
    assert(!sim_display_take_changed()); /* Background construction never flushes Face. */
    assert(!w->home_prewarming && orb_home_host_retained(w->home_host));
    assert(!orb_app_home_build_pending(orb_app_host_current(w->home_host)));
    canonical = orb_screen_root(orb_app_host_current(w->home_host));
    orb_workspace_navigate(w, ORB_SHELL_HOME); settle_workspace(display, w);
    assert(orb_screen_root(orb_app_host_current(w->home_host)) == canonical);
    sim_display_rgb(actual); assert(!memcmp(expected, actual, sizeof(actual)));
    orb_workspace_navigate(w, ORB_SHELL_FACE); settle_workspace(display, w);
    assert(orb_home_host_release(w->home_host));
    w->compositor = orb_nav_compositor_create(466, 466); assert(w->compositor);
    w->nav_timer = lv_timer_create(nav_tick, 16, w); assert(w->nav_timer); lv_timer_pause(w->nav_timer);
    assert(nav_start(w, ORB_SHELL_HOME, ORB_NAV_TRANSITION_SLIDE, ORB_NAV_DIRECTION_LEFT, false, NULL, false));
    settle_workspace(display, w);
    assert(w->surface == ORB_SHELL_HOME && !w->nav_pending && !w->nav_presenting);
    assert(lv_obj_get_style_opa_layered(orb_screen_root(orb_app_host_current(w->home_host)), 0) == LV_OPA_COVER);
    sim_display_rgb(actual);
    if (memcmp(expected, actual, sizeof(actual))) sim_display_save_png("/tmp/c2-home-nav-actual.png");
    assert(!memcmp(expected, actual, sizeof(actual)));
    const orb_shell_surface_t idle_surfaces[] = {ORB_SHELL_FACE, ORB_SHELL_APPS, ORB_SHELL_AGENTS,
        ORB_SHELL_SETTINGS, ORB_SHELL_TIME, ORB_SHELL_PLAY};
    for (unsigned i = 0; i < sizeof(idle_surfaces) / sizeof(*idle_surfaces); i++) {
        orb_workspace_navigate(w, idle_surfaces[i]); settle_workspace(display, w);
        home_prewarm_stop(w); assert(orb_home_host_release(w->home_host));
        lv_display_trigger_activity(display); prewarm_step(timer); assert(!w->home_prewarming);
        s_now += 1000; prewarm_step(timer); assert(w->home_prewarming);
        lv_obj_send_event(w->root, LV_EVENT_PRESSED, NULL); assert(!w->home_prewarming);
        w->nav.touch.down = true; unsigned blocked = created_count(); prewarm_step(timer);
        assert(!w->home_prewarming && created_count() == blocked); w->nav.touch.down = false;
        assert(orb_memory_reserve(ORB_MEMORY_GAMES, 1)); prewarm_step(timer); assert(!w->home_prewarming);
        orb_memory_release(ORB_MEMORY_GAMES, 1);
        unsigned frames = 0;
        do { prewarm_step(timer); s_now += 16; frames++; } while (w->home_prewarming && frames < 32);
        assert(frames < 32 && orb_home_host_retained(w->home_host));
        assert(!orb_app_home_build_pending(orb_app_host_current(w->home_host)));
    }
    lv_timer_delete(timer); orb_workspace_destroy(w); free(snapshot); free(home);
    lv_display_delete(display); lv_deinit();
    printf("Home cold/evicted/prewarm: max_objects=%u budget=50 slices=%u host_max_slice_ms=%.3f; settled pixels identical\n", s_peak, s_slices, s_peak_ms);
    return 0;
}

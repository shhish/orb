/* Retained re-entry after shared caches are lost. The benchmark measures the
 * actual refresh, not only the host attach; production admission keeps the
 * previous/scaffold nav plane while preparing raster sources in quiet slices. */
#include "home_scale_fixture.h"
#include "orb_home_host.h"
#include "orb_ui.h"
#include "orb_shell.h"
#include "orb_memory.h"
#include "orb_model.h"
#include "orb_kit_motion.h"
#include "orb_kit.h"
#include "orb_neighbour.h"
#include "orb_glass_cache.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
static uint32_t s_now = 1000;
static uint32_t tick(void) { return s_now; }
static double ms(void)
{
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000.0 + now.tv_nsec / 1e6;
}
static double s_refresh_start, s_refresh_peak;
static uint32_t s_refresh_builds;
static unsigned s_refresh_max_builds;
static void observed(lv_event_t *e)
{
    lv_obj_raster_stats_t stats; lv_obj_raster_get_stats(&stats);
    if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
        s_refresh_start = ms(); s_refresh_builds = stats.builds;
    } else if (lv_event_get_code(e) == LV_EVENT_REFR_READY) {
        double elapsed = ms() - s_refresh_start;
        if (elapsed > s_refresh_peak) s_refresh_peak = elapsed;
        if (stats.builds - s_refresh_builds > s_refresh_max_builds) s_refresh_max_builds = stats.builds - s_refresh_builds;
    }
}
static size_t payload(void)
{
    lv_mem_monitor_t m; lv_mem_monitor(&m);
    orb_memory_stats_t model, workspace;
    orb_memory_get(ORB_MEMORY_MODEL, &model); orb_memory_get(ORB_MEMORY_WORKSPACE, &workspace);
    return m.total_size + model.used + workspace.used;
}
static void settle(lv_display_t *display, lv_obj_t *page)
{
    for (unsigned i = 0; i < 120; i++) { s_now += 16; lv_timer_handler(); }
    orb_kit_arrival_complete(page, false); orb_kit_material_finish(page);
    lv_obj_invalidate(page); lv_refr_now(display);
}
static lv_obj_t *label(lv_obj_t *root, const char *text)
{
    if (lv_obj_check_type(root, &lv_label_class) && !strncmp(lv_label_get_text(root), text, strlen(text))) return root;
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = label(lv_obj_get_child(root, i), text); if (found) return found;
    }
    return NULL;
}
static void open_detail(orb_app_host_t *host, lv_display_t *display, lv_obj_t *page)
{
    lv_obj_t *root = orb_screen_root(orb_app_host_current(host));
    lv_obj_t *room = label(root, "Living Room"); assert(room);
    lv_obj_send_event(lv_obj_get_parent(room), LV_EVENT_PRESSED, NULL);
    lv_obj_send_event(lv_obj_get_parent(room), LV_EVENT_RELEASED, NULL);
    lv_obj_send_event(lv_obj_get_parent(room), LV_EVENT_CLICKED, NULL); settle(display, page);
    lv_obj_t *accessory = label(root, "Accessory 36"); assert(accessory);
    lv_obj_send_event(lv_obj_get_parent(accessory), LV_EVENT_PRESSED, NULL);
    lv_obj_send_event(lv_obj_get_parent(accessory), LV_EVENT_RELEASED, NULL);
    lv_obj_send_event(lv_obj_get_parent(accessory), LV_EVENT_LONG_PRESSED, NULL); settle(display, page);
}
static void drop(lv_obj_t *root)
{
    lv_draw_wait_for_finish();
    assert(lv_draw_sw_blur_cache_clear() == LV_RESULT_OK);
    lv_obj_raster_drop_subtree(root);
}
static double refresh(lv_display_t *display, lv_obj_t *page)
{
    lv_obj_invalidate(page);
    double start = ms(); lv_refr_now(display); return ms() - start;
}
static void nested_sources(lv_display_t *display, lv_obj_t *page)
{
    lv_obj_t *parent = lv_obj_create(page); lv_obj_set_pos(parent, 160, 180); lv_obj_set_size(parent, 150, 100);
    lv_obj_t *text = lv_label_create(parent); lv_label_set_text(text, "Retained");
    lv_obj_set_raster(text, true); lv_obj_set_raster(parent, true); /* parent is first in cache LRU */
    lv_obj_raster_prepare(parent); refresh(display, page);
    static uint8_t expected[466 * 466 * 3], actual[sizeof(expected)]; sim_display_rgb(expected);
    lv_draw_wait_for_finish(); lv_obj_raster_drop_subtree(parent); assert(lv_obj_raster_admit_begin(parent));
    unsigned slices = 0;
    while (!lv_obj_raster_admit_step(parent) && slices++ < 10) s_now += 16;
    assert(slices < 10); refresh(display, page); sim_display_rgb(actual);
    assert(!memcmp(expected, actual, sizeof(actual))); lv_obj_delete(parent);
}
static void reveal_budget(lv_display_t *display, lv_obj_t *page)
{
    if (orb_ui_reduce_transparency()) return;
    lv_obj_t *controls[3];
    for (unsigned i = 0; i < 3; i++) {
        controls[i] = orb_kit_disc_create(page, ORB_KIT_DISC_KIND_MINI,
            ORB_KIT_NEUTRAL_GLASS, ORB_KIT_GREY, ORB_ICON_X);
        assert(controls[i]); lv_obj_set_pos(controls[i], 100 + i * 100, 200);
    }
    orb_glass_open_subtree(page); settle(display, page);
    for (unsigned i = 0; i < 3; i++) assert(orb_glass_control_ready(controls[i]));
    orb_glass_reopen_subtree(page);
    unsigned shown = 0;
    for (unsigned frame = 0; frame < 6; frame++) {
        /* Three timer opportunities without a refresh represent a slow panel
         * or TE gate. Time alone must not admit three backdrops together. */
        for (unsigned tick = 0; tick < 3; tick++) { s_now += 16; orb_glass_reveal_tick(); }
        unsigned next = 0;
        for (unsigned i = 0; i < 3; i++) next += lv_obj_get_style_opa_layered(controls[i], 0) > 0;
        assert(next <= shown + 1); shown = next;
        refresh(display, page);
    }
    settle(display, page); assert(orb_glass_open_ready(page));
    for (unsigned i = 0; i < 3; i++) lv_obj_delete(controls[i]);
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create();
    lv_display_add_event_cb(display, observed, LV_EVENT_ALL, NULL);
    orb_ui_init(NULL); orb_model_init(); orb_model_load_demo(); orb_home_init();
    bool detail = argc > 2 && !strcmp(argv[2], "detail");
    const char *profile = argc > 1 ? argv[1] : "default";
    if (!strcmp(profile, "ax3")) {
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
    }
    orb_ui_set_reduce_transparency(!strcmp(profile, "rt"));
    orb_ui_set_reduce_motion(!strcmp(profile, "rm"));
    /* Exercise the actual backdrop cache even for Home's solid black canvas;
     * the production solid-input shortcut is pixel-identical, but otherwise
     * masks the cold-cache recovery workload on this host fixture. */
    lv_draw_sw_blur_set_solid_enabled(false);
    lv_draw_sw_blur_cache_config_t config = {.budget_bytes = 192 * 1024, .max_entry_bytes = 96 * 1024};
    assert(lv_draw_sw_blur_cache_configure(&config) == LV_RESULT_OK);
    home_scale_publish();
    lv_obj_t *parking = lv_screen_active(), *page = lv_obj_create(parking);
    lv_obj_remove_style_all(page); lv_obj_set_size(page, 466, 466);
    orb_app_home_model_t model = {.hour = 19, .system_navigation = true};
    orb_app_host_t *seed = orb_home_host_create(false, NULL); assert(seed);
    assert(orb_home_host_attach(seed, page, &model)); settle(display, page); orb_app_host_destroy(seed);
    orb_app_host_t *host = orb_home_host_create(false, NULL); assert(host);
    double start = ms(); assert(orb_home_host_attach(host, page, &model)); double fresh_attach = ms() - start;
    if (detail) { settle(display, page); open_detail(host, display, page); }
    lv_obj_t *root = orb_screen_root(orb_app_host_current(host));
    /* Stress the backdrop budget with three real kit controls on this
     * retained root. Home's idle dial/press glass is normally hidden. These
     * fixtures are present in both the fresh and retained pixel references. */
    for (unsigned i = 0; i < 3; i++) {
        lv_obj_t *control = orb_kit_disc_create(root, ORB_KIT_DISC_KIND_MINI,
            ORB_KIT_NEUTRAL_GLASS, ORB_KIT_GREY, ORB_ICON_X);
        assert(control); lv_obj_set_pos(control, 100 + i * 100, 280);
    }
    settle(display, page);
    s_refresh_peak = 0; s_refresh_max_builds = 0;
    drop(root); double fresh_refresh = refresh(display, page);
    settle(display, page);
    lv_draw_sw_blur_cache_stats_t backdrops; lv_draw_sw_blur_cache_get_stats(&backdrops);
    if (detail && strcmp(profile, "rt")) assert(backdrops.misses && backdrops.bytes);
    double fresh_peak = s_refresh_peak; unsigned fresh_builds = s_refresh_max_builds;
    static uint8_t expected[466 * 466 * 3], actual[sizeof(expected)];
    sim_display_rgb(expected);
    /* Show the former failure mode with identical cold caches: displaying
     * the retained objects directly makes refresh prepare every stale raster. */
    drop(root); double unbounded = refresh(display, page); settle(display, page);
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE); drop(root);
    start = ms(); assert(orb_home_host_attach(host, page, &model)); double retained_attach = ms() - start;
    assert(orb_screen_root(orb_app_host_current(host)) == root);
    s_refresh_peak = 0; s_refresh_max_builds = 0;
    lv_obj_raster_stats_t before, after; lv_obj_raster_get_stats(&before);
    double first = refresh(display, page); lv_obj_raster_get_stats(&after);
    assert(after.builds == before.builds); /* Never hide cold source work in refresh. */
    double worst_slice = 0, worst_refresh = first;
    unsigned slices = 0;
    for (unsigned i = 0; i < 120; i++) {
        s_now += 16;
        lv_obj_raster_get_stats(&before); start = ms();
        bool ready = orb_home_host_prepare_step(host);
        double slice = ms() - start; if (slice > worst_slice) worst_slice = slice;
        lv_obj_raster_get_stats(&after); assert(after.builds - before.builds <= 5);
        if (!ready) slices++;
        lv_timer_handler();
        double frame = refresh(display, page); if (frame > worst_refresh) worst_refresh = frame;
    }
    settle(display, page); sim_display_rgb(actual);
    worst_refresh = s_refresh_peak;
    assert(s_refresh_max_builds <= fresh_builds);
    unsigned changed = 0;
    for (unsigned i = 0; i < sizeof(actual); i += 3) changed += memcmp(actual + i, expected + i, 3) != 0;
    if (changed) fprintf(stderr, "cold retained/fresh: %u pixels\n", changed);
    assert(!changed);
    printf("home_cold profile=%s detail=%u fresh_attach_ms=%.3f fresh_refresh_ms=%.3f fresh_worst_refresh_ms=%.3f unbounded_refresh_ms=%.3f "
        "retained_attach_ms=%.3f retained_first_refresh_ms=%.3f retained_worst_refresh_ms=%.3f worst_slice_ms=%.3f slices=%u\n",
        profile, detail, fresh_attach, fresh_refresh, fresh_peak, unbounded, retained_attach, first, worst_refresh, worst_slice, slices);
    /* Incoming planes can be completely off display while admission runs.
     * Prepare in the final semantic viewport, not that transient placement. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE); drop(root);
    lv_obj_set_style_translate_x(page, 520, 0); lv_obj_set_style_translate_y(page, 180, 0);
    assert(orb_home_host_attach(host, page, &model)); lv_obj_raster_get_stats(&before);
    unsigned offscreen_slices = 0;
    while (!orb_home_host_prepare_step(host) && offscreen_slices++ < 80) s_now += 16;
    assert(offscreen_slices < 80); lv_obj_raster_get_stats(&after); assert(after.builds > before.builds);
    lv_obj_set_style_translate_x(page, 0, 0); lv_obj_set_style_translate_y(page, 0, 0);
    lv_obj_raster_get_stats(&before); refresh(display, page); lv_obj_raster_get_stats(&after);
    assert(after.builds == before.builds);
    settle(display, page); sim_display_rgb(actual); assert(!memcmp(expected, actual, sizeof(actual)));
    /* Navigation can keep the live page at zero opacity after all sources
     * are ready. Reveal clocks must restart at its eventual actual paint. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE); drop(root);
    lv_obj_set_style_opa(page, LV_OPA_TRANSP, 0); assert(orb_home_host_attach(host, page, &model));
    for (unsigned i = 0; i < 32; i++) { s_now += 16; lv_timer_handler(); }
    lv_obj_set_style_opa(page, LV_OPA_COVER, 0);
    lv_obj_raster_get_stats(&before); refresh(display, page); lv_obj_raster_get_stats(&after);
    assert(after.builds == before.builds);
    if (detail && strcmp(profile, "rt")) assert(!orb_glass_open_ready(root));
    settle(display, page); sim_display_rgb(actual); assert(!memcmp(expected, actual, sizeof(actual)));
    /* The warm-neighbour path must use the same slices, including while
     * parked/borrowed. Its snapshot cannot drain stale offscreen sources. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE); drop(root);
    orb_neighbour_t *borrow = orb_neighbour_home_borrow(host, parking, &model, false); assert(borrow);
    assert(orb_neighbour_page(borrow) == root && !orb_home_host_release(host));
    orb_nav_compositor_t *compositor = orb_nav_compositor_create(466, 466); assert(compositor);
    orb_neighbour_capture_t *capture = orb_neighbour_capture_begin(root, borrow, compositor, 0, 1); assert(capture);
    int result = 0; unsigned captures = 0;
    while (!result && captures++ < 180) {
        s_now += 16; lv_timer_handler();
        lv_obj_raster_get_stats(&before); result = orb_neighbour_capture_step(capture);
        lv_obj_raster_get_stats(&after); assert(after.builds - before.builds <= 5);
    }
    assert(result == 1);
    lv_display_enable_invalidation(display, false); lv_obj_set_hidden(root, false);
    assert(orb_nav_compositor_capture_begin(compositor, 1, 1));
    assert(orb_neighbour_capture_sync(root, compositor, 1));
    assert(orb_nav_compositor_capture_complete(compositor, 1));
    assert(!memcmp(orb_nav_compositor_pixels(compositor, 0), orb_nav_compositor_pixels(compositor, 1), 466u * 466u * 2u));
    lv_obj_set_hidden(root, true); lv_display_enable_invalidation(display, true);
    orb_neighbour_capture_destroy(capture); orb_nav_compositor_destroy(compositor);
    assert(orb_home_host_retained(host) && orb_screen_root(orb_app_host_current(host)) == root);
    assert(orb_home_host_attach(host, page, &model)); settle(display, page);
    /* A second live Home shares icon/dot leases and the motion pool. Only
     * resources actually released with the parked tree may be reported. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    orb_app_host_t *other = orb_home_host_create(false, NULL); assert(other);
    assert(orb_home_host_attach(other, page, &model)); settle(display, page);
    orb_home_host_poll(host);
    orb_memory_stats_t held; orb_memory_get(ORB_MEMORY_HOME_RETAINED, &held);
    size_t before_free = payload(); assert(orb_home_host_release(host));
    size_t freed = before_free - payload();
    printf("home_shared profile=%s reported_bytes=%zu evict_freed_bytes=%zu\n", profile, held.used, freed);
    fflush(stdout); assert(held.used == freed);
    orb_app_host_destroy(other);
    assert(orb_home_host_attach(host, page, &model)); settle(display, page);
    orb_app_host_destroy(host); nested_sources(display, page); reveal_budget(display, page); lv_display_delete(display); lv_deinit();
    return 0;
}

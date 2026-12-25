/* Direct navigate/page_replace/render_async, with C1's production pool. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "../../firmware/components/orb_ui/orb_round_list_private.h"
#include "src/core/lv_obj_private.h"
#if defined(CONFIG_ORB_REFRESH_PROFILE) && CONFIG_ORB_REFRESH_PROFILE
#define PROFILE_LOG(tag, line) ((void)(tag), (void)(line))
#include "../../firmware/third_party/lvgl__lvgl/src/core/lv_refr_profile.c"
#endif
#include "sim_display.h"
#include <assert.h>
static uint32_t s_now = 1000;
static bool s_observe, s_in_refresh, s_plane_seen;
static unsigned s_guarded, s_native_root, s_native_row;
static lv_obj_t *s_home_list;
static uint32_t s_entry_tick, s_plane_tick;
static uint8_t s_expected[466 * 466 * 3], s_actual[sizeof(s_expected)];
static uint32_t tick(void) { return s_now; }
static void native(lv_event_t *e)
{
    if (!s_observe || !s_in_refresh) return;
    unsigned *count = lv_event_get_user_data(e); ++*count;
}
static lv_obj_t *plane_image(orb_workspace_t *w)
{
    for (unsigned i = 0; i < lv_obj_get_child_count(w->page); i++) {
        lv_obj_t *obj = lv_obj_get_child(w->page, i);
        if (!lv_obj_check_type(obj, &lv_image_class)) continue;
        const void *source = lv_image_get_src(obj);
        if (!source) continue;
        if (lv_image_src_get_type(source) != LV_IMAGE_SRC_VARIABLE) continue;
        const lv_image_dsc_t *dsc = source;
        if (dsc->data == (void *)orb_nav_compositor_pixels(w->compositor, 1)) return obj;
    }
    return NULL;
}
static void observed(lv_event_t *e)
{
    orb_workspace_t *w = lv_event_get_user_data(e);
    if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
        s_in_refresh = true; s_native_root = s_native_row = 0;
    }
    if (lv_event_get_code(e) != LV_EVENT_REFR_READY) return;
    s_in_refresh = false;
    if (!s_observe || w->surface != ORB_SHELL_HOME || !home_screen(w) || orb_home_host_retained(w->home_host)) return;
    lv_obj_t *root = orb_screen_root(home_screen(w));
    if (lv_obj_get_style_opa_layered(root, 0) > LV_OPA_MIN) return;
    ++s_guarded; assert(!s_native_root && !s_native_row);
    orb_nav_compositor_stats_t pool; orb_nav_compositor_stats(w->compositor, &pool);
    assert(pool.snapshot_bytes == 2u * 466u * 466u * 2u);
#if defined(CONFIG_ORB_REFRESH_PROFILE) && CONFIG_ORB_REFRESH_PROFILE
    assert(!s_frame.kinds[LV_REFR_PROF_LAYER_ALLOC].n && !s_frame.kinds[LV_REFR_PROF_LAYER_ALLOC].bytes);
    assert(!s_frame.kinds[LV_REFR_PROF_ROUND].n && !s_frame.kinds[LV_REFR_PROF_RASTER].n);
#endif
    lv_obj_t *image = plane_image(w);
    if (image && image->rendered) {
        if (!s_plane_seen) s_plane_tick = s_now;
        s_plane_seen = true; sim_display_rgb(s_actual);
        if (memcmp(s_actual, s_expected, sizeof(s_actual))) sim_display_save_png("/tmp/home-layer-plane-mismatch.png");
        assert(!memcmp(s_actual, s_expected, sizeof(s_actual)));
    }
}
static void slice(lv_timer_cb_t callback, bool entering)
{
    (void)callback;
    static uint32_t before;
    if (!s_observe) return;
    orb_round_list_cache_stats_t stats = {0}; orb_round_list_cache_stats(s_home_list, &stats);
    if (entering) before = stats.source_builds;
    else assert(stats.source_builds - before <= 5); /* 30 units / 6 per source */
}
static void settle(void)
{
    for (unsigned i = 0; i < 125; i++) { s_now += 20; lv_timer_handler(); }
}
static round_list_t *list_state(lv_obj_t *obj)
{
    for (unsigned i = 0; i < lv_obj_get_event_count(obj); i++) {
        lv_event_dsc_t *event = lv_obj_get_event_dsc(obj, i);
        if (lv_event_dsc_get_cb(event) == round_list_event) return lv_event_dsc_get_user_data(event);
    }
    return NULL;
}
/* Fault-inject independent composed-cache loss through the real teardown,
 * preserving semantic rows and the requested mode, with eager work paused. */
static void lose_composed(lv_obj_t *list)
{
    round_list_t *state = list_state(list); assert(state && state->config.chord_fit);
    lv_draw_wait_for_finish(); round_list_sources_clear(state); state->admitting = true;
    if (state->prepare_timer) lv_timer_pause(state->prepare_timer);
    orb_round_list_cache_stats_t stats; assert(orb_round_list_cache_stats(list, &stats) && !stats.source_bytes);
}
/* Displace the actual raster LRU during other-screen visits. Noise avoids
 * solid/empty shortcuts; eight snapshots exceed the shared source budget. */
static lv_obj_t *pressure(lv_display_t *display, unsigned seed)
{
    static uint16_t pixels[230 * 240]; static lv_image_dsc_t source;
    for (unsigned i = 0; i < 230 * 240; i++) pixels[i] = (uint16_t)(i * 3517u + seed * 293u);
    source = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565, .w = 230, .h = 240, .stride = 460},
        .data_size = sizeof(pixels), .data = (void *)pixels};
    lv_display_enable_invalidation(display, false);
    lv_obj_t *image = lv_image_create(lv_screen_active()); lv_image_set_src(image, &source);
    lv_obj_set_raster(image, true); lv_obj_raster_prepare(image); lv_obj_set_hidden(image, true);
    lv_display_enable_invalidation(display, true); return image;
}
int main(int argc, char **argv)
{
    const char *profile = argc > 1 ? argv[1] : "default";
    bool missing = argc > 2 && !strcmp(argv[2], "missing");
    lv_init(); lv_tick_set_cb(tick); lv_timer_set_observer_cb(slice); lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (!strcmp(profile, "ax3")) {
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
    }
    orb_ui_set_reduce_transparency(!strcmp(profile, "rt")); orb_ui_set_reduce_motion(!strcmp(profile, "rm"));
    orb_model_init(); orb_home_init(); orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w && w->compositor);
    lv_display_add_event_cb(display, observed, LV_EVENT_ALL, w);
    orb_workspace_navigate(w, ORB_SHELL_HOME); settle(); assert(!w->opening && !w->open.active);
    lv_obj_invalidate(w->root); lv_refr_now(display); sim_display_rgb(s_expected);
    lv_obj_t *canonical = orb_screen_root(home_screen(w)), *list = orb_app_home_scroll(home_screen(w));
    s_home_list = list;
    lv_obj_add_event_cb(canonical, native, LV_EVENT_DRAW_MAIN, &s_native_root);
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        lv_obj_t *row = lv_obj_get_child(list, i);
        if (!lv_obj_is_floating(row)) lv_obj_add_event_cb(row, native, LV_EVENT_DRAW_MAIN, &s_native_row);
    }
    lv_obj_t *junk[8]; unsigned count = 0;
    lv_obj_raster_stats_t before, after; lv_obj_raster_get_stats(&before);
    const orb_shell_surface_t chain[] = {ORB_SHELL_AGENTS, ORB_SHELL_SETTINGS, ORB_SHELL_TIME, ORB_SHELL_APPS};
    for (unsigned i = 0; i < sizeof(chain) / sizeof(chain[0]); i++) {
        orb_workspace_navigate(w, chain[i]); settle();
        for (unsigned n = 0; n < 2; n++) { junk[count] = pressure(display, count); count++; }
        assert(orb_screen_root(orb_app_host_current(w->home_host)) == canonical);
    }
    lv_obj_raster_get_stats(&after); assert(after.evictions > before.evictions);
    if (missing) lose_composed(list);
    unsigned pages = w->page_rebuilds; s_observe = true; s_entry_tick = s_now;
    orb_workspace_navigate(w, ORB_SHELL_HOME); settle();
    assert(w->page_rebuilds > pages && orb_screen_root(home_screen(w)) == canonical);
    assert(s_guarded && s_plane_seen && lv_obj_get_style_opa_layered(canonical, 0) == LV_OPA_COVER);
    lv_obj_invalidate(w->root); lv_refr_now(display); sim_display_rgb(s_actual);
    assert(!memcmp(s_actual, s_expected, sizeof(s_actual))); s_observe = false;
    /* Interrupt a capture on game entry and again during workspace teardown. */
    orb_workspace_navigate(w, ORB_SHELL_APPS); settle(); orb_workspace_navigate(w, ORB_SHELL_HOME);
    for (unsigned i = 0; i < 5; i++) { s_now += 20; lv_timer_handler(); }
    orb_nav_compositor_game_mode(true); assert(orb_nav_compositor_suspended(w->compositor));
    orb_nav_compositor_game_mode(false);
    orb_workspace_navigate(w, ORB_SHELL_APPS); settle(); orb_workspace_navigate(w, ORB_SHELL_HOME);
    for (unsigned i = 0; i < 5; i++) { s_now += 20; lv_timer_handler(); }
    orb_workspace_destroy(w);
    for (unsigned i = 0; i < count; i++) lv_obj_delete(junk[i]);
    lv_display_delete(display); lv_deinit();
    printf("home_layers profile=%s missing=%u guarded=%u plane=identical settled=identical raster_evictions=%u virtual_first_plane_ms=%u\n",
        profile, missing, s_guarded, after.evictions - before.evictions, s_plane_tick - s_entry_tick); return 0;
}

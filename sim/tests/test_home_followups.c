/* Follow-ups from 0.5.40: elapsed budgets, metrics, borrow retirement and sleep. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#undef SECONDARY
#include "orb_home_view_private.h"
#include "sim_display.h"
#include <assert.h>
#include <time.h>

static uint32_t s_now = 1000;
static uint32_t tick(void) { return s_now; }
static void frame(void) { s_now += 1; lv_timer_handler(); }
static void settle(lv_display_t *display, lv_obj_t *root)
{
    for (unsigned i = 0; i < 2000; i++) frame();
    orb_kit_arrival_complete(root, false); orb_kit_material_finish(root);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
}
static int64_t now_us(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
static void pressed(lv_indev_t *input, lv_indev_data_t *data)
{
    (void)input; data->point = (lv_point_t){10, 10}; data->state = LV_INDEV_STATE_PRESSED;
}
static void budget(void)
{
    orb_home_work_begin();
    assert(orb_home_work_more(11000, 6)); orb_home_work_charge(6);
    orb_home_work_begin(); /* Nesting must not reset time or work. */
    orb_home_work_charge(24); assert(!orb_home_work_more(0, 1));
    orb_home_work_end(); assert(!orb_home_work_more(0, 1)); orb_home_work_end();
    orb_home_work_begin(); orb_home_work_charge(1);
    assert(orb_home_work_more(21000, 6)); orb_home_work_end();
    orb_home_work_begin();
    int64_t at = now_us();
    while (now_us() - at < 23000) {}
    assert(!orb_home_work_more(0, 1)); orb_home_work_end();
    lv_indev_t *input = lv_indev_create(); lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(input, pressed); lv_indev_read(input);
    lv_timer_ready(lv_indev_get_read_timer(input));
    orb_home_work_begin(); assert(!orb_home_work_more(0, 1)); orb_home_work_end(); lv_indev_delete(input);
}
static void raster_cadence(void)
{
    lv_obj_t *parent = lv_obj_create(lv_screen_active()); lv_obj_set_pos(parent, 120, 200);
    lv_obj_t *child = lv_label_create(parent); lv_label_set_text(child, "Source");
    lv_obj_set_raster(child, true); lv_obj_set_raster(parent, true);
    lv_obj_raster_prepare(parent); lv_draw_wait_for_finish(); lv_obj_raster_drop_subtree(parent);
    assert(lv_obj_raster_admit_begin(parent));
    uint32_t at = s_now;
    assert(!lv_obj_raster_admit_step_now(parent));
    assert(lv_obj_raster_ready(child) && !lv_obj_raster_ready(parent));
    assert(!lv_obj_raster_admit_step_now(parent)); assert(lv_obj_raster_ready(parent));
    assert(lv_obj_raster_admit_step_now(parent) && s_now == at);
    lv_obj_delete(parent);
}
static void round_cadence(void)
{
    lv_obj_t *owner = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(owner); lv_obj_set_size(owner, 466, 466);
    lv_obj_t *lists[2];
    for (unsigned i = 0; i < 2; i++) {
        lists[i] = orb_kit_list_page(owner, &(orb_kit_list_page_config_t){.top = 88, .height = 340});
        for (unsigned row = 0; row < 2; row++)
            assert(orb_kit_row_create(lists[i], &(orb_kit_row_config_t){
                .title = "Cadence", .glyph = ORB_ICON_INFO, .deferred = true}));
        assert(orb_kit_list_apply_deferred(lists[i]));
        assert(orb_round_list_admit_begin(lists[i]));
    }
    s_now += 16;
    while (!orb_round_list_admit_step_now(lists[0])) {}
    orb_round_list_cache_stats_t before, after;
    assert(orb_round_list_cache_stats(lists[1], &before));
    assert(!orb_round_list_admit_step(lists[1]));
    assert(orb_round_list_cache_stats(lists[1], &after));
    assert(after.source_builds == before.source_builds + 1);
    before = after;
    assert(!orb_round_list_admit_step(lists[1]));
    assert(orb_round_list_cache_stats(lists[1], &after));
    assert(after.source_builds == before.source_builds);
    s_now += 16;
    assert(!orb_round_list_admit_step(lists[1]));
    assert(orb_round_list_cache_stats(lists[1], &after));
    assert(after.source_builds == before.source_builds + 1);
    lv_obj_delete(owner);
}

static void view_metrics(void)
{
    bool bold = orb_fonts_bold_text();
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    orb_home_view_t *view = orb_home_view_create_deferred(page, NULL); assert(view);
    (void)orb_home_view_build_step(view); assert(view->build_phase);
    assert(orb_fonts_set_bold_text(!bold) == ORB_FONTS_OK);
    orb_home_ui_render(view);
    assert(view->build_phase == 1 && view->build_fonts == orb_fonts_revision());
    (void)orb_home_view_build_step(view); assert(view->build_phase);
    assert(orb_fonts_set_bold_text(bold) == ORB_FONTS_OK);
    orb_home_view_poll(view);
    assert(view->build_phase == 1 && view->build_fonts == orb_fonts_revision());
    for (unsigned i = 0; i < 100 && !orb_home_view_build_step(view); i++) {}
    assert(!view->build_phase); orb_home_view_destroy(view); lv_obj_delete(page);
    assert(orb_fonts_set_bold_text(bold) == ORB_FONTS_OK);
}
static void metrics(lv_display_t *display, bool borrowed)
{
    bool bold = orb_fonts_bold_text(); orb_content_size_t size = orb_fonts_content_size();
    lv_obj_t *parking = lv_screen_active(), *page = lv_obj_create(parking);
    lv_obj_remove_style_all(page); lv_obj_set_size(page, 466, 466);
    orb_app_home_model_t model = {.hour = 19, .system_navigation = true, .deferred = true};
    orb_app_host_t *host = orb_home_host_create(false, NULL); assert(host);
    if (borrowed) assert(orb_home_host_borrow(host, parking, &model, true));
    else assert(orb_home_host_attach(host, page, &model));
    assert(!orb_home_host_prepare_step(host));
    assert(orb_app_home_build_pending(orb_app_host_current(host)));
    if (borrowed) assert(orb_fonts_set_bold_text(!bold) == ORB_FONTS_OK);
    else assert(orb_fonts_set_content_size(size == ORB_CONTENT_SIZE_AX3 ? ORB_CONTENT_SIZE_DEFAULT : ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    if (!borrowed) assert(orb_home_host_refresh_active(host, 19, false));
    for (unsigned i = 0; i < 100 && !orb_home_host_prepare_step(host); i++) {}
    assert(!orb_app_home_build_pending(orb_app_host_current(host)));
    if (borrowed) {
        orb_home_host_return(host);
        assert(orb_home_host_attach(host, page, &model));
    }
    orb_home_host_hold(host, false); settle(display, page);
    static uint8_t actual[466 * 466 * 3], expected[sizeof(actual)];
    sim_display_rgb(actual); orb_app_host_destroy(host);
    model.deferred = false; host = orb_home_host_create(false, NULL);
    assert(orb_home_host_attach(host, page, &model)); settle(display, page); sim_display_rgb(expected);
    if (memcmp(actual, expected, sizeof(actual))) sim_display_save_png("/tmp/c2-follow-font-fresh.png");
    assert(!memcmp(actual, expected, sizeof(actual)));
    orb_app_host_destroy(host); lv_obj_delete(page);
    assert(orb_fonts_set_bold_text(bold) == ORB_FONTS_OK);
    assert(orb_fonts_set_content_size(size) == ORB_FONTS_OK);
}
static void bounds(orb_workspace_t *w)
{
    uint8_t out[32]; memset(out, 0xa5, sizeof(out));
    assert(!orb_home_host_render_band(w->compositor, 1, true, -1, 0, 1, 1, out, 2, false));
    assert(!orb_home_host_render_band(w->compositor, 1, true, 0, -1, 1, 1, out, 2, false));
    assert(!orb_home_host_render_band(w->compositor, 1, true, 466, 0, 1, 1, out, 2, false));
    assert(!orb_home_host_render_band(w->compositor, 1, true, 0, 466, 1, 1, out, 2, false));
    assert(!orb_home_host_render_band(w->compositor, 1, true, 0, 0, 4, 1, out, 2, false));
    assert(!orb_home_host_render_band(w->compositor, 1, true, 0, 0, 1, 1, NULL, 2, false));
    for (unsigned i = 0; i < sizeof(out); i++) assert(out[i] == 0xa5);
    assert(orb_home_host_render_band(w->compositor, 1, true, 465, 465, 4, 4, out, 8, false));
    for (unsigned i = 2; i < sizeof(out); i++) assert(out[i] == 0xa5);
    /* Also exercise byte swapping on real nonzero row ink, not a black rim. */
    const uint16_t *plane = orb_nav_compositor_pixels(w->compositor, 0);
    unsigned ink = 0;
    while (ink < 466u * 466u && (!plane[ink] || (plane[ink] >> 8) == (plane[ink] & 255))) ink++;
    assert(ink < 466u * 466u);
    assert(orb_home_host_render_band(w->compositor, 0, true, ink % 466, ink / 466, 1, 1, out, 2, false));
    uint8_t normal[2] = {out[0], out[1]}; assert(normal[0] != normal[1]);
    assert(orb_home_host_render_band(w->compositor, 0, true, ink % 466, ink / 466, 1, 1, out, 2, true));
    assert(out[0] == normal[1] && out[1] == normal[0]);
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (argc > 1 && !strcmp(argv[1], "ax3")) assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    orb_ui_set_reduce_transparency(argc > 1 && !strcmp(argv[1], "rt"));
    orb_ui_set_reduce_motion(argc > 1 && !strcmp(argv[1], "rm"));
    orb_model_init(); orb_home_init(); orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    budget(); raster_cadence(); round_cadence(); view_metrics(); metrics(display, false); metrics(display, true);
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w);
    orb_workspace_navigate(w, ORB_SHELL_FACE); settle(display, w->page);
    home_prewarm_stop(w); (void)orb_home_host_release(w->home_host);
    lv_display_trigger_activity(display); home_prewarm_schedule(w);
    assert(!lv_timer_get_paused(w->home_prewarm_timer));
    /* The timer is a single idle deadline, not sixteen-millisecond polling. */
    for (unsigned i = 0; i < 999; i++) frame();
    assert(!w->home_prewarming && !orb_app_host_current(w->home_host));
    for (unsigned i = 0; i < 2; i++) frame();
    assert(w->home_prewarming);
    lv_obj_t *canonical = orb_screen_root(orb_app_host_current(w->home_host));
    face_open(ORB_FACES_OPEN_HOME, w);
    assert(!w->home_prewarming && lv_timer_get_paused(w->home_prewarm_timer));
    assert(w->nav_pending && w->nav_kind == ORB_NAV_TRANSITION_IRIS && !w->nav_fallback);
    settle(display, w->root);
    assert(w->surface == ORB_SHELL_HOME && !w->nav_pending && !w->nav_fallback);
    assert(canonical == orb_screen_root(orb_app_host_current(w->home_host)));
    assert(lv_timer_get_paused(w->home_prewarm_timer)); bounds(w);
    orb_workspace_navigate(w, ORB_SHELL_APPS); settle(display, w->root);
    assert(lv_timer_get_paused(w->home_prewarm_timer)); /* Retained Home: no wakeups. */
    assert(orb_home_host_release(w->home_host)); home_prewarm_schedule(w);
    assert(!lv_timer_get_paused(w->home_prewarm_timer));
    orb_workspace_display_active(w, false); assert(lv_timer_get_paused(w->home_prewarm_timer));
    for (unsigned i = 0; i < 2000; i++) frame();
    assert(!w->home_prewarming && lv_timer_get_paused(w->home_prewarm_timer));
    orb_workspace_display_active(w, true); home_prewarm_schedule(w);
    assert(!lv_timer_get_paused(w->home_prewarm_timer));
    settle(display, w->root); assert(orb_home_host_retained(w->home_host));
    assert(lv_timer_get_paused(w->home_prewarm_timer));
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
    puts("C2 follow-ups: shared elapsed/work budgets, font restart pixels, Face native iris, idle/off/warm timer suspension, clipped bands passed");
}

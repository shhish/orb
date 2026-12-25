/* Every refresh is checked, including the former 240/400 ms black frames. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#undef SECONDARY
#include "orb_home_view_private.h"
#include "sim_display.h"
#include "home_scale_fixture.h"

#include <assert.h>
static uint32_t s_now = 1000, s_start, s_slide_at;
static bool s_observe, s_motion;
static unsigned s_frames, s_held, s_rows, s_clicks;
static uint8_t s_source[466 * 466 * 3], s_rgb[sizeof(s_source)];
static uint32_t tick(void) { return s_now; }
static void click(lv_event_t *event) { (void)event; s_clicks++; }
static void frame(lv_display_t *display)
{ s_now += 16; lv_timer_handler(); lv_refr_now(display); }
static void observed(lv_event_t *event)
{
    if (!s_observe || lv_event_get_code(event) != LV_EVENT_REFR_READY) return;
    orb_workspace_t *w = lv_event_get_user_data(event);
    sim_display_rgb(s_rgb); s_frames++;
    bool full_source = !memcmp(s_rgb, s_source, sizeof(s_rgb));
    if (w->nav_pending && !w->nav_presenting) {
        assert(w->surface == ORB_SHELL_FACE && full_source);
        assert(lv_obj_get_style_opa(w->page, 0) == LV_OPA_COVER);
        s_held++; return;
    }
    if (w->nav_presenting && orb_nav_compositor_progress(w->compositor) > 0 && !s_slide_at) s_slide_at = s_now - s_start;
    if (full_source) { s_held++; return; }
    /* The first few slide pixels expose Home's true-black round margin.
     * Face must still be visibly intact until a row enters that margin. */
    unsigned source_ink = 0, visible_ink = 0;
    for (unsigned i = 0; i < sizeof(s_rgb); i += 3) {
        source_ink += s_source[i] > 200 && s_source[i+1] > 200 && s_source[i+2] > 200;
        visible_ink += s_rgb[i] > 200 && s_rgb[i+1] > 200 && s_rgb[i+2] > 200;
    }
    /* Witness actual row ink in the visible destination, not just a Home
     * descriptor or header. Compare a neutral row pixel with the prepared
     * target plane; Face pixels outside the incoming viewport cannot pass. */
    int dx = 0, dy = 0;
    if (w->nav_presenting) orb_nav_compositor_incoming_offset(w->compositor, &dx, &dy);
    const uint16_t *target = orb_nav_compositor_pixels(w->compositor, w->nav_presenting ? w->nav_to : 0);
    unsigned rows = 0;
    if (!w->nav_presenting) for (int y = 180; y < 310; y++) for (int x = 90; x < 380; x++) {
        const uint8_t *pixel = &s_rgb[(y * 466 + x) * 3];
        rows += pixel[0] >= 8 && pixel[0] <= 64 && pixel[1] >= 8 && pixel[1] <= 64 && pixel[2] >= 8 && pixel[2] <= 64;
    }
    for (int y = 112; y < 380 && !rows; y++) for (int x = 40; x < 425; x++) {
        int px = x + dx, py = y + dy;
        if (px < 30 || px >= 436 || py < 90 || py >= 410) continue;
        uint16_t c = target[y * 466 + x];
        unsigned r = c >> 11, g = (c >> 5) & 63, b = c & 31;
        if (!s_motion && (!r || !g || !b || r > 8 || g > 16 || b > 8)) continue;
        if (s_motion && !c) continue;
        const uint8_t *pixel = &s_rgb[(py * 466 + px) * 3];
        int red = r << 3 | r >> 2, green = g << 2 | g >> 4, blue = b << 3 | b >> 2;
        if (s_motion) rows += pixel[0] || pixel[1] || pixel[2];
        else rows += abs((int)pixel[0] - red) <= 2 && abs((int)pixel[1] - green) <= 2 && abs((int)pixel[2] - blue) <= 2;
    }
    bool source_margin = w->nav_presenting && dx >= 390 && visible_ink * 100 >= source_ink * 85;
    if (!rows && !source_margin) {
        fprintf(stderr, "row witness failed t=%u present=%u pending=%u surface=%u phase=%u dx=%d dy=%d to=%u\n", s_now-s_start, w->nav_presenting, w->nav_pending, w->surface, w->nav_phase, dx, dy, w->nav_to);
        sim_display_save_png("/tmp/c2-source-hold-failure.png");
    }
    assert(rows || source_margin);
    if (rows) s_rows++; else s_held++;
}
static void settle(lv_display_t *display, orb_workspace_t *w)
{
    for (unsigned i = 0; i < 125; i++) frame(display);
    orb_kit_arrival_complete(w->page, false); lv_obj_invalidate(w->root); lv_refr_now(display);
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (argc > 1 && !strcmp(argv[1], "ax3")) {
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
    }
    orb_ui_set_reduce_transparency(argc > 1 && !strcmp(argv[1], "rt"));
    s_motion = argc > 1 && !strcmp(argv[1], "rm"); orb_ui_set_reduce_motion(s_motion);
    orb_model_init(); orb_home_init(); orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    if (argc > 2) home_scale_publish();
    /* Also assert deterministic weighted work, not just desktop elapsed time. */
    lv_obj_t *parking = lv_obj_create(lv_screen_active()); lv_obj_set_size(parking, 466, 466);
    orb_home_view_t *view = orb_home_view_create_deferred(parking, NULL); assert(view);
    unsigned slices = 0;
    while (orb_home_view_build_pending(view) && slices < 20) {
        s_now += 16; orb_home_view_build_step(view); slices++;
        assert(view->build_slice_units <= 30);
    }
    /* The former 12-slot limit allowed several 5-object measurement trees
     * and raster sources in one callback. C6 caps calibrated callback work;
     * the complete source remains visible throughout the extra slots. */
    printf("landing construction frames=%u budget=20\n", slices); assert(slices <= 20);
    orb_home_view_destroy(view); lv_obj_delete(parking);
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w);
    lv_timer_pause(w->home_prewarm_timer);
    settle(display, w); home_prewarm_stop(w); (void)orb_home_host_release(w->home_host);
    assert(!orb_app_host_current(w->home_host));
    lv_obj_t *source = w->page;
    sim_display_rgb(s_source);
    lv_obj_add_event_cb(source, click, LV_EVENT_CLICKED, NULL);
    lv_display_add_event_cb(display, observed, LV_EVENT_REFR_READY, w);
    s_start = s_now; s_observe = true;
    assert(nav_start(w, ORB_SHELL_HOME, ORB_NAV_TRANSITION_SLIDE, ORB_NAV_DIRECTION_LEFT, false, NULL, false));
    frame(display);
    assert(w->page == source && !w->nav_presenting);
    lv_obj_send_event(source, LV_EVENT_CLICKED, NULL); assert(s_clicks == 1);
    for (unsigned i = 0; i < 100; i++) frame(display);
    assert(s_held && s_rows && s_slide_at && s_slide_at <= 346);
    assert(w->surface == ORB_SHELL_HOME && !w->nav_pending && !w->nav_presenting);
    s_observe = false;
    /* Cancel a second cold request before readiness: source remains live. */
    orb_workspace_navigate(w, ORB_SHELL_FACE); settle(display, w); assert(orb_home_host_release(w->home_host));
    source = w->page; orb_nav_compositor_invalidate(w->compositor, 1);
    assert(nav_start(w, ORB_SHELL_HOME, ORB_NAV_TRANSITION_SLIDE, ORB_NAV_DIRECTION_LEFT, false, NULL, false));
    frame(display); nav_cancel(w); assert(w->page == source && w->surface == ORB_SHELL_FACE);
    orb_workspace_navigate(w, ORB_SHELL_HOME); frame(display);
    assert(w->page == source && w->surface == ORB_SHELL_FACE && !w->nav_presenting);
    for (unsigned i = 0; i < 100; i++) frame(display);
    assert(w->surface == ORB_SHELL_HOME && !w->nav_pending);
    lv_display_remove_event_cb_with_user_data(display, observed, w);
    printf("source_hold frames=%u source=%u rows=%u slide_ms=%u\n", s_frames, s_held, s_rows, s_slide_at);
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit(); return 0;
}

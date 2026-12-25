/* Compare retained RGB565 artwork with the native vectors, including layers
 * where quantizing early would change motion pixels. No screenshot tolerance. */
#include "../../firmware/components/orb_games/orb_game_play.c"
#include "orb_workspace_page.h"
#include "sim_display.h"
#include <assert.h>

static uint32_t tick(void) { return 1000; }
static uint8_t s_cached[466 * 466 * 3], s_native[466 * 466 * 3];
static uint64_t s_circle_hash = UINT64_C(14695981039346656037);

static void capture(lv_obj_t *root, uint8_t *pixels)
{
    lv_obj_invalidate(root);
    lv_refr_now(lv_obj_get_display(root));
    sim_display_rgb(pixels);
}

static void compare(orb_game_play_view_t *view, lv_obj_t *root)
{
    assert(view->raster.data);
    capture(root, s_cached);
    raster_drop(view);
    capture(root, s_native);
    assert(!memcmp(s_cached, s_native, sizeof(s_native)));
    raster_prepare(view);
}

static void damage(lv_obj_t *root)
{
    lv_obj_t *page = orb_workspace_page_candidate(root);
    lv_obj_set_hidden(page, false);
    lv_obj_t *ink = lv_label_create(page);
    lv_label_set_text(ink, "Old pixels");
    lv_obj_set_pos(ink, 120, 120);
    capture(root, s_native);
    (void)sim_display_take_changed();
    orb_workspace_page_layout(root, page, NULL, NULL, NULL, false, false);
    lv_refr_now(lv_obj_get_display(root));
    assert(!sim_display_take_changed());
    lv_obj_set_pos(ink, 170, 230);
    orb_workspace_page_layout(root, page, NULL, NULL, NULL, false, false);
    lv_refr_now(lv_obj_get_display(root));
    sim_display_rgb(s_cached);
    capture(root, s_native);
    assert(!memcmp(s_cached, s_native, sizeof(s_native)));
    /* C6 shows a completed candidate below the held source for one refresh.
     * Its black source background must continue to cover candidate ink. */
    lv_obj_t *candidate = orb_workspace_page_candidate(root);
    lv_obj_set_hidden(candidate, false);
    lv_obj_t *next = lv_label_create(candidate);
    lv_label_set_text(next, "Candidate must remain covered");
    lv_obj_set_pos(next, 80, 300);
    lv_obj_move_foreground(page);
    capture(root, s_cached);
    assert(!memcmp(s_cached, s_native, sizeof(s_native)));
    lv_obj_delete(page);
    lv_refr_now(lv_obj_get_display(root));
    sim_display_rgb(s_cached);
    capture(root, s_native);
    assert(!memcmp(s_cached, s_native, sizeof(s_native)));
    lv_obj_delete(candidate);
}

static void custom_background(lv_event_t *event)
{
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target_obj(event), &area);
    lv_draw_rect_dsc_t fill;
    lv_draw_rect_dsc_init(&fill);
    fill.bg_color = lv_color_white();
    lv_draw_rect(lv_event_get_layer(event), &fill, &area);
}

static void decorated_canvases(lv_obj_t *root)
{
    static uint16_t pixel = 0xffff;
    static const lv_image_dsc_t image = {.header = {.magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565, .w = 1, .h = 1, .stride = 2}, .data_size = 2,
        .data = (const uint8_t *)&pixel};
    static const lv_grad_dsc_t gradient = {.dir = LV_GRAD_DIR_HOR, .stops_count = 2};
    for (unsigned style = 0; style < 10; style++) {
        lv_obj_t *ancestor = lv_obj_create(root);
        lv_obj_remove_style_all(ancestor); lv_obj_set_size(ancestor, 466, 466);
        lv_obj_set_style_bg_color(ancestor, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(ancestor, LV_OPA_COVER, 0);
        switch (style) {
        case 0: lv_obj_set_style_blur_backdrop(ancestor, true, 0); break;
        case 1: lv_obj_set_style_blur_radius(ancestor, 8, 0); break;
        case 2: lv_obj_set_style_bg_image_src(ancestor, &image, 0); break;
        case 3: lv_obj_set_style_bg_grad_dir(ancestor, LV_GRAD_DIR_HOR, 0); break;
        case 4: lv_obj_set_style_bg_grad(ancestor, &gradient, 0); break;
        case 5: lv_obj_add_event_cb(ancestor, custom_background, LV_EVENT_DRAW_MAIN, NULL); break;
        case 6: lv_obj_set_style_border_width(ancestor, 2, 0); break;
        case 7: lv_obj_set_style_shadow_width(ancestor, 8, 0); break;
        case 8: lv_obj_set_style_transform_scale(ancestor, 224, 0); break;
        case 9: lv_obj_set_style_recolor_opa(ancestor, 120, 0); break;
        }
        lv_obj_t *page = orb_workspace_page_candidate(ancestor);
        assert(lv_obj_get_style_bg_opa(page, 0) == LV_OPA_COVER);
        lv_obj_set_hidden(page, false);
        /* A nominally black style with a white background image/callback
         * must not leak its non-black drawing through the page. */
        if (style == 2 || style == 5) {
            capture(root, s_cached);
            for (size_t i = 0; i < sizeof(s_cached); i++) assert(!s_cached[i]);
        }
        lv_obj_delete(ancestor);
    }
}

static void launch_discs(lv_obj_t *root)
{
    const int radii[] = {42, 90, 180, 240, 320, 480, 592};
    const lv_point_t centres[] = {{80, 80}, {233, 233}, {350, 300}};
    const unsigned opacity[] = {11, 87, 173, 255};
    lv_obj_t *disc = lv_obj_create(root);
    lv_obj_remove_style_all(disc);
    lv_obj_set_style_bg_color(disc, lv_color_hex(0x30d158), 0);
    lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
    for (unsigned alpha = 0; alpha < 2; alpha++) {
        lv_obj_set_style_opa_layered(root, alpha ? 170 : LV_OPA_COVER, 0);
        for (unsigned r = 0; r < 7; r++) for (unsigned c = 0; c < 3; c++) for (unsigned o = 0; o < 4; o++) {
            lv_obj_set_size(disc, 2 * radii[r], 2 * radii[r]);
            lv_obj_set_pos(disc, centres[c].x - radii[r], centres[c].y - radii[r]);
            lv_obj_set_style_opa(disc, opacity[o], 0);
            capture(root, s_native);
            for (size_t i = 0; i < sizeof(s_native); i++)
                s_circle_hash = (s_circle_hash ^ s_native[i]) * UINT64_C(1099511628211);

        }
    }
    lv_obj_set_style_opa_layered(root, LV_OPA_COVER, 0);
    lv_obj_delete(disc);
    assert(s_circle_hash == UINT64_C(0x21062782c3727d25));
}

static void deferred_raster(lv_obj_t *root)
{
    orb_game_play_view_t *view = orb_game_play_view_scaffold(root, NULL, NULL, NULL);
    assert(view);
    assert(!raster_can_prepare(view));
    bool done = false;
    while (!done) {
        orb_build_slice_begin(); done = orb_game_play_view_build_step(view); orb_build_end();
    }
    assert(view->raster_deferred && !view->raster.data);
    capture(root, s_native); /* Revelation arms optional work; never paints a partial cache. */
    for (unsigned band = 0; band < 3; band++) {
        raster_tick(view->raster_timer);
        assert(view->raster_row == (band + 1) * 60);
        assert(view->raster_ready == (band == 2));
        capture(root, s_cached);
        assert(!memcmp(s_cached, s_native, sizeof(s_native)));
    }
    raster_drop(view);
    view->raster_attempted = false;
    view->raster_deferred = true;
    raster_tick(view->raster_timer);
    assert(view->raster_row == 60 && !view->raster_ready);
    lv_obj_set_style_bg_color(view->art[1], lv_color_hex(0x48484a), 0);
    raster_tick(view->raster_timer);
    assert(!view->raster.data && !view->raster_ready && lv_timer_get_paused(view->raster_timer));
    orb_game_play_view_destroy(view);
}

int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (argc > 1 && !strcmp(argv[1], "ax3"))
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    lv_obj_t *root = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, 466, 466);
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    orb_memory_stats_t before, after;
    orb_memory_get(ORB_MEMORY_RASTER, &before);
    orb_game_play_view_t *view = orb_game_play_view_create(root, NULL, NULL, NULL);
    assert(view);
    orb_memory_get(ORB_MEMORY_RASTER, &after);
    assert(after.used == before.used + 64800);
    view->raster_pinned = true;
    assert(!raster_evict(NULL));
    view->raster_pinned = false;
    for (unsigned kind = 0; kind < ORB_GAME_COUNT; kind++) {
        orb_game_play_view_select(view, kind);
        assert(view->raster.data_size == 64800);
        uint8_t *pixels = view->raster.data;
        orb_game_play_view_select(view, kind);
        assert(view->raster.data == pixels);
        compare(view, root);
        lv_obj_set_style_transform_scale(view->art[1], 224, 0);
        compare(view, root);
        lv_obj_set_style_transform_scale(view->art[1], 256, 0);
        lv_obj_set_style_opa(view->root, 170, 0);
        compare(view, root);
        lv_obj_set_style_opa(view->root, LV_OPA_COVER, 0);
        assert(!view->raster_pinned && raster_evict(NULL));
        assert(!view->raster.data);
        capture(root, s_native);
        raster_prepare(view);
        capture(root, s_cached);
        assert(!memcmp(s_cached, s_native, sizeof(s_native)));
    }
    orb_game_play_view_destroy(view);
    assert(!s_rasters);
    orb_memory_get(ORB_MEMORY_RASTER, &after);
    assert(after.used == before.used);
    damage(root);
    decorated_canvases(root);
    launch_discs(root);
    deferred_raster(root);
    lv_obj_delete(root); lv_display_delete(display); lv_deinit();
    puts("Play raster: all selections, press/alpha layers, eviction and page damage identical");
    printf("Circle reference hash: %016llx\n", (unsigned long long)s_circle_hash);
    return 0;
}

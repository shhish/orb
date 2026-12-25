/* D1: signed coverage, digit damage and top-layer Face occlusion. */
#include "orb_kit.h"
#include "orb_app_faces.h"
#include "orb_screen_build.h"
#include "orb_fonts_private.h"
#include "sim_display.h"
#include "src/display/lv_display_private.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s_now;
static unsigned s_draws;
static uint8_t s_partial[SIM_D * SIM_D * 3], s_full[SIM_D * SIM_D * 3];
static uint32_t tick(void) { return s_now; }
static void draw(lv_event_t *event) { (void)event; s_draws++; }
static void watch_draws(lv_obj_t *root)
{
    lv_obj_add_event_cb(root, draw, LV_EVENT_DRAW_MAIN, NULL);
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) watch_draws(lv_obj_get_child(root, i));
}
static void advance(unsigned ms)
{
    unsigned end = s_now + ms;
    while (s_now < end) { s_now += LV_MIN(8, end - s_now); lv_timer_handler(); }
}

static void atlas_pixels(void)
{
    for (unsigned size = 0; size < ORB_CONTENT_SIZE_COUNT; size++) {
        assert(orb_fonts_set_content_size(size) == ORB_FONTS_OK);
        for (unsigned bold = 0; bold < 2; bold++) {
            assert(orb_fonts_set_bold_text(bold) == ORB_FONTS_OK);
            for (unsigned clock = 0; clock < ORB_CLOCK_COUNT; clock++) {
                if (clock == ORB_CLOCK_ALWAYS_ON) continue;
                const lv_font_t *font = orb_clock_font(clock);
                const lv_font_t *source = orb_fonts_handle_source(font);
                assert(source->static_bitmap && font->static_bitmap);
                lv_font_t reference = *source;
                reference.get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt;
                reference.get_glyph_bitmap = lv_font_get_bitmap_fmt_txt;
                reference.static_bitmap = 0;
                for (unsigned cp = '0'; cp <= ':'; cp++) {
                    lv_font_glyph_dsc_t a, b;
                    assert(lv_font_get_glyph_dsc(font, &a, cp, 0));
                    assert(lv_font_get_glyph_dsc(&reference, &b, cp, 0));
                    assert(a.adv_w == b.adv_w && a.box_w == b.box_w && a.box_h == b.box_h);
                    assert(a.ofs_x == b.ofs_x && a.ofs_y == b.ofs_y);
                    assert(a.format == LV_FONT_GLYPH_FORMAT_A8);
                    lv_draw_buf_t *decoded = lv_draw_buf_create(b.box_w, b.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
                    assert(decoded && lv_font_get_glyph_bitmap(&b, decoded));
                    a.req_raw_bitmap = 1;
                    const uint8_t *pixels = font->get_glyph_bitmap(&a, NULL);
                    assert(pixels);
                    for (unsigned y = 0; y < a.box_h; y++)
                        assert(!memcmp(pixels + y * a.stride, decoded->data + y * decoded->header.stride, a.box_w));
                    lv_draw_buf_destroy(decoded);
                }
            }
        }
    }
    assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_DEFAULT) == ORB_FONTS_OK);
    assert(orb_fonts_set_bold_text(false) == ORB_FONTS_OK);
}

static void exact_partial(lv_obj_t *root)
{
    lv_refr_now(NULL); sim_display_rgb(s_partial);
    lv_obj_invalidate(root); lv_refr_now(NULL); sim_display_rgb(s_full);
    static unsigned check;
    check++;
    if (memcmp(s_partial, s_full, sizeof(s_full))) {
        unsigned count = 0, x1 = SIM_D, y1 = SIM_D, x2 = 0, y2 = 0;
        for (unsigned y = 0; y < SIM_D; y++) for (unsigned x = 0; x < SIM_D; x++) {
            if (!memcmp(s_partial + (y * SIM_D + x) * 3, s_full + (y * SIM_D + x) * 3, 3)) continue;
            count++; x1 = LV_MIN(x1, x); y1 = LV_MIN(y1, y); x2 = LV_MAX(x2, x); y2 = LV_MAX(y2, y);
        }
        fprintf(stderr, "D1 partial check %u: %u different pixels (%u,%u)-(%u,%u) tick=%u\n", check, count, x1, y1, x2, y2, s_now);
        assert(false);
    }
}

static void digit_damage(lv_obj_t *root, bool reduced, bool scaled)
{
    orb_ui_set_reduce_motion(reduced);
    lv_obj_t *label = lv_label_create(root);
    orb_clock_apply(label, ORB_CLOCK_LARGE, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_set_pos(label, 60, 160);
    if (scaled) lv_obj_set_style_transform_scale(label, 220, 0);
    orb_kit_value_set_rolling(label, "12:34", "88:88");
    advance(1200); lv_refr_now(NULL);
    lv_display_t *display = lv_display_get_default();
    lv_display_enable_invalidation(display, false);
    orb_kit_value_set_rolling(label, "12:36", NULL);
    orb_kit_motion_finish(label);
    assert(!lv_display_is_invalidation_enabled(display));
    lv_display_enable_invalidation(display, true);
    assert(lv_display_is_invalidation_enabled(display));
    orb_kit_value_set_rolling(label, "12:34", NULL);
    advance(1200); lv_refr_now(NULL);
    orb_kit_value_set_rolling(label, "12:35", NULL);
    lv_area_t box; lv_obj_get_content_coords(label, &box);
    assert(display->inv_p > 0);
    for (unsigned i = 0; i < display->inv_p; i++) {
        if (!scaled) {
            assert(display->inv_areas[i].x1 > box.x1 + lv_obj_get_width(label) / 2);
            assert(display->inv_areas[i].x2 <= box.x2);
        }
    }
    /* Native clocks match a complete display repaint. A transformed image
     * must match its legacy whole-source repaint, whose band sampling phase
     * differs from a whole-display repaint in the current LVGL renderer. */
    lv_obj_t *reference = scaled ? label : root;
    exact_partial(reference);
    if (!reduced) {
        for (unsigned i = 0; i < 24; i++) { advance(16); exact_partial(reference); }
    }
    /* Every column may change at midnight. An interrupted roll and a
     * length-changing 12-hour boundary must also repair the previous pose. */
    const char *values[] = {"23:59", "00:00", "9:59", "10:00", "10:01"};
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        advance(1200);
        orb_kit_value_set_rolling(label, values[i], NULL);
        advance(80); exact_partial(reference);
        orb_kit_value_set_rolling(label, "12:34", NULL);
        exact_partial(reference); advance(400); exact_partial(reference);
    }
    lv_obj_delete(label); advance(400);
    orb_ui_set_reduce_motion(false);
}

static void occlusion(lv_obj_t *root)
{
    orb_screen_host_t host;
    orb_screen_host_init(&host, &(orb_screen_host_config_t){0});
    orb_screen_instance_t private = {0}, public = {0};
    assert(orb_screen_create(&private, &host, orb_app_faces_descriptor(), root, NULL, false));
    while (orb_screen_build_pending(&private)) assert(orb_screen_build_resume(&private) >= 0);
    lv_obj_t *backing = lv_obj_create(lv_display_get_layer_top(lv_display_get_default()));
    lv_obj_remove_style_all(backing); lv_obj_set_size(backing, SIM_D, SIM_D);
    lv_obj_set_style_bg_color(backing, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(backing, 255, 0);
    assert(orb_screen_create(&public, &host, orb_app_faces_public_descriptor(), backing, NULL, false));
    while (orb_screen_build_pending(&public)) assert(orb_screen_build_resume(&public) >= 0);
    lv_obj_t *face = orb_app_faces_root(&private);
    watch_draws(face);
    lv_obj_update_layout(root); lv_obj_update_layout(backing);
    s_draws = 0; lv_obj_invalidate(root); lv_refr_now(NULL);
    assert(lv_obj_is_hidden(face) && !s_draws);
    exact_partial(root);
    lv_obj_set_style_bg_opa(backing, 128, 0);
    s_draws = 0; lv_refr_now(NULL);
    if (lv_obj_is_hidden(face) || !s_draws) {
        fprintf(stderr, "D1 translucent: hidden=%d draws=%u\n", lv_obj_is_hidden(face), s_draws);
        for (lv_obj_t *p = orb_app_faces_root(&public); p; p = lv_obj_get_parent(p)) {
            lv_area_t a; lv_obj_get_coords(p, &a);
            fprintf(stderr, "ancestor bg=%u opa=%u visible=%d (%d,%d)-(%d,%d)\n", lv_obj_get_style_bg_opa(p, 0), lv_obj_get_style_opa_recursive(p, 0), lv_obj_is_visible(p), (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2);
        }
        assert(false);
    }
    lv_obj_set_style_bg_opa(backing, 255, 0); lv_refr_now(NULL);
    assert(lv_obj_is_hidden(face));
    lv_obj_set_hidden(backing, true); lv_refr_now(NULL);
    assert(!lv_obj_is_hidden(face));
    orb_screen_destroy(&public); lv_obj_delete(backing);
    orb_screen_destroy(&private);
}

int main(void)
{
    lv_init(); lv_tick_set_cb(tick); assert(sim_display_create());
    orb_ui_init(NULL);
    lv_obj_t *root = lv_screen_active();
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(root, 255, 0); lv_obj_set_scrollable(root, false);
    atlas_pixels();
    digit_damage(root, false, false); digit_damage(root, true, false);
    digit_damage(root, true, true); digit_damage(root, false, true); occlusion(root);
    lv_display_delete(lv_display_get_default()); lv_deinit();
    puts("D1: 132 clock glyphs exact; digit-only damage, roll repair, Reduce Motion and AOD culling passed");
    return 0;
}

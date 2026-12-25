/* Real compatibility hosts, production room builder, synthetic owner-scale
 * input. Timings are host wall milliseconds, never estimated panel timings. */
#include "home_scale_fixture.h"
#include "orb_home_host.h"
#include "orb_time_host.h"
#include "orb_time.h"
#include "orb_model.h"
#include "orb_ui.h"
#include "orb_home_view_private.h"
#include "sim_display.h"
#include "../../firmware/components/orb_ui/orb_kit_row.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

static double s_rows, s_titles, s_live, s_accents, s_finish, s_container;
static double s_objects, s_disc, s_layout, s_flush, s_press, s_styles;
static unsigned s_row_count;
static double s_quiet_max, s_quiet_total;
static unsigned s_quiet_rows_max;

static uint32_t s_now = 1000;
static uint32_t tick(void) { return s_now; }
static double ms(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static lv_obj_t *timed_row(lv_obj_t *list, const orb_kit_row_config_t *config)
{
    double start = ms(); lv_obj_t *row = orb_kit_row_create(list, config);
    s_rows += ms() - start; s_row_count++; return row;
}
static lv_obj_t *timed_container(orb_home_view_t *v, int top, int bottom)
{
    double start = ms(); lv_obj_t *list = orb_home_ui_list(v, top, bottom);
    s_container += ms() - start; return list;
}
#ifdef ORB_HOME_BENCH_LEGACY
static void timed_title(lv_obj_t *row, orb_text_variant_t variant)
{
    double start = ms(); orb_kit_row_show_full_title(row, variant); s_titles += ms() - start;
}
#endif
#ifndef ORB_HOME_BENCH_LEGACY
static lv_obj_t *timed_populate(lv_obj_t *slot, const orb_kit_row_config_t *config)
{
    double start = ms(); lv_obj_t *row = orb_kit_row_populate(slot, config);
    s_rows += ms() - start; s_row_count++; return row;
}
#endif
static void timed_live(lv_obj_t *row, orb_kit_row_text_role_t role, const char *text, const char *reservation)
{
    double start = ms(); orb_kit_row_set_live_text(row, role, text, reservation); s_live += ms() - start;
}
static void timed_accent(lv_obj_t *row, lv_color_t fill, lv_color_t ink)
{
    double start = ms(); orb_kit_row_set_live_accent(row, fill, ink); s_accents += ms() - start;
}
static void timed_finish(lv_obj_t *list, int scroll)
{
    double start = ms(); orb_home_ui_list_finish(list, scroll); s_finish += ms() - start;
}

int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_model_init(); orb_home_init(); orb_model_load_demo();
    orb_time_init(); home_scale_publish();
    if (argc == 4) {
        if (!strcmp(argv[2], "ax3")) {
            assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
            assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
        }
        orb_ui_set_reduce_transparency(!strcmp(argv[2], "rt"));
        orb_prefs_t prefs; orb_model_prefs_defaults(&prefs);
        prefs.temperature = ORB_TEMPERATURE_F; assert(orb_model_set_prefs(&prefs));
        orb_home_view_t *view = orb_home_view_create(lv_screen_active(), NULL); assert(view);
        for (unsigned i = 0; i < 40; i++) { s_now += 20; lv_timer_handler(); }
        lv_refr_now(display); assert(sim_display_save_png(argv[3]));
        orb_home_view_destroy(view); lv_display_delete(display); lv_deinit(); return 0;
    }
    printf("summary_cache_bytes=%zu\n", sizeof(home_summary_cache_t));
    static orb_home_snapshot_t data; assert(orb_home_snapshot(&data));
    printf("source accessories=70 rooms=9 scenes=12; projected accessories=%zu rooms=%zu scenes=%zu\n",
        data.accessory_count, data.room_count, data.scene_count);
    for (unsigned run = 0; run < 7; run++) {
        orb_app_host_t *host = orb_home_host_create(false, NULL);
        s_rows = s_titles = s_live = s_accents = s_finish = s_container = 0;
        s_objects = s_disc = s_layout = s_flush = s_press = s_styles = 0; s_row_count = 0;
        double start = ms();
        assert(orb_home_host_attach(host, lv_screen_active(), &(orb_app_home_model_t){.hour = 19, .system_navigation = true}));
        double attach = ms() - start; bool fresh = true; start = ms();
        orb_home_host_enter(host, &fresh); double enter = ms() - start;
        printf("home run=%u attach_ms=%.3f enter_ms=%.3f row_create_ms=%.3f full_title_ms=%.3f live_text_ms=%.3f accent_ms=%.3f list_finish_ms=%.3f\n",
            run, attach, enter, s_rows, s_titles, s_live, s_accents, s_finish);
        printf("stages rows=%u container_ms=%.3f objects_ms=%.3f disc_icon_ms=%.3f text_layout_ms=%.3f layout_flush_ms=%.3f press_ms=%.3f direct_style_ms=%.3f per_row_ms=%.3f\n",
            s_row_count, s_container, s_objects, s_disc, s_layout, s_flush, s_press, s_styles,
            s_row_count ? (s_rows + s_titles + s_live + s_accents) / s_row_count : 0);
        s_quiet_max = s_quiet_total = 0; s_quiet_rows_max = 0;
        unsigned admitted = s_row_count;
        double initial_work = attach;
        for (unsigned i = 0; i < 80; i++) { s_now += 16; lv_timer_handler(); }
        printf("home_build run=%u admission_ms=%.3f quiet_max_ms=%.3f quiet_total_ms=%.3f total_build_ms=%.3f admitted_rows=%u all_rows=%u quiet_rows_max=%u\n",
            run, initial_work, s_quiet_max, s_quiet_total, initial_work + s_quiet_total,
            admitted, s_row_count, s_quiet_rows_max);
        start = ms();
        assert(orb_home_host_attach(host, lv_screen_active(), &(orb_app_home_model_t){.hour = 19, .system_navigation = true}));
        double reattach = ms() - start; fresh = true; start = ms(); orb_home_host_enter(host, &fresh);
        printf("home_saved_rooms run=%u attach_ms=%.3f enter_ms=%.3f\n", run, reattach, ms() - start);
        orb_app_host_destroy(host);
    }
    orb_home_view_t *view = orb_home_view_create(lv_screen_active(), NULL);
    double start = ms();
    for (unsigned i = 0; i < 100; i++) orb_home_rooms_summary(view);
    printf("summary_repeat_ms=%.6f\n", (ms() - start) / 100);
    start = ms();
    for (unsigned i = 0; i < 100; i++) assert(orb_home_snapshot(&data));
    printf("snapshot_copy_ms=%.6f bytes=%zu\n", (ms() - start) / 100, sizeof(data));
    orb_home_view_destroy(view);
    for (unsigned run = 0; run < 7; run++) {
        orb_app_host_t *host = orb_time_host_create(false); double start = ms();
        assert(orb_time_host_attach(host, lv_screen_active(), &(orb_app_time_model_t){0}, false, false));
        printf("time run=%u attach_ms=%.3f\n", run, ms() - start);
        orb_app_host_destroy(host);
    }
    lv_display_delete(display); lv_deinit(); return 0;
}

/* Interpose only in this executable; firmware has no profiling branches. */
#define orb_home_ui_list timed_container
#define orb_kit_row_create timed_row
#ifdef ORB_HOME_BENCH_LEGACY
#define orb_kit_row_show_full_title timed_title
#else
#define orb_kit_row_populate timed_populate
#endif
#define orb_kit_row_set_live_text timed_live
#define orb_kit_row_set_live_accent timed_accent
#define orb_home_ui_list_finish timed_finish
#ifndef ORB_HOME_ROOMS_SOURCE
#define ORB_HOME_ROOMS_SOURCE "../../firmware/components/orb_home/orb_home_rooms.c"
#endif
#include ORB_HOME_ROOMS_SOURCE
#ifndef ORB_HOME_BENCH_LEGACY
#include "../../firmware/components/orb_home/orb_home_rooms_lazy.c"
#endif

#undef orb_home_ui_list
#undef orb_kit_row_create
#undef orb_kit_row_populate
#undef orb_kit_row_show_full_title
#undef orb_kit_row_set_live_text
#undef orb_kit_row_set_live_accent
#undef orb_home_ui_list_finish

static lv_obj_t *profile_obj(lv_obj_t *parent)
{
    double start = ms(); lv_obj_t *obj = lv_obj_create(parent); s_objects += ms() - start; return obj;
}
static lv_obj_t *profile_label(lv_obj_t *parent)
{
    double start = ms(); lv_obj_t *obj = lv_label_create(parent); s_objects += ms() - start; return obj;
}
static lv_obj_t *profile_disc(lv_obj_t *parent, orb_kit_disc_kind_t kind,
                             orb_kit_disc_style_t style, lv_color_t color, const char *glyph)
{
    double start = ms(); lv_obj_t *obj = orb_kit_disc_create(parent, kind, style, color, glyph);
    s_disc += ms() - start; return obj;
}
static void profile_layout(lv_obj_t *row, kit_row_t *state)
{
    double start = ms(); orb_kit_row_layout(row, state); s_layout += ms() - start;
}
#if !defined(CONFIG_ORB_HOME_PROFILE) || !CONFIG_ORB_HOME_PROFILE
static void profile_flush(lv_obj_t *obj)
{
    double start = ms(); lv_obj_update_layout(obj); s_flush += ms() - start;
}
#endif
static void profile_press(lv_obj_t *obj)
{
    double start = ms(); orb_kit_press_apply(obj); s_press += ms() - start;
}
#ifndef ORB_HOME_BENCH_LEGACY
static void profile_icon(lv_obj_t *label)
{
    double start = ms(); orb_kit_row_icon_cache(label); s_disc += ms() - start;
}
#define orb_kit_row_icon_cache profile_icon
#endif
#define lv_obj_create profile_obj
#define lv_label_create profile_label
#define orb_kit_disc_create profile_disc
#define orb_kit_row_layout profile_layout
#define lv_obj_update_layout profile_flush
#define orb_kit_press_apply profile_press
#define PROFILE_STYLE(call) do { double start = ms(); call; s_styles += ms() - start; } while (0)
#define lv_obj_set_style_bg_color(...) PROFILE_STYLE(lv_obj_set_style_bg_color(__VA_ARGS__))
#define lv_obj_set_style_bg_opa(...) PROFILE_STYLE(lv_obj_set_style_bg_opa(__VA_ARGS__))
#define lv_obj_set_style_max_width(...) PROFILE_STYLE(lv_obj_set_style_max_width(__VA_ARGS__))
#define lv_obj_set_style_opa(...) PROFILE_STYLE(lv_obj_set_style_opa(__VA_ARGS__))
#define lv_obj_set_style_radius(...) PROFILE_STYLE(lv_obj_set_style_radius(__VA_ARGS__))
#define lv_obj_set_style_text_align(...) PROFILE_STYLE(lv_obj_set_style_text_align(__VA_ARGS__))
#define lv_obj_set_style_text_color(...) PROFILE_STYLE(lv_obj_set_style_text_color(__VA_ARGS__))
#define lv_obj_set_style_text_font(...) PROFILE_STYLE(lv_obj_set_style_text_font(__VA_ARGS__))
#define lv_obj_set_style_text_letter_space(...) PROFILE_STYLE(lv_obj_set_style_text_letter_space(__VA_ARGS__))
#define lv_obj_set_style_text_opa(...) PROFILE_STYLE(lv_obj_set_style_text_opa(__VA_ARGS__))
#define lv_obj_set_style_transform_pivot_x(...) PROFILE_STYLE(lv_obj_set_style_transform_pivot_x(__VA_ARGS__))
#define lv_obj_set_style_transform_pivot_y(...) PROFILE_STYLE(lv_obj_set_style_transform_pivot_y(__VA_ARGS__))
#define lv_obj_set_style_transform_scale(...) PROFILE_STYLE(lv_obj_set_style_transform_scale(__VA_ARGS__))
#ifndef ORB_KIT_ROW_BENCH_SOURCE
#define ORB_KIT_ROW_BENCH_SOURCE "../../firmware/components/orb_ui/orb_kit_row.c"
#endif
#include ORB_KIT_ROW_BENCH_SOURCE
#undef lv_obj_set_style_bg_color
#undef lv_obj_set_style_bg_opa
#undef lv_obj_set_style_max_width
#undef lv_obj_set_style_opa
#undef lv_obj_set_style_radius
#undef lv_obj_set_style_text_align
#undef lv_obj_set_style_text_color
#undef lv_obj_set_style_text_font
#undef lv_obj_set_style_text_letter_space
#undef lv_obj_set_style_text_opa
#undef lv_obj_set_style_transform_pivot_x
#undef lv_obj_set_style_transform_pivot_y
#undef lv_obj_set_style_transform_scale


#undef lv_obj_create
#undef lv_label_create
#undef orb_kit_disc_create
#undef orb_kit_row_layout
#undef lv_obj_update_layout
#undef orb_kit_press_apply
#ifndef ORB_HOME_BENCH_LEGACY
static lv_timer_cb_t s_quiet_callback;
static void profile_quiet(lv_timer_t *timer)
{
    unsigned before = s_row_count;
    double start = ms(); s_quiet_callback(timer); double elapsed = ms() - start;
    if (s_row_count != before) {
        s_quiet_max = fmax(s_quiet_max, elapsed); s_quiet_total += elapsed;
        s_quiet_rows_max = LV_MAX(s_quiet_rows_max, s_row_count - before);
    }
}
static lv_timer_t *profile_timer(lv_timer_cb_t callback, uint32_t period, void *data)
{
    s_quiet_callback = callback;
    return lv_timer_create(profile_quiet, period, data);
}
#define lv_timer_create profile_timer
#include "../../firmware/components/orb_ui/orb_kit_row_lazy.c"

#endif

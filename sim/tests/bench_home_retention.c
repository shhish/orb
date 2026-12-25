/* Requested payload, not process RSS. No retention policy is implemented. */
#include "home_scale_fixture.h"
#include "orb_home_host.h"
#include "orb_home_view_private.h"
#include "orb_memory.h"
#include "orb_model.h"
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
static size_t payload(void)
{
    lv_mem_monitor_t lvgl; lv_mem_monitor(&lvgl);
    orb_memory_stats_t model, workspace;
    orb_memory_get(ORB_MEMORY_MODEL, &model); orb_memory_get(ORB_MEMORY_WORKSPACE, &workspace);
    /* UI/cache providers go through the tracked LVGL allocator on this host.
     * Only MODEL/WORKSPACE use a distinct raw allocation path. Other cache
     * telemetry may observe LVGL storage and must not be added a second time. */
    return lvgl.total_size + model.used + workspace.used;
}
static unsigned objects(lv_obj_t *object)
{
    unsigned count = 1;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); i++) count += objects(lv_obj_get_child(object, i));
    return count;
}
static void settle(void)
{
    for (unsigned i = 0; i < 120; i++) { s_now += 16; lv_timer_handler(); }
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_model_init(); orb_model_load_demo(); orb_home_init();
    if (argc > 1 && !strcmp(argv[1], "ax3")) {
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
    }
    orb_ui_set_reduce_transparency(argc > 1 && !strcmp(argv[1], "rt"));
    home_scale_publish();
    lv_obj_t *page = lv_screen_active();
    orb_app_home_model_t model = {.hour = 19, .system_navigation = true};
    /* Load shared fonts/styles/metric caches before measuring marginal tree
     * retention. A cold profile reports first-touch costs separately. */
    orb_app_host_t *warm = orb_home_host_create(false, NULL);
    assert(orb_home_host_attach(warm, page, &model)); settle(); orb_app_host_destroy(warm); settle();
    orb_home_view_t header_view = {.current.page = page};
    size_t header_base = payload(); double header_start = ms();
    lv_obj_t *heading = orb_home_ui_header(&header_view, "Home");
    double header_ms = ms() - header_start;
    settle(); size_t header_bytes = payload() - header_base;
    lv_obj_delete(heading); settle();
    orb_app_host_t *host = orb_home_host_create(false, NULL);
    size_t empty = payload(); double start = ms();
    assert(orb_home_host_attach(host, page, &model)); double attach = ms() - start;
    size_t admission = payload(); unsigned admission_objects = objects(page) - 1;
    settle(); size_t settled = payload(); unsigned settled_objects = objects(page) - 1;
    lv_obj_t *list = orb_app_home_scroll(orb_app_host_current(host));
    orb_round_list_cache_stats_t cache; assert(orb_round_list_cache_stats(list, &cache));
    start = ms(); orb_app_home_enter(orb_app_host_current(host)); double existing = ms() - start;
    assert(orb_app_home_scroll(orb_app_host_current(host)) == list);
    /* Bottom and top keep the same semantic tree but a different cache window. */
    lv_obj_scroll_to_y(list, lv_obj_get_scroll_y(list) + lv_obj_get_scroll_bottom(list), LV_ANIM_OFF);
    settle(); size_t bottom = payload();
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF); settle(); size_t top = payload();
    size_t before_detach = payload(); orb_app_host_detach_page(host, page);
    size_t detached = payload(); assert(!orb_app_host_current(host));
    start = ms(); assert(orb_home_host_attach(host, page, &model)); double rebuild = ms() - start;
    printf("retention profile=%s empty_bytes=%zu admission_delta=%zu admission_objects=%u settled_delta=%zu "
        "settled_objects=%u bottom_delta=%zu top_delta=%zu departure_frees=%zu context_delta=%zu "
        "attach_ms=%.3f existing_enter_ms=%.3f saved_rebuild_ms=%.3f view_bytes=%zu snapshot_bytes=%zu "
        "source_bytes=%zu metadata_bytes=%zu width_bytes=%zu pose_bytes=%zu header_bytes=%zu header_ms=%.3f\n",
        argc > 1 ? argv[1] : "default", empty, admission - empty, admission_objects, settled - empty,
        settled_objects, bottom - empty, top - empty, before_detach - detached, detached - empty,
        attach, existing, rebuild, sizeof(orb_home_view_t), sizeof(orb_home_snapshot_t),
        cache.source_bytes, cache.metadata_bytes, cache.width_table_bytes, cache.draw_pose_bytes, header_bytes, header_ms);
    orb_app_host_destroy(host); lv_display_delete(display); lv_deinit();
    return 0;
}

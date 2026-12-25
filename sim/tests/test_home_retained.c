/* Retained Home must equal a fresh renderer after off-screen model changes. */
#include "home_scale_fixture.h"
#include "orb_home_host.h"
#include "orb_shell_services.h"
#include "orb_ui.h"
#include "orb_kit.h"
#include "orb_neighbour.h"
#include "orb_memory.h"
#include "orb_model.h"
#include "orb_kit_motion.h"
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
static void settle(lv_display_t *display, lv_obj_t *page)
{
    for (unsigned i = 0; i < 120; i++) { s_now += 16; lv_timer_handler(); }
    orb_kit_arrival_complete(page, false); orb_kit_material_finish(page);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
}
static size_t payload(void)
{
    lv_mem_monitor_t memory; lv_mem_monitor(&memory);
    orb_memory_stats_t model, workspace;
    orb_memory_get(ORB_MEMORY_MODEL, &model); orb_memory_get(ORB_MEMORY_WORKSPACE, &workspace);
    return memory.total_size + model.used + workspace.used;
}
static bool release_exact(orb_app_host_t *host)
{
    orb_home_host_poll(host);
    orb_memory_stats_t retained; orb_memory_get(ORB_MEMORY_HOME_RETAINED, &retained);
    size_t before = payload();
    bool released = orb_home_host_release(host);
    if (released) {
        size_t freed = before - payload();
        if (freed != retained.used) fprintf(stderr, "release reported=%zu freed=%zu\n", retained.used, freed);
        assert(freed == retained.used);
    }
    return released;
}
static unsigned objects(lv_obj_t *root)
{
    unsigned count = 1;
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) count += objects(lv_obj_get_child(root, i));
    return count;
}
static void publish(orb_home_snapshot_t *data)
{
    assert(orb_home_snapshot_chunk(data->rooms, data->room_count, data->accessories,
        data->accessory_count, data->scenes, data->scene_count, true, false));
    orb_home_set_connection(true, true);
}
static void equals_fresh(orb_app_host_t *host, lv_obj_t *page, lv_display_t *display,
    const orb_app_home_model_t *model)
{
    static uint8_t retained[466 * 466 * 3], fresh[sizeof(retained)];
    /* Production holds its navigation plane through bounded source admission;
     * compare the resulting settled destination with a fresh composition. */
    settle(display, page);
    orb_kit_arrival_complete(page, false); orb_kit_material_finish(page);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display); sim_display_rgb(retained);
    orb_app_host_detach_page(host, page);
    assert(orb_home_host_attach(host, page, model));
    settle(display, page); sim_display_rgb(fresh);
    unsigned changed = 0;
    for (unsigned i = 0; i < sizeof(fresh); i += 3) changed += memcmp(retained + i, fresh + i, 3) != 0;
    if (changed) fprintf(stderr, "retained/fresh: %u changed pixels\n", changed);
    assert(!changed);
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
    orb_home_snapshot_t data; home_scale_fixture(&data); publish(&data);
    orb_app_host_t *host = orb_home_host_create(false, NULL); assert(host);
    lv_obj_t *parking = lv_screen_active(), *page = lv_obj_create(parking);
    lv_obj_remove_style_all(page); lv_obj_set_size(page, 466, 466);
    orb_app_home_model_t model = {.hour = 19, .system_navigation = true};
    /* First-touch font/style costs are shared with a fresh build, not charged
     * as a retention saving. Warm once, then measure both paths. */
    orb_app_host_t *seed = orb_home_host_create(false, NULL);
    assert(seed && orb_home_host_attach(seed, page, &model)); settle(display, page);
    orb_app_host_destroy(seed); settle(display, page);
    double start = ms(); assert(orb_home_host_attach(host, page, &model)); double cold = ms() - start;
    settle(display, page);
    orb_screen_instance_t *screen = orb_app_host_current(host);
    lv_obj_t *root = orb_screen_root(screen), *list = orb_app_home_scroll(screen);
    unsigned count = objects(root);
    orb_round_list_cache_stats_t before_cache, after_cache;
    assert(orb_round_list_cache_stats(list, &before_cache));
    lv_obj_add_state(list, LV_STATE_PRESSED | LV_STATE_FOCUSED | LV_STATE_HOVERED);
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    assert(orb_home_host_retained(host) && lv_obj_is_hidden(root));
    assert(!(lv_obj_get_state(list) & (LV_STATE_PRESSED | LV_STATE_FOCUSED | LV_STATE_HOVERED)));
    assert(orb_screen_visibility_get(screen) == ORB_VISIBILITY_SUSPENDED);
    orb_memory_stats_t retained; orb_memory_get(ORB_MEMORY_HOME_RETAINED, &retained);
    assert(retained.used);
    start = ms(); assert(orb_home_host_attach(host, page, &model)); double warm = ms() - start;
    assert(orb_app_host_current(host) == screen && orb_app_home_scroll(screen) == list);
    assert(objects(root) == count && !lv_obj_is_hidden(root));
    assert(orb_round_list_cache_stats(list, &after_cache));
    assert(before_cache.source_builds == after_cache.source_builds);
    assert(before_cache.lookahead_builds == after_cache.lookahead_builds);
    assert(!orb_home_host_release(host)); /* An active presentation is pinned. */
    /* Unrelated allocations between attach and departure must never be
     * mistaken for retained Home. They survive its eviction. */
    void *noise = lv_malloc(434312), *noise_model = orb_memory_alloc(ORB_MEMORY_MODEL, 8192);
    assert(noise && noise_model);
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    orb_memory_get(ORB_MEMORY_HOME_RETAINED, &retained);
    size_t held = payload(); assert(release_exact(host));
    size_t freed = held - payload();
    printf("home_retained profile=%s fresh_ms=%.3f retained_ms=%.3f reported_bytes=%zu evict_freed_bytes=%zu objects=%u\n",
        argc > 1 ? argv[1] : "default", cold, warm, retained.used, freed, count);
    fflush(stdout); assert(retained.used == freed);
    lv_free(noise); orb_memory_free(noise_model);
    assert(orb_home_host_attach(host, page, &model)); settle(display, page);
    screen = orb_app_host_current(host); list = orb_app_home_scroll(screen);
    /* B1's native-zero and positive offsets survive both retention and eviction. */
    const int positions[] = {0, 144};
    for (unsigned i = 0; i < 2; i++) {
        lv_obj_scroll_to_y(list, positions[i], LV_ANIM_OFF); settle(display, page);
        int32_t saved = lv_obj_get_scroll_y(list);
        orb_home_host_retain(host, page, parking, ORB_SHELL_CONTROL_CENTER);
        assert(orb_home_host_attach(host, page, &model));
        assert(orb_app_home_scroll(orb_app_host_current(host)) == list);
        assert(lv_obj_get_scroll_y(list) == saved);
        orb_home_host_retain(host, page, parking, ORB_SHELL_CONTROL_CENTER);
        assert(release_exact(host));
        assert(orb_home_host_attach(host, page, &model)); settle(display, page);
        screen = orb_app_host_current(host); list = orb_app_home_scroll(screen);
        assert(lv_obj_get_scroll_y(list) == saved);
    }
    bool fresh = false;
    orb_home_host_departure(host, ORB_SHELL_FACE, true, &fresh); assert(fresh);
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    assert(orb_home_host_attach(host, page, &model)); orb_home_host_enter(host, &fresh);
    assert(!fresh && orb_app_home_scroll(screen) == list);
    /* Value-only updates do not construct a different list. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    data.accessories[0].state.on = !data.accessories[0].state.on; publish(&data);
    orb_home_host_poll(host); assert(orb_app_home_scroll(screen) == list);
    assert(orb_home_host_attach(host, page, &model));
    assert(orb_app_home_scroll(screen) == list); equals_fresh(host, page, display, &model);
    /* Topology replacements rebuild before the first retained destination paint. */
    for (unsigned rooms = 6; rooms <= 7; rooms++) {
        orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
        home_scale_fixture(&data); data.room_count = rooms;
        unsigned count = 0;
        for (unsigned i = 0; i < data.accessory_count; i++) {
            bool keep = false;
            for (unsigned r = 0; r < rooms; r++) keep |= !strcmp(data.accessories[i].room, data.rooms[r].id);
            if (keep) data.accessories[count++] = data.accessories[i];
        }
        data.accessory_count = count; publish(&data);
        assert(orb_home_host_attach(host, page, &model)); equals_fresh(host, page, display, &model);
    }
    /* A scene-list change replaces its structure. Unrelated room values
     * preserve that same scene list when returning from a covering sheet. */
    orb_app_home_show_scenes(orb_app_host_current(host)); settle(display, page);
    orb_home_host_retain(host, page, parking, ORB_SHELL_CONTROL_CENTER);
    data.scenes[0].name[0] = 'X'; publish(&data);
    assert(orb_home_host_attach(host, page, &model)); equals_fresh(host, page, display, &model);
    list = orb_app_home_scroll(orb_app_host_current(host));
    orb_home_host_retain(host, page, parking, ORB_SHELL_CONTROL_CENTER);
    data.accessories[0].state.on = !data.accessories[0].state.on; publish(&data);
    assert(orb_home_host_attach(host, page, &model));
    assert(orb_app_home_scroll(orb_app_host_current(host)) == list);
    equals_fresh(host, page, display, &model);
    orb_app_home_enter(orb_app_host_current(host)); settle(display, page);
    /* Font/AX, contrast and material changes invalidate retained geometry. */
    for (unsigned appearance = 0; appearance < 3; appearance++) {
        orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
        if (appearance == 0) model.contrast = !model.contrast;
        if (appearance == 1) orb_ui_set_reduce_transparency(!orb_ui_reduce_transparency());
        if (appearance == 2) assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_LARGER) == ORB_FONTS_OK);
        assert(orb_home_host_attach(host, page, &model)); equals_fresh(host, page, display, &model);
    }
    /* Quiet font invalidation may release hidden Home, never an observer's
     * currently executing row. Its saved route still restores fresh pixels. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_CONTROL_CENTER);
    assert(orb_fonts_set_bold_text(!orb_fonts_bold_text()) == ORB_FONTS_OK);
    orb_home_host_poll(host); assert(!orb_app_host_current(host));
    assert(orb_home_host_attach(host, page, &model)); equals_fresh(host, page, display, &model);
    /* A warm neighbour borrows this exact instance and pins it against trim. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    screen = orb_app_host_current(host);
    orb_neighbour_t *borrow = orb_neighbour_home_borrow(host, parking, &model, false);
    assert(borrow && orb_neighbour_screen(borrow) == screen);
    assert(!orb_home_host_release(host));
    orb_memory_cache_trim(SIZE_MAX); assert(orb_app_host_current(host) == screen);
    orb_neighbour_destroy(borrow);
    assert(release_exact(host)); assert(!orb_app_host_current(host));
    assert(orb_home_host_attach(host, page, &model)); equals_fresh(host, page, display, &model);
    /* Ordinary cache pressure uses the same eviction callback as explicit release. */
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    orb_memory_cache_trim(SIZE_MAX); assert(!orb_app_host_current(host));
    assert(orb_home_host_attach(host, page, &model)); equals_fresh(host, page, display, &model);
    orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
    assert(orb_home_host_request_app(host, "marble"));
    assert(orb_home_host_retained(host));
    assert(orb_home_host_attach(host, page, &model));
    orb_shell_app_state_t app; orb_shell_apps_snapshot(&app);
    assert(app.pending && !strcmp(app.requested, "marble"));
    orb_app_host_destroy(host); lv_obj_delete(page);
    orb_memory_get(ORB_MEMORY_HOME_RETAINED, &retained); assert(!retained.used);
    lv_display_delete(display); lv_deinit();
    puts("Home retention: values/topology/borrow pins/pressure/fresh pixels passed");
    return 0;
}

/* Dependency truth is checked against real RGB565 renders and retained roots. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "sim_display.h"
#include <assert.h>

static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static void advance(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) { s_now += 20; lv_timer_handler(); }
}
static size_t lv_bytes(void)
{
    lv_mem_monitor_t monitor; lv_mem_monitor(&monitor); return monitor.total_size;
}
static size_t workspace_bytes(void)
{
    orb_memory_stats_t stats; orb_memory_get(ORB_MEMORY_WORKSPACE, &stats); return stats.used;
}
static void render_pixels(lv_obj_t *root, uint16_t *pixels)
{
    bool hidden = lv_obj_is_hidden(root);
    lv_obj_set_hidden(root, false);
    lv_draw_buf_t draw;
    assert(lv_draw_buf_init(&draw, 466, 466, LV_COLOR_FORMAT_RGB565, 932,
        pixels, 466u * 466u * 2u) == LV_RESULT_OK);
    assert(orb_display_capture_snapshot(root, &draw));
    lv_obj_set_hidden(root, hidden);
}
static void retained_cost(void)
{
    orb_model_snapshot_t model; assert(orb_model_snapshot(&model));
    orb_home_snapshot_t home; orb_home_snapshot(&home);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .battery_pct = 80, .clock_time = "10:09", .clock_date = "Friday, November 6"};
    for (unsigned kind = 0; kind < ORB_FACE_COUNT; kind++)
    for (unsigned mode = 0; mode <= ORB_FACES_SLOTS; mode++) {
        lv_obj_t *parent = lv_obj_create(lv_screen_active());
        lv_obj_set_size(parent, 466, 466);
        orb_app_host_t *host = orb_faces_host_create(false, NULL, NULL);
        assert(host && orb_faces_host_attach(host, parent));
        orb_screen_instance_t *screen = orb_app_host_current(host);
        _Alignas(max_align_t) unsigned char context[ORB_SCREEN_CONTEXT_MAX];
        assert(orb_screen_save(screen, (orb_screen_context_t *)context, sizeof(context)));
        orb_app_faces_context_t *value = (void *)((orb_screen_context_t *)context)->payload;
        value->mode = mode;
        value->prefs[1] = kind; /* the typed context's Face preference byte */
        assert(orb_screen_restore(screen, (orb_screen_context_t *)context, sizeof(context)));
        orb_faces_snapshot_t snapshot;
        orb_faces_host_project(&snapshot, &model, &home, &status);
        orb_faces_host_update(host, &snapshot);
        advance(800);
        lv_obj_t *root = orb_screen_root(screen);
        size_t bytes = lv_bytes(), owners = workspace_bytes();
        assert(orb_app_faces_retain(screen, lv_screen_active()));
        assert(orb_screen_root(screen) == root && lv_obj_is_hidden(root));
        assert(lv_bytes() <= bytes); /* retention never allocates a second tree */
        size_t retained = lv_bytes();
        orb_memory_stats_t owners_before[ORB_MEMORY_COUNT];
        for (unsigned i = 0; i < ORB_MEMORY_COUNT; i++) orb_memory_get(i, &owners_before[i]);
        orb_app_host_destroy(host);
        size_t optional = 0;
        for (unsigned i = 0; i < ORB_MEMORY_COUNT; i++) {
            orb_memory_stats_t after; orb_memory_get(i, &after);
            if (i != ORB_MEMORY_WORKSPACE && owners_before[i].used > after.used)
                optional += owners_before[i].used - after.used;
        }
        printf("FACE_RETAIN kind=%u mode=%u lvgl_psram_payload=%zu owner_psram_payload=%zu optional_psram_payload=%zu internal_tree_payload=0 basis=allocator_routing\n",
            kind, mode, retained - lv_bytes(), owners - workspace_bytes(), optional);
        lv_obj_delete(parent);
    }
}
static void keys_and_pixels(orb_workspace_t *w)
{
    orb_shell_snapshot_t status = w->status;
    static uint16_t before[466 * 466], after[466 * 466];
    lv_obj_t *root = orb_neighbour_retained_face(w->faces_host, w->model, w->home, &status);
    assert(root && orb_app_faces_retained(orb_app_host_current(w->faces_host)));
    uint64_t key = orb_neighbour_content_revision_for_host(ORB_SHELL_FACE,
        w->model, w->home, &w->time, &status, w->faces_host);
    render_pixels(root, before);
    status.rssi -= 25;
    memset(&status.battery_detail, 0x53, sizeof(status.battery_detail));
    assert(key == orb_neighbour_content_revision_for_host(ORB_SHELL_FACE,
        w->model, w->home, &w->time, &status, w->faces_host));
    assert(orb_neighbour_retained_face(w->faces_host, w->model, w->home, &status) == root);
    render_pixels(root, after);
    assert(!memcmp(before, after, sizeof(before)));
    strcpy(status.clock_time, "10:10");
    assert(key != orb_neighbour_content_revision_for_host(ORB_SHELL_FACE,
        w->model, w->home, &w->time, &status, w->faces_host));
    orb_neighbour_retained_face(w->faces_host, w->model, w->home, &status);
    render_pixels(root, after);
    assert(memcmp(before, after, sizeof(before)));
    const unsigned routes[] = {ORB_SHELL_FACE, ORB_SHELL_STACK, ORB_SHELL_CHARGING,
        ORB_SHELL_CONTROL_CENTER, ORB_SHELL_SETTINGS, ORB_SHELL_DISPLAY, ORB_SHELL_ACCESSIBILITY,
        ORB_SHELL_ABOUT, ORB_SHELL_UNITS, ORB_SHELL_TEMPERATURE, ORB_SHELL_SOUND, ORB_SHELL_UPDATES};
    orb_shell_snapshot_t jitter = status;
    jitter.rssi -= 10; jitter.battery_detail.battery_mv++;
    for (unsigned i = 0; i < sizeof(routes) / sizeof(*routes); i++) {
        uint64_t old = orb_neighbour_content_revision(routes[i], w->model, w->home, &w->time, &status);
        assert(old == orb_neighbour_content_revision(routes[i], w->model, w->home, &w->time, &jitter));
    }
    puts("NEIGHBOUR_KEYS rssi+PMU diagnostics: same key and pixels; displayed minute: changed key and pixels");

    /* A stale plane is rejected even while content-only rebuilding is delayed. */
    w->status = status;
    nav_capture_warm_begin(w, ORB_SHELL_FACE, 1);
    assert(w->nav_warm.job && lv_obj_is_hidden(root));
    unsigned slices = 0;
    while (w->nav_warm.job && slices++ < 100) { s_now += 20; nav_capture_warm_step(w); }
    assert(slices > 2 && slices < 100 && nav_cache_valid(w, 1));
    assert(lv_obj_is_hidden(root));
    /* Only pixel dependencies cancel a partial retained capture. */
    nav_capture_warm_begin(w, ORB_SHELL_FACE, 1);
    lv_display_enable_invalidation(lv_obj_get_display(root), false);
    nav_capture_stop(w);
    assert(!lv_display_is_invalidation_enabled(lv_obj_get_display(root)));
    lv_display_enable_invalidation(lv_obj_get_display(root), true);
    assert(lv_display_is_invalidation_enabled(lv_obj_get_display(root)));
    w->status.battery_pct++;
    assert(!nav_cache_valid(w, 1));
    assert(!orb_neighbour_warm_due(&w->nav_warm, 1, ORB_SHELL_FACE, nav_surface_generation(w, ORB_SHELL_FACE), w->nav_surface_revision[ORB_SHELL_FACE], s_now));
    assert(orb_neighbour_warm_due(&w->nav_warm, 1, ORB_SHELL_FACE, nav_surface_generation(w, ORB_SHELL_FACE), w->nav_surface_revision[ORB_SHELL_FACE], s_now + 10000));
    nav_capture_stop(w);
    nav_warm_tick(w, w->nav_timer, s_now + 399);
    assert(!w->nav_warm.job);
    assert(nav_start(w, ORB_SHELL_FACE, ORB_NAV_TRANSITION_SLIDE,
        ORB_NAV_DIRECTION_RIGHT, true, NULL, false));
    unsigned attempts = 0;
    while (!w->nav_presenting && attempts++ < 100) {
        s_now += 20; nav_prepare_async(w); lv_refr_now(lv_display_get_default());
    }
    assert(w->nav_presenting && w->nav_scaffold); /* B1b: no stale plane */
    nav_cancel(w);
    puts("NEIGHBOUR_KEYS retained warm capture preserves root/hidden state; stale key uses live admission; 10s rate and 400ms input guards passed");
}
int main(void)
{
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); assert(display);
    orb_ui_init(NULL); orb_apps_init(ORB_APP_NEEDS_IMU);
    assert(orb_model_init() && orb_home_init());
    orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    retained_cost();
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w);
    orb_workspace_show(w, true);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .brightness = 70, .battery_pct = 80, .clock_time = "10:09", .clock_date = "Friday, November 6"};
    orb_workspace_update(w, &status); advance(2000);
    orb_workspace_navigate(w, ORB_SHELL_HOME); advance(2000);
    for (lv_timer_t *timer = lv_timer_get_next(NULL); timer; timer = lv_timer_get_next(timer)) lv_timer_pause(timer);
    nav_capture_stop(w);
    assert(lv_display_is_invalidation_enabled(display));
    keys_and_pixels(w);
    assert(lv_display_is_invalidation_enabled(display));
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
    return 0;
}

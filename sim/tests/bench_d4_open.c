/* Production bench_open source preparation, injection and completion. Only
 * RTOS waits/panel completions are virtual; draw and callback costs are real. */
#define PROFILE_LOG(tag, line) ((void)0)
#include "../../firmware/third_party/lvgl__lvgl/src/core/lv_refr_profile.c"
#define main d4_regression_main
#include "test_open_benchmark.c"
#undef main
#include "src/misc/lv_timer_private.h"
#include "orb_home.h"


static uint64_t s_draw_at, s_callback_max;
static struct { uint64_t at; bool measured; } s_callbacks[16];
static unsigned s_callback_depth;
static unsigned s_run;
static bool s_objects;

static void callback_cost(lv_timer_cb_t callback, bool entering)
{
    if (entering) {
        assert(s_callback_depth < 16);
        s_callbacks[s_callback_depth].at = lv_refr_profile_now();
        s_callbacks[s_callback_depth++].measured = callback != lv_display_refr_timer &&
            s_open && s_open->measured && !s_open->restoring;
    } else {
        assert(s_callback_depth);
        if (s_callbacks[--s_callback_depth].measured ||
            (s_open && s_open->measured && !s_open->restoring))
            s_callback_max = LV_MAX(s_callback_max, lv_refr_profile_now() - s_callbacks[s_callback_depth].at);
    }
}

static void costs(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_RENDER_START || code == LV_EVENT_FLUSH_FINISH)
        s_draw_at = lv_refr_profile_now();
    else if (code == LV_EVENT_FLUSH_START)
        s_counters.draw_us += lv_refr_profile_now() - s_draw_at;
    if (code != LV_EVENT_REFR_READY || !s_objects || !s_open || !s_open->measured || s_open->restoring) return;
    for (unsigned i = 0; i < OBJECTS; i++) {
        object_t *obj = &s_frame.objects[i];
        if (!obj->obj || !obj->us || obj->owner >= OWNERS || !lv_obj_is_valid(obj->obj)) continue;
        owner_t *owner = &s_owners[obj->owner];
        if (owner->surface != (int)s_open->target || strcmp(owner->owner, "shell")) continue;
        lv_area_t a; lv_obj_get_coords(obj->obj, &a);
        printf("OBJECT surface=%d role=%s index=%d class=%s box=%d,%d,%d,%d us=%u bg=%06x bg_opa=%u radius=%d opa=%u\n",
            owner->surface, obj->obj == owner->root ? "page" : "descendant", lv_obj_get_index(obj->obj),
            obj->class_name, a.x1,a.y1,a.x2,a.y2,obj->us,
            (unsigned)lv_color_to_u32(lv_obj_get_style_bg_color(obj->obj,0)),
            lv_obj_get_style_bg_opa(obj->obj,0),lv_obj_get_style_radius(obj->obj,0),lv_obj_get_style_opa(obj->obj,0));
    }
}

static void run_open(const char *name, orb_shell_surface_t target)
{
    /* Same production callbacks as benchmark_open. Home uses the generic
     * receipt directly because the console's current parser has no home alias. */
    if (!s_open_done) s_open_done = xSemaphoreCreateBinary();
    s_open = heap_caps_calloc(1, sizeof(*s_open), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_open);
    s_open->name = name; s_open->target = target; s_open->source = ORB_SHELL_APPS;
    s_callback_max = 0;
    xSemaphoreTake(s_open_done, 0);
    assert(lv_async_call(open_start, NULL) == LV_RESULT_OK);
    assert(xSemaphoreTake(s_open_done, 10000) == pdTRUE);
    assert(!s_open->failure && s_open->response.first_frame_us && s_open->response.settled_frame_us);
    const open_bench_t *b = s_open;
    printf("OPEN run=%u surface=%s draw_us=%llu frames=%llu first_changed_frame_us=%lld max_slice_us=%llu transition_end_us=%lld build_slices=%u\n",
        s_run,name,(unsigned long long)(b->after.draw_us-b->before.draw_us),
        (unsigned long long)(b->after.frames-b->before.frames),
        (long long)(b->response.first_frame_us-b->metrics.input_us),
        (unsigned long long)s_callback_max,(long long)(b->response.settled_frame_us-b->metrics.input_us),b->metrics.build_slices);
    heap_caps_free(s_open); s_open = NULL;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    s_objects = argc > 1 && !strcmp(argv[1], "--objects");
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    assert(orb_model_init()); orb_model_load_demo(); orb_model_set_connection(true,true);
    orb_home_init(); orb_home_load_demo();
    orb_shell_t *shell = orb_shell_create(lv_screen_active(),NULL,NULL); assert(shell);
    orb_shell_snapshot_t status = {.net=ORB_SHELL_NET_CONNECTED,.link=ORB_SHELL_LINK_ONLINE,
        .battery_pct=80,.rssi=-54,.usb=true,.brightness=70};
    snprintf(status.clock_time,sizeof(status.clock_time),"10:09");
    orb_shell_update(shell,&status);
    lv_display_add_event_cb(display,costs,LV_EVENT_ALL,NULL);
    lv_display_add_event_cb(display,panel,LV_EVENT_ALL,NULL);
    orb_devtools_set_shell(shell);
    lv_timer_set_observer_cb(callback_cost);
    settle();
    unsigned runs = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 10) : 4;
    assert(runs >= 2 && runs <= 64);
    for (s_run=0;s_run<runs;s_run++) {
        run_open("agents",ORB_SHELL_AGENTS); run_open("dot",ORB_SHELL_DOT);
        run_open("play",ORB_SHELL_PLAY); run_open("home",ORB_SHELL_HOME);
    }
    lv_timer_set_observer_cb(NULL); orb_shell_destroy(s_shell); orb_glass_cache_clear();
    lv_display_delete(display); lv_deinit(); return 0;
}

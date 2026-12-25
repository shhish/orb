/* Deterministic 50 ms boundary, per-kind attribution, real refresh hooks,
 * owner deletion, overflow and privacy. The collector itself may not allocate. */
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
static uint64_t s_test_clock = 1000;
static unsigned s_refresh_lines, s_render_lines;
static char s_log[2048];
static char s_render_log[512];
static uint64_t test_clock(void) { return s_test_clock; }
static void capture(const char *tag, const char *line)
{
    assert(strlen(line) < sizeof(s_log));
    if (!strcmp(tag, "refr_prof")) { s_refresh_lines++; snprintf(s_log, sizeof(s_log), "%s", line); }
    else if (!strcmp(tag, "render_prof")) {
        s_render_lines++; snprintf(s_render_log, sizeof(s_render_log), "%s", line);
    }
    else assert(false);
    assert(!strstr(line, "PRIVATE-CONTENT"));
}
#define ORB_REFR_PROFILE_CLOCK test_clock
#define PROFILE_LOG(tag, line) capture(tag, line)
#include "../../firmware/third_party/lvgl__lvgl/src/core/lv_refr_profile.c"
extern size_t home_memory_allocations(void);
static uint32_t tick(void) { return 1000; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; lv_display_flush_ready(d); }
static void slow_draw(lv_event_t *e) { (void)e; s_test_clock += 60001; }
static uint32_t slow_gate(lv_display_t *d) { (void)d; s_test_clock += 60001; return 1; }
static void *worker_draws(void *obj)
{
    for (unsigned i = 0; i < 2000; i++) lv_refr_profile_draw_event(obj, s_test_clock - 1);
    return NULL;
}
int main(void)
{
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = lv_display_create(120, 120); assert(display);
    static uint8_t buffer[120 * 120 * 2];
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_t *root = lv_obj_create(lv_screen_active());
    lv_refr_profile_tag(root, "screen", 18);
    lv_obj_t *label = lv_label_create(root); lv_label_set_text(label, "PRIVATE-CONTENT");
    size_t allocations = home_memory_allocations();
    bool frame = lv_refr_profile_begin(display); assert(frame);
    s_test_clock += 50000; lv_refr_profile_end(frame); assert(!s_refresh_lines);
    frame = lv_refr_profile_begin(display); assert(frame);
    assert(!lv_refr_profile_begin(display));
    uint64_t started = lv_refr_profile_start(); s_test_clock += 20000;
    lv_refr_profile_record(LV_REFR_PROF_ROUND, label, started, 0);
    started = lv_refr_profile_start(); s_test_clock += 31001;
    lv_refr_profile_draw_event(label, started);
    lv_refr_profile_hit(LV_REFR_PROF_MASK_FALLBACK, label);
    lv_refr_profile_end(false); assert(!s_refresh_lines);
    lv_refr_profile_end(frame); assert(s_refresh_lines == 1);
    assert(strstr(s_log, "round_prepare_n=1 round_prepare_us=20000"));
    assert(strstr(s_log, "mask_fallback_n=1") && strstr(s_log, "nested=1"));
    assert(strstr(s_log, "top1=lv_label/screen:18/31001"));
    assert(home_memory_allocations() == allocations);
    lv_refr_profile_request(root, 18, "queued-source", 123);
    { LV_REFR_PROFILE_RENDER(root, 18, "render_async", 456); s_test_clock += 300000; }
    assert(strstr(s_render_log, "request=queued-source:123 request_surface=18 execute=render_async:456 total_us=300000"));
    lv_refr_profile_page(root, 18, "replace-site", 789); assert(s_render_lines == 2);
    assert(strstr(s_render_log, "phase=page_replace") && strstr(s_render_log, "request=queued-source:123"));
    /* A display refresh invokes the real begin/end and native draw hooks. */
    lv_obj_add_event_cb(label, slow_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
    assert(s_refresh_lines == 2 && strstr(s_log, "text_n="));
    assert(strstr(s_log, "screen:18") && !strstr(s_log, "PRIVATE-CONTENT"));
    lv_obj_remove_event_cb(label, slow_draw);
    /* Strings/owner metadata survive deletion until the frame is reported. */
    frame = lv_refr_profile_begin(display);
    started = lv_refr_profile_start(); s_test_clock += 60001;
    lv_refr_profile_draw_event(label, started); lv_obj_delete(root);
    lv_refr_profile_end(frame); assert(s_refresh_lines == 3);
    assert(strstr(s_log, "top1=lv_label/screen:18/60001"));
    lv_obj_t *many[140];
    for (unsigned i = 0; i < 140; i++) many[i] = lv_obj_create(lv_screen_active());
    allocations = home_memory_allocations(); frame = lv_refr_profile_begin(display);
    for (unsigned i = 0; i < 140; i++) {
        started = lv_refr_profile_start(); s_test_clock++;
        lv_refr_profile_draw_event(many[i], started);
    }
    s_test_clock += 60000; lv_refr_profile_end(frame);
    assert(strstr(s_log, "object_drops=12") && strstr(s_log, "top5="));
    assert(home_memory_allocations() == allocations);
    for (unsigned i = 0; i < 140; i++) lv_obj_delete(many[i]);
    label = lv_label_create(lv_screen_active());
    allocations = home_memory_allocations(); frame = lv_refr_profile_begin(display);
    s_test_clock++;
    pthread_t workers[2];
    for (unsigned i = 0; i < 2; i++) assert(!pthread_create(&workers[i], NULL, worker_draws, label));
    for (unsigned i = 0; i < 2; i++) assert(!pthread_join(workers[i], NULL));
    s_test_clock += 60000; lv_refr_profile_end(frame);
    assert(strstr(s_log, "sync_draw_n=4000 sync_draw_us=4000"));
    assert(strstr(s_log, "top1=lv_label/lvgl:-1/4000"));
    assert(home_memory_allocations() == allocations);
    lv_obj_delete(label);
    /* A slow gate/early return is still a slow display refresh callback. */
    lv_display_set_refresh_gate_cb(display, slow_gate);
    lv_obj_invalidate(lv_screen_active()); unsigned lines = s_refresh_lines;
    lv_display_refr_timer(lv_display_get_refr_timer(display));
    assert(s_refresh_lines == lines + 1 && strstr(s_log, "total_us=60001"));
    lv_display_set_refresh_gate_cb(display, NULL);
    lv_display_delete(display); lv_deinit();
    puts("refresh profile: threshold/kinds/top objects/privacy/no allocations/real refresh/concurrent counters passed");
    return 0;
}

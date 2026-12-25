"""Verify real-controller polling deadlines and IRQ early wake without hardware."""

import os
import shlex
import subprocess
import tempfile
from pathlib import Path


def main():
    component = Path(__file__).resolve().parents[2]
    source = (component / "orb_display_touch.c").read_text()

    def function(signature):
        start = source.index(signature)
        end = source.index("\n}", start) + len("\n}")
        return source[start:end]

    fixture = r"""
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <stdlib.h>
#include "orb_touch_ring.h"
typedef int esp_err_t;
typedef void lv_indev_t;
typedef struct { struct { int x, y; } point; int state; bool continue_reading; uint32_t timestamp; } lv_indev_data_t;
#define LV_INDEV_STATE_PRESSED 1
#define LV_INDEV_STATE_RELEASED 0
typedef void *esp_timer_handle_t;
typedef struct { void (*callback)(void *); const char *name; } esp_timer_create_args_t;
typedef struct { int x, y; } esp_lcd_touch_point_data_t;
#define TOUCH_POLL_MS 16
#define TOUCH_IDLE_MS 250
#define IRAM_ATTR
#define ESP_OK 0
#define ESP_LOGW(tag, message) ((void)0)
#define SCROLL_TRACE(kind, at, a, b) ((void)0)
#define portMAX_DELAY UINT32_MAX
#define portTICK_PERIOD_MS s_tick_ms
#define portENTER_CRITICAL(lock) do { (void)(lock); assert(!s_locked); s_locked = true; } while (0)
#define portEXIT_CRITICAL(lock) do { (void)(lock); assert(s_locked); s_locked = false; } while (0)
static unsigned s_tick_ms, s_reads, s_starts, s_stops, s_waits, s_signals, s_deadline;
static unsigned s_wakes, s_indev_reads, s_count = 3;
static bool s_fail_alloc, s_locked, s_early, s_sleep_eligible, s_timer_active;
static int s_errors[32];
static bool s_samples[32] = {true, true, false};
static int s_touch_lock, s_touch_irq = 1, s_tp = 2;
static atomic_bool s_touch_ready;

static bool orb_display_sleep_poll(void) { return s_sleep_eligible; }
static void orb_display_wake(void) { s_wakes++; }
static void *s_touch_indev = (void *)3;
static orb_touch_ring_t *s_touch;
static unsigned s_cancels, s_allocations, s_frees, s_board_calls, s_task_calls;
static bool s_fail_ring, s_fail_semaphore, s_fail_board, s_fail_task;
typedef void lv_display_t;
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define pdPASS 1
static void *heap_caps_calloc(size_t n, size_t bytes, unsigned caps) {
    assert(n == 1 && bytes == sizeof(*s_touch) && caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (s_fail_ring) return NULL;
    s_allocations++; return calloc(n, bytes);
}
static void heap_caps_free(void *p) {assert(p); s_frees++; free(p);}
static int xSemaphoreCreateBinary(void) { return s_fail_semaphore ? 0 : 1; }
static void on_touch_irq(void *arg) {(void)arg;}
static int orb_board_touch_new(int *tp, void (*irq)(void *), void *arg) {
    s_board_calls++; assert(irq == on_touch_irq && !arg); *tp=2; return s_fail_board ? -1 : 0;
}
static void touch_task(void *arg);
static int xTaskCreatePinnedToCore(void (*task)(void *),const char *name,unsigned stack,void *arg,unsigned priority,void *out,int core) {
    s_task_calls++; assert(task==touch_task && !strcmp(name,"touch") && stack==2560 && !arg && priority==5 && !out && core==0);
    return !s_fail_task;
}
static lv_indev_t *lv_indev_create(void) {return s_touch_indev;}
#define LV_INDEV_TYPE_POINTER 1
static void lv_indev_set_type(void *p,int type) {assert(p==s_touch_indev && type==LV_INDEV_TYPE_POINTER);}
static void lv_indev_set_display(void *p,void *display) {assert(p==s_touch_indev && display==(void *)4);}
static void touch_read(lv_indev_t *indev, lv_indev_data_t *data);
static void lv_indev_set_read_cb(void *p,void (*read)(lv_indev_t *,lv_indev_data_t *)) {assert(p==s_touch_indev && read==touch_read);}
static void lv_indev_wait_release(void *indev) { assert(indev == s_touch_indev); s_cancels++; }
static void lv_indev_read(void *indev) {
    assert(indev == s_touch_indev); s_indev_reads++;
    lv_indev_data_t data;
    do { touch_read(indev, &data); } while (data.continue_reading);
}
static int64_t esp_timer_get_time(void) { return 1000000 + s_reads * 16000; }
static jmp_buf s_done;
static int esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out) {
    assert(args->callback && !strcmp(args->name, "touch_poll"));
    if (s_fail_alloc) return -1;
    *out = (void *)1; return ESP_OK;
}
static int esp_timer_start_once(esp_timer_handle_t timer, unsigned us) {
    assert(timer == (void *)1 && !s_fail_alloc && !s_locked);
    assert(us == 16000 || us == 250000);
    s_deadline = us; s_starts++; s_timer_active = true; return ESP_OK;
}
static void esp_timer_stop(esp_timer_handle_t timer) {
    assert(timer == (void *)1); s_stops++; s_timer_active = false;
}
static void xSemaphoreGive(int semaphore) { assert(semaphore == s_touch_irq); s_signals++; }
static void xSemaphoreGiveFromISR(int semaphore, void *woken) {
    assert(semaphore == s_touch_irq && !woken); s_signals++;
}
static int xSemaphoreTake(int semaphore, unsigned ticks) {
    assert(semaphore == s_touch_irq && !s_locked);
    if (s_reads == s_count) longjmp(s_done, 1);
    s_waits++;
    if (s_sleep_eligible && !s_touch->pressed) {
        assert(ticks == portMAX_DELAY && !s_timer_active);
    } else if (s_fail_alloc) {
        unsigned ms = s_touch->pressed ? TOUCH_POLL_MS : TOUCH_IDLE_MS;
        assert(ticks * s_tick_ms >= ms && ticks * s_tick_ms < ms + s_tick_ms);
    } else {
        assert(ticks == portMAX_DELAY && s_deadline);
        /* IRQ can wake before its fallback deadline. The task cancels the
         * timer and reads fresh state rather than waiting another poll. */
        if (s_early) assert(s_deadline > 1000);
    }
    return 1;
}
static int esp_lcd_touch_read_data(int touch) {
    assert(touch == s_tp && !s_locked);
    if (s_errors[s_reads]) return s_errors[s_reads++];
    return ESP_OK;
}
static void esp_lcd_touch_get_data(int touch, esp_lcd_touch_point_data_t *point, uint8_t *count, unsigned max) {
    assert(touch == s_tp && max == 1 && !s_locked);
    point->x = 200 + s_reads; point->y = 300 - s_reads;
    *count = s_samples[s_reads];
    s_reads++;
}
"""
    fixture += function("static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)") + "\n"
    fixture += function("static void touch_poll_ready(void *arg)") + "\n"
    fixture += function("static void touch_task(void *arg)")
    fixture += "\n" + function("bool orb_display_touch_ready(void)")
    fixture += "\n" + function("void IRAM_ATTR orb_display_touch_sleep_wake(void)")
    fixture += "\n" + function("void orb_display_touch_sleep_changed(void)")
    fixture += "\n" + function("void orb_display_touch_service(void)")
    fixture += "\n" + function("bool orb_display_touch_pressed(void)")
    fixture += "\n" + function(
        "void orb_display_touch_start(lv_display_t *display, unsigned priority)"
    )
    fixture += r"""
int main(void) {
    assert(!orb_display_touch_pressed()); orb_display_touch_service();
    s_fail_ring = true; orb_display_touch_start((void *)4, 5);
    assert(!s_touch && !s_board_calls && !s_task_calls);
    s_fail_ring = false; s_fail_semaphore = true; orb_display_touch_start((void *)4, 5);
    assert(!s_touch && !s_board_calls && s_frees == s_allocations);
    s_fail_semaphore = false; s_fail_board = true; orb_display_touch_start((void *)4, 5);
    assert(!s_touch && s_board_calls == 1 && !s_task_calls && s_frees == s_allocations);
    s_fail_board = false; s_fail_task = true; orb_display_touch_start((void *)4, 5);
    assert(!s_touch && s_task_calls == 1 && s_frees == s_allocations);
    s_fail_task = false; orb_display_touch_start((void *)4, 5);
    assert(s_touch && s_touch->delivered.kind == ORB_TOUCH_UP && orb_display_touch_ready());
    assert(s_signals == 1); s_signals = 0; atomic_store(&s_touch_ready, false);
    for (s_tick_ms = 1; s_tick_ms <= 10; s_tick_ms += 9) {
        for (unsigned failed = 0; failed < 2; failed++) {
            for (unsigned early = 0; early < 2; early++) {
                memset(s_touch, 0, sizeof(*s_touch));
                s_fail_alloc = failed; s_early = early;
                s_reads = s_starts = s_stops = s_waits = 0;
                s_wakes = 0; s_timer_active = false;
                if (!setjmp(s_done)) touch_task(NULL);
                assert(s_reads == 3 && s_waits == 3 && !s_locked && !s_touch->pressed);
                assert(s_touch->count == 3);
                orb_display_touch_service();
                assert(s_touch->delivered.x == 201 && s_touch->delivered.y == 299);
                if (failed) assert(!s_starts && !s_stops);
                else assert(s_starts == 4 && s_stops == 3);
                assert(s_wakes == 3);
            }
        }
    }
    /* One configuration kick reads an unchanged idle controller. Then a real
     * IRQ publishes first contact, held samples and release at the old16ms. */
    s_count = 4; s_samples[0] = false; s_samples[1] = s_samples[2] = true; s_samples[3] = false;
    for (unsigned failed = 0; failed < 2; failed++) {
        memset(s_touch, 0, sizeof(*s_touch));
        s_reads = s_starts = s_stops = s_waits = s_wakes = 0;
        s_fail_alloc = failed; s_sleep_eligible = true;
        s_timer_active = false;
        if (!setjmp(s_done)) touch_task(NULL);
        assert(s_reads == 4 && s_waits == 4 && s_wakes == 3 && !s_timer_active);
        assert(s_starts == (failed ? 0u : 2u) && s_stops == s_starts);
        assert(s_touch->count == 3);
        s_indev_reads = 0;
        orb_display_touch_service(); assert(!s_touch->count && s_indev_reads == 1);
        orb_display_touch_service(); assert(s_indev_reads == 1);
    }
    /* Backlogged tap then drag: exact edge order and capture times survive
     * an indefinitely stalled UI; only adjacent MOVEs are coalesced. */
    memset(s_touch, 0, sizeof(*s_touch));
    assert(orb_touch_ring_sample(s_touch, 10, 20, true, 1000));
    assert(orb_touch_ring_sample(s_touch, 30, 40, false, 2000));
    assert(orb_touch_ring_sample(s_touch, 50, 60, true, 3000));
    for (unsigned i = 0; i < 1000; i++) orb_touch_ring_sample(s_touch, i, 60, true, 4000 + i);
    assert(s_touch->count == 4);
    lv_indev_data_t data;
    touch_read(s_touch_indev, &data); assert(data.state == 1 && data.timestamp == 1 && data.continue_reading);
    touch_read(s_touch_indev, &data); assert(data.state == 0 && data.timestamp == 2 && data.point.x == 10);
    touch_read(s_touch_indev, &data); assert(data.state == 1 && data.timestamp == 3);
    touch_read(s_touch_indev, &data); assert(data.state == 1 && data.point.x == 999 && !data.continue_reading);
    /* A full edge-only queue cancels instead of producing a click. */
    memset(s_touch, 0, sizeof(*s_touch));
    for (unsigned i = 0; i < ORB_TOUCH_RING_SIZE; i++)
        orb_touch_ring_sample(s_touch, i, 0, !(i % 2), i);
    orb_touch_ring_sample(s_touch, 5, 0, true, 100);
    assert(s_touch->count == 1 && s_touch->blocked);
    touch_read(s_touch_indev, &data); assert(data.state == 0 && s_cancels == 1);
    assert(!orb_touch_ring_sample(s_touch, 5, 0, true, 101));
    assert(!orb_touch_ring_sample(s_touch, 5, 0, false, 102));
    assert(orb_touch_ring_sample(s_touch, 5, 0, true, 103));
    touch_read(s_touch_indev, &data); assert(data.state == 1);
    /* A single unavailable sample cannot release a held control. */
    memset(s_touch, 0, sizeof(*s_touch));
    s_sleep_eligible = false; s_tick_ms = 1; s_fail_alloc = false;
    s_count = 3; s_reads = 0; s_errors[1] = -1;
    s_samples[0] = true; s_samples[2] = false;
    if (!setjmp(s_done)) touch_task(NULL);
    assert(!s_touch->blocked && s_touch->count == 2);
    touch_read(s_touch_indev, &data); assert(data.state == 1);
    touch_read(s_touch_indev, &data); assert(data.state == 0);
    memset(s_errors, 0, sizeof(s_errors));
    /* On the real sampler path, failures never consume stale driver points.
     * At 100 ms the held contact is cancelled, and a still-held recovery
     * sample is suppressed until a confirmed no-contact frame arrives. */
    memset(s_touch, 0, sizeof(*s_touch));
    s_sleep_eligible = false; s_tick_ms = 1; s_fail_alloc = false;
    s_count = 10; s_reads = 0;
    s_samples[0] = true;
    for (unsigned i = 1; i < 9; i++) s_errors[i] = -1;
    s_samples[9] = true;
    if (!setjmp(s_done)) touch_task(NULL);
    assert(s_touch->blocked && s_touch->count == 1);
    unsigned cancels = s_cancels;
    touch_read(s_touch_indev, &data); assert(data.state == 0 && s_cancels == cancels + 1);
    assert(!orb_touch_ring_sample(s_touch, 8, 9, false, 2000000));
    assert(orb_touch_ring_sample(s_touch, 8, 9, true, 2010000));
    /* The full queue can shed an old MOVE while preserving every edge. */
    memset(s_touch, 0, sizeof(*s_touch));
    orb_touch_ring_sample(s_touch, 1, 1, true, 1);
    orb_touch_ring_sample(s_touch, 2, 2, true, 2);
    orb_touch_ring_sample(s_touch, 2, 2, false, 3);
    for (unsigned i = 3; i < ORB_TOUCH_RING_SIZE; i++)
        orb_touch_ring_sample(s_touch, i, 0, i % 2, i + 1);
    assert(s_touch->count == ORB_TOUCH_RING_SIZE);
    orb_touch_ring_sample(s_touch, 40, 0, false, 40);
    assert(s_touch->count == ORB_TOUCH_RING_SIZE && !s_touch->blocked);
    orb_touch_event_t event;
    assert(orb_touch_ring_pop(s_touch, &event) && event.kind == ORB_TOUCH_DOWN);
    assert(orb_touch_ring_pop(s_touch, &event) && event.kind == ORB_TOUCH_UP);
    assert(!orb_display_touch_ready());
    atomic_store(&s_touch_ready, true); assert(orb_display_touch_ready());
    orb_display_touch_sleep_changed(); assert(s_signals == 1);
    touch_poll_ready(NULL); assert(s_signals == 2);
    unsigned reads = s_reads;
    orb_display_touch_sleep_wake(); assert(s_signals == 3 && s_reads == reads);
    heap_caps_free(s_touch); assert(s_allocations == s_frees);
    puts("touch poll:16ms held cadence, IRQ-only sleep idle, unchanged reads silent, pending physical indev and fallback passed");
}
"""
    with tempfile.TemporaryDirectory(prefix="orb-touch-poll-") as temporary:
        directory = Path(temporary)
        path = directory / "touch.c"
        path.write_text(fixture)
        binary = directory / "touch"
        subprocess.run(
            [
                *shlex.split(os.environ.get("CC", "cc")),
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                f"-I{component}",
                str(path),
                "-o",
                str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
    subprocess.run(
        [
            "python3",
            str(
                Path(__file__).resolve().parents[3] / "orb_touch_cst9217/tests/host/test_driver.py"
            ),
        ],
        check=True,
    )

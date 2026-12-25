/* Execute production bench_launch through real shell/timers. Panel completions
 * and RTOS waits are virtual: these checks cannot establish device latency. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "orb_display.h"
#include "orb_fonts.h"
#include "orb_model.h"
#include "orb_open_source.h"
#include "orb_shell.h"
#include "orb_shell_services.h"
#include "orb_ui.h"
#include "orb_apps.h"
#include "orb_games.h"
#include "orb_app_play.h"
#include "sim_display.h"

static uint32_t s_now;
static orb_shell_t *s_shell;
static orb_display_response_t s_response;
static orb_display_counters_t s_counters;
static uint32_t s_token, s_frame_token;
static bool s_frame_settled, s_rendering, s_bench_active;
static bool s_fail_alloc, s_fail_drain, s_fail_transfer, s_suppress_render;
static unsigned s_allocations;
static int s_done;
typedef int *SemaphoreHandle_t;
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define MALLOC_CAP_DMA 8
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)

static uint32_t tick(void) { return s_now; }
static int64_t esp_timer_get_time(void) { return (int64_t)s_now * 1000; }
static size_t heap_caps_get_free_size(int caps) { (void)caps; return 1024 * 1024; }
static void *heap_caps_calloc(size_t n, size_t size, int caps)
{
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (s_fail_alloc) return NULL;
    void *p = calloc(n, size);
    if (p) s_allocations++;
    return p;
}
static void heap_caps_free(void *p) { if (p) { assert(s_allocations); s_allocations--; free(p); } }
static SemaphoreHandle_t xSemaphoreCreateBinary(void) { return &s_done; }
static void xSemaphoreGive(SemaphoreHandle_t sem) { *sem = 1; }
static int xSemaphoreTake(SemaphoreHandle_t sem, unsigned timeout);

static bool command_reply_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int written = vprintf(format, args);
    va_end(args);
    return written >= 0;
}

void orb_display_counters(orb_display_counters_t *out) { *out = s_counters; }
void orb_display_accounting(orb_display_accounting_t *out) { memset(out, 0, sizeof(*out)); }
bool orb_display_accounting_active(void) { return false; }
bool orb_display_drain(void) { return !s_fail_drain; }
uint32_t orb_display_response_begin(int64_t input_us, const lv_area_t *a)
{
    s_response = (orb_display_response_t){.token = ++s_token, .input_us = input_us,
        .x1 = a ? a->x1 : 0, .y1 = a ? a->y1 : 0, .x2 = a ? a->x2 : 465, .y2 = a ? a->y2 : 465, .causal = true};
    s_frame_token = s_token;
    s_frame_settled = false;
    return s_token;
}
void orb_display_response_settled(uint32_t token) { assert(token == s_response.token); s_response.settled = true; }
void orb_display_response_snapshot(orb_display_response_t *out) { *out = s_response; }
void orb_display_response_end(uint32_t token) { if (token == s_response.token) s_response.token = 0; }
bool orb_fs_valid_app_id(const char *id)
{
    return id && *id;
}
bool orb_fs_ready(void) { return false; }
esp_err_t orb_fs_app_prepare(const char *id)
{
    return orb_fs_valid_app_id(id) ? ESP_OK : ESP_ERR_INVALID_ARG;
}
esp_err_t orb_fs_read(const char *id, const char *key, void *data, size_t capacity, size_t *size)
{
    (void)id; (void)key; (void)data; (void)capacity;
    if (size) *size = 0;
    return ESP_ERR_NOT_FOUND;
}
esp_err_t orb_fs_write(const char *id, const char *key, const void *data, size_t size)
{
    (void)id; (void)key; (void)data; (void)size;
    return ESP_OK;
}

#define ORB_SIM_HOST_TEST 1
#include "devtools_launch_benchmark.inc"

static bool benchmark_launch(const char *name)
{
    return orb_devtools_benchmark_launch(s_shell, s_bench_active, command_reply_printf, name);
}

static void panel(lv_event_t *event)
{
    int64_t now = esp_timer_get_time();
    switch (lv_event_get_code(event)) {
    case LV_EVENT_RENDER_START:
        s_rendering = true;
        s_frame_token = s_response.token;
        s_frame_settled = s_response.settled;
        break;
    case LV_EVENT_FLUSH_START: {
        const lv_area_t *a = lv_event_get_param(event);
        orb_response_complete(&s_response, s_frame_token, s_frame_settled,
                              a->x1, a->y1, a->x2, a->y2, now, true, false);
        if (s_fail_transfer && s_frame_token) { s_counters.transfer_errors++; s_fail_transfer = false; }
        break;
    }
    case LV_EVENT_REFR_READY:
        if (!s_rendering) break;
        s_rendering = false;
        s_counters.frames++;
        orb_response_complete(&s_response, s_frame_token, s_frame_settled,
                              0, 0, 465, 465, now, true, true);
        break;
    default: break;
    }
}

static void poll_apps(void)
{
    orb_shell_apps_service();
    orb_app_input_t input = {.now_us = esp_timer_get_time()};
    orb_apps_poll_input(&input, false, true);
    orb_shell_apps_publish();
}

static int xSemaphoreTake(SemaphoreHandle_t sem, unsigned timeout)
{
    unsigned end = s_now + timeout;
    while (!*sem && s_now < end) {
        s_now += 5;
        orb_shell_poll(s_shell);
        poll_apps();
        if (s_suppress_render) lv_timer_pause(lv_display_get_refr_timer(lv_display_get_default()));
        lv_timer_handler();
    }
    if (!*sem) return 0;
    *sem = 0;
    return pdTRUE;
}

static void settle(void)
{
    for (unsigned i = 0; i < 60; i++) {
        s_now += 20;
        orb_shell_poll(s_shell);
        poll_apps();
        lv_timer_handler();
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create();
    assert(display);
    orb_ui_init(NULL);
    assert(orb_model_init());
    orb_model_load_demo();
    orb_model_set_connection(true, true);
    assert(orb_app_play_init());
    orb_apps_init(ORB_APP_NEEDS_IMU | ORB_APP_NEEDS_STORAGE);
    orb_shell_t *shell = orb_shell_create(lv_screen_active(), NULL, NULL);
    assert(shell);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .battery_pct = 80, .rssi = -54, .usb = true, .brightness = 70};
    snprintf(status.clock_time, sizeof(status.clock_time), "10:09");
    orb_shell_update(shell, &status);
    lv_display_add_event_cb(display, panel, LV_EVENT_ALL, NULL);
    s_shell = shell;
    settle();

    /* Validation and rejection checks */
    assert(!benchmark_launch("unknown"));
    assert(!benchmark_launch(NULL));

    s_fail_alloc = true;
    assert(!benchmark_launch("marble"));
    s_fail_alloc = false;

    s_bench_active = true;
    assert(!benchmark_launch("marble"));
    s_bench_active = false;

    /* Launch all 5 games from Play */
    orb_shell_navigate(shell, ORB_SHELL_PLAY);
    settle();
    assert(orb_shell_surface(shell) == ORB_SHELL_PLAY);
    const char *games[] = {"marble", "beads", "orbit", "ring-snake", "pop"};
    for (unsigned i = 0; i < 5; i++) {
        assert(benchmark_launch(games[i]));
        assert(!s_launch && !s_allocations && !s_response.token);
        assert(orb_shell_surface(shell) == ORB_SHELL_PLAY);
        assert(!orb_apps_active());
        settle();
    }

    /* Launch from another surface (Face), ensuring restoration */
    orb_shell_navigate(shell, ORB_SHELL_FACE);
    settle();
    assert(orb_shell_surface(shell) == ORB_SHELL_FACE);
    assert(benchmark_launch("orbit"));
    assert(!s_launch && !s_allocations && !s_response.token);
    assert(orb_shell_surface(shell) == ORB_SHELL_FACE);
    assert(!orb_apps_active());
    settle();

    /* Launch from Apps, ensuring restoration */
    orb_shell_navigate(shell, ORB_SHELL_APPS);
    settle();
    assert(orb_shell_surface(shell) == ORB_SHELL_APPS);
    assert(benchmark_launch("pop"));
    assert(!s_launch && !s_allocations && !s_response.token);
    assert(orb_shell_surface(shell) == ORB_SHELL_APPS);
    assert(!orb_apps_active());
    settle();

    orb_shell_destroy(shell);
    orb_glass_cache_clear();
    printf("launch_benchmark: all 5 games launched, measured, returned and verified\n");
    return 0;
}

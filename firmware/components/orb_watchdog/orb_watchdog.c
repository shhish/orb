#include "orb_watchdog.h"
#include "watchdog_policy.h"

#include <string.h>
#include <stdatomic.h>
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/soc.h"
#include "soc/extmem_reg.h"

#define RECEIPT_MAGIC 0x4f524257u
static const char *TAG = "watchdog";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_progress_at, s_lock_at, s_display_at;
static uint32_t s_progress, s_depth;
static bool s_started, s_awake, s_display_fault, s_ui_subscribed;
static TaskHandle_t s_ui, s_owner_task;
static char s_owner[17];
/* Internal DRAM, also readable when panic has stopped the other CPU. */
static DRAM_ATTR orb_watchdog_breadcrumb_t s_snapshot;
static RTC_NOINIT_ATTR struct {
    volatile uint32_t magic;
    orb_watchdog_breadcrumb_t data;
} s_receipt;
static orb_watchdog_breadcrumb_t s_previous;
static bool s_have_previous;

/* Writers already serialize their tiny updates with s_lock. Publish atomic
 * words so the timer never waits for that lock (or reads a torn 64-bit time on
 * Xtensa). A racing writer defers one check instead of producing a torn
 * observation or falsely expiring a heartbeat that has just advanced. */
typedef struct {
    int64_t progress_at, lock_at, display_at;
    uint32_t progress, depth;
    bool awake, display_fault;
    char owner[17];
} observation_t;
enum { OBSERVATION_WORDS = sizeof(observation_t) / sizeof(uint32_t) };
_Static_assert(sizeof(observation_t) % sizeof(uint32_t) == 0, "whole observation words");
static DRAM_ATTR atomic_uint s_sequence, s_words[OBSERVATION_WORDS];

static void publish(void)
{
    observation_t observation = {
        .progress_at = s_progress_at, .lock_at = s_lock_at, .display_at = s_display_at,
        .progress = s_progress, .depth = s_depth, .awake = s_awake,
        .display_fault = s_display_fault,
    };
    memcpy(observation.owner, s_owner, sizeof(s_owner));
    uint32_t words[OBSERVATION_WORDS];
    memcpy(words, &observation, sizeof(words));
    /* Sequential consistency also orders the odd marker before payload writes
     * and the reader's payload loads before its final sequence check. */
    atomic_fetch_add(&s_sequence, 1);
    for (unsigned i = 0; i < OBSERVATION_WORDS; i++) atomic_store(&s_words[i], words[i]);
    atomic_fetch_add(&s_sequence, 1);
}

static uint32_t age_ms(int64_t now, int64_t then)
{
    if (!then) return UINT32_MAX;
    uint64_t age = now > then ? (uint64_t)(now - then) / 1000 : 0;
    return age > UINT32_MAX ? UINT32_MAX : (uint32_t)age;
}

/* Called only by the LVGL general mutex, while its ownership is exclusive.
 * Recursion extends depth but must never restart the outer hold deadline. */
void orb_watchdog_lv_lock(const char *owner)
{
    portENTER_CRITICAL(&s_lock);
    TaskHandle_t owner_task = xTaskGetCurrentTaskHandle();
    if (!s_depth || s_owner_task != owner_task) {
        s_depth = 1;
        s_lock_at = esp_timer_get_time();
        s_owner_task = xTaskGetCurrentTaskHandle();
        unsigned i = 0;
        while (i < 16 && owner[i]) {
            unsigned char ch = owner[i];
            s_owner[i++] = ch >= 32 && ch <= 126 ? ch : '?';
        }
        s_owner[i] = 0;
    } else s_depth++;
    publish();
    portEXIT_CRITICAL(&s_lock);
}

void orb_watchdog_lv_unlock(void)
{
    portENTER_CRITICAL(&s_lock);
    if (s_depth && s_owner_task == xTaskGetCurrentTaskHandle() && !--s_depth) {
        s_lock_at = 0;
        s_owner_task = NULL;
        s_owner[0] = 0;
    }
    publish();
    portEXIT_CRITICAL(&s_lock);
}

static unsigned sample(void)
{
    int64_t now = esp_timer_get_time();
    unsigned sequence = atomic_load(&s_sequence);
    if (sequence & 1) return 0;
    uint32_t words[OBSERVATION_WORDS];
    for (unsigned i = 0; i < OBSERVATION_WORDS; i++) words[i] = atomic_load(&s_words[i]);
    if (sequence != atomic_load(&s_sequence)) return 0;
    observation_t state;
    memcpy(&state, words, sizeof(state));
    unsigned fault = orb_watchdog_expired(state.awake, now - state.progress_at, state.depth,
                                          now - state.lock_at, state.display_fault);
    s_snapshot = (orb_watchdog_breadcrumb_t){
        .fault = fault, .progress = state.progress,
        .progress_age_ms = age_ms(now, state.progress_at),
        .lock_hold_ms = state.depth ? age_ms(now, state.lock_at) : 0,
        .display_age_ms = age_ms(now, state.display_at), .uptime_ms = now / 1000,
    };
    memcpy(s_snapshot.lock_owner, state.owner, sizeof(state.owner));
    return fault;
}

/* orb_display owns the UI task; a weak reference keeps this component free of a
 * display dependency (host tests and display-less images link without it). */
#ifdef ESP_PLATFORM
#include "esp_log.h"
extern uintptr_t orb_display_ui_callback(int64_t *since_us) __attribute__((weak));

static void report(void)
{
    int64_t since = 0;
    uintptr_t callback = orb_display_ui_callback ? orb_display_ui_callback(&since) : 0;
    /* One line naming the stalled LVGL callback, symbolized from the archived ELF. */
    ESP_EARLY_LOGE(TAG, "liveness: fault=%u lock_owner=%s hold=%u ms ui_callback=%p for %lld ms",
                   (unsigned)s_snapshot.fault, s_snapshot.lock_owner, (unsigned)s_snapshot.lock_hold_ms,
                   (void *)callback, callback ? (long long)((esp_timer_get_time() - since) / 1000) : 0LL);
}
#else
static void report(void) {}
#endif

static void supervisor(void *arg)
{
    (void)arg;
    if (sample()) {
        report();
        esp_system_abort("Orb liveness deadline");
    }
}

esp_err_t orb_watchdog_start(void)
{
    if (s_started) return ESP_OK;
    esp_reset_reason_t reason = esp_reset_reason();
    s_have_previous = s_receipt.magic == RECEIPT_MAGIC &&
        (reason == ESP_RST_PANIC || reason == ESP_RST_TASK_WDT ||
         reason == ESP_RST_INT_WDT || reason == ESP_RST_WDT);
    if (s_have_previous) s_previous = s_receipt.data;
    s_receipt.magic = 0; /* Never attribute an earlier boot's receipt to this one. */
    /* Reuse IDF's internal-stack timer task instead of reserving another 3 KiB.
     * Missed sleep ticks need one observation, not a burst of stale checks. */
    esp_timer_handle_t timer;
    const esp_timer_create_args_t args = {
        .callback = supervisor, .name = "orb_watchdog", .dispatch_method = ESP_TIMER_TASK,
        .skip_unhandled_events = true,
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &timer), TAG, "timer");
    esp_err_t err = esp_timer_start_periodic(timer, 100000);
    if (err != ESP_OK) {
        esp_timer_delete(timer);
        return err;
    }
    s_started = true;
    return ESP_OK;
}

void orb_watchdog_ui_start(void)
{
    s_ui = xTaskGetCurrentTaskHandle();
    orb_watchdog_awake(true);
}

void orb_watchdog_awake(bool awake)
{
    /* Called by the UI itself before sleep/after wake, never by a foreign task.
     * A sleeping UI has no handler deadline and must not trip TWDT. */
    if (s_ui && awake != s_ui_subscribed) {
        if (awake) ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
        else ESP_ERROR_CHECK(esp_task_wdt_delete(NULL));
        s_ui_subscribed = awake;
    }
    portENTER_CRITICAL(&s_lock);
    if (awake && !s_awake) s_progress_at = esp_timer_get_time();
    s_awake = awake;
    publish();
    portEXIT_CRITICAL(&s_lock);
}

void orb_watchdog_progress(void)
{
    portENTER_CRITICAL(&s_lock);
    s_progress++;
    s_progress_at = esp_timer_get_time();
    publish();
    portEXIT_CRITICAL(&s_lock);
    if (s_ui_subscribed) ESP_ERROR_CHECK(esp_task_wdt_reset());
}

void orb_watchdog_display_complete(void)
{
    portENTER_CRITICAL(&s_lock);
    s_display_at = esp_timer_get_time();
    publish();
    portEXIT_CRITICAL(&s_lock);
}

_Noreturn void orb_watchdog_display_fault(void)
{
    portENTER_CRITICAL(&s_lock);
    s_display_fault = true;
    publish();
    portEXIT_CRITICAL(&s_lock);
    /* Preserve all buffers/descriptors and their current ownership until reset. */
    for (;;) vTaskDelay(pdMS_TO_TICKS(100));
}

bool orb_watchdog_breadcrumb(orb_watchdog_breadcrumb_t *out)
{
    if (!out || !s_have_previous) return false;
    *out = s_previous;
    return true;
}

void __real_esp_panic_handler(panic_info_t *info);
void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    /* Panic can interrupt s_lock's owner: no locks, allocation, logging or LVGL.
     * Word copies avoid a flash-resident libc call while caches are unavailable.
     * IDF has already stopped the other CPU at this boundary. */
    s_receipt.magic = 0;
    volatile uint32_t *dst = (volatile uint32_t *)&s_receipt.data;
    const volatile uint32_t *src = (const volatile uint32_t *)&s_snapshot;
    for (unsigned i = 0; i < sizeof(s_snapshot) / sizeof(uint32_t); i++) dst[i] = src[i];
    s_receipt.data.cache_illegal = REG_READ(EXTMEM_CACHE_ILG_INT_ST_REG);
    s_receipt.data.cache_access0 = REG_READ(EXTMEM_CORE0_ACS_CACHE_INT_ST_REG);
    s_receipt.data.cache_access1 = REG_READ(EXTMEM_CORE1_ACS_CACHE_INT_ST_REG);
    s_receipt.magic = RECEIPT_MAGIC;
    __real_esp_panic_handler(info);
}

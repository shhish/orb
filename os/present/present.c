/*
 * One frame: the app hands over a display list; a worker on each core claims
 * changed bands and draws them into internal DMA buffers; one sender writes
 * them in order, starting at the panel's tearing-effect edge so the write runs
 * ahead of the scan.
 */
#include "present.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "orb_board.h"

#define BUFFERS 4
#define BAND_BYTES (GFX_SIZE * GFX_BAND_ROWS * 2)

static uint8_t *s_buf[BUFFERS];
static QueueHandle_t s_free;
static TaskHandle_t s_workers[2], s_sender;
static SemaphoreHandle_t s_te, s_ready_sem, s_sent, s_drawn;

static const gfx_frame_t *s_frame;
static uint8_t s_dirty[GFX_BANDS];
static int s_dirty_count;
static atomic_int s_next, s_workers_done;
static _Atomic(uint8_t *) s_ready[GFX_BANDS];
static uint32_t s_shown[GFX_BANDS];
static bool s_shown_valid;
static present_stats_t s_stats;
static atomic_uint s_render_us;
static int64_t s_te_at;
static atomic_uint s_period_us = 16667;
static atomic_uint s_refreshes;

static void IRAM_ATTR on_te(void *arg)
{
    BaseType_t woken = pdFALSE;
    int64_t now = esp_timer_get_time();
    uint32_t gap = (uint32_t)(now - s_te_at), period = atomic_load(&s_period_us);
    s_te_at = now;
    atomic_fetch_add(&s_refreshes, 1);
    if (gap > 12000 && gap < 22000) {       /* not across a panel sleep */
        atomic_store(&s_period_us, (period * 15 + gap + 8) / 16);
    }
    xSemaphoreGiveFromISR(s_te, &woken);
    portYIELD_FROM_ISR(woken);
}

static void worker(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            /* Take a buffer before claiming, so the sender's next band always
             * belongs to a worker that can finish it. */
            uint8_t *buf;
            xQueueReceive(s_free, &buf, portMAX_DELAY);
            int i = atomic_fetch_add(&s_next, 1);
            if (i >= s_dirty_count) {
                xQueueSend(s_free, &buf, portMAX_DELAY);
                break;
            }
            int64_t t0 = esp_timer_get_time();
            gfx_draw_band(s_frame, s_dirty[i], (gfx_color_t *)buf);
            atomic_fetch_add(&s_render_us, (unsigned)(esp_timer_get_time() - t0));
            atomic_store(&s_ready[i], buf);
            xSemaphoreGive(s_ready_sem);
        }
        if (atomic_fetch_add(&s_workers_done, 1) == 1) {
            xSemaphoreGive(s_drawn);    /* the frame's list is free again */
        }
    }
}

static void sender(void *arg)
{
    /* The panel's SPI interrupt lands on this task's core. */
    ESP_ERROR_CHECK(orb_board_panel_start(BAND_BYTES, NULL, NULL));
    xTaskNotifyGive((TaskHandle_t)arg);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint8_t *previous = NULL;
        for (int k = 0; k < s_dirty_count; k++) {
            uint8_t *buf;
            while (!(buf = atomic_load(&s_ready[k]))) {
                xSemaphoreTake(s_ready_sem, pdMS_TO_TICKS(100));
            }
            if (k == 0) {
                int64_t t0 = esp_timer_get_time();
                xSemaphoreTake(s_te, 0);
                xSemaphoreTake(s_te, pdMS_TO_TICKS(40));
                s_stats.te_wait_us = (uint32_t)(esp_timer_get_time() - t0);
                s_stats.refresh = atomic_load(&s_refreshes);
            }
            int x0, x1, y0, y1;
            gfx_band_span(s_dirty[k], &x0, &x1, &y0, &y1);
            size_t bytes = (size_t)(x1 - x0 + 1) * (y1 - y0 + 1) * 2;
            /* write() first drains the previous transfer, so only then is that
             * buffer free again. */
            ESP_ERROR_CHECK(orb_board_panel_write(x0, y0, x1, y1, buf, bytes));
            s_stats.bytes += bytes;
            if (previous) {
                xQueueSend(s_free, &previous, portMAX_DELAY);
            }
            previous = buf;
        }
        ESP_ERROR_CHECK(orb_board_panel_finish());
        if (previous) {
            xQueueSend(s_free, &previous, portMAX_DELAY);
        }
        xSemaphoreGive(s_sent);
    }
}

void present_init(void)
{
    s_free = xQueueCreate(BUFFERS, sizeof(uint8_t *));
    s_te = xSemaphoreCreateBinary();
    s_ready_sem = xSemaphoreCreateCounting(64, 0);
    s_sent = xSemaphoreCreateBinary();
    s_drawn = xSemaphoreCreateBinary();
    xSemaphoreGive(s_sent);
    xSemaphoreGive(s_drawn);
    for (int i = 0; i < BUFFERS; i++) {
        s_buf[i] = heap_caps_aligned_alloc(16, BAND_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        assert(s_buf[i]);
        xQueueSend(s_free, &s_buf[i], 0);
    }
    const gpio_config_t te = { .pin_bit_mask = 1ULL << ORB_LCD_TE_GPIO, .mode = GPIO_MODE_INPUT,
                               .intr_type = GPIO_INTR_POSEDGE };
    ESP_ERROR_CHECK(gpio_config(&te));
    esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    ESP_ERROR_CHECK(err == ESP_ERR_INVALID_STATE ? ESP_OK : err);
    ESP_ERROR_CHECK(gpio_isr_handler_add(ORB_LCD_TE_GPIO, on_te, NULL));

    xTaskCreatePinnedToCore(sender, "send", 4096, xTaskGetCurrentTaskHandle(), 20, &s_sender, 0);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    xTaskCreatePinnedToCore(worker, "draw0", 6144, NULL, 10, &s_workers[0], 0);
    xTaskCreatePinnedToCore(worker, "draw1", 6144, NULL, 10, &s_workers[1], 1);
}

void present_invalidate(void)
{
    s_shown_valid = false;
}

/*
 * Returns as soon as drawing has started, so the caller builds the next frame,
 * in another gfx_frame_t, while this one is drawn and sent. f must stay
 * untouched until the next call returns. Stats are the previous frame's.
 */
void present_frame(const gfx_frame_t *f, present_stats_t *stats)
{
    int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(s_drawn, portMAX_DELAY);     /* the previous frame is drawn */
    xSemaphoreTake(s_sent, portMAX_DELAY);      /* ... and on the panel */
    present_stats_t out = s_stats;
    out.render_us = atomic_load(&s_render_us);
    s_stats = (present_stats_t){0};
    atomic_store(&s_render_us, 0);
    s_frame = f;
    s_dirty_count = 0;
    for (int band = 0; band < GFX_BANDS; band++) {
        if (!s_shown_valid || s_shown[band] != f->band_hash[band]) {
            s_dirty[s_dirty_count++] = (uint8_t)band;
            s_shown[band] = f->band_hash[band];
        }
    }
    s_shown_valid = true;
    out.bands = (uint32_t)s_dirty_count;
    if (s_dirty_count) {
        for (int i = 0; i < GFX_BANDS; i++) {
            atomic_store(&s_ready[i], NULL);
        }
        atomic_store(&s_next, 0);
        atomic_store(&s_workers_done, 0);
        xTaskNotifyGive(s_sender);
        xTaskNotifyGive(s_workers[0]);
        xTaskNotifyGive(s_workers[1]);
    } else {
        xSemaphoreGive(s_sent);
        xSemaphoreGive(s_drawn);
    }
    out.total_us = (uint32_t)(esp_timer_get_time() - t0);
    if (stats) {
        *stats = out;
    }
}

float present_period(void)
{
    return atomic_load(&s_period_us) / 1e6f;
}

bool present_power(bool on)
{
    xSemaphoreTake(s_sent, portMAX_DELAY);
    orb_board_panel_awake(on);
    for (int i = 0; i < 100 && !orb_board_panel_ready(on); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        orb_board_panel_service();
    }
    s_shown_valid = false;      /* send it all again */
    bool done = orb_board_panel_ready(on);
    xSemaphoreGive(s_sent);
    return done;
}

/* The panel has one owner at a time: commands wait for the frame to leave. */
void present_brightness(int pct)
{
    xSemaphoreTake(s_sent, portMAX_DELAY);
    orb_board_panel_brightness(pct);
    xSemaphoreGive(s_sent);
}

/* The board driver calls this if the panel never completes a transfer. */
_Noreturn void orb_watchdog_display_fault(void)
{
    abort();
}

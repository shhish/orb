#include "orb_display.h"
#include "orb_display_touch.h"
#include "orb_touch_ring.h"
#include "orb_board.h"
#include "esp_lcd_touch.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>

#define TOUCH_POLL_MS 16    /* while a finger is down */
#define TOUCH_IDLE_MS 250   /* IRQ remains the prompt wake path. */
#if CONFIG_ORB_DISPLAY_SCROLL_TRACE
#define SCROLL_TRACE(kind, at, a, b) orb_display_scroll_trace_record(kind, at, a, b)
#else
#define SCROLL_TRACE(kind, at, a, b) ((void)0)
#endif
static const char *TAG = "display";
static lv_indev_t *s_touch_indev;
static esp_lcd_touch_handle_t s_tp;
static SemaphoreHandle_t s_touch_irq;
static atomic_bool s_touch_ready;

static portMUX_TYPE s_touch_lock = portMUX_INITIALIZER_UNLOCKED;
/* Only the sampler/UI touch this data, never the IRQ or a cache-off path.
 * The IRQ semaphore and producer/consumer spinlock stay in internal RAM. */
static orb_touch_ring_t *s_touch;
static void IRAM_ATTR on_touch_irq(void *arg)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_touch_irq, &woken);
    portYIELD_FROM_ISR(woken);
}

static void touch_poll_ready(void *arg)
{
    xSemaphoreGive(s_touch_irq);
}

/*
 * Reads the touch controller off the UI task: an I2C read takes milliseconds,
 * which the UI task would otherwise spend waiting instead of drawing. Idle, it
 * waits for the controller's interrupt (and reads now and then anyway, should
 * one be missed); while a finger is down it reads at the panel's pace until it
 * lifts.
 */
static void touch_task(void *arg)
{
    esp_timer_handle_t poll = NULL;
    const esp_timer_create_args_t poll_args = { .callback = touch_poll_ready, .name = "touch_poll" };
    if (esp_timer_create(&poll_args, &poll) != ESP_OK) {
        ESP_LOGW(TAG, "precise touch poll unavailable; using rounded-up RTOS ticks");
    }
    bool pressed = false;
    int64_t fault_us = 0;
    for (;;) {
        uint32_t poll_ms = pressed || fault_us ? TOUCH_POLL_MS : TOUCH_IDLE_MS;
        if (!pressed && !fault_us && orb_display_sleep_poll()) {
            xSemaphoreTake(s_touch_irq, portMAX_DELAY);
        } else if (poll && esp_timer_start_once(poll, poll_ms * 1000u) == ESP_OK) {
            xSemaphoreTake(s_touch_irq, portMAX_DELAY);
            /* An interrupt may beat the fallback timer. A pending callback is
             * harmless: it requests another controller read, not synthetic input. */
            esp_timer_stop(poll);
        } else {
            xSemaphoreTake(s_touch_irq, (poll_ms + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS);
        }
        esp_lcd_touch_point_data_t pt;
        uint8_t n = 0;
        esp_err_t err = esp_lcd_touch_read_data(s_tp);
        int64_t now_us = esp_timer_get_time();
        bool publish = false;
        if (err == ESP_OK) {
            esp_lcd_touch_get_data(s_tp, &pt, &n, 1);
            fault_us = 0;
            pressed = n > 0;
            portENTER_CRITICAL(&s_touch_lock);
            publish = orb_touch_ring_sample(s_touch, n ? pt.x : s_touch->delivered.x,
                n ? pt.y : s_touch->delivered.y, pressed, now_us);
            portEXIT_CRITICAL(&s_touch_lock);
        } else {
            /* Unavailable is not UP. A brief bus fault cannot click a held
             * control; after 100 ms cancel it and require a real release. */
            if (!fault_us) fault_us = now_us;
            if (pressed && now_us - fault_us >= 100000) {
                portENTER_CRITICAL(&s_touch_lock);
                orb_touch_ring_cancel(s_touch, now_us);
                portEXIT_CRITICAL(&s_touch_lock);
                pressed = false;
                publish = true;
            }
        }
        if (!publish) continue;
        /* This notifies ui directly: sampling must never wait for LVGL. */
        orb_display_wake();
        SCROLL_TRACE(n ? ORB_SCROLL_TRACE_TOUCH_SAMPLE : ORB_SCROLL_TRACE_TOUCH_RELEASE,
                     now_us, n ? pt.x : 0, n ? pt.y : 0);
    }
}

bool orb_display_touch_ready(void)
{
    return atomic_load(&s_touch_ready);
}

void IRAM_ATTR orb_display_touch_sleep_wake(void)
{
    if (s_touch_irq) xSemaphoreGiveFromISR(s_touch_irq, NULL);
}

void orb_display_touch_sleep_changed(void)
{
    if (s_touch_irq) xSemaphoreGive(s_touch_irq);
}

void orb_display_touch_service(void)
{
    if (!s_touch) return;
    portENTER_CRITICAL(&s_touch_lock);
    bool pending = s_touch->count > 0;
    portEXIT_CRITICAL(&s_touch_lock);
    if (pending && s_touch_indev) lv_indev_read(s_touch_indev);
}

bool orb_display_touch_pressed(void)
{
    if (!s_touch) return false;
    portENTER_CRITICAL(&s_touch_lock);
    bool pressed = s_touch->pressed;
    portEXIT_CRITICAL(&s_touch_lock);
    return pressed;
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    orb_touch_event_t sample;
    portENTER_CRITICAL(&s_touch_lock);
    bool fresh = orb_touch_ring_pop(s_touch, &sample);
    if (!fresh) sample = s_touch->delivered;
    data->continue_reading = s_touch->count > 0;
    portEXIT_CRITICAL(&s_touch_lock);
    /* wait_release sends PRESS_LOST and clears the active target before a
     * release can trigger CLICKED, including when UI was stalled at overflow. */
    if (fresh && sample.kind == ORB_TOUCH_CANCEL) lv_indev_wait_release(indev);
    data->point.x = sample.x;
    data->point.y = sample.y;
    data->state = sample.kind == ORB_TOUCH_DOWN || sample.kind == ORB_TOUCH_MOVE ?
        LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->timestamp = fresh ? (uint32_t)(sample.at_us / 1000) : 0;
    SCROLL_TRACE(data->state == LV_INDEV_STATE_PRESSED ? ORB_SCROLL_TRACE_INPUT_READ : ORB_SCROLL_TRACE_INPUT_RELEASE,
                 esp_timer_get_time(), data->point.x, data->point.y);
}

void orb_display_touch_start(lv_display_t *display, unsigned priority)
{
    s_touch = heap_caps_calloc(1, sizeof(*s_touch), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_touch) {
        ESP_LOGW(TAG, "no touch ring");
        return;
    }
    s_touch->delivered.kind = ORB_TOUCH_UP;
    s_touch_irq = xSemaphoreCreateBinary();
    if (s_touch_irq && orb_board_touch_new(&s_tp, on_touch_irq, NULL) == ESP_OK &&
        xTaskCreatePinnedToCore(touch_task, "touch", 2560, NULL, priority, NULL, 0) == pdPASS) {
        lv_indev_t *touch = lv_indev_create();
        s_touch_indev = touch;
        lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(touch, touch_read);
        lv_indev_set_display(touch, display);
        atomic_store(&s_touch_ready, true);
        /* Kick the reset/settling state machine even if the panel entered
         * sleep before its first IRQ (RESET is still asserted at startup). */
        xSemaphoreGive(s_touch_irq);
    } else {
        heap_caps_free(s_touch);
        s_touch = NULL;
        ESP_LOGW(TAG, "no touch");
    }

}

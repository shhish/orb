/*
 * SPDX-FileCopyrightText: 2015-2024 Espressif Systems (Shanghai) CO LTD
 * SPDX-FileCopyrightText: 2025 Waveshare
 * SPDX-License-Identifier: Apache-2.0
 *
 * Adapted from waveshare/esp_lcd_touch_cst9217 2.0.0, commit
 * 9daffb7168b3c093a330da700988a22092294eef (Waveshare-ESP32-components).
 * Orb replaces the panel-IO retry/reset path with bounded direct I2C and a
 * single nonblocking recovery state machine. Packet decoding is unchanged.
 */
#include "orb_touch_cst9217.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef enum { TOUCH_RESET_LOW, TOUCH_SETTLING, TOUCH_STARTING, TOUCH_READY, TOUCH_BACKOFF } touch_phase_t;
typedef struct {
    esp_lcd_touch_t base;
    i2c_master_dev_handle_t dev;
    touch_phase_t phase;
    int64_t next_us;
} orb_touch_t;
static const char *TAG = "orb_touch";

static esp_err_t reset_begin(orb_touch_t *touch)
{
    if (touch->base.config.rst_gpio_num == GPIO_NUM_NC) {
        touch->phase = TOUCH_SETTLING;
        touch->next_us = esp_timer_get_time() + 50000;
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(gpio_set_level(touch->base.config.rst_gpio_num,
        touch->base.config.levels.reset), TAG, "reset low");
    touch->phase = TOUCH_RESET_LOW;
    touch->next_us = esp_timer_get_time() + 10000;
    return ESP_OK;
}

static esp_err_t transfer_packet(orb_touch_t *touch, uint16_t reg, uint8_t *data, size_t size, bool read)
{
    /* CST9217 needs a STOP and 2 ms between address and data, unlike a normal
     * repeated-start register read. Both transfers share one deadline. */
    int64_t deadline_us = esp_timer_get_time() + 20000;
    const uint8_t address[] = {(uint8_t)(reg >> 8), (uint8_t)reg};
    ESP_RETURN_ON_ERROR(i2c_master_transmit(touch->dev, address, sizeof(address), 20), TAG, "address");
    vTaskDelay((2 + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS);
    int remaining_ms = (int)((deadline_us - esp_timer_get_time()) / 1000);
    if (remaining_ms <= 0) return ESP_ERR_TIMEOUT;
    esp_err_t err = read ? i2c_master_receive(touch->dev, data, size, remaining_ms) :
        i2c_master_transmit(touch->dev, data, size, remaining_ms);
    if (esp_timer_get_time() > deadline_us) return ESP_ERR_TIMEOUT;
    return err;
}

static esp_err_t touch_read_data(esp_lcd_touch_handle_t tp)
{
    orb_touch_t *touch = (orb_touch_t *)tp;
    /* Even callers that mistakenly ask get_data after an error cannot reuse
     * an old DOWN. The acquisition task still distinguishes error from UP. */
    portENTER_CRITICAL(&tp->data.lock);
    tp->data.points = 0;
    portEXIT_CRITICAL(&tp->data.lock);
    int64_t now_us = esp_timer_get_time();
    if (touch->phase != TOUCH_READY) {
        if (now_us < touch->next_us) return ESP_ERR_NOT_FINISHED;
        if (touch->phase == TOUCH_BACKOFF) {
            esp_err_t err = reset_begin(touch);
            if (err != ESP_OK) touch->next_us = now_us + 1000000;
            return err == ESP_OK ? ESP_ERR_NOT_FINISHED : err;
        }
        if (touch->phase == TOUCH_RESET_LOW) {
            esp_err_t err = gpio_set_level(tp->config.rst_gpio_num, !tp->config.levels.reset);
            if (err != ESP_OK) {
                touch->phase = TOUCH_BACKOFF;
                touch->next_us = now_us + 1000000;
                return err;
            }
            touch->phase = TOUCH_SETTLING;
            touch->next_us = esp_timer_get_time() + 50000;
            return ESP_ERR_NOT_FINISHED;
        }
        if (touch->phase == TOUCH_SETTLING) {
            /* Preserve Waveshare's command-mode entry after the single reset.
             * Configuration identity reads were diagnostic only. */
            uint8_t command[] = {0xD1, 0x01};
            esp_err_t err = transfer_packet(touch, 0xD101, command, sizeof(command), false);
            if (err != ESP_OK) {
                touch->phase = TOUCH_BACKOFF;
                touch->next_us = esp_timer_get_time() + 1000000;
                return err;
            }
            touch->phase = TOUCH_STARTING;
            touch->next_us = esp_timer_get_time() + 10000;
            return ESP_ERR_NOT_FINISHED;
        }
        touch->phase = TOUCH_READY;
    }
    uint8_t data[10] = {0};
    esp_err_t err = transfer_packet(touch, 0xD000, data, sizeof(data), true);
    if (err == ESP_OK && data[6] != 0xAB) err = ESP_ERR_INVALID_RESPONSE;
    if (err != ESP_OK) {
        /* One reset per failed attempt, at most once per second. No retry loop
         * or GPIO delay may extend the read's bus deadline. */
        touch->phase = TOUCH_BACKOFF;
        touch->next_us = esp_timer_get_time() + 1000000;
        return err;
    }
    if ((data[5] & 0x7F) && (data[0] & 0x0F) == 0x06) {
        portENTER_CRITICAL(&tp->data.lock);
        tp->data.coords[0].x = (data[1] << 4) | (data[3] >> 4);
        tp->data.coords[0].y = (data[2] << 4) | (data[3] & 0x0F);
        tp->data.points = 1;
        portEXIT_CRITICAL(&tp->data.lock);
    }
    return ESP_OK;
}

static bool touch_get_xy(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y,
    uint16_t *strength, uint8_t *count, uint8_t max_count)
{
    portENTER_CRITICAL(&tp->data.lock);
    *count = max_count && tp->data.points ? 1 : 0;
    if (*count) {
        x[0] = tp->data.coords[0].x;
        y[0] = tp->data.coords[0].y;
        if (strength) strength[0] = 1;
    }
    portEXIT_CRITICAL(&tp->data.lock);
    return *count > 0;
}

static esp_err_t touch_del(esp_lcd_touch_handle_t tp)
{
    orb_touch_t *touch = (orb_touch_t *)tp;
    if (touch->dev) i2c_master_bus_rm_device(touch->dev);
    if (tp->config.rst_gpio_num != GPIO_NUM_NC) gpio_reset_pin(tp->config.rst_gpio_num);
    if (tp->config.int_gpio_num != GPIO_NUM_NC) gpio_reset_pin(tp->config.int_gpio_num);
    heap_caps_free(touch);
    return ESP_OK;
}

esp_err_t orb_touch_cst9217_new(i2c_master_bus_handle_t bus,
    const esp_lcd_touch_config_t *config, esp_lcd_touch_handle_t *out_touch)
{
    ESP_RETURN_ON_FALSE(bus && config && out_touch, ESP_ERR_INVALID_ARG, TAG, "arguments");
    *out_touch = NULL;
    /* Orb's GPIO ISR only signals the sampler semaphore; it never receives
     * this handle. State/coordinates and their short task-only critical
     * sections are cache-on; I2C packets remain on the internal task stack. */
    orb_touch_t *touch = heap_caps_calloc(1, sizeof(*touch), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(touch, ESP_ERR_NO_MEM, TAG, "allocation");
    touch->base.config = *config;
    touch->base.data.lock = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    touch->base.read_data = touch_read_data;
    touch->base.get_xy = touch_get_xy;
    touch->base.del = touch_del;
    const i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x5A,
        .scl_speed_hz = 400000,
        .scl_wait_us = 10000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &device, &touch->dev);
    if (ret != ESP_OK) goto err;
    if (config->int_gpio_num != GPIO_NUM_NC) {
        const gpio_config_t irq = {.mode = GPIO_MODE_INPUT,
            .intr_type = config->levels.interrupt ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE,
            .pin_bit_mask = BIT64(config->int_gpio_num)};
        ret = gpio_config(&irq);
        if (ret != ESP_OK) goto err;
    }
    if (config->rst_gpio_num != GPIO_NUM_NC) {
        const gpio_config_t reset = {.mode = GPIO_MODE_OUTPUT, .pin_bit_mask = BIT64(config->rst_gpio_num)};
        ret = gpio_config(&reset);
        if (ret != ESP_OK) goto err;
    }
    ret = reset_begin(touch);
    if (ret != ESP_OK) goto err;
    *out_touch = &touch->base;
    return ESP_OK;
err:
    touch_del(&touch->base);
    return ret;
}

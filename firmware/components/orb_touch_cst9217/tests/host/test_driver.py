"""Compile the device-only local driver against a timed fake I2C/GPIO bus."""

import os
import re
import shlex
import subprocess
import tempfile
from pathlib import Path


def main():
    component = Path(__file__).resolve().parents[2]
    source = re.sub(
        r"^#include[^\n]*\n", "", (component / "orb_touch_cst9217.c").read_text(), flags=re.M
    )
    fixture = (
        r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
typedef int esp_err_t;
typedef int portMUX_TYPE;
typedef void *i2c_master_dev_handle_t;
typedef void *i2c_master_bus_handle_t;
typedef struct { int dev_addr_length, device_address, scl_speed_hz, scl_wait_us; } i2c_device_config_t;
typedef struct { unsigned mode, intr_type; uint64_t pin_bit_mask; } gpio_config_t;
typedef struct { int rst_gpio_num, int_gpio_num; struct { bool reset, interrupt; } levels; } esp_lcd_touch_config_t;
typedef struct esp_lcd_touch_s esp_lcd_touch_t;
typedef esp_lcd_touch_t *esp_lcd_touch_handle_t;
struct esp_lcd_touch_s {
    esp_lcd_touch_config_t config;
    struct { uint8_t points; struct { uint16_t x, y; } coords[1]; portMUX_TYPE lock; } data;
    esp_err_t (*read_data)(esp_lcd_touch_handle_t);
    bool (*get_xy)(esp_lcd_touch_handle_t,uint16_t*,uint16_t*,uint16_t*,uint8_t*,uint8_t);
    esp_err_t (*del)(esp_lcd_touch_handle_t);
};
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_TIMEOUT 1
#define ESP_ERR_NOT_FINISHED 2
#define ESP_ERR_INVALID_RESPONSE 3
#define ESP_ERR_INVALID_ARG 4
#define ESP_ERR_NO_MEM 5
#define GPIO_NUM_NC -1
#define GPIO_MODE_INPUT 0
#define GPIO_MODE_OUTPUT 1
#define GPIO_INTR_POSEDGE 1
#define GPIO_INTR_NEGEDGE 2
#define I2C_ADDR_BIT_LEN_7 7
#define BIT64(n) (UINT64_C(1) << (n))
#define portTICK_PERIOD_MS 1
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(lock) do { (void)(lock); assert(!s_locked); s_locked = true; } while (0)
#define portEXIT_CRITICAL(lock) do { (void)(lock); assert(s_locked); s_locked = false; } while (0)
#define ESP_RETURN_ON_ERROR(expr, tag, message) do { (void)(tag); int e = (expr); if (e) return e; } while (0)
#define ESP_RETURN_ON_FALSE(expr, code, tag, message) do { (void)(tag); if (!(expr)) return (code); } while (0)
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
static bool s_locked, s_fail_alloc;
static unsigned s_allocations, s_frees;
static void *heap_caps_calloc(size_t count, size_t size, unsigned caps) {
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    assert(!s_locked && count == 1);
    if (s_fail_alloc) return NULL;
    s_allocations++;
    return calloc(count, size);
}
static void heap_caps_free(void *p) {assert(p && !s_locked); s_frees++; free(p);}
static int64_t s_now;
static int s_tx_error, s_rx_error, s_tx_ms = 1;
static unsigned s_tx, s_rx, s_low, s_high, s_delays;
static uint8_t s_packet[10] = {6, 0x12, 0x34, 0x56, 0, 1, 0xAB};
static int64_t esp_timer_get_time(void) { return s_now; }
static void vTaskDelay(unsigned ticks) { assert(!s_locked); s_now += ticks * 1000; s_delays++; }
static int i2c_master_bus_add_device(void *bus, const i2c_device_config_t *cfg, void **dev) {
    assert(bus && cfg->device_address == 0x5A && cfg->scl_wait_us == 10000); *dev = (void *)1; return 0;
}
static int i2c_master_bus_rm_device(void *dev) { assert(dev); return 0; }
static int i2c_master_transmit(void *dev, const uint8_t *data, size_t len, int timeout) {
    assert(dev && !s_locked && len == 2 && ((data[0] == 0xD0 && data[1] == 0) || (data[0] == 0xD1 && data[1] == 1)));
    assert(timeout > 0 && timeout <= 20); s_now += s_tx_ms * 1000; s_tx++; return s_tx_error;
}
static int i2c_master_receive(void *dev, uint8_t *data, size_t len, int timeout) {
    assert(dev && !s_locked && len == 10 && timeout > 0 && timeout <= 18);
    s_now += 1000; s_rx++; memcpy(data, s_packet, len); return s_rx_error;
}
static int gpio_set_level(int gpio, int level) { assert(gpio == 2); if (level) s_high++; else s_low++; return 0; }
static int gpio_reset_pin(int gpio) { assert(gpio == 2 || gpio == 11); return 0; }
static int gpio_config(const gpio_config_t *cfg) { assert(cfg->pin_bit_mask); return 0; }
"""
        + source
        + r"""
static void ready(esp_lcd_touch_handle_t tp) {
    orb_touch_t *touch = (orb_touch_t *)tp;
    s_now = touch->next_us;
    assert(tp->read_data(tp) == ESP_ERR_NOT_FINISHED);
    s_now = touch->next_us;
    assert(tp->read_data(tp) == ESP_ERR_NOT_FINISHED); /* Single command-mode entry. */
    assert(touch->phase == TOUCH_STARTING);
    s_now = touch->next_us;
}
int main(void) {
    esp_lcd_touch_config_t config = {.rst_gpio_num = 2, .int_gpio_num = 11};
    esp_lcd_touch_handle_t tp = NULL;
    s_fail_alloc = true; tp = (void *)1;
    assert(orb_touch_cst9217_new((void *)1, &config, &tp) == ESP_ERR_NO_MEM);
    assert(!tp && !s_allocations && !s_tx && !s_low);
    s_fail_alloc = false;
    assert(orb_touch_cst9217_new((void *)1, &config, &tp) == ESP_OK);
    assert(s_allocations == 1);
    assert(s_low == 1 && !s_high && !s_tx && !s_delays);
    assert(tp->read_data(tp) == ESP_ERR_NOT_FINISHED && !s_tx);
    ready(tp);
    assert(tp->read_data(tp) == ESP_OK && tp->data.points == 1);
    uint16_t x, y, strength; uint8_t count;
    assert(tp->get_xy(tp, &x, &y, &strength, &count, 1));
    assert(x == 0x125 && y == 0x346 && strength == 1 && count == 1);
    unsigned tx = s_tx, rx = s_rx, delays = s_delays;
    s_rx_error = ESP_ERR_TIMEOUT;
    int64_t start = s_now;
    assert(tp->read_data(tp) == ESP_ERR_TIMEOUT && s_now - start <= 20000);
    assert(s_tx == tx + 1 && s_rx == rx + 1 && s_delays == delays + 1);
    assert(!tp->get_xy(tp, &x, &y, &strength, &count, 1) && !count);
    for (unsigned i = 0; i < 20; i++) assert(tp->read_data(tp) == ESP_ERR_NOT_FINISHED);
    assert(s_tx == tx + 1 && s_low == 1); /* No nested retries or duplicate reset. */
    s_now = ((orb_touch_t *)tp)->next_us;
    assert(tp->read_data(tp) == ESP_ERR_NOT_FINISHED && s_low == 2);
    ready(tp); s_rx_error = 0; s_packet[5] = 0;
    assert(tp->read_data(tp) == ESP_OK && !tp->data.points); /* Real UP. */
    s_packet[6] = 0;
    assert(tp->read_data(tp) == ESP_ERR_INVALID_RESPONSE && !tp->data.points);
    s_now = ((orb_touch_t *)tp)->next_us;
    assert(tp->read_data(tp) == ESP_ERR_NOT_FINISHED && s_low == 3);
    ready(tp); s_packet[6] = 0xAB; s_tx_ms = 19;
    rx = s_rx;
    assert(tp->read_data(tp) == ESP_ERR_TIMEOUT && s_rx == rx); /* Exhausted shared deadline. */
    assert(tp->del(tp) == ESP_OK);
    assert(s_frees == s_allocations);
    puts("local touch driver: finite shared deadline, stale-data clearing, reset/backoff and UP/error distinction passed");
}
"""
    )
    with tempfile.TemporaryDirectory(prefix="orb-touch-driver-") as directory:
        path = Path(directory) / "driver.c"
        path.write_text(fixture)
        binary = path.with_suffix("")
        subprocess.run(
            [
                *shlex.split(os.environ.get("CC", "clang")),
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                str(path),
                "-o",
                str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()

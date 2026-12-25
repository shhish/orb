#include "devlink.h"

#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

static devlink_command_t s_app;
static atomic_bool s_shot, s_shooting, s_wifi_shot;
static _Atomic(uint8_t *) s_wifi_image;

bool devlink_shooting(void)
{
    return atomic_load(&s_shooting) || atomic_load(&s_shot);
}
static struct {
    int x0, y0, x1, y1;
    int64_t start, length;
} s_touch;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static void inject(int x0, int y0, int x1, int y1, int ms)
{
    portENTER_CRITICAL(&s_lock);
    s_touch.x0 = x0;
    s_touch.y0 = y0;
    s_touch.x1 = x1;
    s_touch.y1 = y1;
    s_touch.start = esp_timer_get_time();
    s_touch.length = (int64_t)ms * 1000;
    portEXIT_CRITICAL(&s_lock);
}

bool devlink_touch(int *x, int *y)
{
    portENTER_CRITICAL(&s_lock);
    int64_t at = esp_timer_get_time() - s_touch.start;
    bool down = s_touch.length && at < s_touch.length;
    if (down) {
        *x = s_touch.x0 + (int)((s_touch.x1 - s_touch.x0) * at / s_touch.length);
        *y = s_touch.y0 + (int)((s_touch.y1 - s_touch.y0) * at / s_touch.length);
    }
    portEXIT_CRITICAL(&s_lock);
    return down;
}

static void handle(char *line)
{
    int a, b, c, d, ms = 200;
    if (!strcmp(line, "shot")) {
        atomic_store(&s_shot, true);
    } else if (sscanf(line, "tap %d %d", &a, &b) == 2) {
        inject(a, b, a, b, 60);
    } else if (sscanf(line, "swipe %d %d %d %d %d", &a, &b, &c, &d, &ms) >= 4) {
        inject(a, b, c, d, ms);
    } else if (*line && s_app) {
        s_app(line);
    }
}

void devlink_command(const char *line)
{
    char copy[96];
    snprintf(copy, sizeof(copy), "%s", line);
    handle(copy);
}

void devlink_shot_request(void)
{
    free(atomic_exchange(&s_wifi_image, NULL));
    atomic_store(&s_wifi_shot, true);
}

uint8_t *devlink_shot_take(void)
{
    return atomic_exchange(&s_wifi_image, NULL);
}

/* The whole panel for the hub: bands into one image, outside the circle black. */
static void wifi_shot(const gfx_frame_t *f)
{
    const size_t band_bytes = GFX_SIZE * GFX_BAND_ROWS * 2;
    gfx_color_t *band = heap_caps_aligned_alloc(16, band_bytes, MALLOC_CAP_SPIRAM);
    uint8_t *image = heap_caps_calloc(1, DEVLINK_SHOT_BYTES, MALLOC_CAP_SPIRAM);
    if (!band || !image) {
        free(band);
        free(image);
        return;     /* the link times out and says so */
    }
    for (int i = 0; i < GFX_BANDS; i++) {
        int x0, x1, y0, y1;
        gfx_band_span(i, &x0, &x1, &y0, &y1);
        gfx_draw_band(f, i, band);
        const gfx_color_t *p = band;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++, p++) {
                /* The panel's byte order is big-endian; the hub wants little. */
                uint16_t c = (uint16_t)(*p << 8 | *p >> 8);
                image[(y * GFX_SIZE + x) * 2] = (uint8_t)c;
                image[(y * GFX_SIZE + x) * 2 + 1] = (uint8_t)(c >> 8);
            }
        }
    }
    free(band);
    free(atomic_exchange(&s_wifi_image, image));
}

static void reader(void *arg)
{
    char line[96];
    size_t n = 0;
    for (;;) {
        char ch;
        if (usb_serial_jtag_read_bytes(&ch, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (ch == '\n' || ch == '\r') {
            line[n] = 0;
            handle(line);
            n = 0;
        } else if (n < sizeof(line) - 1) {
            line[n++] = ch;
        }
    }
}

void devlink_start(devlink_command_t app_command)
{
    s_app = app_command;
    usb_serial_jtag_driver_config_t cfg = { .tx_buffer_size = 4096, .rx_buffer_size = 256 };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    usb_serial_jtag_vfs_use_driver();
    xTaskCreatePinnedToCore(reader, "devlink", 3072, NULL, 4, NULL, 0);
}

/* The console's printf drops bytes when the host is slow; a screenshot cannot. */
static void put(const void *data, size_t n)
{
    const char *p = data;
    while (n) {
        int sent = usb_serial_jtag_write_bytes(p, n, pdMS_TO_TICKS(1000));
        if (sent <= 0) {
            return;             /* nobody is reading */
        }
        p += sent;
        n -= sent;
    }
}

static void putline(const char *fmt, ...)
{
    char line[64];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    put(line, n);
}

/* Redraws the frame band by band into a scratch buffer and prints it. */
void devlink_poll(const gfx_frame_t *f)
{
    if (atomic_exchange(&s_wifi_shot, false)) {
        wifi_shot(f);
    }
    if (!atomic_exchange(&s_shot, false)) {
        return;
    }
    const size_t band_bytes = GFX_SIZE * GFX_BAND_ROWS * 2;
    gfx_color_t *band = heap_caps_aligned_alloc(16, band_bytes, MALLOC_CAP_SPIRAM);
    unsigned char *text = heap_caps_malloc(1024 + 1, MALLOC_CAP_SPIRAM);
    if (!band || !text) {
        putline("\n@@SHOT failed: no memory\n");
        goto done;
    }
    fflush(stdout);
    atomic_store(&s_shooting, true);
    putline("\n@@SHOT begin %d %d\n", GFX_SIZE, GFX_BANDS);
    for (int i = 0; i < GFX_BANDS; i++) {
        int x0, x1, y0, y1;
        gfx_band_span(i, &x0, &x1, &y0, &y1);
        gfx_draw_band(f, i, band);
        size_t bytes = (size_t)(x1 - x0 + 1) * (y1 - y0 + 1) * 2;
        putline("@@SHOT band %d %d %d %d\n", x0, y0, x1, y1);
        for (size_t at = 0; at < bytes; at += 768) {
            size_t len = bytes - at < 768 ? bytes - at : 768, out = 0;
            mbedtls_base64_encode(text, 1025, &out, (const unsigned char *)band + at, len);
            put("@@SHOT ", 7);
            put(text, out);
            put("\n", 1);
        }
    }
    putline("@@SHOT end\n");
    atomic_store(&s_shooting, false);
done:
    free(band);
    free(text);
}

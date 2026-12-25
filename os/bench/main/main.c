/*
 * Renderer bench on the board. Untouched, it scrolls each scene itself and
 * prints timings. Touch: drag to scroll (with momentum), swipe sideways to
 * change scene.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_touch.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orb_board.h"

#include "devlink.h"
#include "gfx.h"
#include "present.h"
#include "scenes.h"

static const char *TAG = "bench";

static volatile int s_wanted_scene = -1;

/* "scene face|list|glass" holds one scene. */
static void command(const char *line)
{
    for (int i = 0; i < SCENE_COUNT; i++) {
        if (!strncmp(line, "scene ", 6) && !strcmp(line + 6, scene_name((scene_t)i))) {
            s_wanted_scene = i;
        }
    }
}

#define GLASS_POOL_PX (6 * 1024)

/* One frame is built while the other is drawn. */
static gfx_frame_t s_frames[2];
static int s_front;

typedef struct {
    uint32_t frames, over_17ms;
    uint64_t build_us, render_us, total_us, te_us, bytes, bands;
    uint32_t max_us;
} window_t;

static void report(scene_t scene, const window_t *w, int64_t span_us, bool touched)
{
    if (!w->frames) {
        return;
    }
    printf("BENCH scene=%s%s fps=%.1f frame_ms=%.2f max_ms=%.2f late=%lu build_ms=%.2f render_ms=%.2f te_ms=%.2f "
           "kb=%.1f bands=%.1f dropped=%u internal_free=%u\n",
           scene_name(scene), touched ? " touch" : "", w->frames * 1e6 / span_us, w->total_us / 1e3 / w->frames,
           w->max_us / 1e3, (unsigned long)w->over_17ms, w->build_us / 1e3 / w->frames,
           w->render_us / 1e3 / w->frames, w->te_us / 1e3 / w->frames, w->bytes / 1024.0 / w->frames,
           (double)w->bands / w->frames, s_frames[s_front].dropped,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
#ifdef GFX_PROFILE
    extern volatile uint32_t gfx_prof[8];
    static const char *const names[] = { "rrect", "stroke", "arc", "text", "glass", "clear", "swap", "?" };
    printf("PROF ms/frame:");
    for (int i = 0; i < 7; i++) {
        printf(" %s=%.2f", names[i], gfx_prof[i] / 240e3 / w->frames);
        gfx_prof[i] = 0;
    }
    printf("\n");
#endif
}

void app_main(void)
{
    ESP_ERROR_CHECK(orb_board_init());
    for (int i = 0; i < 2; i++) {
        gfx_color_t *pool = heap_caps_malloc(GLASS_POOL_PX * sizeof(gfx_color_t), MALLOC_CAP_INTERNAL);
        assert(pool);
        gfx_frame_init(&s_frames[i], pool, GLASS_POOL_PX);
    }
    present_init();

    esp_lcd_touch_handle_t touch = NULL;
    if (orb_board_touch_new(&touch, NULL, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "no touch");
    }
    /* Above the core-1 worker: a late display list costs more than a late band. */
    vTaskPrioritySet(NULL, 11);
    devlink_start(command);

    scene_t scene = SCENE_FACE;
    float scroll = 0, velocity = 0;
    bool down = false, horizontal = false, lit = false;
    int start_x = 0, start_y = 0, last_y = 0;
    int64_t last_touch = -10000000, scene_since = esp_timer_get_time(), window_since = scene_since, prev = scene_since;
    window_t w = {0};

    for (;;) {
        int64_t now = esp_timer_get_time();
        float dt = (now - prev) / 1e6f;
        prev = now;

        if (s_wanted_scene >= 0) {
            scene = (scene_t)s_wanted_scene;
            s_wanted_scene = -1;
            scene_since = now;
            last_touch = now;   /* hold it */
        }
        if (touch) {
            esp_lcd_touch_point_data_t p;
            uint8_t count = 0;
            int ix, iy;
            bool pressed = esp_lcd_touch_read_data(touch) == ESP_OK &&
                           esp_lcd_touch_get_data(touch, &p, &count, 1) == ESP_OK && count;
            if (devlink_touch(&ix, &iy)) {
                pressed = true;
                p.x = (uint16_t)ix;
                p.y = (uint16_t)iy;
            }
            if (pressed) {
                last_touch = now;
                if (!down) {
                    down = true;
                    horizontal = false;
                    start_x = p.x;
                    start_y = last_y = p.y;
                    velocity = 0;
                } else {
                    int dx = p.x - start_x, dy = p.y - start_y;
                    if (!horizontal && abs(dx) > 60 && abs(dx) > 2 * abs(dy)) {
                        horizontal = true;
                        scene = (scene_t)((scene + (dx < 0 ? 1 : SCENE_COUNT - 1)) % SCENE_COUNT);
                        scene_since = now;
                    }
                    if (!horizontal) {
                        float step = (float)(last_y - p.y);
                        scroll += step;
                        if (dt > 0) {
                            velocity = 0.6f * velocity + 0.4f * step / dt;
                        }
                    }
                    last_y = p.y;
                }
            } else {
                down = false;
            }
        }
        bool idle = now - last_touch > 6000000;
        if (!down) {
            if (idle) {
                velocity = 0;
                scroll += 420.0f * dt * sinf(now / 1.3e6f);
            } else {
                scroll += velocity * dt;
                velocity *= expf(-3.0f * dt);
            }
        }
        if (idle && now - scene_since > 10000000) {
            report(scene, &w, now - window_since, false);
            w = (window_t){0};
            window_since = now;
            scene = (scene_t)((scene + 1) % SCENE_COUNT);
            scene_since = now;
        }

        int64_t b0 = esp_timer_get_time();
        s_front ^= 1;
        scene_draw(&s_frames[s_front], scene, now / 1e6f, scroll);
        uint32_t build = (uint32_t)(esp_timer_get_time() - b0);
        present_stats_t st;
        present_frame(&s_frames[s_front], &st);
        devlink_poll(&s_frames[s_front]);
        if (!lit) {
            present_brightness(65);
            lit = true;
        }

        uint32_t frame_us = (uint32_t)(dt * 1e6f);    /* the loop period */
        w.frames++;
        w.build_us += build;
        w.render_us += st.render_us;
        w.total_us += frame_us;
        w.te_us += st.te_wait_us;
        w.bytes += st.bytes;
        w.bands += st.bands;
        w.max_us = frame_us > w.max_us ? frame_us : w.max_us;
        w.over_17ms += frame_us > 17500;
        if (now - window_since > 2000000) {
            report(scene, &w, now - window_since, !idle);
            w = (window_t){0};
            window_since = now;
        }
        if (!st.bands) {
            vTaskDelay(pdMS_TO_TICKS(16));
        } else {
            taskYIELD();
        }
    }
}

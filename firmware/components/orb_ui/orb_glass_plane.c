/* Exact sparse glass planes. No draw-time allocation or full-plane decode. */
#include "orb_glass_plane.h"
#include <string.h>
#include "src/draw/lv_draw_private.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_private.h"
#include "src/misc/lv_area_private.h"

size_t orb_glass_plane_measure(orb_glass_row_t *row, const uint8_t *alpha, int width, size_t offset)
{
    int first = 0, end = width;
    while (first < end && !alpha[first]) first++;
    while (end > first && !alpha[end - 1]) end--;
    int gap_start = end, gap_end = end;
    for (int x = first; x < end;) {
        if (alpha[x]) { x++; continue; }
        int start = x;
        while (x < end && !alpha[x]) x++;
        if (x - start > gap_end - gap_start) { gap_start = start; gap_end = x; }
    }
    *row = (orb_glass_row_t){.offset = offset, .x = {first, gap_start, gap_end, end}};
    return gap_start - first + end - gap_end;
}

void orb_glass_plane_pack(const orb_glass_plane_t *plane, int y, const uint8_t *alpha)
{
    const orb_glass_row_t *row = &plane->rows[y];
    uint8_t *out = plane->alpha + row->offset;
    for (unsigned i = 0; i < 4; i += 2) {
        size_t n = row->x[i + 1] - row->x[i];
        memcpy(out, alpha + row->x[i], n);
        out += n;
    }
}

void orb_glass_plane_read(const orb_glass_plane_t *plane, int y, int x, int width, uint8_t *out)
{
    memset(out, 0, width);
    const orb_glass_row_t *row = &plane->rows[y];
    const uint8_t *alpha = plane->alpha + row->offset;
    for (unsigned i = 0; i < 4; i += 2) {
        int first = LV_MAX(x, row->x[i]), end = LV_MIN(x + width, row->x[i + 1]);
        if (end > first) memcpy(out + first - x, alpha + first - row->x[i], end - first);
        alpha += row->x[i + 1] - row->x[i];
    }
}

/* Keep the fork's neutral-shadow arithmetic exactly. A compact span cannot
 * call the dense row kernel without paying its setup twice on every row.
 * Cache repeated neutral inputs across spans, as lv_draw_sw_blend does. */
static inline __attribute__((always_inline)) uint16_t neutral_pixel(uint16_t raw, unsigned alpha,
                                                                  bool swapped, uint32_t *key, uint16_t *last)
{
    unsigned mix = (alpha + 4) >> 3;
    if (!mix || !raw) return raw;
    uint32_t next = ((uint32_t)raw << 6) | mix;
    if (next != *key) {
        uint16_t original = swapped ? lv_color_swap_16(raw) : raw;
        unsigned r = original >> 11, g = (original >> 5) & 63;
        uint16_t result;
        if (r == (original & 31) && (g == 2 * r || g == 2 * r + 1)) {
            unsigned level = (r * (32 - mix)) >> 5;
            result = (level << 11) | (((level << 1) | (level >> 4)) << 5) | level;
        }
        else {
            uint32_t bg = LV_COLOR_MIX_16_PREPARE(original);
            uint32_t value = (((0u - bg) * mix >> 5) + bg) & 0x07E0F81Fu;
            result = (value >> 16) | value;
        }
        *last = swapped ? lv_color_swap_16(result) : result;
        *key = next;
    }
    return *last;
}

static void blend_rgb565(lv_layer_t *layer, const lv_area_t *visible, const orb_glass_plane_t *plane,
                        const lv_area_t *area, lv_color_t color, lv_opa_t opa)
{
    bool swapped = layer->color_format == LV_COLOR_FORMAT_RGB565_SWAPPED;
    uint16_t color16 = lv_color_to_u16(color), stored = swapped ? lv_color_swap_16(color16) : color16;
    uint32_t prepared = LV_COLOR_MIX_16_PREPARE(color16), key = UINT32_MAX;
    uint16_t last = 0;
    int left = visible->x1 - area->x1, right = visible->x2 - area->x1 + 1;
    uint8_t *destination = lv_draw_buf_goto_xy(layer->draw_buf, visible->x1 - layer->buf_area.x1,
                                              visible->y1 - layer->buf_area.y1);
    for (int y = visible->y1; y <= visible->y2; y++, destination += layer->draw_buf->header.stride) {
        const orb_glass_row_t *row = &plane->rows[y - area->y1];
        const uint8_t *alpha = plane->alpha + row->offset;
        uint16_t *dest = (uint16_t *)destination;
        for (unsigned i = 0; i < 4; i += 2) {
            int first = LV_MAX(left, row->x[i]), end = LV_MIN(right, row->x[i + 1]);
            if (!color16) {
                for (int x = first; x < end; x++) {
                    unsigned a = alpha[x - row->x[i]];
                    if (opa < LV_OPA_MAX) a = LV_OPA_MIX2(a, opa);
                    dest[x - left] = neutral_pixel(dest[x - left], a, swapped, &key, &last);
                }
            }
            else {
                for (int x = first; x < end; x++) {
                    unsigned a = alpha[x - row->x[i]];
                    if (opa < LV_OPA_MAX) a = LV_OPA_MIX2(a, opa);
                    if (!a) continue;
                    uint16_t *pixel = &dest[x - left];
                    if (opa >= LV_OPA_MAX && a >= LV_OPA_MAX) *pixel = stored;
                    else {
                        uint16_t value = swapped ? lv_color_swap_16(*pixel) : *pixel;
                        LV_COLOR_MIX_16_TO_16_PREPARED(value, prepared, value, a);
                        *pixel = swapped ? lv_color_swap_16(value) : value;
                    }
                }
            }
            alpha += row->x[i + 1] - row->x[i];
        }
    }
}

void orb_glass_plane_blend(lv_layer_t *layer, const lv_area_t *clip, const orb_glass_plane_t *plane,
                          const lv_area_t *area, lv_color_t color, lv_opa_t opa)
{
    if (opa <= LV_OPA_MIN) return;
    lv_area_t visible;
    if (!lv_area_intersect(&visible, area, clip) || !lv_area_intersect(&visible, &visible, &layer->buf_area)) return;
    if (layer->color_format == LV_COLOR_FORMAT_RGB565 || layer->color_format == LV_COLOR_FORMAT_RGB565_SWAPPED) {
        blend_rgb565(layer, &visible, plane, area, color, opa);
        return;
    }
    lv_draw_task_t task = {.target_layer = layer, .clip_area = visible};
    lv_draw_sw_blend_dsc_t blend = {.opa = opa, .color = color,
        .mask_res = LV_DRAW_SW_MASK_RES_CHANGED, .rgb565_neutral_shadow = lv_color_to_u16(color) == 0};
    for (int y = visible.y1; y <= visible.y2; y++) {
        const orb_glass_row_t *row = &plane->rows[y - area->y1];
        const uint8_t *alpha = plane->alpha + row->offset;
        for (unsigned i = 0; i < 4; i += 2) {
            lv_area_t span = {area->x1 + row->x[i], y, area->x1 + row->x[i + 1] - 1, y};
            if (span.x2 >= span.x1 && span.x2 >= visible.x1 && span.x1 <= visible.x2) {
                blend.blend_area = blend.mask_area = &span;
                blend.mask_buf = alpha;
                lv_draw_sw_blend(&task, &blend);
            }
            alpha += row->x[i + 1] - row->x[i];
        }
    }
}

typedef struct {
    const orb_glass_plane_t *plane;
    lv_area_t area;
    lv_color_t color;
    lv_opa_t opa;
} plane_draw_t;
static void plane_execute(lv_layer_t *layer, const lv_area_t *clip, const void *payload)
{
    const plane_draw_t *draw = payload;
    orb_glass_plane_blend(layer, clip, draw->plane, &draw->area, draw->color, draw->opa);
}
static void plane_retire(void *payload) { lv_draw_metadata_free(payload); }
void orb_glass_plane_draw(lv_layer_t *layer, const orb_glass_plane_t *plane,
                         const lv_area_t *area, lv_color_t color, lv_opa_t opa)
{
    if (!plane->alpha || opa <= LV_OPA_MIN) return;
    plane_draw_t *draw = lv_draw_metadata_alloc(sizeof(*draw));
    if (!draw) return;
    *draw = (plane_draw_t){plane, *area, color, opa};
    if (!lv_draw_custom(layer, area, plane_execute, plane_retire, draw)) plane_retire(draw);
}

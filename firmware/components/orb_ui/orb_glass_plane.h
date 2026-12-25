#pragma once

#include "lvgl.h"

/* Two half-open occupied spans, with an offset into exact A8 samples. The
 * widest zero run and exterior are implicit, never quantized. */
typedef struct {
    uint32_t offset;
    uint16_t x[4];
} orb_glass_row_t;
typedef struct {
    uint16_t w, h;
    orb_glass_row_t *rows;
    uint8_t *alpha;
    size_t size;
} orb_glass_plane_t;

size_t orb_glass_plane_measure(orb_glass_row_t *row, const uint8_t *alpha, int width, size_t offset);
void orb_glass_plane_pack(const orb_glass_plane_t *plane, int y, const uint8_t *alpha);
/* The fused renderer already stages one row, never a complete A8 plane. */
void orb_glass_plane_read(const orb_glass_plane_t *plane, int y, int x, int width, uint8_t *out);
void orb_glass_plane_blend(lv_layer_t *layer, const lv_area_t *clip, const orb_glass_plane_t *plane,
                          const lv_area_t *area, lv_color_t color, lv_opa_t opa);
void orb_glass_plane_draw(lv_layer_t *layer, const orb_glass_plane_t *plane,
                         const lv_area_t *area, lv_color_t color, lv_opa_t opa);

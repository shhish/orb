#pragma once

#include "gfx.h"

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define GFX_HOT IRAM_ATTR
#else
#define GFX_HOT
#endif

/*
 * Where items are drawn: a band, or a glass backdrop at reduced size. Bounds
 * are half-open, in target pixels; scale maps screen coordinates to them.
 */
typedef struct {
    gfx_color_t *px;
    int stride;
    int x0, y0, x1, y1;
    float scale;
} gfx_target_t;

void gfx_draw_items(const gfx_frame_t *f, int first, int end, const gfx_target_t *t);

/*
 * RGB565 spread across a word, so all three channels scale in one multiply.
 * Green is mixed at 5 bits like red and blue, then widened back: otherwise its
 * extra bit rounds differently and every faded grey shows green or magenta.
 */
#define GFX_FIELDS 0x07C0F81Fu
/* Half a step in each field, so blends round instead of truncating. */
#define GFX_HALF 0x04008010u

static inline uint32_t gfx_spread(gfx_color_t c)
{
    return (c | ((uint32_t)c << 16)) & GFX_FIELDS;
}

static inline gfx_color_t gfx_unspread(uint32_t v)
{
    v &= GFX_FIELDS;
    v |= (v >> 5) & 0x00200000u;    /* green: 5 bits to 6 */
    return (gfx_color_t)(v | (v >> 16));
}

/* a is 0..32. */
static inline gfx_color_t gfx_mix(gfx_color_t under, uint32_t over_spread, uint32_t a)
{
    uint32_t u = gfx_spread(under);
    return gfx_unspread((((over_spread - u) * a + GFX_HALF) >> 5) + u);
}

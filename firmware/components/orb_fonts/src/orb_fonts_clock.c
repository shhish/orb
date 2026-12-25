/* A clock's eleven masks are decoded once, before font-set publication. HIG
 * §4: retain the signed font's metrics and exact coverage, including tracking.
 * Native static A8 masks use the same blend as decoded text, without a decode
 * or an image-decoder/cache lease for every display band. */
#include "orb_fonts_private.h"

#include <string.h>

#define CLOCK_GLYPHS 11

typedef struct {
    uint32_t gid[CLOCK_GLYPHS];
    lv_draw_buf_t masks[CLOCK_GLYPHS];
} clock_atlas_t;

#ifdef ESP_PLATFORM
_Static_assert(sizeof(clock_atlas_t) == 352 && LV_DRAW_BUF_ALIGN == 4 && LV_DRAW_BUF_STRIDE_ALIGN == 1,
               "update tools/fonts/budget.py for the clock atlas ABI");
#endif

static bool clock_glyph(const lv_font_t *font, lv_font_glyph_dsc_t *glyph,
                         uint32_t letter, uint32_t next)
{
    if (!lv_font_get_glyph_dsc_fmt_txt(font, glyph, letter, next)) return false;
    if (letter >= '0' && letter <= ':') {
        glyph->format = LV_FONT_GLYPH_FORMAT_A8;
        glyph->stride = lv_draw_buf_width_to_stride(glyph->box_w, LV_COLOR_FORMAT_A8);
    }
    return true;
}

static const void *clock_bitmap(lv_font_glyph_dsc_t *glyph, lv_draw_buf_t *buffer)
{
    (void)buffer;
    const clock_atlas_t *atlas = glyph->resolved_font->user_data;
    for (unsigned i = 0; i < CLOCK_GLYPHS; i++) {
        if (atlas->gid[i] != glyph->gid.index) continue;
        const lv_draw_buf_t *mask = &atlas->masks[i];
        if (glyph->req_raw_bitmap) return mask->data;
        if (!buffer) return NULL;
        /* Non-static clients (rotated/rim text and atlas builders) own their
         * scratch buffer. Keep that established decoder contract too. */
        for (unsigned y = 0; y < glyph->box_h; y++)
            memcpy(buffer->data + y * buffer->header.stride,
                mask->data + y * mask->header.stride, glyph->box_w);
        return buffer;
    }
    /* Legacy period/separator glyphs remain available from the resident
     * signed record; only the eleven clock digits occupy the hot atlas. */
    return lv_font_get_bitmap_fmt_txt(glyph, buffer);
}

size_t orb_fonts_clock_prepare(lv_font_t *font)
{
    lv_font_glyph_dsc_t glyphs[CLOCK_GLYPHS];
    size_t bytes = LV_ROUND_UP(sizeof(clock_atlas_t), LV_DRAW_BUF_ALIGN);
    for (unsigned i = 0; i < CLOCK_GLYPHS; i++) {
        if (!lv_font_get_glyph_dsc(font, &glyphs[i], '0' + i, 0) ||
            !glyphs[i].box_w || !glyphs[i].box_h) return 0;
        bytes += LV_ROUND_UP(lv_draw_buf_width_to_stride(glyphs[i].box_w,
            LV_COLOR_FORMAT_A8) * glyphs[i].box_h, LV_DRAW_BUF_ALIGN);
    }
    clock_atlas_t *atlas = orb_fonts_port_alloc(bytes);
    if (!atlas) return 0;
    memset(atlas, 0, bytes);
    uint8_t *pixels = (uint8_t *)atlas + LV_ROUND_UP(sizeof(*atlas), LV_DRAW_BUF_ALIGN);
    for (unsigned i = 0; i < CLOCK_GLYPHS; i++) {
        lv_font_glyph_dsc_t *glyph = &glyphs[i];
        uint32_t stride = lv_draw_buf_width_to_stride(glyph->box_w, LV_COLOR_FORMAT_A8);
        size_t size = stride * glyph->box_h;
        atlas->gid[i] = glyph->gid.index;
        if (lv_draw_buf_init(&atlas->masks[i], glyph->box_w, glyph->box_h,
                LV_COLOR_FORMAT_A8, stride, pixels, size) != LV_RESULT_OK ||
            !font->get_glyph_bitmap(glyph, &atlas->masks[i])) {
            orb_fonts_port_free(atlas);
            return 0;
        }
        pixels += LV_ROUND_UP(size, LV_DRAW_BUF_ALIGN);
    }
    /* One required fonts-owner PSRAM allocation; no render-time flash access.
     * Publication and retirement use the existing font-set draw barrier. */
    font->user_data = atlas;
    font->get_glyph_dsc = clock_glyph;
    font->get_glyph_bitmap = clock_bitmap;
    font->static_bitmap = 1;
    return bytes;
}

void orb_fonts_clock_release(lv_font_t *font)
{
    if (font->get_glyph_bitmap == clock_bitmap) orb_fonts_port_free(font->user_data);
}

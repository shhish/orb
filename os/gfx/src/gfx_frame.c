/* Building a frame: the display list, glass backdrops and band hashes. */
#include <math.h>
#include <string.h>

#include "gfx_internal.h"

void gfx_frame_init(gfx_frame_t *f, gfx_color_t *glass_pool, size_t pool_px)
{
    memset(f, 0, sizeof(*f));
    f->glass_pool = glass_pool;
    f->glass_pool_px = pool_px;
    gfx_set_light(f, -0.125f);   /* top left */
}

void gfx_set_light(gfx_frame_t *f, float turns)
{
    f->light_x = (int8_t)lroundf(64 * sinf(turns * 6.2831853f));
    f->light_y = (int8_t)lroundf(-64 * cosf(turns * 6.2831853f));
}

void gfx_begin(gfx_frame_t *f)
{
    f->count = f->glass_count = f->text_used = f->dropped = 0;
    f->glass_pool_used = 0;
    f->depth = 0;
    f->xform = (gfx_xform_t){ 1, 0, 0, 256 };
}

void gfx_push(gfx_frame_t *f, float ox, float oy, float scale, float dx, float dy, uint8_t alpha)
{
    if (f->depth == GFX_MAX_XFORMS) {
        f->dropped++;
        return;
    }
    gfx_xform_t p = f->xform;
    f->saved[f->depth++] = p;
    /* The child's transform first, then the parent's. */
    f->xform.scale = p.scale * scale;
    f->xform.dx = p.scale * (ox * (1 - scale) + dx) + p.dx;
    f->xform.dy = p.scale * (oy * (1 - scale) + dy) + p.dy;
    f->xform.alpha = (uint16_t)((p.alpha * (alpha + 1)) >> 8);
}

void gfx_pop(gfx_frame_t *f)
{
    if (f->depth) {
        f->xform = f->saved[--f->depth];
    }
}

static inline float tx(const gfx_frame_t *f, float x) { return x * f->xform.scale + f->xform.dx; }
static inline float ty(const gfx_frame_t *f, float y) { return y * f->xform.scale + f->xform.dy; }
static inline uint8_t ta(const gfx_frame_t *f, uint8_t a) { return (uint8_t)((a * f->xform.alpha) >> 8); }

/* Zeroed, so padding and unused union bytes hash the same every frame. */
static gfx_item_t *add(gfx_frame_t *f, gfx_kind_t kind, float top, float bottom, gfx_color_t c, uint8_t alpha)
{
    if (!alpha || bottom <= 0 || top >= GFX_SIZE) {
        return NULL;
    }
    if (f->count == GFX_MAX_ITEMS) {
        f->dropped++;
        return NULL;
    }
    gfx_item_t *it = &f->items[f->count++];
    memset(it, 0, sizeof(*it));
    it->kind = kind;
    it->alpha = alpha;
    it->color = c;
    it->top = top > 0 ? (int16_t)floorf(top) : 0;
    it->bottom = bottom < GFX_SIZE ? (int16_t)ceilf(bottom) : GFX_SIZE;
    return it;
}

void gfx_rrect(gfx_frame_t *f, float x, float y, float w, float h, float r, gfx_color_t c, uint8_t alpha)
{
    x = tx(f, x);
    y = ty(f, y);
    w *= f->xform.scale;
    h *= f->xform.scale;
    r *= f->xform.scale;
    alpha = ta(f, alpha);
    if (w <= 0 || h <= 0 || x >= GFX_SIZE || x + w <= 0) {
        return;
    }
    gfx_item_t *it = add(f, GFX_RRECT, y - 1, y + h + 1, c, alpha);
    if (it) {
        it->box.x = x;
        it->box.y = y;
        it->box.w = w;
        it->box.h = h;
        it->box.r = fminf(r, fminf(w, h) / 2);
    }
}

void gfx_circle(gfx_frame_t *f, float cx, float cy, float radius, gfx_color_t c, uint8_t alpha)
{
    gfx_rrect(f, cx - radius, cy - radius, 2 * radius, 2 * radius, radius, c, alpha);
}

void gfx_stroke(gfx_frame_t *f, float x, float y, float w, float h, float r, float width, gfx_color_t c,
                uint8_t alpha)
{
    x = tx(f, x);
    y = ty(f, y);
    w *= f->xform.scale;
    h *= f->xform.scale;
    r *= f->xform.scale;
    width *= f->xform.scale;
    alpha = ta(f, alpha);
    if (w <= 0 || h <= 0 || width <= 0) {
        return;
    }
    gfx_item_t *it = add(f, GFX_STROKE, y - 1, y + h + 1, c, alpha);
    if (it) {
        it->box.x = x;
        it->box.y = y;
        it->box.w = w;
        it->box.h = h;
        it->box.r = fminf(r, fminf(w, h) / 2);
        it->box.width = width;
    }
}

void gfx_arc(gfx_frame_t *f, float cx, float cy, float radius, float width, float start, float sweep,
             gfx_color_t c, uint8_t alpha)
{
    cx = tx(f, cx);
    cy = ty(f, cy);
    radius *= f->xform.scale;
    width *= f->xform.scale;
    alpha = ta(f, alpha);
    if (radius <= 0 || width <= 0 || sweep <= 0) {
        return;
    }
    float reach = radius + width / 2 + 1;
    gfx_item_t *it = add(f, GFX_ARC, cy - reach, cy + reach, c, alpha);
    if (it) {
        it->arc.cx = cx;
        it->arc.cy = cy;
        it->arc.radius = radius;
        it->arc.width = width;
        it->arc.start = start - floorf(start);
        it->arc.sweep = fminf(sweep, 1);
    }
}

void gfx_line(gfx_frame_t *f, float x0, float y0, float x1, float y1, float width, gfx_color_t c, uint8_t alpha)
{
    x0 = tx(f, x0);
    y0 = ty(f, y0);
    x1 = tx(f, x1);
    y1 = ty(f, y1);
    width *= f->xform.scale;
    alpha = ta(f, alpha);
    if (width <= 0) {
        return;
    }
    float half = width / 2 + 1;
    gfx_item_t *it = add(f, GFX_LINE, fminf(y0, y1) - half, fmaxf(y0, y1) + half, c, alpha);
    if (it) {
        it->line.x0 = x0;
        it->line.y0 = y0;
        it->line.x1 = x1;
        it->line.y1 = y1;
        it->line.width = width;
    }
}

void gfx_text(gfx_frame_t *f, const gfx_font_t *font, const char *s, float x, float baseline, gfx_align_t align,
              float scale, gfx_color_t c, uint8_t alpha)
{
    size_t len = strlen(s);
    if (!len || scale <= 0) {
        return;
    }
    if (f->text_used + len > GFX_TEXT_ARENA) {
        f->dropped++;
        return;
    }
    if (align != GFX_LEFT) {
        float w = gfx_text_width(font, s, scale);
        x -= align == GFX_CENTER ? w / 2 : w;
    }
    x = tx(f, x);
    baseline = ty(f, baseline);
    scale *= f->xform.scale;
    alpha = ta(f, alpha);
    if (scale <= 0.05f) {
        return;
    }
    gfx_item_t *it = add(f, GFX_TEXT, baseline - font->ascent * scale - 2, baseline + font->descent * scale + 2, c,
                         alpha);
    if (it) {
        it->text.x = x;
        it->text.y = baseline;
        it->text.scale = scale;
        it->text.font = font;
        it->text.at = f->text_used;
        it->text.len = (uint16_t)len;
        memcpy(f->text + f->text_used, s, len);
        f->text_used += (uint16_t)len;
    }
}

void gfx_glass(gfx_frame_t *f, float x, float y, float w, float h, float r, gfx_color_t tint, uint8_t tint_alpha)
{
    /* Glass cannot fade (its blur would stay); a faint group drops it. */
    if (f->xform.alpha < 96) {
        return;
    }
    x = tx(f, x);
    y = ty(f, y);
    w *= f->xform.scale;
    h *= f->xform.scale;
    r *= f->xform.scale;
    tint_alpha = ta(f, tint_alpha);
    if (w <= 0 || h <= 0 || f->glass_count == GFX_MAX_GLASS) {
        f->dropped += f->glass_count == GFX_MAX_GLASS;
        return;
    }
    /* The backdrop covers the surface plus a margin for the blur to reach into. */
    int x0 = (int)floorf(x / GFX_GLASS_DIV) - 2, y0 = (int)floorf(y / GFX_GLASS_DIV) - 2;
    int x1 = (int)ceilf((x + w) / GFX_GLASS_DIV) + 2, y1 = (int)ceilf((y + h) / GFX_GLASS_DIV) + 2;
    size_t px = (size_t)(x1 - x0) * (size_t)(y1 - y0);
    if (f->glass_pool_used + px > f->glass_pool_px) {
        f->dropped++;
        return;
    }
    gfx_item_t *it = add(f, GFX_GLASS, y - 1, y + h + 1, tint, 255);
    if (!it) {
        return;
    }
    it->alpha = tint_alpha;
    it->glass.x = x;
    it->glass.y = y;
    it->glass.w = w;
    it->glass.h = h;
    it->glass.r = fminf(r, fminf(w, h) / 2);
    it->glass.slot = (uint8_t)f->glass_count;
    it->glass.lx = f->light_x;
    it->glass.ly = f->light_y;
    gfx_backdrop_t *b = &f->backdrop[f->glass_count++];
    b->x0 = (int16_t)x0;
    b->y0 = (int16_t)y0;
    b->w = (int16_t)(x1 - x0);
    b->h = (int16_t)(y1 - y0);
    b->pixels = f->glass_pool + f->glass_pool_used;
    f->glass_pool_used += px;
}

static uint32_t mix_words(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    for (; n >= 4; n -= 4, b += 4) {
        uint32_t w;
        memcpy(&w, b, 4);    /* text is not word aligned */
        h = (h ^ w) * 0x9E3779B1u;
        h ^= h >> 15;
    }
    while (n--) {
        h = (h ^ *b++) * 0x01000193u;
    }
    return h;
}

/* Three-pixel box blur, run twice each way: a close match for a Gaussian. */
static void blur(gfx_color_t *p, int w, int h)
{
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < h; y++) {
            gfx_color_t *row = p + y * w;
            uint32_t prev = gfx_spread(row[0]);
            for (int x = 0; x < w; x++) {
                uint32_t cur = gfx_spread(row[x]);
                uint32_t next = gfx_spread(row[x + 1 < w ? x + 1 : x]);
                row[x] = gfx_unspread((prev + 2 * cur + next + GFX_HALF / 8) >> 2);
                prev = cur;
            }
        }
        for (int x = 0; x < w; x++) {
            uint32_t prev = gfx_spread(p[x]);
            for (int y = 0; y < h; y++) {
                uint32_t cur = gfx_spread(p[y * w + x]);
                uint32_t next = gfx_spread(p[(y + 1 < h ? y + 1 : y) * w + x]);
                p[y * w + x] = gfx_unspread((prev + 2 * cur + next + GFX_HALF / 8) >> 2);
                prev = cur;
            }
        }
    }
}

void gfx_end(gfx_frame_t *f)
{
    uint32_t item_hash[GFX_MAX_ITEMS];
    for (int i = 0; i < f->count; i++) {
        const gfx_item_t *it = &f->items[i];
        uint32_t h = mix_words(0x811C9DC5u, it, sizeof(*it));
        if (it->kind == GFX_TEXT) {
            h = mix_words(h, f->text + it->text.at, it->text.len);
        } else if (it->kind == GFX_GLASS) {
            gfx_backdrop_t *b = &f->backdrop[it->glass.slot];
            /* What is under the glass, drawn from the same list at 1/4 size. */
            gfx_target_t t = {
                .px = b->pixels, .stride = b->w, .x0 = b->x0, .y0 = b->y0,
                .x1 = b->x0 + b->w, .y1 = b->y0 + b->h, .scale = 1.0f / GFX_GLASS_DIV,
            };
            memset(b->pixels, 0, (size_t)b->w * b->h * sizeof(gfx_color_t));
            gfx_draw_items(f, 0, i, &t);
            blur(b->pixels, b->w, b->h);
            b->hash = mix_words(0x811C9DC5u, b->pixels, (size_t)b->w * b->h * sizeof(gfx_color_t));
            h = mix_words(h, &b->hash, sizeof(b->hash));
        }
        item_hash[i] = h;
    }
    for (int band = 0; band < GFX_BANDS; band++) {
        int y0 = band * GFX_BAND_ROWS, y1 = y0 + GFX_BAND_ROWS;
        uint32_t h = 0x811C9DC5u;
        for (int i = 0; i < f->count; i++) {
            if (f->items[i].top < y1 && f->items[i].bottom > y0) {
                h = mix_words(h, &item_hash[i], sizeof(item_hash[i]));
            }
        }
        f->band_hash[band] = h;
    }
}

void gfx_band_span(int band, int *x0, int *x1, int *y0, int *y1)
{
    *y0 = band * GFX_BAND_ROWS;
    *y1 = *y0 + GFX_BAND_ROWS - 1;
    if (*y1 >= GFX_SIZE) {
        *y1 = GFX_SIZE - 1;
    }
    const float r = GFX_SIZE / 2.0f;
    /* The widest chord in the band is at its row nearest the middle. */
    float dy = *y1 < r ? r - (*y1 + 1) : *y0 > r ? *y0 - r : 0;
    int half = (int)ceilf(sqrtf(r * r - dy * dy)) + 1;
    *x0 = ((int)r - half) & ~1;
    *x1 = ((int)r + half) | 1;
    if (*x0 < 0) {
        *x0 = 0;
    }
    if (*x1 > GFX_SIZE - 1) {
        *x1 = GFX_SIZE - 1;
    }
}

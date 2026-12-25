#pragma once

/*
 * Orb's renderer. A frame is a flat display list, rebuilt from state every
 * time; there is no widget tree and no framebuffer. The list is rasterised in
 * horizontal bands straight into internal RAM, by as many cores as the caller
 * likes, and a band whose items did not change is neither drawn nor sent (the
 * panel keeps its own copy). Plain C, no OS calls: the same code draws on the
 * Mac.
 *
 * Coordinates are float pixels, so motion is sub-pixel. Colours are RGB565.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GFX_SIZE 466            /* the round panel */
#define GFX_BAND_ROWS 24
#define GFX_BANDS ((GFX_SIZE + GFX_BAND_ROWS - 1) / GFX_BAND_ROWS)
#define GFX_MAX_ITEMS 192
#define GFX_TEXT_ARENA 2048
#define GFX_MAX_GLASS 6
#define GFX_GLASS_DIV 4         /* glass is blurred at 1/4 resolution */

typedef uint16_t gfx_color_t;

#define GFX_RGB(r, g, b) ((gfx_color_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
/* A neutral grey: green is red and blue widened by one bit. */
#define GFX_GREY(v) ((gfx_color_t)((((v) >> 3) << 11) | (((((v) >> 3) << 1) | ((v) >> 7)) << 5) | ((v) >> 3)))

typedef struct {
    uint32_t offset;    /* into the font's coverage bytes */
    uint8_t w, h;
    int8_t left, top;   /* bitmap origin relative to the pen, top is above the baseline */
    uint16_t advance;   /* 1/16 px */
} gfx_glyph_t;

typedef struct {
    const uint8_t *coverage;    /* A8, row by row */
    const gfx_glyph_t *glyphs;  /* one per entry of charset */
    const char *charset;        /* ASCII, sorted */
    int16_t size, ascent, descent;
} gfx_font_t;

typedef enum { GFX_LEFT, GFX_CENTER, GFX_RIGHT } gfx_align_t;

typedef enum { GFX_RRECT, GFX_STROKE, GFX_ARC, GFX_TEXT, GFX_GLASS, GFX_LINE } gfx_kind_t;

typedef struct {
    uint8_t kind, alpha;
    gfx_color_t color;
    int16_t top, bottom;        /* rows touched, half-open */
    union {
        struct { float x, y, w, h, r, width; } box;                 /* rrect, stroke */
        struct { float cx, cy, radius, width, start, sweep; } arc;  /* turns, 0 = 12 o'clock, clockwise */
        struct { float x0, y0, x1, y1, width; } line;               /* round ends */
        struct { float x, y, scale; const gfx_font_t *font; uint16_t at, len; } text; /* pen at baseline */
        struct { float x, y, w, h, r; uint8_t slot; int8_t lx, ly; } glass;
    };
} gfx_item_t;

/* A glass surface's backdrop: what lies under it, drawn small and blurred. */
typedef struct {
    int16_t x0, y0, w, h;       /* low-res origin (in low-res pixels) and size */
    uint32_t hash;
    gfx_color_t *pixels;
} gfx_backdrop_t;

/* Where a group of items lands: scaled about a point, moved, faded. */
typedef struct {
    float scale, dx, dy;
    uint16_t alpha;             /* 0..256 */
} gfx_xform_t;

#define GFX_MAX_XFORMS 8

typedef struct {
    gfx_xform_t xform, saved[GFX_MAX_XFORMS];
    uint8_t depth;
    int8_t light_x, light_y;    /* unit vector towards the light, x 64 */
    gfx_item_t items[GFX_MAX_ITEMS];
    uint16_t count, glass_count, text_used;
    uint16_t dropped;           /* items that did not fit: a bug, never silent */
    char text[GFX_TEXT_ARENA];
    gfx_backdrop_t backdrop[GFX_MAX_GLASS];
    gfx_color_t *glass_pool;
    size_t glass_pool_px, glass_pool_used;
    uint32_t band_hash[GFX_BANDS];
} gfx_frame_t;

/* glass_pool: scratch for blurred backdrops, about 12 K pixels per large pill. */
void gfx_frame_init(gfx_frame_t *f, gfx_color_t *glass_pool, size_t pool_px);
void gfx_begin(gfx_frame_t *f);

/* Until the matching pop, everything added is scaled by scale about (ox, oy),
 * moved by (dx, dy) and faded by alpha. Nests. */
void gfx_push(gfx_frame_t *f, float ox, float oy, float scale, float dx, float dy, uint8_t alpha);
void gfx_pop(gfx_frame_t *f);

void gfx_rrect(gfx_frame_t *f, float x, float y, float w, float h, float r, gfx_color_t c, uint8_t alpha);
void gfx_circle(gfx_frame_t *f, float cx, float cy, float radius, gfx_color_t c, uint8_t alpha);
void gfx_stroke(gfx_frame_t *f, float x, float y, float w, float h, float r, float width, gfx_color_t c,
                uint8_t alpha);
/* A ring segment with round caps. start and sweep are in turns from 12 o'clock. */
void gfx_arc(gfx_frame_t *f, float cx, float cy, float radius, float width, float start, float sweep,
             gfx_color_t c, uint8_t alpha);
/* A straight stroke with round ends: the ring's ticks. */
void gfx_line(gfx_frame_t *f, float x0, float y0, float x1, float y1, float width, gfx_color_t c, uint8_t alpha);
void gfx_text(gfx_frame_t *f, const gfx_font_t *font, const char *s, float x, float baseline, gfx_align_t align,
              float scale, gfx_color_t c, uint8_t alpha);
float gfx_text_width(const gfx_font_t *font, const char *s, float scale);
/* Where glass rims catch the light, in turns from 12 o'clock. */
void gfx_set_light(gfx_frame_t *f, float turns);
/* Liquid glass over everything added before it. */
void gfx_glass(gfx_frame_t *f, float x, float y, float w, float h, float r, gfx_color_t tint, uint8_t tint_alpha);

/* Blurs the glass backdrops and hashes each band. Call once, before drawing. */
void gfx_end(gfx_frame_t *f);

/* The columns a band needs on the round panel: even start, odd end. */
void gfx_band_span(int band, int *x0, int *x1, int *y0, int *y1);

/*
 * Draws one band into buf, (x1 - x0 + 1) * (y1 - y0 + 1) pixels in panel byte
 * order. Safe to call for different bands from different cores.
 */
void gfx_draw_band(const gfx_frame_t *f, int band, gfx_color_t *buf);

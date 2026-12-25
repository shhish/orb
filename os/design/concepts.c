/*
 * Product directions for Orb 2, drawn by the device's own renderer.
 *   concepts OUTDIR
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fonts.h"
#include "gfx.h"

#define C (GFX_SIZE / 2.0f)
#define TAU 6.28318531f
#define WHITE GFX_RGB(255, 255, 255)
#define SOFT GFX_GREY(160)
#define DIM GFX_GREY(96)
#define PLATTER GFX_GREY(32)
#define LIFT GFX_GREY(56)
#define BLUE GFX_RGB(0, 145, 255)
#define GREEN GFX_RGB(48, 209, 88)
#define YELLOW GFX_RGB(255, 214, 10)
#define TEAL GFX_RGB(0, 210, 224)
#define CLAUDE GFX_RGB(217, 119, 255)
#define PINK GFX_RGB(255, 55, 95)
#define BLACK GFX_RGB(0, 0, 0)

static gfx_frame_t f;
static gfx_color_t pool[64 * 1024];

/* Small icons from the renderer's own shapes. */
static void spark(float x, float y, float r, gfx_color_t c)
{
    gfx_rrect(&f, x - r * 0.16f, y - r, r * 0.32f, 2 * r, r * 0.16f, c, 255);
    gfx_rrect(&f, x - r, y - r * 0.16f, 2 * r, r * 0.32f, r * 0.16f, c, 255);
    gfx_circle(&f, x, y, r * 0.42f, c, 255);
}
static void bulb(float x, float y, float r, gfx_color_t c)
{
    gfx_circle(&f, x, y - r * 0.2f, r * 0.68f, c, 255);
    gfx_rrect(&f, x - r * 0.32f, y + r * 0.55f, r * 0.64f, r * 0.42f, r * 0.12f, c, 255);
}
static void code(float x, float y, float r, gfx_color_t c)
{
    gfx_stroke(&f, x - r, y - r * 0.78f, 2 * r, r * 1.56f, r * 0.34f, r * 0.2f, c, 255);
    gfx_rrect(&f, x - r * 0.5f, y + r * 0.18f, r * 0.6f, r * 0.2f, r * 0.1f, c, 255);
}
static void note(float x, float y, float r, gfx_color_t c)
{
    gfx_circle(&f, x - r * 0.3f, y + r * 0.45f, r * 0.42f, c, 255);
    gfx_rrect(&f, x - r * 0.02f, y - r * 0.9f, r * 0.2f, r * 1.35f, r * 0.1f, c, 255);
    gfx_rrect(&f, x - r * 0.02f, y - r * 0.9f, r * 0.75f, r * 0.34f, r * 0.17f, c, 255);
}

static void yes_no(float y)
{
    gfx_glass(&f, C - 170, y, 160, 82, 41, GFX_GREY(64), 140);
    gfx_glass(&f, C + 10, y, 160, 82, 41, GFX_GREY(64), 140);
    gfx_text(&f, &font_headline, "Deny", C - 90, y + 51, GFX_CENTER, 1, WHITE, 255);
    gfx_text(&f, &font_headline, "Allow", C + 90, y + 51, GFX_CENTER, 1, WHITE, 255);
}

/* A: Orbit. Everything you care about circles the time. */
static void satellite(float turn, float r, gfx_color_t ring, void (*icon)(float, float, float, gfx_color_t),
                      float progress)
{
    float x = C + 178 * sinf(turn * TAU), y = C - 178 * cosf(turn * TAU);
    gfx_circle(&f, x, y, r, PLATTER, 255);
    if (progress > 0) {
        gfx_arc(&f, x, y, r - 3, 5, 0, progress, ring, 255);
    }
    icon(x, y, r * 0.46f, ring);
}
static void orbit_face(void)
{
    gfx_stroke(&f, C - 178, C - 178, 356, 356, 178, 2, LIFT, 255);
    satellite(0.0f, 46, CLAUDE, spark, 0);
    gfx_arc(&f, C, C - 178, 55, 4, 0, 1, CLAUDE, 255);   /* needs you */
    satellite(0.17f, 34, BLUE, code, 0.62f);
    satellite(0.36f, 34, YELLOW, bulb, 0);
    satellite(0.64f, 34, PINK, note, 0);
    satellite(0.83f, 34, GREEN, spark, 0.8f);
    gfx_text(&f, &font_clock, "10:09", C, 280, GFX_CENTER, 0.82f, WHITE, 255);
    gfx_text(&f, &font_caption, "Claude needs you", C, 322, GFX_CENTER, 1, CLAUDE, 255);
}
static void orbit_ask(void)
{
    gfx_circle(&f, C, 98, 44, PLATTER, 255);
    spark(C, 98, 21, CLAUDE);
    gfx_text(&f, &font_title, "Deploy Cortex", C, 208, GFX_CENTER, 1, WHITE, 255);
    gfx_text(&f, &font_title, "to the Mac?", C, 254, GFX_CENTER, 1, WHITE, 255);
    gfx_text(&f, &font_caption, "Claude, in cortex", C, 296, GFX_CENTER, 1, SOFT, 255);
    yes_no(328);
}

/* B: Stack. A watch face, then a column of live cards you turn through. */
static void complication(float x, float y, float value, gfx_color_t c, const char *label)
{
    gfx_arc(&f, x, y, 38, 8, 0.625f, 0.75f, PLATTER, 255);
    gfx_arc(&f, x, y, 38, 8, 0.625f, 0.75f * value, c, 255);
    gfx_text(&f, &font_headline, label, x, y + 10, GFX_CENTER, 0.9f, WHITE, 255);
}
static void stack_face(void)
{
    gfx_text(&f, &font_headline, "SAT 28", C, 96, GFX_CENTER, 1, TEAL, 255);
    gfx_text(&f, &font_clock, "10:09", C, 248, GFX_CENTER, 1, WHITE, 255);
    complication(C - 112, 346, 0.7f, CLAUDE, "2");
    complication(C, 370, 0.45f, GREEN, "41\260");
    complication(C + 112, 346, 0.84f, BLUE, "84");
}
static void card(float y, float s, gfx_color_t accent, void (*icon)(float, float, float, gfx_color_t),
                 const char *title, const char *detail, uint8_t a)
{
    float w = 396 * s, h = 112 * s, x = C - w / 2;
    gfx_rrect(&f, x, y - h / 2, w, h, 36 * s, PLATTER, a);
    gfx_circle(&f, x + 54 * s, y, 28 * s, LIFT, a);
    icon(x + 54 * s, y, 15 * s, accent);
    gfx_text(&f, &font_headline, title, x + 96 * s, y - 6 * s, GFX_LEFT, s, WHITE, a);
    gfx_text(&f, &font_caption, detail, x + 96 * s, y + 30 * s, GFX_LEFT, s, SOFT, a);
}
static void stack_cards(void)
{
    card(110, 0.86f, CLAUDE, spark, "Claude", "Allow deploy?", 255);
    card(233, 1.0f, YELLOW, bulb, "Living Room", "3 lights on", 255);
    card(356, 0.86f, PINK, note, "Weird Fishes", "Radiohead", 255);
    for (int i = 0; i < 9; i++) {   /* where you are, along the rim */
        float turn = 0.25f + (i - 4) * 0.018f;
        gfx_circle(&f, C + 222 * sinf(turn * TAU), C - 222 * cosf(turn * TAU), i == 3 ? 6 : 4,
                   i == 3 ? WHITE : DIM, 255);
    }
}

/* C: Signal. Calm until something needs you, then it is the whole screen. */
static void signal_face(void)
{
    gfx_text(&f, &font_clock, "10", C, 210, GFX_CENTER, 1.3f, WHITE, 255);
    gfx_text(&f, &font_clock, "09", C, 372, GFX_CENTER, 1.3f, SOFT, 255);
    gfx_arc(&f, C, C, 224, 10, 0.93f, 0.14f, CLAUDE, 255);
}
static void signal_ask(void)
{
    gfx_arc(&f, C, C, 224, 10, 0, 1, CLAUDE, 255);
    gfx_text(&f, &font_headline, "Claude asks", C, 104, GFX_CENTER, 1, CLAUDE, 255);
    gfx_text(&f, &font_title, "Deploy Cortex", C, 200, GFX_CENTER, 1.15f, WHITE, 255);
    gfx_text(&f, &font_title, "to the Mac?", C, 254, GFX_CENTER, 1.15f, WHITE, 255);
    yes_no(318);
}

static void write_ppm(const char *path)
{
    static uint8_t rgb[GFX_SIZE * GFX_SIZE * 3];
    static gfx_color_t buf[GFX_SIZE * GFX_BAND_ROWS];
    memset(rgb, 0, sizeof(rgb));
    for (int band = 0; band < GFX_BANDS; band++) {
        int x0, x1, y0, y1;
        gfx_band_span(band, &x0, &x1, &y0, &y1);
        gfx_draw_band(&f, band, buf);
        const gfx_color_t *p = buf;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++, p++) {
                uint16_t c = (uint16_t)(*p << 8 | *p >> 8);
                uint8_t *out = rgb + (y * GFX_SIZE + x) * 3;
                out[0] = (uint8_t)((c >> 11) * 255 / 31);
                out[1] = (uint8_t)((c >> 5 & 63) * 255 / 63);
                out[2] = (uint8_t)((c & 31) * 255 / 31);
            }
        }
    }
    FILE *out = fopen(path, "wb");
    if (!out) {
        perror(path);
        exit(1);
    }
    fprintf(out, "P6\n%d %d\n255\n", GFX_SIZE, GFX_SIZE);
    fwrite(rgb, 1, sizeof(rgb), out);
    fclose(out);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*draw)(void);
    } screens[] = {
        { "a1", orbit_face },  { "a2", orbit_ask },   { "b1", stack_face },
        { "b2", stack_cards }, { "c1", signal_face }, { "c2", signal_ask },
    };
    if (argc != 2) {
        return 2;
    }
    gfx_frame_init(&f, pool, sizeof(pool) / sizeof(pool[0]));
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        gfx_begin(&f);
        screens[i].draw();
        gfx_end(&f);
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s.ppm", argv[1], screens[i].name);
        write_ppm(path);
        if (f.dropped) {
            fprintf(stderr, "%s dropped %d\n", screens[i].name, f.dropped);
        }
    }
    return 0;
}

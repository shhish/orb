#include "scenes.h"

#include <math.h>
#include <stdio.h>

#include "fonts.h"

#define C (GFX_SIZE / 2.0f)
#define WHITE GFX_RGB(255, 255, 255)
#define SECOND GFX_GREY(152)
#define PLATTER GFX_GREY(32)
#define BLUE GFX_RGB(0, 145, 255)
#define GREEN GFX_RGB(48, 209, 88)
#define ORANGE GFX_RGB(255, 146, 48)
#define PURPLE GFX_RGB(191, 90, 242)

static void face(gfx_frame_t *f, float t)
{
    float sec = fmodf(t, 60.0f) / 60.0f;
    gfx_arc(f, C, C, 222, 10, 0, 1, PLATTER, 255);
    gfx_arc(f, C, C, 222, 10, 0, sec, GREEN, 255);
    gfx_text(f, &font_headline, "Saturday 28", C, 122, GFX_CENTER, 1, ORANGE, 255);
    char clock[8];
    int minutes = 10 * 60 + 9 + (int)(t / 60);
    snprintf(clock, sizeof(clock), "%d:%02d", minutes / 60 % 12, minutes % 60);
    gfx_text(f, &font_clock, clock, C, 278, GFX_CENTER, 1, WHITE, 255);
    gfx_glass(f, C - 150, 312, 300, 74, 37, GFX_GREY(64), 120);
    gfx_circle(f, C - 112, 349, 9, ORANGE, 255);
    gfx_text(f, &font_headline, "2 need you", C - 90, 359, GFX_LEFT, 1, WHITE, 255);
}

static const struct {
    const char *title, *detail;
    gfx_color_t accent;
} ROWS[] = {
    { "Living Room", "3 lights on", ORANGE },  { "Claude", "Waiting for you", PURPLE },
    { "Timer", "12:40 left", GREEN },          { "Weather", "41 and clear", BLUE },
    { "Codex", "Running tests", BLUE },        { "Bedroom", "All off", SECOND },
    { "Now Playing", "Radiohead", GREEN },     { "Kitchen", "1 light on", ORANGE },
    { "Battery", "84 percent", GREEN },        { "Study", "Lamp at 75%", ORANGE },
    { "Settings", "Display and sound", SECOND }, { "Marble", "Best 0:41", PURPLE },
};
#define ROW_COUNT (int)(sizeof(ROWS) / sizeof(ROWS[0]))
#define ROW_PITCH 104.0f

/* A list that bends with the bezel: rows shrink and fade away from the middle. */
static void list(gfx_frame_t *f, float scroll)
{
    int first = (int)floorf((scroll - C) / ROW_PITCH);
    for (int i = first; i <= first + 6; i++) {
        float cy = C + i * ROW_PITCH - scroll;
        if (cy < -60 || cy > GFX_SIZE + 60) {
            continue;
        }
        int r = ((i % ROW_COUNT) + ROW_COUNT) % ROW_COUNT;
        float d = fabsf(cy - C) / C;
        float s = 1.0f - 0.26f * d * d;
        uint8_t a = (uint8_t)(255 * fmaxf(0.25f, 1.0f - 0.55f * d * d * d));
        float w = 404 * s, h = 94 * s, x = C - w / 2, y = cy - h / 2;
        gfx_rrect(f, x, y, w, h, 34 * s, PLATTER, a);
        gfx_circle(f, x + 48 * s, cy, 25 * s, ROWS[r].accent, a);
        gfx_text(f, &font_headline, ROWS[r].title, x + 88 * s, cy - 4 * s, GFX_LEFT, s, WHITE, a);
        gfx_text(f, &font_caption, ROWS[r].detail, x + 88 * s, cy + 28 * s, GFX_LEFT, s, SECOND, a);
    }
}

void scene_draw(gfx_frame_t *f, scene_t scene, float t, float scroll)
{
    gfx_begin(f);
    switch (scene) {
    case SCENE_FACE:
        face(f, t);
        break;
    case SCENE_LIST:
        list(f, scroll);
        gfx_glass(f, C - 70, 14, 140, 54, 27, GFX_GREY(64), 100);
        gfx_text(f, &font_headline, "Home", C, 51, GFX_CENTER, 1, WHITE, 255);
        break;
    case SCENE_GLASS: {
        list(f, scroll);
        float drift = 40 * sinf(t * 1.7f);
        gfx_glass(f, C - 70, 14, 140, 54, 27, GFX_GREY(64), 100);
        gfx_text(f, &font_headline, "Glass", C, 51, GFX_CENTER, 1, WHITE, 255);
        gfx_glass(f, C - 150 + drift, 366, 96, 72, 36, GFX_GREY(64), 90);
        gfx_glass(f, C + 54 - drift, 366, 96, 72, 36, BLUE, 150);
        gfx_text(f, &font_headline, "No", C - 102 + drift, 412, GFX_CENTER, 1, WHITE, 255);
        gfx_text(f, &font_headline, "Yes", C + 102 - drift, 412, GFX_CENTER, 1, WHITE, 255);
        break;
    }
    default:
        break;
    }
    gfx_end(f);
}

const char *scene_name(scene_t scene)
{
    static const char *const names[] = { "face", "list", "glass" };
    return names[scene % SCENE_COUNT];
}

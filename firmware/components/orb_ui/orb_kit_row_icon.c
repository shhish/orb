#include "orb_home_profile.h"
/* Native live icons keep the label compositor's exact sampling phase. Cache
 * decoded alpha, not a coloured/scaled raster, so colour and shoulder motion
 * continue to use LVGL's original painter (HIG §§4/5/6). */
#include "orb_kit_row.h"
#include "orb_ui_private.h"
#include "src/misc/lv_text_private.h"
#include <string.h>

typedef struct row_icon {
    struct row_icon *next;
    const lv_font_t *base;
    lv_font_t font;
    lv_font_glyph_dsc_t glyph;
    lv_draw_buf_t *alpha;
    uint32_t codepoint, revision;
    unsigned refs;
} row_icon_t;

typedef struct { row_icon_t *icon; } row_icon_label_t;
static row_icon_t *s_icons;
static void icon_event(lv_event_t *event);

static bool icon_descriptor(const lv_font_t *font, lv_font_glyph_dsc_t *out,
                             uint32_t letter, uint32_t next)
{
    (void)next;
    const row_icon_t *icon = font->user_data;
    if (letter != icon->codepoint) return false;
    *out = icon->glyph;
    return true;
}

static const void *icon_bitmap(lv_font_glyph_dsc_t *descriptor, lv_draw_buf_t *scratch)
{
    (void)scratch;
    const row_icon_t *icon = descriptor->resolved_font->user_data;
    return descriptor->req_raw_bitmap ? (const void *)icon->alpha->data : (const void *)icon->alpha;
}

static void icon_release(row_icon_t *icon)
{
    if (!icon || --icon->refs) return;
    row_icon_t **slot = &s_icons;
    while (*slot != icon) slot = &(*slot)->next;
    *slot = icon->next;
    lv_draw_buf_destroy(icon->alpha);
    orb_ui_free(icon);
}

static row_icon_t *icon_acquire(const lv_font_t *font, uint32_t codepoint)
{
    uint32_t revision = orb_fonts_revision();
    for (row_icon_t *icon = s_icons; icon; icon = icon->next)
        if (icon->base == font && icon->codepoint == codepoint && icon->revision == revision) {
            icon->refs++; return icon;
        }
    lv_font_glyph_dsc_t glyph;
    if (!lv_font_get_glyph_dsc(font, &glyph, codepoint, 0)) return NULL;
    if (!glyph.box_w || !glyph.box_h || glyph.format > LV_FONT_GLYPH_FORMAT_A8) {
        lv_font_glyph_release_draw_data(&glyph); return NULL;
    }
    row_icon_t *icon = orb_ui_alloc(sizeof(*icon));
    if (!icon) { lv_font_glyph_release_draw_data(&glyph); return NULL; }
    memset(icon, 0, sizeof(*icon));
    icon->alpha = lv_draw_buf_create(glyph.box_w, glyph.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if (!icon->alpha || lv_font_get_glyph_bitmap(&glyph, icon->alpha) != icon->alpha) {
        if (icon->alpha) lv_draw_buf_destroy(icon->alpha);
        lv_font_glyph_release_draw_data(&glyph); orb_ui_free(icon); return NULL;
    }
    lv_font_glyph_release_draw_data(&glyph);
    icon->base = font; icon->codepoint = codepoint; icon->revision = revision; icon->refs = 1;
    icon->font = *font;
    icon->font.user_data = icon; icon->font.fallback = font;
    icon->font.get_glyph_dsc = icon_descriptor; icon->font.get_glyph_bitmap = icon_bitmap;
    icon->font.release_glyph = NULL; icon->font.static_bitmap = 0;
    icon->glyph = glyph; icon->glyph.entry = NULL;
    icon->glyph.format = LV_FONT_GLYPH_FORMAT_A8;
    icon->glyph.stride = icon->alpha->header.stride;
    icon->next = s_icons; s_icons = icon;
    return icon;
}

static row_icon_label_t *icon_state(lv_obj_t *label)
{
    for (unsigned i = 0; i < lv_obj_get_event_count(label); i++) {
        lv_event_dsc_t *event = lv_obj_get_event_dsc(label, i);
        if (lv_event_dsc_get_cb(event) == icon_event) return lv_event_dsc_get_user_data(event);
    }
    return NULL;
}

void orb_kit_row_icon_cache(lv_obj_t *label)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_DISC);
    if (!label) return;
    const char *text = lv_label_get_text(label);
    uint32_t pos = 0, codepoint = lv_text_encoded_next(text, &pos);
    const lv_font_t *base = orb_icon_font_variant(ORB_TEXT_FOOTNOTE2, ORB_TEXT_EMPHASIZED);
    row_icon_label_t *state = icon_state(label);
    if (state && state->icon && state->icon->base == base && state->icon->codepoint == codepoint &&
        state->icon->revision == orb_fonts_revision()) return;
    row_icon_t *icon = codepoint && !text[pos] ? icon_acquire(base, codepoint) : NULL;
    if (!state && icon) {
        state = orb_ui_alloc(sizeof(*state));
        if (!state) { icon_release(icon); return; }
        state->icon = NULL;
        if (!lv_obj_add_event_cb(label, icon_event, LV_EVENT_ALL, state)) {
            icon_release(icon); orb_ui_free(state); return;
        }
    }
    /* Replace the font before dropping the last lease on its old descriptor. */
    lv_obj_set_style_text_font(label, icon ? &icon->font : base, 0);
    if (state) { icon_release(state->icon); state->icon = icon; }
}

static unsigned icon_refs(lv_obj_t *obj, row_icon_t *icon)
{
    row_icon_label_t *state = icon_state(obj);
    unsigned refs = state && state->icon == icon;
    for (unsigned i = 0; i < lv_obj_get_child_count(obj); i++) refs += icon_refs(lv_obj_get_child(obj, i), icon);
    return refs;
}

static void icon_event(lv_event_t *event)
{
    row_icon_label_t *state = lv_event_get_user_data(event);
    if (lv_event_reclaim(event, orb_ui_reclaim_size(state, sizeof(*state)))) {
        row_icon_t *icon = state->icon;
        lv_reclaim_t *q = lv_event_get_param(event);
        for (unsigned i = 0; i < q->shared_count; i++) if (q->shared[i] == icon) return;
        if (icon) {
            size_t bytes = icon_refs(q->root, icon) == icon->refs ? orb_ui_reclaim_size(icon, sizeof(*icon)) +
                lv_mem_get_size(icon->alpha) + lv_mem_get_size(icon->alpha->unaligned_data) : 0;
            lv_event_reclaim_shared(event, icon, bytes);
        }
        return;
    }
    if (lv_event_get_code(event) != LV_EVENT_DELETE) return;
    icon_release(state->icon); orb_ui_free(state);
}

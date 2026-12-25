#include "include/lvgl/core/lv_refr_profile.h"
/*
 * Liquid Glass (docs/hig.md §2.2). Per frame, a glass control is LVGL's
 * backdrop blur of what's beneath, tinted as the blur writes it (an Orb patch
 * to LVGL: no extra pass), plus two exact sparse alpha masks: a black one
 * holding the soft shadow outside and the darkened inner edge, and the lit
 * rim. The masks are drawn
 * from signed distance fields once per shape size (orb_glass_sdf.c) and kept
 * in slow memory; only the rim is rewritten, and only its own pixels, when the
 * light moves. LVGL's rounded fills, borders, arcs and box shadows cost far
 * more, as they rebuild their masks every frame.
 */
#include <math.h>
#include <string.h>

#include "orb_glass_sdf.h"
#include "orb_glass_masks.h"
#include "orb_glass_fused.h"
#include "orb_ui.h"
#include "orb_kit_motion.h"
#include "orb_ui_private.h"
#include "src/core/lv_obj_material_private.h"
#include "src/draw/lv_draw_private.h"
#include "src/misc/lv_area_private.h"

#define MAX_GLASS 16
#define BLUR_RADIUS ORB_PT(16)
typedef orb_glass_masks_t masks_t;
#include "orb_glass_private.h"

static glass_t *s_glass[MAX_GLASS];
static int s_count;
static orb_glass_preference_t s_preference = ORB_GLASS_PREFERENCE_DEFAULT;
static float s_light_deg = 270;   /* LVGL angles: 0 at 3 o'clock, clockwise; 270 is up */
static float s_light_amt = 0.5f;  /* 0..1, how far the device leans */
static uint32_t s_fallback_draws;
static lv_timer_t *s_prepare_timer;
static bool s_cache_suspended;
static int32_t s_pending_w, s_pending_h;
static int s_pending_step;

static void set_tint(glass_t *g);

static int32_t preference_blur(void)
{
    if (orb_ui_reduce_transparency()) return BLUR_RADIUS;
    return s_preference == ORB_GLASS_PREFERENCE_CLEAR ? BLUR_RADIUS * 2 / 3 :
        s_preference == ORB_GLASS_PREFERENCE_TINTED ? BLUR_RADIUS * 3 / 2 : BLUR_RADIUS;
}

bool orb_glass_set_preference(orb_glass_preference_t preference)
{
    if ((unsigned)preference > ORB_GLASS_PREFERENCE_TINTED) return false;
    if (preference == s_preference) return true;
    s_preference = preference;
    for (int i = 0; i < s_count; i++) {
        set_tint(s_glass[i]);
        lv_obj_invalidate(s_glass[i]->obj);
    }
    return true;
}

orb_glass_preference_t orb_glass_preference(void) { return s_preference; }

void orb_glass_build_stats(orb_glass_build_stats_t *out)
{
    if (!out) return;
    orb_glass_masks_stats(out);
    out->fallback_draws = s_fallback_draws;
}

static int swell_step(const glass_t *g)
{
    return orb_ui_reduce_motion() ? 0 : (int)(g->swell * (SWELL_STEPS - 1) + 0.5f);
}

static void release_mask(glass_t *g)
{
    if (g->mask) g->mask->refs--;
    g->mask = NULL;
}

static bool mask_matches_state(glass_t *g, int32_t w, int32_t h)
{
    return g->mask && g->mask->w == w && g->mask->h == h &&
        g->mask->rest_w == g->w && g->mask->rest_h == g->h;
}

static void release_hidden_leases(void)
{
    /* orb_memory calls this under the UI lock. No style writes, preparation
     * or cache admission here: eviction can happen while drawing a snapshot. */
    for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        int32_t w, h;
        orb_glass_masks_size(g->w, g->h, g->kit_press ? -swell_step(g) : swell_step(g), &w, &h);
        if (g->mask && ((!g->admission && !lv_obj_is_visible(g->obj)) || !mask_matches_state(g, w, h))) release_mask(g);
    }
}

/* This is also run before cache admission/eviction, not just from DRAW: a
 * hidden parent or a replaced active screen sends no event to its children. */
static void request_masks(glass_t *g)
{
    bool visible = !s_cache_suspended && (g->admission || orb_glass_reveal_pending(g->obj) || lv_obj_is_visible(g->obj));
    if (visible != g->visible) g->mask_failed = 0;
    g->visible = visible;
    int32_t w, h;
    int step = swell_step(g);
    orb_glass_masks_size(g->w, g->h, g->kit_press ? -step : step, &w, &h);
    if (g->mask && (!visible || !mask_matches_state(g, w, h))) release_mask(g);
    if (!visible) return;
    if (g->kit_press && (g->prepared_steps | g->mask_failed) != (1u << SWELL_STEPS) - 1 && s_prepare_timer)
        lv_timer_resume(s_prepare_timer);
    if (g->mask) return;
    g->mask = orb_glass_masks_lookup(g->w, g->h, g->kit_press ? -step : step);
    if (g->mask) { g->mask->refs++; g->prepared_steps |= 1u << step; }
    else if (!(g->mask_failed & (1u << step)) && s_prepare_timer) {
        g->prepared_steps &= ~(1u << step);
        orb_glass_masks_defer();
        lv_timer_resume(s_prepare_timer);
    }
}

static void sync_masks(void)
{
    for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        masks_t *before = g->mask;
        request_masks(g);
        if (g->mask != before) {
            set_tint(g);
            if (g->visible) lv_obj_invalidate(g->obj);
        }
    }
}

static bool preparation_idle(void)
{
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input))
        if (lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED || lv_indev_get_scroll_obj(input)) return false;
    /* Native navigation/scroll animations get the frame budget first. Kit
     * material clocks can safely keep showing their established flat fallback. */
    return lv_anim_count_running() == 0;
}

/* The bounded queue is the live owner registry (MAX_GLASS), with one shared
 * geometry in flight. It contains no object pointers that can outlive DELETE.
 * Rest geometry always precedes a lazily requested press-state variant. */
static bool needs_shape(glass_t *g, int step)
{
    if (g->mask_failed & (1u << step)) return false;
    if (orb_glass_masks_lookup(g->w, g->h, g->kit_press ? -step : step)) {
        g->prepared_steps |= 1u << step;
        return false;
    }
    return true;
}

static glass_t *next_shape(int *step)
{
    for (int pass = -1; pass < 3; pass++) for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        if (!g->visible || (pass == -1 && !g->admission) || (pass == 2 && g->admission)) continue;
        int active = swell_step(g);
        int first = pass == 2 ? 1 : pass == 1 ? active : 0;
        int end = pass == 2 ? SWELL_STEPS : first + 1;
        if (pass == 2 && (!g->kit_press || !(g->prepared_steps & 1))) continue;
        if (pass == 0 && active && (g->prepared_steps & 1)) continue;
        for (int k = first; k < end; k++) {
            if (pass == 2 && (g->prepared_steps & (1u << k))) continue;
            if (!needs_shape(g, k)) continue;
            *step = k;
            return g;
        }
    }
    return NULL;
}

static bool job_wanted(void)
{
    for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        if (!g->visible) continue;
        int step = swell_step(g);
        if (orb_glass_masks_matches(g->w, g->h, 0) ||
            orb_glass_masks_matches(g->w, g->h, g->kit_press ? -step : step)) return true;
        if (g->kit_press) for (int k = 1; k < SWELL_STEPS; k++)
            if (!(g->prepared_steps & (1u << k)) &&
                orb_glass_masks_matches(g->w, g->h, -k)) return true;
    }
    return false;
}

static void prepare_masks(lv_timer_t *timer)
{
    uint64_t started = orb_glass_masks_clock_us();
    /* Timer callbacks run after the previous renderer has joined its workers.
     * No draw-task buffer can be evicted merely because a press has ended. */
    orb_glass_masks_draw_done();
    sync_masks();
    bool revealing = orb_glass_reveal_tick();
    if (orb_glass_masks_pending() && !job_wanted()) orb_glass_masks_cancel();
    bool admission = false;
    for (int i = 0; i < s_count; i++) admission |= s_glass[i]->admission || orb_glass_reveal_pending(s_glass[i]->obj);
    if (!admission && !preparation_idle()) {
        orb_glass_masks_defer();
        orb_glass_masks_record_slice(started);
        return;
    }
    int step = 0;
    glass_t *owner = next_shape(&step);
    if (!orb_glass_masks_pending()) {
        if (!owner) {
            if (!revealing) lv_timer_pause(timer);
            orb_glass_masks_record_slice(started);
            return;
        }
        if (!orb_glass_masks_begin(owner->w, owner->h, owner->kit_press ? -step : step)) {
            owner->mask_failed |= 1u << step;
            orb_glass_masks_record_slice(started);
            return;
        }
        s_pending_w = owner->w;
        s_pending_h = owner->h;
        s_pending_step = owner->kit_press ? -step : step;
    }
    /* Begin/allocate/generate/publish are individually resumable. Never start
     * a second shape in the same callback, even on a fast host. */
    bool finished = orb_glass_masks_slice();
    if (finished) {
        /* A denied geometry is not retried every tick. Visibility, resize and
         * explicit cache restoration provide fresh admission opportunities. */
        bool ready = orb_glass_masks_lookup(s_pending_w, s_pending_h, s_pending_step) != NULL;
        for (int i = 0; i < s_count; i++) {
            glass_t *g = s_glass[i];
            if (g->w != s_pending_w || g->h != s_pending_h ||
                (s_pending_step && g->kit_press != (s_pending_step < 0))) continue;
            unsigned bit = 1u << (s_pending_step < 0 ? -s_pending_step : s_pending_step);
            g->prepared_steps |= bit;
            if (!ready) g->mask_failed |= bit;
        }
        sync_masks();
    }
    orb_glass_masks_record_slice(started);
}

/* Admission is an explicit lease for an inactive snapshot subtree. The
 * bounded B2 worker remains the sole generator; this API never drains it. */
bool orb_glass_request_subtree(lv_obj_t *root, bool request)
{
    bool ready = !s_cache_suspended;
    for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        lv_obj_t *parent = g->obj;
        while (parent && parent != root) parent = lv_obj_get_parent(parent);
        if (!parent) continue;
        g->admission = request;
        if (request && !orb_glass_masks_lookup(g->w, g->h, 0)) ready = false;
    }
    sync_masks();
    if (request && s_prepare_timer) lv_timer_resume(s_prepare_timer);
    return ready;
}

bool orb_glass_control_ready(lv_obj_t *obj)
{
    for (int i = 0; i < s_count; i++) if (s_glass[i]->obj == obj) {
        glass_t *g = s_glass[i];
        return !s_cache_suspended && orb_glass_masks_lookup(g->w, g->h, g->kit_press ? -swell_step(g) : swell_step(g));
    }
    return false;
}

void orb_glass_open_subtree_mode(lv_obj_t *root, bool cold)
{
    for (int i = 0; i < s_count; i++) {
        lv_obj_t *parent = s_glass[i]->obj;
        while (parent && parent != root) parent = lv_obj_get_parent(parent);
        if (parent) orb_glass_reveal_request(s_glass[i]->obj, !cold && orb_glass_control_ready(s_glass[i]->obj));
    }
    orb_glass_request_subtree(root, true);
}

static void refresh_leases(lv_event_t *event)
{
    orb_glass_reveal_frame();
    (void)event;
    /* REFR_START is before tasks are queued; previously submitted work has
     * completed. Checking all owners also covers screens hidden under games. */
    orb_glass_masks_draw_done();
    sync_masks();
}

void orb_glass_cache_clear(void)
{
    orb_glass_masks_draw_done();
    sync_masks();
    if (orb_glass_masks_pending() && !job_wanted()) orb_glass_masks_cancel();
    orb_glass_masks_clear(!s_count);
}

void orb_glass_cache_prewarm(void)
{
    if (s_cache_suspended) return;
    orb_glass_masks_draw_done();
    sync_masks();
    orb_glass_masks_prewarm();
}

static masks_t *masks_for(glass_t *g)
{
    masks_t *m = g->mask;
    /* Snapshot rendering can draw an inactive tree. Borrow cached geometry
     * for that draw without retaining a hidden control's object lease. */
    if (!m && !s_cache_suspended)
        m = orb_glass_masks_lookup(g->w, g->h, g->kit_press ? -swell_step(g) : swell_step(g));
    if (m) orb_glass_masks_relight(m, s_light_deg, s_light_amt);
    return m;
}

void orb_glass_cache_suspend(void)
{
    if (s_cache_suspended) return;
    s_cache_suspended = true;
    if (s_prepare_timer) lv_timer_pause(s_prepare_timer);
    orb_glass_masks_cancel();
    for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        lv_obj_material_unregister(g->obj);
        release_mask(g);
        g->mask_failed = g->prepared_steps = 0;
    }
    orb_glass_cache_clear();
}

void orb_glass_cache_resume(void)
{
    if (!s_cache_suspended) return;
    s_cache_suspended = false;
    for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        g->mask_failed = 0;
        set_tint(g); /* lookup-only; missing geometry keeps the existing fallback */
        if (lv_obj_is_visible(g->obj)) {
            lv_obj_material_register(g->obj, g->w + 2 * (int32_t)(g->w * SWELL / 2),
                g->h + 2 * (int32_t)(g->h * SWELL / 2), SHADOW_PAD, orb_ui_alloc, orb_ui_free);
            lv_obj_material_set_active(g->obj, !(g->material_reduced && g->amount < 1));
            lv_obj_invalidate(g->obj);
        }
    }
}

static glass_t *find(lv_obj_t *obj)
{
    for (int i = 0; i < s_count; i++) {
        if (s_glass[i]->obj == obj) {
            return s_glass[i];
        }
    }
    return NULL;
}

/* The rectangle the glass is drawn in: its box, grown while pressed. */
static void glass_area(lv_obj_t *obj, lv_area_t *a)
{
    lv_obj_get_coords(obj, a);
    lv_area_increase(a, lv_obj_get_style_transform_width(obj, LV_PART_MAIN),
                     lv_obj_get_style_transform_height(obj, LV_PART_MAIN));
}

#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
static void fused_frame(lv_event_t *e)
{
    glass_t *g = lv_event_get_user_data(e);
    g->fused_attempted = g->fused_ready = g->fused_drawn = false;
    /* Bench/navigation preserves inactive objects. Their reduced maps must
     * not consume the active screen's internal material admission budget. */
    if (lv_obj_get_screen(g->obj) != lv_display_get_screen_active(lv_obj_get_display(g->obj)))
        orb_glass_fused_release(&g->fused);
}

static bool fused_draw(lv_draw_task_t *task, const lv_draw_blur_dsc_t *dsc, const lv_area_t *coords)
{
    glass_t *g = find(dsc->base.obj);
    if (!g || !g->fused_ready) return false;
    masks_t *m = g->mask;
    if (!m) return false;
    bool drawn = orb_glass_fused_draw(&g->fused, task, dsc, coords, &m->dark, &m->rim,
                                      SHADOW_PAD, (lv_opa_t)(g->amount * LV_OPA_COVER));
    g->fused_drawn = drawn;
    return drawn;
}

static void prepare_fused(glass_t *g, lv_layer_t *layer)
{
    g->fused_drawn = false;
    if (g->fused_attempted) return;
    lv_area_t shape, visible;
    glass_area(g->obj, &shape);
    if (!lv_area_intersect(&visible, &shape, &layer->_clip_area) ||
        !lv_area_intersect(&visible, &visible, &layer->buf_area)) return;
    g->fused_attempted = true;
    if (orb_ui_reduce_transparency() || g->material_reduced || !masks_for(g) ||
        (layer->color_format != LV_COLOR_FORMAT_RGB565 && layer->color_format != LV_COLOR_FORMAT_RGB565_SWAPPED)) {
        orb_glass_fused_note_fallback();
        return;
    }
    masks_t *m = masks_for(g);
    /* A press's independently rounded transform can lie between shared SDF
     * sizes. Preserve the reference material for those transient geometries. */
    if (lv_area_get_width(&shape) != m->w || lv_area_get_height(&shape) != m->h) {
        orb_glass_fused_note_fallback();
        return;
    }
    g->fused_ready = orb_glass_fused_prepare(&g->fused, g->obj, &shape, (int32_t)(preference_blur() * g->amount));
    if (g->fused_ready) lv_obj_material_unregister(g->obj);
}
#endif

/* HIG §6: Reduce Motion cross-fades a fixed material. LVGL's ordinary
 * opacity does not attenuate backdrop blur, so preserve only this control's
 * actual backdrop, then mix its complete rendered pixels back over it. The
 * small buffer lives in the UI allocator (PSRAM) for the transition only. */
static void finish_layer(lv_layer_t *layer)
{
    /* wait_for_finish alone only joins work already dispatched; pending
     * content and blur tasks also have to be drained before touching pixels. */
    while (layer->draw_task_head) {
        lv_draw_dispatch();
        lv_draw_wait_for_finish();
    }
}

static void capture_backdrop(lv_event_t *e)
{
    glass_t *g = find(lv_event_get_target_obj(e));
    if (!g) return;
    /* Hidden system/setup objects do not consume preparation jobs. Their
     * first visible refresh schedules an unfamiliar shape for the next tick. */
    set_tint(g); /* also refresh a snapshot's borrowed-cache/fallback style */
    masks_t *mask = masks_for(g);
    if (mask) orb_glass_masks_draw_pin(mask);
    lv_layer_t *layer = lv_event_get_layer(e);
#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
    prepare_fused(g, layer);
    if (g->fused_ready) return;
#endif
    /* Inactive screens release their bounded material leases. Re-admit the
     * preserved shell on its first draw after a benchmark/navigation return. */
    if (lv_obj_material_register(g->obj, g->w + 2 * (int32_t)(g->w * SWELL / 2),
                                 g->h + 2 * (int32_t)(g->h * SWELL / 2),
                                 SHADOW_PAD, orb_ui_alloc, orb_ui_free)) {
        lv_obj_material_set_active(g->obj, !(g->material_reduced && g->amount < 1));
        lv_obj_material_restore(layer, g->obj);
    }
    if (!g->material_reduced || !g->backdrop || g->amount >= 1) return;
    lv_area_t area;
    glass_area(g->obj, &area);
    g->backdrop_ready = false;
    if (!lv_area_intersect(&area, &area, &layer->_clip_area) ||
        !lv_area_intersect(&area, &area, &layer->buf_area)) return;
    unsigned bytes = lv_color_format_get_size(layer->color_format);
    size_t row_bytes = (size_t)lv_area_get_width(&area) * bytes;
    if (!bytes || row_bytes * lv_area_get_height(&area) > g->backdrop_capacity) return;
    finish_layer(layer);
    for (int32_t y = area.y1; y <= area.y2; y++) {
        const void *source = lv_draw_layer_go_to_xy(layer, area.x1 - layer->buf_area.x1, y - layer->buf_area.y1);
        memcpy(g->backdrop + (size_t)(y - area.y1) * row_bytes, source, row_bytes);
    }
    g->backdrop_area = area;
    g->backdrop_ready = true;
}

static void crossfade_backdrop(glass_t *g, lv_layer_t *layer)
{
    if (!g->backdrop_ready) return;
    finish_layer(layer);
    const lv_area_t *area = &g->backdrop_area;
    unsigned bytes = lv_color_format_get_size(layer->color_format);
    size_t row_bytes = (size_t)lv_area_get_width(area) * bytes;
    unsigned alpha = (unsigned)(g->amount * 255);
    for (int32_t y = area->y1; y <= area->y2; y++) {
        uint8_t *result = lv_draw_layer_go_to_xy(layer, area->x1 - layer->buf_area.x1, y - layer->buf_area.y1);
        const uint8_t *backdrop = g->backdrop + (size_t)(y - area->y1) * row_bytes;
        if (layer->color_format == LV_COLOR_FORMAT_RGB565 ||
            layer->color_format == LV_COLOR_FORMAT_RGB565_SWAPPED) {
            bool swapped = layer->color_format == LV_COLOR_FORMAT_RGB565_SWAPPED;
            for (size_t x = 0; x < row_bytes; x += 2) {
                uint16_t src, dst;
                memcpy(&src, backdrop + x, 2);
                memcpy(&dst, result + x, 2);
                if (swapped) {
                    src = (src >> 8) | (src << 8);
                    dst = (dst >> 8) | (dst << 8);
                }
                unsigned r = (((dst >> 11) * alpha + (src >> 11) * (255 - alpha)) + 127) / 255;
                unsigned green = ((((dst >> 5) & 63) * alpha + ((src >> 5) & 63) * (255 - alpha)) + 127) / 255;
                unsigned b = (((dst & 31) * alpha + (src & 31) * (255 - alpha)) + 127) / 255;
                dst = (r << 11) | (green << 5) | b;
                if (swapped) dst = (dst >> 8) | (dst << 8);
                memcpy(result + x, &dst, 2);
            }
        } else {
            for (size_t x = 0; x < row_bytes; x++) {
                result[x] = (result[x] * alpha + backdrop[x] * (255 - alpha) + 127) / 255;
            }
        }
    }
    g->backdrop_ready = false;
}

static void on_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    glass_t *g = find(obj);
    if (!g) {
        return;
    }
    /* Retain the exact material before shadow/rim/labels; HIG §2.2 still draws
     * real backdrop-dependent glass and screen-anchored dither unchanged. */
#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
    /* Join the blur before deciding whether its edge/rim were fused. */
    if (g->fused_ready) finish_layer(lv_event_get_layer(e));
    if (!g->fused_drawn)
#endif
        lv_obj_material_capture_base(lv_event_get_layer(e), obj);
    /* After LVGL's tinted blur (DRAW_MAIN): shadow and darkened edge, then the lit rim. */
    masks_t *m = masks_for(g);
    lv_layer_t *layer = lv_event_get_layer(e);
    crossfade_backdrop(g, layer);
    if (!m) {
        lv_refr_profile_hit(LV_REFR_PROF_MASK_FALLBACK, obj);
        s_fallback_draws++;
        return;
    }
    orb_glass_masks_draw_pin(m);
    lv_area_t a, ma, da;
    glass_area(obj, &a);
    lv_area_set(&ma, 0, 0, m->w - 1, m->h - 1);
    lv_area_align(&a, &ma, LV_ALIGN_CENTER, 0, 0);
    da = ma;
    lv_area_increase(&da, SHADOW_PAD, SHADOW_PAD);
    /* HIG §2.2: the edge, shadow and highlight develop with the material.
     * Reduced Motion cross-fades its complete rendered pixels over the backdrop. */
    lv_opa_t amount = (lv_opa_t)(g->amount * LV_OPA_COVER);
#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
    if (g->fused_drawn) {
        /* The inner dark edge and relit rim were already composed. Only the
         * external shadow remains; clip it around the material rectangle. */
        lv_area_t saved = layer->_clip_area;
        const lv_area_t outside[] = {
            {da.x1, da.y1, da.x2, ma.y1 - 1}, {da.x1, ma.y2 + 1, da.x2, da.y2},
            {da.x1, ma.y1, ma.x1 - 1, ma.y2}, {ma.x2 + 1, ma.y1, da.x2, ma.y2},
        };
        for (unsigned i = 0; i < 4; i++) {
            if (lv_area_intersect(&layer->_clip_area, &saved, &outside[i]))
                orb_glass_plane_draw(layer, &m->dark, &da, lv_color_black(), amount);
        }
        layer->_clip_area = saved;
        return;
    }
#endif
    orb_glass_plane_draw(layer, &m->dark, &da, lv_color_black(), amount);
    orb_glass_plane_draw(layer, &m->rim, &ma, lv_color_white(), amount);
}

/* The tint, which LVGL's blur mixes in: brighter while pressed. With Reduce
 * Transparency it is nearly opaque, as Apple's frostier material. */
static void set_tint(glass_t *g)
{
    request_masks(g);
    bool missing = !g->mask && (s_cache_suspended || !orb_glass_masks_lookup(
        g->w, g->h, g->kit_press ? -swell_step(g) : swell_step(g)));
    bool opaque = orb_ui_reduce_transparency() || missing;
    lv_opa_t opa;
    if (g->kind == ORB_GLASS_TINTED) {
        /* Low tints over black use accent ink (Design 1.0). Preserve the
         * established 70..90% recipe, and brighten lighter tints only within
         * the same bounded material instead of jumping to a solid accent. */
        float strength = fmaxf(0, (float)(g->tint_opa - LV_OPA_70) / (LV_OPA_90 - LV_OPA_70));
        float pressed = g->tint_opa < LV_OPA_70 ? g->tint_opa + LV_OPA_20 :
            LV_OPA_90 + (LV_OPA_COVER * 95 / 100 - LV_OPA_90) * strength;
        opa = (lv_opa_t)(opaque ? LV_OPA_COVER : g->tint_opa + (pressed - g->tint_opa) * g->swell);
    } else {
        opa = (lv_opa_t)(opaque ? LV_OPA_90 : LV_OPA_20 + (LV_OPA_40 - LV_OPA_20) * g->swell);
    }
    /* HIG §6: clarity changes the existing material, never adds another tint
     * or removes adaptive contrast. Opaque accessibility remains identical. */
    if (!opaque && g->kind == ORB_GLASS_REGULAR) {
        if (s_preference == ORB_GLASS_PREFERENCE_CLEAR) opa = opa * 2 / 3;
        else if (s_preference == ORB_GLASS_PREFERENCE_TINTED)
            opa = LV_MIN(LV_OPA_90, opa + LV_OPA_20);
    }
    /* HIG §6: Reduce Transparency replaces glass with an opaque dark
     * surface; it must not turn a low-alpha tint into a bright solid fill. */
    bool dark_surface = opaque && (g->kind == ORB_GLASS_REGULAR || g->tint_opa < LV_OPA_70);
    lv_color_t colour = dark_surface ? ORB_GRAY6 : g->tint;
    if (dark_surface && g->kit_press) {
        /* Reduce Transparency retains a solid surface, with the same bounded
         * press brightening instead of introducing translucent pixels. */
        colour = lv_color_mix(ORB_GRAY5, ORB_GRAY6, (lv_opa_t)(g->swell * LV_OPA_COVER));
    }
    lv_obj_set_style_bg_color(g->obj, colour, 0);
    float amount = g->material_reduced ? 1.0f : g->amount;
    lv_obj_set_style_bg_opa(g->obj, (lv_opa_t)(opa * amount), 0);
    lv_obj_set_style_blur_radius(g->obj, missing ? 0 : (int32_t)(preference_blur() * amount), 0);
    /* A cold/memory-denied SDF uses an ordinary opaque fill. Backdrop blur
     * consumes that fill as tint, but a zero-radius blur emits no pixels;
     * keeping it enabled would leave only the control’s label visible. */
    lv_obj_set_style_blur_backdrop(g->obj, !missing, 0);
}

bool orb_glass_set_tint_opacity(lv_obj_t *obj, lv_opa_t resting_opa)
{
    glass_t *g = find(obj);
    if (!g || g->kind != ORB_GLASS_TINTED || resting_opa < 61 || resting_opa > LV_OPA_90)
        return false;
    if (g->tint_opa == resting_opa) return true;
    /* HIG §2.2: tune the existing backdrop tint; retain blur, lensing,
     * relit rim and press geometry instead of painting an opaque fill. */
    g->tint_opa = resting_opa;
    set_tint(g);
    return true;
}

static void apply_amount(glass_t *g)
{
    /* Reduced Motion mixes a complete material with its real backdrop after
     * DRAW_MAIN. Do not admit that transient external mix into the base key. */
    lv_obj_material_set_active(g->obj, !(g->material_reduced && g->amount < 1));
    set_tint(g);
    /* Only labels follow amount in the normal path; never alpha-fade the
     * complete glass. HIG §6 explicitly permits a 150 ms cross-fade for RM. */
    lv_obj_set_style_opa(g->obj, g->rest_opa, 0);
    lv_obj_set_style_text_opa(g->obj, (lv_opa_t)(g->rest_text_opa * g->amount), 0);
    lv_obj_set_hidden(g->obj, g->amount <= 0);
    lv_obj_invalidate(g->obj);
}

static bool material_frame(void *context, uint32_t elapsed, uint32_t dt, bool finish)
{
    glass_t *g = context;
    if (finish || elapsed >= (g->material_reduced ? 150 : 550)) {
        g->amount = g->target;
        orb_delight_spring_reset(&g->material, g->amount);
        orb_ui_free(g->backdrop);
        g->backdrop = NULL;
        g->backdrop_capacity = 0;
        g->backdrop_ready = false;
        apply_amount(g);
        return false;
    }
    if (g->material_reduced) {
        float progress = LV_CLAMP(0.0f, elapsed / 150.0f, 1.0f);
        g->amount = g->start_amount + (g->target - g->start_amount) * progress;
    } else {
        orb_delight_spring_step(&g->material, dt / 1000.f, .55f, 0);
        g->amount = LV_CLAMP(0.0f, g->material.value, 1.0f);
    }
    apply_amount(g);
    return true;
}

/* The clock slot lives on the parent at start time; cancel there even if
 * the glass has since been reparented, so the slot never outlives g. */
static void material_cancel(glass_t *g)
{
    if (!g->material_owner) return;
    orb_kit_motion_cancel(g->material_owner, g, false);
    g->material_owner = NULL;
}

bool orb_glass_set_amount(lv_obj_t *obj, float amount)
{
    glass_t *g = find(obj);
    if (!g || !isfinite(amount)) return false;
    material_cancel(g);
    g->material_started = true;
    orb_ui_free(g->backdrop);
    g->backdrop = NULL;
    g->backdrop_capacity = 0;
    g->backdrop_ready = false;
    g->material_reduced = false;
    g->amount = LV_CLAMP(0.0f, amount, 1.0f);
    orb_delight_spring_reset(&g->material, g->amount);
    apply_amount(g);
    return true;
}

float orb_glass_get_amount(lv_obj_t *obj)
{
    glass_t *g = find(obj);
    return g ? g->amount : 0;
}

bool orb_glass_materialise(lv_obj_t *obj, bool visible)
{
    glass_t *g = find(obj);
    if (!g) return false;
    /* The first entrance starts absent; apply() itself remains immediate for
     * existing callers. Subsequent calls reverse from the current material. */
    if (!g->material_started) {
        g->rest_opa = lv_obj_get_style_opa(obj, 0);
        g->rest_text_opa = lv_obj_get_style_text_opa(obj, 0);
        if (visible) g->amount = 0;
        g->material_started = true;
    }
    material_cancel(g);
    g->material_reduced = orb_ui_reduce_motion();
    g->target = visible ? 1.0f : 0.0f;
    g->start_amount = g->amount;
    g->material.value = g->amount;
    orb_delight_spring_target(&g->material, g->target);
    if (g->amount == g->target && g->material.velocity == 0) {
        orb_ui_free(g->backdrop);
        g->backdrop = NULL;
        g->backdrop_capacity = 0;
        g->backdrop_ready = false;
        apply_amount(g);
        return true;
    }
    if (g->material_reduced) {
        orb_delight_spring_reset(&g->material, g->amount);
        if (!g->backdrop) {
            int32_t w = g->w + 2 * lv_obj_get_style_transform_width(obj, 0);
            int32_t h = g->h + 2 * lv_obj_get_style_transform_height(obj, 0);
            /* A transformed ancestor can introduce an ARGB layer even on
             * the RGB565 panel. Four bytes/pixel bounds both cases. */
            g->backdrop_capacity = (size_t)w * h * sizeof(lv_color32_t);
            g->backdrop = orb_ui_alloc(g->backdrop_capacity);
        }
        /* Low-memory fallback is an immediate fixed material, never an
         * animated blur or an invisible control with an active hit target. */
        if (!g->backdrop) g->amount = g->target;
    } else {
        orb_ui_free(g->backdrop);
        g->backdrop = NULL;
        g->backdrop_capacity = 0;
    }
    apply_amount(g);
    if (g->amount == g->target && g->material.velocity == 0) return true;
    /* The child is intentionally hidden at material amount zero. Its live
     * parent owns the shared clock; deletion cancels this exact property. */
    g->material_owner = lv_obj_get_parent(obj);
    if (!orb_kit_motion_start_fade(g->material_owner, g, material_frame, g)) g->material_owner = NULL;
    return true;
}

static void on_ext_draw_size(lv_event_t *e)
{
    lv_event_set_ext_draw_size(e, SHADOW_PAD);
}

static void swell_exec(void *var, int32_t v)
{
    lv_obj_t *obj = var;
    glass_t *g = find(obj);
    if (!g) {
        return;
    }
    g->swell = v / 1024.0f;
    set_tint(g);
    /* Reduce Motion: the brightening alone, no change of size. */
    float grow = orb_ui_reduce_motion() ? 0 : SWELL * g->swell / 2;
    lv_obj_set_style_transform_width(obj, (int32_t)(g->w * grow), 0);
    lv_obj_set_style_transform_height(obj, (int32_t)(g->h * grow), 0);
}

/* Pressed: the glass swells slightly and brightens, as Apple's controls do. */
static void on_press(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    glass_t *g = find(obj);
    if (!g || g->kit_press) {
        return;
    }
    bool down = lv_event_get_code(e) == LV_EVENT_PRESSED;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, swell_exec);
    lv_anim_set_values(&a, (int32_t)(g->swell * 1024), down ? 1024 : 0);
    lv_anim_set_duration(&a, down ? 120 : 250);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

bool orb_glass_kit_press(lv_obj_t *obj, int32_t progress)
{
    glass_t *g = find(obj);
    if (!g) return false;
    if (!g->kit_press) {
        lv_anim_delete(obj, swell_exec);
        g->kit_press = true;
        /* HIG §2.2 contraction changes the geometry key, never constructs
         * masks in this input/construction callback. */
        release_mask(g);
        g->mask_failed = g->prepared_steps = 0;
    }
    g->swell = LV_CLAMP(0, progress, 1024) / 1024.f;
    int32_t w, h;
    orb_glass_masks_size(g->w, g->h, -swell_step(g), &w, &h);
    lv_obj_set_style_transform_width(obj, (w - g->w) / 2, 0);
    lv_obj_set_style_transform_height(obj, (h - g->h) / 2, 0);
    set_tint(g);
    lv_obj_invalidate(obj);
    return true;
}

void orb_glass_kit_resize(lv_obj_t *obj)
{
    glass_t *g = find(obj);
    if (!g) return;
    lv_obj_update_layout(obj);
    int32_t w = lv_obj_get_width(obj), h = lv_obj_get_height(obj);
    if (w == g->w && h == g->h) return;
    release_mask(g);
    g->w = w;
    g->h = h;
    g->prepared_steps = 0;
    g->mask_failed = 0;
    if (g->kit_press) orb_glass_kit_press(obj, (int32_t)lroundf(g->swell * 1024));
    else request_masks(g);
    if (!s_cache_suspended) lv_obj_material_register(obj, w, h, SHADOW_PAD, orb_ui_alloc, orb_ui_free);
}

static void on_delete(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_DELETE && code != LV_EVENT_GET_RECLAIM_SIZE) return;
    lv_obj_t *obj = lv_event_get_target_obj(e);
    for (int i = 0; i < s_count; i++) {
        glass_t *g = s_glass[i];
        if (g->obj == obj) {
            if (orb_glass_reclaim(e, g, s_glass, s_count, s_prepare_timer)) return;
            if (lv_event_get_code(e) != LV_EVENT_DELETE) return;
#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
            lv_display_remove_event_cb_with_user_data(lv_obj_get_display(obj), fused_frame, g);
            orb_glass_fused_release(&g->fused);
#endif
            lv_obj_material_unregister(obj);
            lv_anim_delete(obj, swell_exec);
            material_cancel(g);
            lv_display_t *display = lv_obj_get_display(obj);
            lv_display_remove_event_cb_with_user_data(display, refresh_leases, g);
            release_mask(g);
            orb_ui_free(g->backdrop);
            orb_ui_free(g);
            s_glass[i] = s_glass[--s_count];
            if (orb_glass_masks_pending() && !job_wanted()) orb_glass_masks_cancel();
            if (!s_count && s_prepare_timer) {
                lv_timer_delete(s_prepare_timer);
                s_prepare_timer = NULL;
            }
            return;
        }
    }
}

void orb_glass_apply(lv_obj_t *obj, orb_glass_kind_t kind, lv_color_t tint)
{
    /* Styling a shared control must replace its material, not stack a second
     * draw/press handler over the first (Design 1.0 neutral and low tints). */
    glass_t *g = find(obj);
    if (g) {
        g->kind = kind;
        g->tint = kind == ORB_GLASS_TINTED ? tint : orb_color_from_rgb(ORB_RGB_GLASS_REGULAR_TINT);
        g->tint_opa = LV_OPA_70;
        set_tint(g);
        return;
    }
    g = orb_ui_alloc(sizeof(glass_t));
    if (!g || s_count >= MAX_GLASS) {
        orb_ui_free(g);
        return;
    }
    memset(g, 0, sizeof(*g));
    lv_obj_update_layout(obj);
    g->obj = obj;
    g->kind = kind;
    g->tint = kind == ORB_GLASS_TINTED ? tint : orb_color_from_rgb(ORB_RGB_GLASS_REGULAR_TINT);
    g->tint_opa = LV_OPA_70;
    g->w = lv_obj_get_width(obj);
    g->h = lv_obj_get_height(obj);
    g->amount = 1;
    orb_delight_spring_reset(&g->material, 1);
    orb_kit_motion_prepare(lv_obj_get_parent(obj));
    g->rest_opa = lv_obj_get_style_opa(obj, 0);
    g->rest_text_opa = lv_obj_get_style_text_opa(obj, 0);
    s_glass[s_count++] = g;
    orb_glass_masks_set_lease_sync(release_hidden_leases);
    /* Allocate the scheduler before any rendering, even when this control is
     * constructed on an inactive screen. DRAW_MAIN may only resume it. */
    if (!s_prepare_timer) {
        s_prepare_timer = lv_timer_create(prepare_masks, 16, NULL);
        if (s_prepare_timer) lv_timer_pause(s_prepare_timer);
    }
#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
    lv_display_add_event_cb(lv_obj_get_display(obj), fused_frame, LV_EVENT_REFR_START, g);
    lv_draw_sw_blur_set_fused_cb(fused_draw);
#endif
    lv_display_add_event_cb(lv_obj_get_display(obj), refresh_leases, LV_EVENT_REFR_START, g);

    /* LVGL draws the backdrop blur with the tint; everything else comes from the masks. */
    lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
    set_tint(g);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_set_style_blur_quality(obj, LV_BLUR_QUALITY_SPEED, 0);

    lv_obj_add_event_cb(obj, capture_backdrop, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
    lv_obj_add_event_cb(obj, on_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(obj, on_ext_draw_size, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_add_event_cb(obj, on_press, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(obj, on_press, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(obj, on_press, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(obj, on_delete, LV_EVENT_ALL, NULL);
    lv_obj_refresh_ext_draw_size(obj);
    /* Admit all independently varying transform rectangles, not just the four
     * SDF sizes. One bounded allocation per control, never per animation tick. */
    if (!s_cache_suspended) lv_obj_material_register(obj, g->w + 2 * (int32_t)(g->w * SWELL / 2),
                             g->h + 2 * (int32_t)(g->h * SWELL / 2),
                             SHADOW_PAD, orb_ui_alloc, orb_ui_free);
}

int32_t orb_glass_band_guard(int32_t y, int32_t y_last, int32_t max_rows)
{
    /* The blur reads only inside the glass, but all of it: keep the glass,
     * grown as far as a press swells it, in one band. */
    int32_t end = y + max_rows - 1;
    for (int i = 0; i < s_count; i++) {
        if (!lv_obj_is_visible(s_glass[i]->obj)) {
            continue;
        }
        lv_area_t c;
        lv_obj_get_coords(s_glass[i]->obj, &c);
        int32_t grow = (int32_t)(s_glass[i]->h * SWELL / 2) + 2;
        int32_t g1 = c.y1 - grow, g2 = c.y2 + grow;
        if (g1 > y && g1 <= end && g2 > end) {
            end = g1 - 1;
        }
    }
    return end - y + 1;
}

void orb_glass_set_light(float deg, float amount)
{
    /* Below these the highlight wouldn't visibly move: don't redraw for noise. */
    float turn = fabsf(fmodf(deg - s_light_deg + 540, 360) - 180);
    /* Lying flat, atan2 of tiny accelerometer noise can swing the angle by
     * sixty degrees. At this strength its direction is not visible; compare
     * angle only once either the old or new highlight has perceptible weight. */
    bool faint = amount < 0.03f && s_light_amt < 0.03f;
    if ((turn < 2 || faint) && fabsf(amount - s_light_amt) < 0.03f) {
        return;
    }
    s_light_deg = deg;
    s_light_amt = amount;
    for (int i = 0; i < s_count; i++) {
        masks_for(s_glass[i]);
        lv_obj_invalidate(s_glass[i]->obj);
    }
}

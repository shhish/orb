/* Material transitions through the public API and actual band renderer. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "orb_ui.h"
#include "orb_glass_cache.h"
#include "../../firmware/components/orb_ui/orb_glass_masks.h"
#include "sim_display.h"
#include "../../firmware/components/orb_ui/orb_ui_private.h"

static uint32_t s_now;
static unsigned s_checks, s_allocations;
static bool s_fail_allocations;
static int s_fail_after = -1;
static uint8_t s_band[SIM_D * 84 * 2] __attribute__((aligned(64)));
static uint8_t s_rgb[SIM_D * SIM_D * 3], s_absent[SIM_D * SIM_D * 3], s_mid[SIM_D * SIM_D * 3];

#define CHECK(condition) do { \
    s_checks++; \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

static uint32_t tick(void) { return s_now; }

static void *tracked_alloc(size_t size)
{
    if (s_fail_allocations || s_fail_after == 0) return NULL;
    if (s_fail_after > 0) s_fail_after--;
    void *p = malloc(size);
    if (p) s_allocations++;
    return p;
}

static void tracked_free(void *p)
{
    if (p) s_allocations--;
    free(p);
}

static void advance(lv_display_t *display, uint32_t ms)
{
    uint32_t end = s_now + ms;
    while (s_now < end) {
        s_now += LV_MIN(10, end - s_now);
        lv_timer_handler();
    }
    lv_refr_now(display);
    sim_display_rgb(s_rgb);
}

static void save(lv_display_t *display, const char *prefix, const char *name)
{
    if (!prefix) return;
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s-%s.png", prefix, name);
    CHECK(n > 0 && n < sizeof(path));
    lv_refr_now(display);
    CHECK(sim_display_save_png(path));
}

static lv_obj_t *control(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_button_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, 123, 260);
    lv_obj_set_size(obj, 220, 72);
    lv_obj_set_scrollable(obj, false);
    lv_obj_t *label = lv_label_create(obj);
    lv_label_set_text(label, "Reply");
    orb_text_apply(label, ORB_TEXT_HEADLINE, ORB_TEXT_REGULAR, 0);
    lv_obj_set_style_text_color(label, ORB_LABEL, 0);
    lv_obj_center(label);
    orb_glass_apply(obj, ORB_GLASS_REGULAR, ORB_BLUE);
    return obj;
}

static lv_obj_t *shape(int w, int h)
{
    lv_obj_t *obj = lv_button_create(lv_screen_active());
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, 150, 200);
    lv_obj_set_size(obj, w, h);
    orb_glass_apply(obj, ORB_GLASS_REGULAR, ORB_BLUE);
    return obj;
}

static void mask_cache_contract(lv_display_t *display)
{
    orb_ui_set_reduce_motion(false);
    orb_ui_set_reduce_transparency(false);
    orb_glass_cache_prewarm();
    orb_glass_build_stats_t before, after;
    orb_glass_build_stats(&before);
    CHECK(before.bytes <= 384u * 1024u && before.entries <= 32);
    lv_obj_t *a = shape(ORB_CONTROL, ORB_CONTROL);
    lv_obj_t *b = shape(ORB_PT(120), ORB_CONTROL);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds); /* boot did not speculate these sizes */
    advance(display, 40);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == ORB_PT(16));
    CHECK(lv_obj_get_style_blur_radius(b, 0) == ORB_PT(16));
    orb_glass_build_stats(&before);
    lv_obj_delete(a); lv_obj_delete(b);
    a = shape(72, 72); b = shape(72, 72);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds); /* construction never prepares */
    CHECK(lv_obj_get_style_blur_radius(a, 0) == ORB_PT(16));
    CHECK(lv_obj_get_style_blur_radius(b, 0) == ORB_PT(16));
    advance(display, 50);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds); /* identical controls share a lease */
    lv_obj_delete(a); lv_obj_delete(b);
    for (int cycle = 0; cycle < 20; cycle++) {
        a = shape(72, 72);
        advance(display, 20);
        lv_obj_delete(a);
    }
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds); /* retained across navigation */
    a = shape(173, 69);
    orb_glass_build_stats(&before);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == 0);
    CHECK(lv_obj_get_style_bg_opa(a, 0) == LV_OPA_90);
    lv_refr_now(display);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds); /* DRAW_MAIN never prepares */
    advance(display, 40);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == ORB_PT(16));
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds + 1);
    lv_obj_delete(a);
    /* Pressure evicts only unleased entries and stays bounded. Keep one
     * standard shape live while enough other keys cycle to fill every slot. */
    a = shape(72, 72);
    for (int w = 121; w < 281; w += 4) {
        b = shape(w, 65);
        advance(display, 40);
        lv_obj_delete(b);
        orb_glass_build_stats(&after);
        CHECK(after.bytes <= 384u * 1024u && after.entries <= 32);
        CHECK(lv_obj_get_style_blur_radius(a, 0) == ORB_PT(16));
    }
    lv_obj_delete(a);
    /* Hidden setup screens must not build masks or evict boot shapes. The
     * first visible frame requests preparation while retaining its fallback. */
    a = lv_button_create(lv_screen_active());
    lv_obj_remove_style_all(a);
    lv_obj_set_size(a, 177, 63);
    lv_obj_set_hidden(a, true);
    orb_glass_apply(a, ORB_GLASS_REGULAR, ORB_BLUE);
    orb_glass_build_stats(&before);
    advance(display, 80);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds);
    lv_obj_set_hidden(a, false);
    lv_refr_now(display);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == 0);
    advance(display, 40);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == ORB_PT(16));
    lv_obj_delete(a);
    a = shape(159, 67);
    s_fail_allocations = true;
    orb_glass_build_stats(&before);
    advance(display, 80);
    orb_glass_build_stats(&after);
    CHECK(after.failures == before.failures + 1);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == 0);
    advance(display, 80);
    orb_glass_build_stats(&before);
    CHECK(before.failures == after.failures); /* OOM never becomes a retry loop */
    s_fail_allocations = false;
    lv_obj_delete(a);
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);
    orb_glass_build_stats(&after);
    CHECK(after.bytes == 0 && after.entries == 0);
    printf("mask cache: peak=%zu budget=%u largest_host_build_us=%llu\n",
           after.peak_bytes, 384u * 1024u, (unsigned long long)after.max_build_us);
}

static void mask_transaction_contract(lv_display_t *display)
{
    orb_glass_cache_prewarm();
    lv_obj_t *a = shape(72, 72), *b = shape(72, 72), *hidden = shape(173, 69);
    advance(display, 40);
    lv_obj_set_hidden(hidden, true);
    advance(display, 20);
    memcpy(s_mid, s_rgb, sizeof(s_mid));
    orb_glass_cache_clear();
    orb_glass_build_stats_t leased, suspended, restored;
    lv_draw_sw_material_stats_t material_before, material_after;
    lv_draw_sw_material_get_stats(&material_before);
#if defined(CONFIG_ORB_DISPLAY_RETAINED_MATERIAL) && CONFIG_ORB_DISPLAY_RETAINED_MATERIAL
    CHECK(material_before.entries > 0 && material_before.bytes > 0);
#endif
    orb_glass_build_stats(&leased);
    printf("mask transaction retained: entries=%u bytes=%zu\n", leased.entries, leased.bytes);
    CHECK(leased.entries == 1 && leased.bytes > 0); /* hidden owners released */
    unsigned allocations = s_allocations;
    /* The caller has drained all rendering and retains LVGL ownership until
     * resume. No refresh, input callback or preparation timer can run here. */
    orb_glass_cache_suspend();
    orb_glass_cache_suspend();
    orb_glass_build_stats(&suspended);
    lv_draw_sw_material_get_stats(&material_after);
    CHECK(material_after.entries == 0 && material_after.bytes == 0);
    CHECK(suspended.entries == 0 && suspended.bytes < 8192);
    CHECK(s_allocations < allocations);
    s_fail_allocations = true;
    orb_glass_cache_prewarm();
    orb_glass_build_stats(&restored);
    CHECK(restored.entries == 0 && restored.failures == suspended.failures);
    s_fail_allocations = false;
    orb_glass_cache_resume();
    orb_glass_cache_resume();
    orb_glass_build_stats(&restored);
    CHECK(restored.entries == 0 && restored.builds == suspended.builds);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == 0); /* lookup-only restoration */
    advance(display, 40);
    orb_glass_build_stats(&restored);
    CHECK(restored.entries == leased.entries && restored.bytes == leased.bytes);
    CHECK(s_allocations <= allocations);
    lv_draw_sw_material_get_stats(&material_after);
    CHECK(material_after.entries <= material_before.entries && material_after.bytes <= material_before.bytes);
#if defined(CONFIG_ORB_DISPLAY_RETAINED_MATERIAL) && CONFIG_ORB_DISPLAY_RETAINED_MATERIAL
    CHECK(material_after.entries > 0 && material_after.bytes > 0);
#endif
    CHECK(lv_obj_get_style_blur_radius(a, 0) == ORB_PT(16));
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(display);
    sim_display_rgb(s_rgb);
    CHECK(!memcmp(s_mid, s_rgb, sizeof(s_rgb)));
    /* Font observers may replace a control during the same locked commit.
     * Saved lease bits belong to each object, never a retired masks pointer. */
    orb_glass_cache_suspend();
    lv_obj_delete(b);
    b = shape(96, 96);
    lv_obj_set_size(a, 73, 72);
    orb_glass_kit_resize(a);
    lv_draw_sw_material_get_stats(&material_after);
    CHECK(material_after.entries == 0 && material_after.bytes == 0);
    orb_glass_cache_resume();
    advance(display, 80);
    CHECK(lv_obj_get_style_blur_radius(b, 0) == ORB_PT(16));
    lv_obj_delete(a); lv_obj_delete(b); lv_obj_delete(hidden);
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);
    puts("mask transaction: live/hidden leases reclaimed, exact pixels restored, replacements safe");
}

static uint64_t fingerprint(uint64_t value, const uint8_t *data, size_t size)
{
    while (size--) value = (value ^ *data++) * UINT64_C(1099511628211);
    return value;
}

/* Wave A reference fingerprints, captured from its independent full-shape
 * generator before this change. Every split must match every A8 byte at all
 * three light directions, including odd sizes and contraction/expansion. */
static void sliced_geometry_contract(void)
{
    static const struct { int w, h, step; uint64_t hash; } cases[] = {
        {72,72,0,UINT64_C(7198742816066337438)},
        {80,80,-3,UINT64_C(7305793665947962195)},
        {217,64,-2,UINT64_C(12804355238553763127)},
        {173,69,2,UINT64_C(15627348863718228189)},
        {73,72,-1,UINT64_C(7350277851953791173)},
        {5,9,0,UINT64_C(6224458556742421998)},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int mw, mh;
        orb_glass_masks_size(cases[i].w, cases[i].h, cases[i].step, &mw, &mh);
        int dw = mw + 40, dh = mh + 40, capacity = 6 * (mw + mh);
        orb_capsule_t glass = {20,20,mw,mh};
        orb_capsule_t rest = {20 + (mw - cases[i].w) / 2, 20 + (mh - cases[i].h) / 2,
                              cases[i].w, cases[i].h};
        for (int chunk = 1; chunk <= 23; chunk += 11) {
            uint8_t *dark = calloc((size_t)dw * dh, 1), *rim = calloc((size_t)mw * mh, 1);
            orb_rim_px_t *pixels = malloc(capacity * sizeof(*pixels));
            CHECK(dark && rim && pixels);
            int n = 0;
            for (int row = 0; row < dh; row += chunk) {
                n = orb_sdf_masks_rows(dark, dw, dw, dh, pixels, capacity, rest,
                    glass, 3, 7, 46, 46, row, chunk, n);
                CHECK(n >= 0 && n <= capacity);
            }
            uint64_t value = fingerprint(UINT64_C(14695981039346656037), dark, (size_t)dw * dh);
            for (int light = 0; light < 3; light++) {
                float a = light * 2.1f;
                orb_sdf_rim_light(rim, mw, pixels, n, cosf(a), sinf(a), .6f);
                value = fingerprint(value, rim, (size_t)mw * mh);
            }
            CHECK(value == cases[i].hash);
            free(dark); free(rim); free(pixels);
        }
    }
    puts("sliced geometry: exact Wave A A8 fingerprints, 6 geometries x 3 partitions x 3 lights");
}

static void compact_allocation_failures(void)
{
    /* Fail every allocation boundary, including the exact-sized second pass.
     * Partial row tables/payloads must never publish or retain reservations. */
    for (int allocation = 0; allocation < 7; allocation++) {
        orb_glass_cache_clear();
        CHECK(s_allocations == 0);
        s_fail_after = allocation;
        if (orb_glass_masks_begin(211, 71, 0)) while (!orb_glass_masks_slice()) {}
        CHECK(!orb_glass_masks_lookup(211, 71, 0));
        CHECK(!orb_glass_masks_pending());
        orb_glass_masks_clear(true);
        s_fail_after = -1;
        orb_glass_build_stats_t stats;
        orb_glass_build_stats(&stats);
        CHECK(stats.bytes == 0 && stats.entries == 0 && s_allocations == 0);
    }
}

static void queue_and_leases_contract(lv_display_t *display)
{
    orb_ui_set_reduce_motion(false);
    orb_ui_set_reduce_transparency(false);
    orb_glass_build_stats_t before, after;
    orb_glass_cache_stats_t cache;
    orb_glass_cache_clear();
    orb_glass_build_stats(&before);
    lv_obj_t *a = shape(211, 71);
    CHECK(orb_glass_kit_press(a, 0));
    lv_obj_set_size(a, 213, 73);
    orb_glass_kit_resize(a);
    orb_glass_cache_suspend(); orb_glass_cache_resume();
    lv_refr_now(display);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == 0);
    lv_obj_delete(a); /* queued owner vanishes before its first idle slot */
    advance(display, 80);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds);
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);

    /* The single in-flight key is never published partially. Cancellation
     * returns its reservation and permits a different key immediately. */
    CHECK(orb_glass_masks_begin(211, 71, 0));
    CHECK(orb_glass_masks_pending());
    CHECK(!orb_glass_masks_lookup(211, 71, 0));
    CHECK(!orb_glass_masks_begin(213, 73, 0));
    orb_glass_masks_cancel();
    CHECK(!orb_glass_masks_pending());
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);

    a = shape(211, 71);
    lv_obj_t *b = shape(211, 71);
    CHECK(orb_glass_kit_press(a, 0) && orb_glass_kit_press(b, 0));
    orb_glass_build_stats(&before);
    advance(display, 80);
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds + 4); /* shared rest + lazy, unpinned press sizes */
    orb_glass_masks_t *mask = orb_glass_masks_lookup(211, 71, 0);
    CHECK(mask && mask->refs == 2);
    size_t expected = LV_MAX(1, mask->dark.size) + LV_MAX(1, mask->rim.size) +
        (mask->dark.h + mask->rim.h) * sizeof(orb_glass_row_t) +
        LV_MAX(1, mask->rim_n) * sizeof(*mask->rim_px);
    CHECK(mask->bytes == expected); /* exact payloads, row tables, no dense planes/scratch */
    CHECK(orb_glass_kit_press(a, 1024));
    CHECK(mask->refs == 1); /* inactive press states do not pin the rest size */
    advance(display, 80);
    orb_glass_cache_stats(&cache);
    CHECK(cache.pinned == 2); /* shared rest + the visible pressed control */
    CHECK(orb_glass_kit_press(a, 0));
    advance(display, 40);
    orb_glass_cache_stats(&cache);
    CHECK(cache.pinned == 1);
    lv_obj_set_hidden(a, true); lv_obj_set_hidden(b, true);
    orb_glass_cache_clear();
    orb_glass_cache_stats(&cache);
    CHECK(cache.pinned == 0);
    orb_glass_build_stats(&after);
    CHECK(after.entries == 0);
    lv_obj_delete(a); lv_obj_delete(b);
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);

    /* Replacing the active screen must release every shell lease, even
     * though LVGL sends no visibility event to the old screen's children. */
    lv_obj_t *saved = lv_screen_active();
    a = shape(211, 71);
    advance(display, 80);
    lv_obj_t *game = lv_obj_create(NULL);
    lv_screen_load(game);
    orb_glass_cache_clear();
    orb_glass_cache_stats(&cache);
    CHECK(cache.pinned == 0);
    orb_glass_build_stats(&after);
    CHECK(after.entries == 0);
    lv_screen_load(saved);
    advance(display, 80);
    CHECK(lv_obj_get_style_blur_radius(a, 0) == ORB_PT(16));
    mask = orb_glass_masks_lookup(211, 71, 0);
    CHECK(mask && mask->refs == 1);
    orb_glass_masks_draw_pin(mask);
    lv_obj_delete(a);
    orb_glass_masks_clear(false); /* model pending LVGL tasks */
    orb_glass_build_stats(&after);
    CHECK(after.entries == 1);
    orb_glass_masks_draw_done();
    orb_glass_cache_clear();
    lv_obj_delete(game);
    CHECK(s_allocations == 0);
    orb_glass_cache_stats(&cache);
    CHECK(cache.hits && cache.misses && cache.evictions && cache.deferrals && cache.cancellations);
    CHECK(cache.worst_slice_us > 0 && cache.budget_bytes == 384u * 1024u);
    printf("queue/leases: hits=%u misses=%u evictions=%u deferrals=%u cancellations=%u worst_host_slice_us=%llu\n",
        cache.hits, cache.misses, cache.evictions, cache.deferrals, cache.cancellations,
        (unsigned long long)cache.worst_slice_us);
}

static void working_set_contract(lv_display_t *display)
{
    lv_obj_t *shell = lv_screen_active();
    const int shell_shapes[][2] = {{56,56}, {80,80}, {220,64}};
    const int app_shapes[][2] = {{72,72}, {88,64}, {250,72}};
    lv_obj_t *shell_controls[3], *app_controls[3];
    for (int i = 0; i < 3; i++) {
        shell_controls[i] = shape(shell_shapes[i][0], shell_shapes[i][1]);
        CHECK(orb_glass_kit_press(shell_controls[i], 0));
    }
    advance(display, 320);
    lv_obj_t *app = lv_obj_create(NULL);
    lv_screen_load(app);
    for (int i = 0; i < 3; i++) {
        app_controls[i] = shape(app_shapes[i][0], app_shapes[i][1]);
        CHECK(orb_glass_kit_press(app_controls[i], 0));
    }
    advance(display, 320);
    /* One return admits any rest shapes evicted by speculative press warming.
     * Already-prepared inactive variants are not an endless refill request. */
    lv_screen_load(shell); advance(display, 160);
    lv_screen_load(app); advance(display, 160);
    orb_glass_build_stats_t before, after;
    orb_glass_build_stats(&before);
    for (int cycle = 0; cycle < 20; cycle++) {
        lv_screen_load(shell); advance(display, 80);
        lv_screen_load(app); advance(display, 80);
    }
    orb_glass_build_stats(&after);
    CHECK(after.builds == before.builds);
    CHECK(after.failures == before.failures);
    CHECK(after.bytes <= 384u * 1024u);
    printf("working set: shell + app, 40 warm switches, rebuilds=%u bytes=%zu\n",
        after.builds - before.builds, after.bytes);
    lv_screen_load(shell);
    for (int i = 0; i < 3; i++) { lv_obj_delete(shell_controls[i]); lv_obj_delete(app_controls[i]); }
    lv_obj_delete(app);
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);
}

int main(int argc, char **argv)
{
    CHECK(argc <= 2);
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create();
    CHECK(display != NULL);
    lv_display_set_buffers(display, s_band, NULL, sizeof(s_band), LV_DISPLAY_RENDER_MODE_PARTIAL);
    orb_ui_init(&(orb_ui_config_t){tracked_alloc, tracked_free});
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);
    /* Real contrasting content must be sampled by the developing material. */
    lv_obj_t *content = lv_label_create(screen);
    lv_label_set_text(content, "Readable content\nbehind the control");
    orb_text_apply(content, ORB_TEXT_BODY, ORB_TEXT_REGULAR, 0);
    lv_obj_set_style_text_color(content, ORB_LABEL, 0);
    lv_obj_set_width(content, 330);
    lv_obj_set_pos(content, 68, 250);
    advance(display, 50);
    unsigned animations = lv_anim_count_running();
    lv_obj_t *obj = control(screen);
    CHECK(!orb_glass_materialise(content, true));
    CHECK(!orb_glass_set_amount(obj, NAN));
    CHECK(orb_glass_get_amount(obj) == 1);
    CHECK(orb_glass_materialise(obj, true));
    CHECK(orb_glass_get_amount(obj) == 0);
    CHECK(lv_obj_is_hidden(obj));
    advance(display, 0);
    memcpy(s_absent, s_rgb, sizeof(s_absent));
    save(display, argc == 2 ? argv[1] : NULL, "absent");
    advance(display, 120);
    float amount = orb_glass_get_amount(obj);
    CHECK(amount > 0 && amount < 1);
    CHECK(!lv_obj_is_hidden(obj));
    CHECK(lv_obj_get_style_opa(obj, 0) == LV_OPA_COVER);
    int32_t blur = lv_obj_get_style_blur_radius(obj, 0);
    CHECK(blur > 0 && blur < ORB_PT(16));
    CHECK(memcmp(s_absent, s_rgb, sizeof(s_rgb)) != 0);
    save(display, argc == 2 ? argv[1] : NULL, "developing");
    /* Reverse twice: neither retarget may jump its material amount. */
    CHECK(orb_glass_materialise(obj, false));
    CHECK(orb_glass_get_amount(obj) == amount);
    advance(display, 100);
    amount = orb_glass_get_amount(obj);
    CHECK(orb_glass_materialise(obj, true));
    CHECK(orb_glass_get_amount(obj) == amount);
    advance(display, 600);
    CHECK(orb_glass_get_amount(obj) == 1);
    CHECK(lv_obj_get_style_blur_radius(obj, 0) == ORB_PT(16));
    CHECK(lv_anim_count_running() == animations);
    save(display, argc == 2 ? argv[1] : NULL, "complete");
    /* Global clarity modifies live and future regular material without new
     * masks or timers. Accessibility always owns the opaque replacement. */
    unsigned preference_allocations = s_allocations;
    lv_opa_t normal_opacity = lv_obj_get_style_bg_opa(obj, 0);
    CHECK(orb_glass_set_preference(ORB_GLASS_PREFERENCE_CLEAR));
    CHECK(lv_obj_get_style_bg_opa(obj, 0) < normal_opacity);
    CHECK(lv_obj_get_style_blur_radius(obj, 0) < ORB_PT(16));
    CHECK(orb_glass_set_preference(ORB_GLASS_PREFERENCE_TINTED));
    CHECK(lv_obj_get_style_bg_opa(obj, 0) > normal_opacity);
    CHECK(lv_obj_get_style_blur_radius(obj, 0) > ORB_PT(16));
    CHECK(!orb_glass_set_preference((orb_glass_preference_t)99));
    CHECK(orb_glass_preference() == ORB_GLASS_PREFERENCE_TINTED);
    CHECK(s_allocations == preference_allocations);
    orb_ui_set_reduce_transparency(true);
    CHECK(orb_glass_set_preference(ORB_GLASS_PREFERENCE_CLEAR));
    CHECK(lv_obj_get_style_bg_opa(obj, 0) == LV_OPA_90);
    CHECK(lv_obj_get_style_blur_radius(obj, 0) == ORB_PT(16));
    orb_ui_set_reduce_transparency(false);
    CHECK(orb_glass_set_preference(ORB_GLASS_PREFERENCE_DEFAULT));
    CHECK(lv_obj_get_style_bg_opa(obj, 0) == normal_opacity);
    CHECK(s_allocations == preference_allocations);

    CHECK(orb_glass_materialise(obj, false));
    advance(display, 600);
    CHECK(orb_glass_get_amount(obj) == 0);
    CHECK(lv_obj_is_hidden(obj));
    CHECK(!memcmp(s_absent, s_rgb, sizeof(s_rgb)));
    CHECK(orb_glass_set_amount(obj, 1));
    CHECK(orb_glass_materialise(obj, false));
    advance(display, 90);
    lv_obj_delete(obj);
    CHECK(lv_anim_count_running() == animations);
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);
    advance(display, 600);

    orb_ui_set_reduce_motion(true);
    orb_ui_set_reduce_transparency(true);
    obj = control(screen);
    CHECK(orb_glass_materialise(obj, true));
    advance(display, 70);
    CHECK(orb_glass_get_amount(obj) > 0 && orb_glass_get_amount(obj) < 1);
    CHECK(lv_obj_get_style_opa(obj, 0) == LV_OPA_COVER);
    /* RM does not animate blur/depth; RT remains the opaque final material. */
    CHECK(lv_obj_get_style_blur_radius(obj, 0) == ORB_PT(16));
    CHECK(lv_obj_get_style_bg_opa(obj, 0) == LV_OPA_90);
    save(display, argc == 2 ? argv[1] : NULL, "reduced-crossfade");
    memcpy(s_mid, s_rgb, sizeof(s_mid));
    advance(display, 100);
    unsigned faded_text = 0;
    for (int y = 266; y < 279; y++) {
        for (int x = 160; x < 300; x++) {
            size_t i = (y * SIM_D + x) * 3;
            if (s_absent[i] > 200 && s_rgb[i] < 90) {
                /* A style-only alpha animation left the backdrop blur fully
                 * visible. The rendered text must actually cross-fade. */
                CHECK(s_mid[i] > s_rgb[i] + 40 && s_mid[i] < s_absent[i] - 25);
                faded_text++;
            }
        }
    }
    CHECK(faded_text > 20);
    CHECK(orb_glass_get_amount(obj) == 1);
    CHECK(lv_obj_get_style_opa(obj, 0) == LV_OPA_COVER);
    CHECK(lv_anim_count_running() == animations);
    unsigned allocations = s_allocations;
    CHECK(orb_glass_materialise(obj, true));
    CHECK(s_allocations == allocations);
    s_fail_allocations = true;
    CHECK(orb_glass_materialise(obj, false));
    CHECK(orb_glass_get_amount(obj) == 0 && lv_obj_is_hidden(obj));
    CHECK(lv_anim_count_running() == animations);
    CHECK(s_allocations == allocations);
    s_fail_allocations = false;
    lv_obj_delete(obj);
    orb_glass_cache_clear();
    CHECK(s_allocations == 0);
    CHECK(lv_anim_count_running() == animations);
    sliced_geometry_contract();
    compact_allocation_failures();
    queue_and_leases_contract(display);
    working_set_contract(display);
    mask_cache_contract(display);
    mask_transaction_contract(display);
    printf("glass materialise: %u checks passed\n", s_checks);
    return 0;
}

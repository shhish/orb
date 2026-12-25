#include "include/lvgl/core/lv_refr_profile.h"
/* Geometry/buffer helpers shared by the bounded glass-cache transaction. */
#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#else
#include <time.h>
#endif

#include "orb_glass_masks.h"
#ifdef ESP_PLATFORM
#include "orb_memory.h"
#endif
#include "orb_ui_private.h"

uint64_t orb_glass_masks_clock_us(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
#endif
}

void orb_glass_masks_light_vector(float degrees, float *lx, float *ly)
{
    float a = degrees * (float)M_PI / 180;
    *lx = cosf(a);
    *ly = sinf(a);
}

void orb_glass_masks_size(int32_t w, int32_t h, int step, int32_t *mw, int32_t *mh)
{
    *mw = w + (int32_t)(w * SWELL * step / (SWELL_STEPS - 1)) / 2 * 2;
    *mh = h + (int32_t)(h * SWELL * step / (SWELL_STEPS - 1)) / 2 * 2;
}

#define MASK_ENTRIES 32
/* The shell/game soak retains 23 geometries: 297 KiB default, 319 KiB AX3.
 * Leave at least 65 KiB for a new control and its bounded row job. */
#define MASK_BUDGET (384u * 1024u)
#define SLICE_US 2000u

typedef orb_glass_masks_t masks_t;
static masks_t *s_masks;
static size_t s_mask_bytes;
static orb_glass_build_stats_t s_build_stats;
static orb_glass_cache_stats_t s_cache_stats;
static void (*s_lease_sync)(void);
static struct {
    masks_t *mask;
    int row, capacity, phase;
    uint8_t *scratch;
    size_t scratch_bytes;
    uint64_t elapsed;
} s_job;
#ifndef ESP_PLATFORM
static uint64_t s_mask_clock;
#endif
static uint64_t mask_touch(void)
{
#ifdef ESP_PLATFORM
    return orb_memory_cache_touch();
#else
    return ++s_mask_clock;
#endif
}
static void masks_free(masks_t *m)
{
    orb_ui_free(m->dark.alpha);
    orb_ui_free(m->rim.alpha);
    orb_ui_free(m->dark.rows);
    orb_ui_free(m->rim.rows);
    orb_ui_free(m->rim_px);
    memset(m, 0, sizeof(*m));
}

/* Capsule radius=min(w,h)/2 and the AA/shadow recipe are fixed by HIG §2.2.
 * Rest size belongs in the key: the shadow caster stays still during swell.
 * Tint, object identity, location and IMU light do not change geometry. */
masks_t *orb_glass_masks_lookup(int32_t w, int32_t h, int step)
{
    if (!s_masks) { s_cache_stats.misses++; return NULL; }
    int32_t mw, mh;
    orb_glass_masks_size(w, h, step, &mw, &mh);
    for (unsigned i = 0; i < MASK_ENTRIES; i++) {
        masks_t *m = &s_masks[i];
        if (m->ready && m->w == mw && m->h == mh && m->rest_w == w && m->rest_h == h) {
            s_cache_stats.hits++;
            m->lookups++;
            m->used = mask_touch();
            return m;
        }
    }
    s_cache_stats.misses++;
    return NULL;
}

static void mask_drop(masks_t *m)
{
    if (!m->bytes) return;
    if (m->ready) s_cache_stats.evictions++;
    s_mask_bytes -= m->bytes;
#ifdef ESP_PLATFORM
    orb_memory_release(ORB_MEMORY_MASKS, m->bytes);
#endif
    masks_free(m);
}


void orb_glass_masks_clear(bool release_table)
{
    if (!s_masks) return;
    bool pinned = false;
    for (unsigned i = 0; i < MASK_ENTRIES; i++) {
        masks_t *m = &s_masks[i];
        if (!m->refs && !m->drawing) mask_drop(m);
        else pinned = true;
    }
    if (!release_table || pinned) return;
#ifdef ESP_PLATFORM
    orb_memory_release(ORB_MEMORY_MASKS, sizeof(*s_masks) * MASK_ENTRIES);
#endif
    orb_ui_free(s_masks);
    s_masks = NULL;
    s_mask_bytes = 0;
}

void orb_glass_masks_stats(orb_glass_build_stats_t *out)
{
    *out = s_build_stats;
    out->bytes = s_mask_bytes;
    out->entries = 0;
    if (s_masks) for (unsigned i = 0; i < MASK_ENTRIES; i++) out->entries += s_masks[i].ready;
}

void orb_glass_cache_stats(orb_glass_cache_stats_t *out)
{
    if (!out) return;
    *out = s_cache_stats;
    out->budget_bytes = MASK_BUDGET;
    out->pending = s_job.mask != NULL;
    out->pinned = 0;
    if (s_masks) for (unsigned i = 0; i < MASK_ENTRIES; i++)
        out->pinned += s_masks[i].refs != 0 || s_masks[i].drawing;
}

void orb_glass_masks_defer(void) { s_cache_stats.deferrals++; }
void orb_glass_masks_set_lease_sync(void (*sync)(void)) { s_lease_sync = sync; }
void orb_glass_masks_record_slice(uint64_t started)
{
    uint64_t elapsed = orb_glass_masks_clock_us() - started;
    if (elapsed > s_cache_stats.worst_slice_us) s_cache_stats.worst_slice_us = elapsed;
}
void orb_glass_masks_draw_pin(masks_t *m) { m->drawing = true; m->draw_pins++; }
void orb_glass_masks_draw_done(void)
{
    if (s_masks) for (unsigned i = 0; i < MASK_ENTRIES; i++) s_masks[i].drawing = false;
}
#ifdef ESP_PLATFORM
static masks_t *oldest_mask(void)
{
    if (s_lease_sync) s_lease_sync();
    masks_t *oldest = NULL;
    if(s_masks) for(unsigned i = 0; i < MASK_ENTRIES; i++) {
        masks_t *m = &s_masks[i];
        if(m->bytes && !m->refs && !m->drawing && (!oldest || m->used < oldest->used)) oldest = m;
    }
    return oldest;
}
static uint64_t mask_oldest(void *ctx)
{
    (void)ctx;
    masks_t *m = oldest_mask();
    return m ? m->used : UINT64_MAX;
}
static bool mask_evict(void *ctx)
{
    (void)ctx;
    masks_t *m = oldest_mask();
    if(!m) return false;
    mask_drop(m);
    return true;
}
#endif


static bool mask_table(void)
{
    if (s_masks) return true;
#ifdef ESP_PLATFORM
    orb_memory_cache_register(ORB_MEMORY_MASKS, mask_oldest, mask_evict, NULL);
    if (!orb_memory_cache_admit(ORB_MEMORY_MASKS, sizeof(*s_masks) * MASK_ENTRIES)) return false;
#endif
    s_masks = orb_ui_alloc(sizeof(*s_masks) * MASK_ENTRIES);
    if (!s_masks) {
#ifdef ESP_PLATFORM
        orb_memory_release(ORB_MEMORY_MASKS, sizeof(*s_masks) * MASK_ENTRIES);
#endif
        return false;
    }
    memset(s_masks, 0, sizeof(*s_masks) * MASK_ENTRIES);
    s_mask_bytes = sizeof(*s_masks) * MASK_ENTRIES;
    return true;
}

static bool mask_room(size_t bytes)
{
    while (s_mask_bytes + bytes > MASK_BUDGET) {
        masks_t *oldest = NULL;
        for (unsigned i = 0; i < MASK_ENTRIES; i++) {
            masks_t *m = &s_masks[i];
            if (m->bytes && !m->refs && !m->drawing && (!oldest || m->used < oldest->used)) oldest = m;
        }
        if (!oldest) return false;
        mask_drop(oldest);
    }
    return true;
}

static masks_t *mask_slot(size_t bytes)
{
    if (!mask_room(bytes)) return NULL;
    masks_t *oldest = NULL;
    for (unsigned i = 0; i < MASK_ENTRIES; i++) {
        masks_t *m = &s_masks[i];
        if (!m->bytes) return m;
        if (!m->refs && !m->drawing && (!oldest || m->used < oldest->used)) oldest = m;
    }
    if (oldest) mask_drop(oldest);
    return oldest;
}

bool orb_glass_masks_begin(int32_t w, int32_t h, int step)
{
    if (s_job.mask) return false;
    if (w <= 0 || h <= 0 || w > ORB_SCREEN_D || h > ORB_SCREEN_D ||
        step <= -SWELL_STEPS || step >= SWELL_STEPS) goto fail;
    int32_t mw, mh;
    orb_glass_masks_size(w, h, step, &mw, &mh);
    int32_t dw = mw + 2 * SHADOW_PAD, dh = mh + 2 * SHADOW_PAD;
    size_t scratch = dw + mw;
    size_t bytes = (dh + mh) * sizeof(orb_glass_row_t) + scratch;
    if (!mask_table()) goto fail;
    masks_t *m = mask_slot(bytes);
    if (!m) goto fail;
#ifdef ESP_PLATFORM
    if (!orb_memory_cache_admit(ORB_MEMORY_MASKS, bytes)) goto fail;
#endif
    m->w = mw; m->h = mh; m->rest_w = w; m->rest_h = h;
    m->dark.w = dw; m->dark.h = dh;
    m->rim.w = mw; m->rim.h = mh;
    m->bytes = bytes;
    m->refs = 1; /* unpublished builder ownership, not an object lease */
    s_mask_bytes += bytes;
    if (s_mask_bytes > s_build_stats.peak_bytes) s_build_stats.peak_bytes = s_mask_bytes;
    s_job.mask = m;
    s_job.scratch_bytes = scratch;
    s_job.row = s_job.phase = 0;
    s_job.elapsed = 0;
    return true;
fail:
    s_build_stats.failures++;
    return false;
}

bool orb_glass_masks_matches(int32_t w, int32_t h, int step)
{
    masks_t *m = s_job.mask;
    if (!m || m->rest_w != w || m->rest_h != h) return false;
    int32_t mw, mh;
    orb_glass_masks_size(w, h, step, &mw, &mh);
    return m->w == mw && m->h == mh;
}
bool orb_glass_masks_pending(void) { return s_job.mask != NULL; }
void orb_glass_masks_cancel(void)
{
    if (!s_job.mask) return;
    orb_ui_free(s_job.scratch);
    mask_drop(s_job.mask);
    memset(&s_job, 0, sizeof(s_job));
    s_cache_stats.cancellations++;
}

/* Count exact occupied bytes first, then generate into the final allocations.
 * Two PSRAM scanlines replace both full A8 construction planes; every slice
 * still yields at the B2 deadline. The count pass skips normal quantization. */
static bool mask_allocate(masks_t *m)
{
    m->dark.rows = orb_ui_alloc(m->dark.h * sizeof(*m->dark.rows));
    m->rim.rows = orb_ui_alloc(m->rim.h * sizeof(*m->rim.rows));
    s_job.scratch = orb_ui_alloc(s_job.scratch_bytes);
    return m->dark.rows && m->rim.rows && s_job.scratch;
}

static bool mask_payload(masks_t *m)
{
    size_t bytes = LV_MAX(1, m->dark.size) + LV_MAX(1, m->rim.size) +
                   LV_MAX(1, m->rim_n) * sizeof(*m->rim_px);
    /* The in-flight builder retains ownership while the budget makes room. */
    if (!mask_room(bytes)) return false;
#ifdef ESP_PLATFORM
    if (!orb_memory_cache_admit(ORB_MEMORY_MASKS, bytes)) return false;
#endif
    m->bytes += bytes;
    s_mask_bytes += bytes;
    if (s_mask_bytes > s_build_stats.peak_bytes) s_build_stats.peak_bytes = s_mask_bytes;
    m->dark.alpha = orb_ui_alloc(LV_MAX(1, m->dark.size));
    m->rim.alpha = orb_ui_alloc(LV_MAX(1, m->rim.size));
    m->rim_px = orb_ui_alloc(LV_MAX(1, m->rim_n) * sizeof(*m->rim_px));
    s_job.capacity = m->rim_n;
    m->rim_n = 0;
    return m->dark.alpha && m->rim.alpha && m->rim_px;
}

static bool mask_row(masks_t *m, bool sizing)
{
    int row = s_job.row++;
    uint8_t *dark = s_job.scratch, *rim = dark + m->dark.w;
    memset(dark, 0, s_job.scratch_bytes);
    orb_capsule_t glass = {SHADOW_PAD, SHADOW_PAD, m->w, m->h};
    orb_capsule_t rest = {SHADOW_PAD + (m->w - m->rest_w) / 2,
                         SHADOW_PAD + (m->h - m->rest_h) / 2, m->rest_w, m->rest_h};
    m->rim_n = orb_sdf_masks_row(dark, rim, m->dark.w, m->dark.h,
        sizing ? NULL : m->rim_px, s_job.capacity, rest, glass, SHADOW_OFF_Y,
        SHADOW_SIGMA, SHADOW_OPA, EDGE_OPA, row, m->rim_n);
    if (m->rim_n < 0) return false;
    if (sizing) m->dark.size += orb_glass_plane_measure(&m->dark.rows[row], dark, m->dark.w, m->dark.size);
    else orb_glass_plane_pack(&m->dark, row, dark);
    if (row >= SHADOW_PAD && row < SHADOW_PAD + m->h) {
        int y = row - SHADOW_PAD;
        if (sizing) m->rim.size += orb_glass_plane_measure(&m->rim.rows[y], rim, m->w, m->rim.size);
        else orb_glass_plane_pack(&m->rim, y, rim);
    }
    return true;
}

static void mask_finish(masks_t *m, uint64_t started)
{
    orb_ui_free(s_job.scratch);
    m->bytes -= s_job.scratch_bytes;
    s_mask_bytes -= s_job.scratch_bytes;
#ifdef ESP_PLATFORM
    orb_memory_release(ORB_MEMORY_MASKS, s_job.scratch_bytes);
#endif
    s_job.elapsed += orb_glass_masks_clock_us() - started;
    m->lit_deg = -1;
    m->used = mask_touch();
    m->ready = true;
    m->refs = 0;
    lv_refr_profile_hit(LV_REFR_PROF_MASK_BUILD, NULL);
    s_build_stats.builds++;
    s_build_stats.elapsed_us += s_job.elapsed;
    if (s_job.elapsed > s_build_stats.max_build_us) s_build_stats.max_build_us = s_job.elapsed;
    if (m->rest_w == m->rest_h && m->rest_w >= 72 && m->rest_w <= 100 &&
        s_job.elapsed > s_build_stats.circle_max_us) s_build_stats.circle_max_us = s_job.elapsed;
    memset(&s_job, 0, sizeof(s_job));
}

bool orb_glass_masks_slice(void)
{
    masks_t *m = s_job.mask;
    if (!m) return true;
    LV_REFR_PROFILE_SCOPE(LV_REFR_PROF_MASK_PREPARE, NULL);
    uint64_t started = orb_glass_masks_clock_us();
    do {
        switch (s_job.phase) {
            case 0:
                if (!mask_allocate(m)) goto fail;
                s_job.phase = 1;
                break;
            case 1:
            case 3:
                if (!mask_row(m, s_job.phase == 1)) goto fail;
                if (s_job.row == m->dark.h) { s_job.row = 0; s_job.phase++; }
                break;
            case 2:
                if (!mask_payload(m)) goto fail;
                s_job.phase = 3;
                break;
            case 4:
                mask_finish(m, started);
                orb_glass_masks_record_slice(started);
                return true;
        }
    } while (orb_glass_masks_clock_us() - started < SLICE_US);
    s_job.elapsed += orb_glass_masks_clock_us() - started;
    orb_glass_masks_record_slice(started);
    return false;
fail:
    s_build_stats.failures++;
    s_build_stats.elapsed_us += s_job.elapsed + orb_glass_masks_clock_us() - started;
    orb_glass_masks_cancel();
    orb_glass_masks_record_slice(started);
    return true;
}

void orb_glass_masks_relight(orb_glass_masks_t *m, float degrees, float amount)
{
    if (!m->rim.alpha || (m->lit_deg == degrees && m->lit_amt == amount)) return;
    float lx, ly;
    orb_glass_masks_light_vector(degrees, &lx, &ly);
    for (int i = 0; i < m->rim_n; i++) {
        const orb_rim_px_t *pixel = &m->rim_px[i];
        const orb_glass_row_t *row = &m->rim.rows[pixel->y];
        size_t offset = row->offset;
        if (pixel->x < row->x[1]) offset += pixel->x - row->x[0];
        else offset += row->x[1] - row->x[0] + pixel->x - row->x[2];
        m->rim.alpha[offset] = orb_sdf_rim_alpha(pixel, lx, ly, amount);
    }
    m->lit_deg = degrees;
    m->lit_amt = amount;
}

void orb_glass_masks_prewarm(void)
{
    /* The first Face control is the 56 px Apps utility disc. Other workspaces
     * and press variants enter the bounded visible-owner queue on demand. */
    static const int32_t shapes[][2] = {{56, 56}};
    for (unsigned i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
        if (orb_glass_masks_lookup(shapes[i][0], shapes[i][1], 0)) continue;
        if (orb_glass_masks_pending()) break;
        if (!orb_glass_masks_begin(shapes[i][0], shapes[i][1], 0)) continue;
        while (!orb_glass_masks_slice()) {}
    }
}

size_t orb_glass_masks_inventory(orb_glass_mask_info_t *out, size_t capacity)
{
    size_t n = 0;
    if (s_masks) for (unsigned i = 0; i < MASK_ENTRIES; i++) {
        masks_t *m = &s_masks[i];
        if (!m->ready) continue;
        if (n < capacity) out[n] = (orb_glass_mask_info_t){m->w, m->h, m->rest_w, m->rest_h,
            m->bytes, m->lookups, m->draw_pins, m->refs};
        n++;
    }
    return n;
}

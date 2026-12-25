#include "orb_nav_compositor_private.h"

#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "orb_memory.h"
#endif

static orb_nav_compositor_t *s_boot_pool;
static orb_nav_compositor_t *s_pools;

static void *snapshot_allocate(size_t bytes, void *context)
{
    (void)context;
#ifdef ESP_PLATFORM
    return orb_memory_alloc(ORB_MEMORY_NAV, bytes);
#else
    return malloc(bytes);
#endif
}

static void snapshot_release(void *pixels, void *context)
{
    (void)context;
#ifdef ESP_PLATFORM
    orb_memory_free(pixels);
#else
    free(pixels);
#endif
}

bool orb_nav_compositor_admit_slot(orb_nav_compositor_t *c, unsigned slot)
{
    if (!slot_exists(c, slot) || (c->suspended && slot != 0)) return false;
    snapshot_t *s = &c->slots[slot];
    if (s->pixels) return true;
    size_t bytes = (size_t)c->width * c->height * sizeof(uint16_t);
    s->pixels = c->allocate(bytes, c->allocator_context);
    if (!s->pixels) return false;
    c->stats.snapshot_bytes += bytes;
    return true;
}

orb_nav_compositor_t *orb_nav_compositor_create(uint16_t width, uint16_t height)
{
    if (s_boot_pool && s_boot_pool->width == width && s_boot_pool->height == height) {
        orb_nav_compositor_t *c = s_boot_pool;
        s_boot_pool = NULL;
        return c;
    }
    orb_nav_compositor_t *c = orb_nav_compositor_create_with_allocator(width, height,
        snapshot_allocate, snapshot_release, NULL);
    if (!c) return NULL;
    for (unsigned slot = 0; slot < ORB_NAV_PLANES; slot++) {
        if (!orb_nav_compositor_admit_slot(c, slot)) {
            orb_nav_compositor_destroy(c);
            return NULL;
        }
    }
    return c;
}

bool orb_nav_compositor_reserve_boot(uint16_t width, uint16_t height)
{
    if (s_boot_pool) return s_boot_pool->width == width && s_boot_pool->height == height;
    s_boot_pool = orb_nav_compositor_create(width, height);
    return s_boot_pool != NULL;
}

orb_nav_compositor_t *orb_nav_compositor_create_with_allocator(uint16_t width, uint16_t height,
    orb_nav_snapshot_alloc_fn allocate, orb_nav_snapshot_free_fn release, void *context)
{
    if (!width || !height || width > 1024 || height > 1024 || !allocate || !release) return NULL;
    orb_nav_compositor_t *c = calloc(1, sizeof(*c));
    if (c) {
        c->width = width; c->height = height;
        c->allocate = allocate; c->release = release; c->allocator_context = context;
        c->next = s_pools; s_pools = c;
    }
    return c;
}

void orb_nav_compositor_destroy(orb_nav_compositor_t *c)
{
    if (!c) return;
    orb_nav_compositor_t **link = &s_pools;
    while (*link && *link != c) link = &(*link)->next;
    if (*link) *link = c->next;
    if (s_boot_pool == c) s_boot_pool = NULL;
    for (unsigned i = 0; i < ORB_NAV_PLANES; i++)
        if (c->slots[i].pixels) c->release(c->slots[i].pixels, c->allocator_context);
    if (c->glyph) c->release(c->glyph, c->allocator_context);
    free(c);
}

bool orb_nav_compositor_swap(orb_nav_compositor_t *c, unsigned a, unsigned b)
{
    if (!slot_exists(c, a) || !slot_exists(c, b) || c->active ||
        c->slots[a].capturing || c->slots[b].capturing) return false;
    snapshot_t temporary = c->slots[a];
    c->slots[a] = c->slots[b];
    c->slots[b] = temporary;
    return true;
}

static void ink_bounds(orb_nav_compositor_t *c, snapshot_t *s, unsigned band)
{
    unsigned left = c->width, right = 0;
    for (unsigned y = band * 32; y < ((band + 1) * 32 < c->height ? (band + 1) * 32 : c->height); y++) {
        const uint16_t *row = s->pixels + (size_t)y * c->width;
        unsigned x = 0;
        while (x < left && !row[x]) x++;
        left = x;
        if (x == c->width) continue; /* Entirely black row. */
        x = c->width;
        while (x > right && !row[x - 1]) x--;
        right = x;
    }
    s->ink[band].left = left;
    s->ink[band].right = right;
}

bool orb_nav_compositor_capture_begin(orb_nav_compositor_t *c, unsigned slot, uint64_t revision)
{
    if (!slot_exists(c, slot) || (c->active && (slot == c->from || slot == c->to)) ||
        !orb_nav_compositor_admit_slot(c, slot)) return false;
    snapshot_t *s = &c->slots[slot];
    if (s->pixels == c->prepared_source) c->prepared_valid = false;
    s->valid = s->filled = false; s->capturing = true; s->next_y = 0; s->revision = revision;
    for (unsigned band = 0; band * 32 < c->height; band++) {
        s->ink[band].left = c->width;
        s->ink[band].right = 0;
    }
    memset(s->pixels, 0, (size_t)c->width * c->height * 2);
    return true;
}

uint16_t *orb_nav_compositor_pixels(orb_nav_compositor_t *c, unsigned slot)
{
    return slot_exists(c, slot) ? c->slots[slot].pixels : NULL;
}

bool orb_nav_compositor_capture_band(orb_nav_compositor_t *c, unsigned slot,
                                    int x, int y, int width, int height,
                                    const void *pixels, size_t stride, bool swapped)
{
    if (!slot_exists(c, slot) || !pixels || x < 0 || y < 0 || width <= 0 || height <= 0 ||
        x + width > c->width || y + height > c->height || stride < (size_t)width * 2) return false;
    snapshot_t *s = &c->slots[slot];
    if (!s->capturing || y != (int)s->next_y) { s->capturing = false; return false; }
    for (int row = 0; row < height; row++) {
        uint16_t *dst = s->pixels + (size_t)(y + row) * c->width + x;
        const uint8_t *src = (const uint8_t *)pixels + (size_t)row * stride;
        if (!swapped) memcpy(dst, src, (size_t)width * 2);
        else for (int col = 0; col < width; col++) dst[col] = (uint16_t)((src[col * 2] << 8) | src[col * 2 + 1]);
    }
    for (unsigned band = (unsigned)y / 32; band <= (unsigned)(y + height - 1) / 32; band++)
        ink_bounds(c, s, band);
    s->next_y += height;
    return true;
}

bool orb_nav_compositor_capture_complete(orb_nav_compositor_t *c, unsigned slot)
{
    if (!slot_exists(c, slot) || !c->slots[slot].capturing) return false;
    /* Raw-plane clients bypass band retention. Banded captures already carry
     * their bounds and never rescan the complete plane at admission. */
    if (c->slots[slot].next_y != c->height)
        for (unsigned band = 0; band * 32 < c->height; band++) ink_bounds(c, &c->slots[slot], band);
    c->slots[slot].next_y = c->height;
    return orb_nav_compositor_capture_end(c, slot);
}

bool orb_nav_compositor_capture_end(orb_nav_compositor_t *c, unsigned slot)
{
    if (!slot_exists(c, slot)) return false;
    snapshot_t *s = &c->slots[slot];
    s->valid = s->capturing && s->next_y == c->height;
    s->capturing = false;
    if (s->valid) { s->filled = true; c->stats.captures++; }
    return s->valid;
}

bool orb_nav_compositor_valid(const orb_nav_compositor_t *c, unsigned slot, uint64_t revision)
{
    return slot_exists(c, slot) && c->slots[slot].valid && c->slots[slot].revision == revision;
}

void orb_nav_compositor_invalidate(orb_nav_compositor_t *c, unsigned slot)
{
    if (!slot_exists(c, slot)) return;
    if (c->slots[slot].pixels == c->prepared_source) c->prepared_valid = false;
    if (c->active && (slot == c->from || slot == c->to)) orb_nav_compositor_cancel(c);
    c->slots[slot].valid = c->slots[slot].capturing = false;
}

void orb_nav_compositor_invalidate_all(orb_nav_compositor_t *c)
{
    if (!c) return;
    orb_nav_compositor_cancel(c);
    c->prepared_valid = false;
    for (unsigned i = 0; i < ORB_NAV_PLANES; i++) c->slots[i].valid = c->slots[i].capturing = false;
}

bool orb_nav_compositor_prepare_background(orb_nav_compositor_t *c)
{
    unsigned source = c->kind == ORB_NAV_TRANSITION_BACK ||
        (c->kind == ORB_NAV_TRANSITION_IRIS && c->reverse) ? c->to : c->from;
    /* Retain the receipt semantics, but never materialize a derived plane. */
    if (c->prepared_valid && c->prepared_kind == c->kind &&
        c->prepared_source == c->slots[source].pixels) c->stats.background_hits++;
    else c->stats.background_prepares++;
    c->prepared_valid = true;
    c->prepared_kind = c->kind;
    c->prepared_source = c->slots[source].pixels;
    return true;
}

bool orb_nav_compositor_scaffold_begin(orb_nav_compositor_t *c, orb_nav_transition_kind_t kind,
    unsigned from, unsigned to, uint64_t revision, orb_nav_direction_t direction,
    const orb_nav_token_rect_t *token, bool reverse, bool reduced)
{
    if (!orb_nav_compositor_capture_begin(c, to, revision)) return false;
    /* The scaffold is known black; its bounds were reset by capture_begin. */
    c->slots[to].next_y = c->height;
    if (!orb_nav_compositor_capture_end(c, to) ||
        !orb_nav_compositor_begin(c, kind, from, to, direction, token, reverse, reduced)) return false;
    c->provisional = true;
    return true;
}

bool orb_nav_compositor_patch_begin(orb_nav_compositor_t *c, unsigned slot, uint64_t revision)
{
    if (!slot_exists(c, slot) || (c->active && (!c->provisional || slot != c->to)) ||
        c->slots[slot].capturing || !c->slots[slot].valid) return false;
    c->slots[slot].capturing = true;
    c->slots[slot].next_y = 0;
    if (revision) c->slots[slot].revision = revision;
    return true;
}

void orb_nav_compositor_patch_end(orb_nav_compositor_t *c, unsigned slot)
{
    if (slot_exists(c, slot)) c->slots[slot].capturing = false;
}

void orb_nav_compositor_patch_background(orb_nav_compositor_t *c, int y, int rows)
{
    /* Live destination patches are sampled directly on the next joined band. */
    (void)c; (void)y; (void)rows;
}

bool orb_nav_compositor_refresh_band(orb_nav_compositor_t *c, unsigned slot,
    int x, int y, int width, int height, const void *pixels, size_t stride, bool swapped, uint64_t revision)
{
    if (!slot_exists(c, slot) || c->active || !c->slots[slot].filled || c->slots[slot].capturing) return false;
    unsigned next = c->slots[slot].next_y;
    c->slots[slot].capturing = true;
    c->slots[slot].next_y = y;
    bool ok = orb_nav_compositor_capture_band(c, slot, x, y, width, height, pixels, stride, swapped);
    c->slots[slot].capturing = false;
    c->slots[slot].next_y = next;
    if (ok) {
        c->slots[slot].valid = true; c->slots[slot].revision = revision;
        if (c->slots[slot].pixels == c->prepared_source) c->prepared_valid = false;
    }
    return ok;
}

bool orb_nav_compositor_retain_source(orb_nav_compositor_t *c, unsigned slot, uint64_t revision)
{
    if (!slot_exists(c, slot) || c->active || c->slots[slot].capturing || !c->slots[slot].filled) return false;
    c->slots[slot].valid = true;
    c->slots[slot].revision = revision;
    return true;
}

bool orb_nav_compositor_resident(const orb_nav_compositor_t *c, unsigned slot, uint64_t revision)
{
    return slot_exists(c, slot) && c->slots[slot].filled && !c->slots[slot].capturing && c->slots[slot].revision == revision;
}

bool orb_nav_compositor_scaffold(const orb_nav_compositor_t *c, unsigned slot)
{
    return c && c->provisional && slot == c->to;
}

bool orb_nav_compositor_live_band(orb_nav_compositor_t *c, unsigned slot,
    int x, int y, int width, int height, const void *pixels, size_t stride, bool swapped)
{
    if (!orb_nav_compositor_scaffold(c, slot) ||
        !orb_nav_compositor_capture_band(c, slot, x, y, width, height, pixels, stride, swapped)) return false;
    orb_nav_compositor_patch_background(c, y, height);
    return true;
}

void orb_nav_compositor_seal(orb_nav_compositor_t *c)
{
    if (c) c->provisional = false;
}

/* Aggregate devtools receipts survive slot swaps and workspace replacement. */
static uint32_t s_warm_captures[ORB_NAV_WARM_SURFACES][ORB_NAV_WARM_REASONS];
void orb_nav_compositor_warm_started(orb_nav_compositor_t *c, unsigned surface, orb_nav_warm_reason_t reason)
{
    if (!c || surface >= ORB_NAV_WARM_SURFACES || reason >= ORB_NAV_WARM_REASONS) return;
    c->stats.warm_captures[surface][reason]++;
    s_warm_captures[surface][reason]++;
}

void orb_nav_compositor_warm_report(int (*report)(const char *, ...))
{
    for (unsigned surface = 0; surface < ORB_NAV_WARM_SURFACES; surface++) {
        const uint32_t *counts = s_warm_captures[surface];
        if (counts[0] || counts[1] || counts[2]) report(
            "@@ORBDEV NAV_WARM surface=%u key_changed=%lu structural=%lu first_fill=%lu\n",
            surface, (unsigned long)counts[0], (unsigned long)counts[1], (unsigned long)counts[2]);
    }
}

bool orb_nav_compositor_content_present(const orb_nav_compositor_t *c, unsigned slot)
{
    return slot_exists(c, slot) && c->slots[slot].filled;
}

void orb_nav_compositor_set_game_hook(orb_nav_compositor_t *c,
    void (*hook)(void *, bool), void *context)
{
    if (!c) return;
    c->game_hook = hook; c->game_context = context;
}

void orb_nav_compositor_suspend(orb_nav_compositor_t *c)
{
    if (!c || c->active) return;
    /* The UI owner has retired writers; abandon any incomplete retention. */
    for (unsigned slot = 0; slot < ORB_NAV_PLANES; slot++)
        if (c->slots[slot].capturing) orb_nav_compositor_invalidate(c, slot);
    c->suspended = true;
    snapshot_t *s = &c->slots[1];
    if (s->pixels) {
        c->release(s->pixels, c->allocator_context);
        c->stats.snapshot_bytes -= (size_t)c->width * c->height * 2;
    }
    *s = (snapshot_t){0};
    c->prepared_valid = false;
    if (c->glyph) c->release(c->glyph, c->allocator_context);
    c->glyph = NULL; c->glyph_capacity = c->stats.sprite_bytes = 0;
    c->glyph_visible = false;
}

bool orb_nav_compositor_reacquire(orb_nav_compositor_t *c)
{
    return c && !c->suspended && orb_nav_compositor_admit_slot(c, 1);
}

void orb_nav_compositor_game_mode(bool entering)
{
    for (orb_nav_compositor_t *c = s_pools; c; c = c->next) {
        if (!entering) c->suspended = false;
        if (c->game_hook) c->game_hook(c->game_context, entering);
        else if (entering) orb_nav_compositor_suspend(c);
    }
}

bool orb_nav_compositor_suspended(const orb_nav_compositor_t *c)
{
    return c && c->suspended;
}

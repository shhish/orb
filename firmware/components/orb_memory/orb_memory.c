#include "orb_memory.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#endif

typedef struct {
    atomic_size_t used, tracked, peak;
    atomic_uint rejections;
} owner_t;

typedef union {
    max_align_t alignment;
    struct { size_t bytes; orb_memory_owner_t owner; } value;
} allocation_t;

static owner_t s_owners[ORB_MEMORY_COUNT];
static atomic_size_t s_cache_used;
static atomic_size_t s_home_cached;
static atomic_size_t s_worker_request;
#ifdef ESP_PLATFORM
static uint64_t s_cache_clock;
static portMUX_TYPE s_clock_lock = portMUX_INITIALIZER_UNLOCKED;
#else
static atomic_uint_fast64_t s_cache_clock;
#endif
typedef struct {
    orb_memory_cache_oldest_t oldest;
    orb_memory_cache_evict_t evict;
    void *context;
} cache_t;
/* Retained material and the draw-worker blur cache share the glass owner.
 * Keep independent LRU providers without duplicating that owner's budget. */
#define CACHES_PER_OWNER 2u
static cache_t s_caches[ORB_MEMORY_COUNT][CACHES_PER_OWNER];
#define CACHE_BUDGET (1024u * 1024u)
/* Allocator headers, alignment and small concurrent payloads. Larger pending
 * classes below are separate from this floor, rather than a second copy of
 * resident navigation/font storage. Required allocations may consume it. */
#define PSRAM_FLOOR (32u * 1024u)
#define NAV_PLANES_BYTES (2u * 466u * 466u * 2u)
static const char *const s_names[ORB_MEMORY_COUNT] = {
    "glass", "glass-masks", "raster", "page", "mips", "row-fonts", "nav",
    "fonts-assets", "lvgl-heap", "games", "network", "model", "workspace", "raster-build", "home-retained", "sound",
};
static const size_t s_budgets[ORB_MEMORY_COUNT] = {
    192 * 1024, 384 * 1024, 768 * 1024, 448 * 1024, 192 * 1024, 512 * 1024,
    /* games: the Play picker (~35 KB) stays beneath a running game, whose
     * runtime and view each hold a state and sprite set of similar size. */
    1280 * 1024, 5 * 1024 * 1024, 512 * 1024, 160 * 1024, 384 * 1024,
    256 * 1024, 256 * 1024,
    /* Matches the rasterizer's bounded transparent build envelope, outside the
     * retained-cache pool so preparation cannot evict its own output. */
    256 * 1024,
    0, /* Observed resident subset, not a second reservation. */
    352 * 1024, /* Fixed resident ceiling for the 344008 B boot PCM palette. */
};

static bool valid(orb_memory_owner_t owner)
{
    return (unsigned)owner < ORB_MEMORY_COUNT;
}

static bool cache_owner(orb_memory_owner_t owner)
{
    return (unsigned)owner <= ORB_MEMORY_ROW_FONTS;
}

static void peak(owner_t *owner, size_t bytes)
{
    size_t previous = atomic_load_explicit(&owner->peak, memory_order_relaxed);
    while (bytes > previous && !atomic_compare_exchange_weak_explicit(
        &owner->peak, &previous, bytes, memory_order_relaxed, memory_order_relaxed)) {}
}

const char *orb_memory_name(orb_memory_owner_t owner)
{
    return valid(owner) ? s_names[owner] : "invalid";
}

void orb_memory_get(orb_memory_owner_t owner, orb_memory_stats_t *stats)
{
    if (!stats) return;
    *stats = (orb_memory_stats_t){0};
    if (!valid(owner)) return;
    stats->used = atomic_load_explicit(&s_owners[owner].used, memory_order_relaxed) +
        atomic_load_explicit(&s_owners[owner].tracked, memory_order_relaxed);
    stats->peak = atomic_load_explicit(&s_owners[owner].peak, memory_order_relaxed);
    stats->rejections = atomic_load_explicit(&s_owners[owner].rejections, memory_order_relaxed);
    stats->budget = s_budgets[owner];
}

bool orb_memory_reserve(orb_memory_owner_t owner, size_t bytes)
{
    if (!valid(owner)) return false;
    if (cache_owner(owner)) {
#ifdef ESP_PLATFORM
        size_t available = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        size_t margin = orb_memory_cache_margin();
        if (available < margin || bytes > available - margin) {
            atomic_fetch_add_explicit(&s_owners[owner].rejections, 1, memory_order_relaxed);
            return false;
        }
#endif
        size_t used = atomic_load_explicit(&s_cache_used, memory_order_relaxed);
        do {
            if (used > CACHE_BUDGET || bytes > CACHE_BUDGET - used) {
                atomic_fetch_add_explicit(&s_owners[owner].rejections, 1, memory_order_relaxed);
                return false;
            }
        } while (!atomic_compare_exchange_weak_explicit(&s_cache_used, &used, used + bytes,
            memory_order_relaxed, memory_order_relaxed));
    }
    owner_t *state = &s_owners[owner];
    size_t used = atomic_load_explicit(&state->used, memory_order_relaxed);
    do {
        if (used > s_budgets[owner] || bytes > s_budgets[owner] - used) {
            if (cache_owner(owner)) atomic_fetch_sub_explicit(&s_cache_used, bytes, memory_order_relaxed);
            atomic_fetch_add_explicit(&state->rejections, 1, memory_order_relaxed);
            return false;
        }
    } while (!atomic_compare_exchange_weak_explicit(&state->used, &used, used + bytes,
        memory_order_relaxed, memory_order_relaxed));
    peak(state, used + bytes + atomic_load_explicit(&state->tracked, memory_order_relaxed));
    return true;
}

void orb_memory_release(orb_memory_owner_t owner, size_t bytes)
{
    if (!valid(owner)) return;
    owner_t *state = &s_owners[owner];
    size_t used = atomic_load_explicit(&state->used, memory_order_relaxed);
    /* Saturate on a bad caller rather than turning underflow into a huge live
     * charge that permanently blocks admission. Tests check balanced ownership. */
    while (!atomic_compare_exchange_weak_explicit(&state->used, &used,
        bytes > used ? 0 : used - bytes, memory_order_relaxed, memory_order_relaxed)) {}
    if (cache_owner(owner)) atomic_fetch_sub_explicit(&s_cache_used, bytes > used ? used : bytes,
        memory_order_relaxed);
}

void orb_memory_track(orb_memory_owner_t owner, size_t bytes)
{
    if (!valid(owner) || cache_owner(owner)) return;
    owner_t *state = &s_owners[owner];
    size_t tracked = atomic_fetch_add_explicit(&state->tracked, bytes, memory_order_relaxed);
    peak(state, tracked + bytes + atomic_load_explicit(&state->used, memory_order_relaxed));
}

void orb_memory_untrack(orb_memory_owner_t owner, size_t bytes)
{
    if (!valid(owner) || cache_owner(owner)) return;
    owner_t *state = &s_owners[owner];
    size_t tracked = atomic_load_explicit(&state->tracked, memory_order_relaxed);
    while (!atomic_compare_exchange_weak_explicit(&state->tracked, &tracked,
        bytes > tracked ? 0 : tracked - bytes, memory_order_relaxed, memory_order_relaxed)) {}
}

void orb_memory_observe(orb_memory_owner_t owner, size_t bytes)
{
    if (!valid(owner)) return;
    atomic_store_explicit(&s_owners[owner].used, bytes, memory_order_relaxed);
    peak(&s_owners[owner], bytes + atomic_load_explicit(&s_owners[owner].tracked, memory_order_relaxed));
}

void orb_memory_cache_register(orb_memory_owner_t owner, orb_memory_cache_oldest_t oldest,
                               orb_memory_cache_evict_t evict, void *context)
{
    if (!valid(owner) || (!cache_owner(owner) && owner != ORB_MEMORY_HOME_RETAINED)) return;
    if (!oldest || !evict) {
        memset(s_caches[owner], 0, sizeof(s_caches[owner]));
        return;
    }
    for (unsigned i = 0; i < CACHES_PER_OWNER; i++) {
        cache_t *cache = &s_caches[owner][i];
        if (!cache->oldest || (cache->oldest == oldest && cache->evict == evict && cache->context == context)) {
            *cache = (cache_t){oldest, evict, context};
            return;
        }
    }
}

size_t orb_memory_cache_used(void)
{
    return atomic_load_explicit(&s_cache_used, memory_order_relaxed);
}

size_t orb_memory_cache_budget(void)
{
    return CACHE_BUDGET;
}

size_t orb_memory_cache_margin(void)
{
    /* These are bounded simultaneous payload envelopes, not historic heap
     * minima (whose separate regions reach their lows at different times).
     * NAV: two measured 434312 B planes; raster build: measured 261480 B,
     * rounded to its 256 KiB ceiling. Games' 160 KiB declaration includes the
     * retained picker/runtime/sprites; its scene allocations share LVGL's
     * 512 KiB ceiling. Reserve both remaining envelopes together, so warming a
     * cache between game entry and lazy pause/result construction is safe.
     * Screenshots trim caches explicitly; font/OTA migration fails before
     * erase if its separately checked working set cannot fit. Flash bitmap
     * savings already appear in free heap and must not increase the floor.
     * Sound loads once at boot: its resident bytes already reduce free heap,
     * so its ceiling must not become another pending-allocation envelope. */
    size_t pending[ORB_MEMORY_COUNT] = {0};
    const orb_memory_owner_t classes[] = {ORB_MEMORY_NAV, ORB_MEMORY_GAMES,
        ORB_MEMORY_LVGL, ORB_MEMORY_WORKSPACE, ORB_MEMORY_RASTER_BUILD, ORB_MEMORY_NETWORK};
    for (unsigned i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        orb_memory_owner_t owner = classes[i];
        orb_memory_stats_t stats;
        orb_memory_get(owner, &stats);
        size_t envelope = owner == ORB_MEMORY_NAV ? NAV_PLANES_BYTES : stats.budget;
        pending[owner] = stats.used < envelope ? envelope - stats.used : 0;
    }
    size_t largest = pending[ORB_MEMORY_GAMES] + pending[ORB_MEMORY_LVGL];
    for (unsigned i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        if (pending[classes[i]] > largest) largest = pending[classes[i]];
    }
    return PSRAM_FLOOR + largest;
}

uint64_t orb_memory_cache_touch(void)
{
    /* Workers and UI compare one sequence. A tiny critical section avoids both
     * tick-wrap ordering and non-lock-free 64-bit S3 atomic helpers. */
#ifdef ESP_PLATFORM
    portENTER_CRITICAL(&s_clock_lock);
    uint64_t stamp = ++s_cache_clock;
    portEXIT_CRITICAL(&s_clock_lock);
    return stamp;
#else
    return atomic_fetch_add_explicit(&s_cache_clock, 1, memory_order_relaxed) + 1;
#endif
}

void orb_memory_observe_home(size_t bytes, size_t cached_bytes)
{
    atomic_store_explicit(&s_home_cached, cached_bytes < bytes ? cached_bytes : bytes, memory_order_relaxed);
    orb_memory_observe(ORB_MEMORY_HOME_RETAINED, bytes);
}

static size_t reclaimable(void)
{
    size_t home = atomic_load_explicit(&s_owners[ORB_MEMORY_HOME_RETAINED].used, memory_order_relaxed);
    size_t cached = atomic_load_explicit(&s_home_cached, memory_order_relaxed);
    return orb_memory_cache_used() + home - (cached < home ? cached : home);
}

static bool evict_oldest(orb_memory_owner_t restricted)
{
    /* A failed/no-progress callback must not hide other evictable providers.
     * A worker can race the glass candidate's lease between lookup/eviction. */
    bool skipped[ORB_MEMORY_COUNT][CACHES_PER_OWNER] = {0};
    for (unsigned attempt = 0; attempt < ORB_MEMORY_COUNT * CACHES_PER_OWNER; attempt++) {
        unsigned victim = ORB_MEMORY_COUNT, provider = 0;
        uint64_t oldest = UINT64_MAX;
        for (unsigned i = 0; i < ORB_MEMORY_COUNT; i++) {
            if (valid(restricted) && i != (unsigned)restricted && i != ORB_MEMORY_HOME_RETAINED) continue;
            for (unsigned j = 0; j < CACHES_PER_OWNER; j++) {
                cache_t *cache = &s_caches[i][j];
                if (skipped[i][j] || !cache->oldest || !cache->evict) continue;
                uint64_t age = cache->oldest(cache->context);
                if (age < oldest) { oldest = age; victim = i; provider = j; }
            }
        }
        if (victim == ORB_MEMORY_COUNT) break;
        cache_t *cache = &s_caches[victim][provider];
        size_t before = reclaimable();
        if (cache->evict(cache->context) && reclaimable() < before) return true;
        skipped[victim][provider] = true;
    }
    return false;
}

bool orb_memory_cache_reserve_worker(size_t bytes)
{
    if (orb_memory_reserve(ORB_MEMORY_GLASS, bytes)) {
        size_t requested = atomic_load_explicit(&s_worker_request, memory_order_relaxed);
        while (requested <= bytes && !atomic_compare_exchange_weak_explicit(
            &s_worker_request, &requested, 0, memory_order_relaxed, memory_order_relaxed)) {}
        return true;
    }
    /* Draw workers cannot delete UI trees. Ask the next UI preparation slot
     * to evict globally; this draw uses the byte-identical ordinary renderer. */
    if (bytes <= s_budgets[ORB_MEMORY_GLASS]) {
        size_t requested = atomic_load_explicit(&s_worker_request, memory_order_relaxed);
        while (bytes > requested && !atomic_compare_exchange_weak_explicit(
            &s_worker_request, &requested, bytes, memory_order_relaxed, memory_order_relaxed)) {}
    }
    return false;
}

void orb_memory_cache_cancel_worker(void)
{
    atomic_store_explicit(&s_worker_request, 0, memory_order_relaxed);
}

void orb_memory_cache_service(void)
{
    size_t bytes = atomic_load_explicit(&s_worker_request, memory_order_relaxed);
    if (!bytes) return;
    for (;;) {
        size_t used = atomic_load_explicit(&s_owners[ORB_MEMORY_GLASS].used, memory_order_relaxed);
        bool own_fit = used <= s_budgets[ORB_MEMORY_GLASS] && bytes <= s_budgets[ORB_MEMORY_GLASS] - used;
        size_t total = orb_memory_cache_used();
        bool fit = own_fit && total <= CACHE_BUDGET && bytes <= CACHE_BUDGET - total;
#ifdef ESP_PLATFORM
        size_t available = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        size_t margin = orb_memory_cache_margin();
        fit = fit && available >= margin && bytes <= available - margin;
#endif
        if (fit || !evict_oldest(own_fit ? ORB_MEMORY_COUNT : ORB_MEMORY_GLASS)) break;
    }
}

bool orb_memory_cache_admit(orb_memory_owner_t owner, size_t bytes)
{
    if (!valid(owner) || !cache_owner(owner)) return false;
    if (bytes > s_budgets[owner] || bytes > CACHE_BUDGET) {
        atomic_fetch_add_explicit(&s_owners[owner].rejections, 1, memory_order_relaxed);
        return false;
    }
    /* No allocator, lock, or recursive admission in this loop. All callbacks
     * retire unpinned entries under their existing UI ownership. */
    for (;;) {
        size_t used = atomic_load_explicit(&s_owners[owner].used, memory_order_relaxed);
        size_t total = orb_memory_cache_used();
        bool own_fit = used <= s_budgets[owner] && bytes <= s_budgets[owner] - used;
        size_t worker = atomic_load_explicit(&s_worker_request, memory_order_relaxed);
        bool total_fit = total <= CACHE_BUDGET && worker <= CACHE_BUDGET - total &&
            bytes <= CACHE_BUDGET - total - worker;
        bool margin_fit = true;
#ifdef ESP_PLATFORM
        size_t available = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        size_t margin = orb_memory_cache_margin();
        margin_fit = available >= margin && worker <= available - margin && bytes <= available - margin - worker;
#endif
        if (own_fit && total_fit && margin_fit) return orb_memory_reserve(owner, bytes);
        if (!evict_oldest(own_fit ? ORB_MEMORY_COUNT : owner)) {
            atomic_fetch_add_explicit(&s_owners[owner].rejections, 1, memory_order_relaxed);
            return false;
        }
    }
}

size_t orb_memory_cache_trim(size_t bytes)
{
    size_t start = reclaimable();
    while (reclaimable() <= start && start - reclaimable() < bytes) {
        if (!evict_oldest(ORB_MEMORY_COUNT)) break;
    }
    size_t now = reclaimable();
    return now < start ? start - now : 0;
}

static void *backend_alloc(size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(bytes);
#endif
}

static void backend_free(void *pointer)
{
#ifdef ESP_PLATFORM
    heap_caps_free(pointer);
#else
    free(pointer);
#endif
}

void *orb_memory_alloc(orb_memory_owner_t owner, size_t bytes)
{
    if (!bytes || bytes > SIZE_MAX - sizeof(allocation_t) || !orb_memory_reserve(owner, bytes)) return NULL;
    allocation_t *allocation = backend_alloc(sizeof(*allocation) + bytes);
    if (!allocation) {
        orb_memory_release(owner, bytes);
        atomic_fetch_add_explicit(&s_owners[owner].rejections, 1, memory_order_relaxed);
        return NULL;
    }
    allocation->value.bytes = bytes;
    allocation->value.owner = owner;
    return allocation + 1;
}

void *orb_memory_calloc(orb_memory_owner_t owner, size_t count, size_t bytes)
{
    if (count && bytes > SIZE_MAX / count) return NULL;
    void *pointer = orb_memory_alloc(owner, count * bytes);
    if (pointer) memset(pointer, 0, count * bytes);
    return pointer;
}

size_t orb_memory_size(const void *pointer)
{
    return pointer ? ((const allocation_t *)pointer - 1)->value.bytes : 0;
}

void orb_memory_free(void *pointer)
{
    if (!pointer) return;
    allocation_t *allocation = (allocation_t *)pointer - 1;
    orb_memory_release(allocation->value.owner, allocation->value.bytes);
    backend_free(allocation);
}

void *orb_memory_realloc(orb_memory_owner_t owner, void *pointer, size_t bytes)
{
    if (!pointer) return orb_memory_alloc(owner, bytes);
    if (!bytes) { orb_memory_free(pointer); return NULL; }
    allocation_t *previous = (allocation_t *)pointer - 1;
    if (previous->value.owner != owner || bytes > SIZE_MAX - sizeof(allocation_t)) return NULL;
    size_t old_size = previous->value.bytes;
    if (bytes > old_size && !orb_memory_reserve(owner, bytes - old_size)) return NULL;
    /* A resize charges its final logical size. Physical overlap is short-lived
     * and belongs to the documented workspace/fragmentation margin. */
    allocation_t *replacement = backend_alloc(sizeof(*replacement) + bytes);
    if (!replacement) {
        if (bytes > old_size) orb_memory_release(owner, bytes - old_size);
        atomic_fetch_add_explicit(&s_owners[owner].rejections, 1, memory_order_relaxed);
        return NULL;
    }
    replacement->value.bytes = bytes;
    replacement->value.owner = owner;
    memcpy(replacement + 1, pointer, bytes < old_size ? bytes : old_size);
    backend_free(previous);
    if (bytes < old_size) orb_memory_release(owner, old_size - bytes);
    return replacement + 1;
}


/* Finite physical heap: cache admission interleaved with the complete required
 * game+scene envelopes, global LRU, pinned entries and worker/UI ownership. */
#include "orb_memory.h"
#include "esp_heap_caps.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef union { max_align_t alignment; size_t bytes; } block_t;
static size_t s_free = 4u * 1024u * 1024u, s_low = SIZE_MAX;
static unsigned s_failed, s_evictions;
void *heap_caps_malloc(size_t bytes, unsigned caps)
{
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (bytes + sizeof(block_t) > s_free) { s_failed++; return NULL; }
    block_t *p = malloc(sizeof(*p) + bytes); assert(p);
    p->bytes = bytes;
    s_free -= bytes + sizeof(*p);
    if (s_free < s_low) s_low = s_free;
    return p + 1;
}
void heap_caps_free(void *p)
{
    if (!p) return;
    block_t *b = (block_t *)p - 1;
    s_free += b->bytes + sizeof(*b);
    free(b);
}
size_t heap_caps_get_free_size(unsigned caps) { assert(caps == MALLOC_CAP_SPIRAM); return s_free; }
typedef struct {
    orb_memory_owner_t owner;
    void *data;
    size_t bytes;
    uint64_t stamp;
    bool pinned, raced;
} entry_t;
static uint64_t oldest(void *ctx)
{
    entry_t *e = ctx;
    return !e->data || e->pinned ? UINT64_MAX : e->stamp;
}
static bool evict(void *ctx)
{
    entry_t *e = ctx;
    if (e->raced) return false;
    assert(e->data && !e->pinned);
    heap_caps_free(e->data); e->data = NULL;
    orb_memory_release(e->owner, e->bytes);
    s_evictions++;
    return true;
}
static void fill(entry_t *e, orb_memory_owner_t owner, size_t bytes)
{
    *e = (entry_t){.owner = owner, .bytes = bytes, .stamp = orb_memory_cache_touch()};
    orb_memory_cache_register(owner, oldest, evict, e);
    assert(orb_memory_cache_admit(owner, bytes));
    e->data = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); assert(e->data);
}
int main(void)
{
    void *nav = orb_memory_alloc(ORB_MEMORY_NAV, 2u * 466u * 466u * 2u);
    void *scene_base = orb_memory_alloc(ORB_MEMORY_LVGL, 256u * 1024u);
    assert(nav && scene_base);
    size_t margin = orb_memory_cache_margin();
    /* The canonical palette is resident, outside the optional pool and the
     * pending-envelope calculation. Its backend still requests PSRAM only. */
    void *sound = orb_memory_alloc(ORB_MEMORY_SOUND, 344008u);
    assert(sound && orb_memory_cache_margin() == margin && orb_memory_cache_used() == 0);
    orb_memory_stats_t sound_stats;
    orb_memory_get(ORB_MEMORY_SOUND, &sound_stats);
    assert(sound_stats.used == 344008u && sound_stats.peak == 344008u);
    assert(sound_stats.budget == 352u * 1024u && !strcmp(orb_memory_name(ORB_MEMORY_SOUND), "sound"));
    assert(!orb_memory_cache_admit(ORB_MEMORY_SOUND, 1));
    assert(!orb_memory_reserve(ORB_MEMORY_SOUND, sound_stats.budget - sound_stats.used + 1));
    assert(margin == (32u + 160u + 256u) * 1024u);
    /* Place physical free space 4 KiB above admission after 700 KiB of caches.
     * Include backend headers; this is intentionally tighter than the board. */
    s_free = 700u * 1024u + margin + 4096;
    entry_t raster, masks;
    fill(&raster, ORB_MEMORY_RASTER, 400u * 1024u);
    fill(&masks, ORB_MEMORY_MASKS, 300u * 1024u);
    assert(s_free >= margin && s_free < 640u * 1024u);
    void *game = orb_memory_alloc(ORB_MEMORY_GAMES, 160u * 1024u);
    assert(game);
    /* A cache attempt between runtime and lazy scene creation cannot consume
     * the remaining required envelope, even though its old contents stay. */
    raster.pinned = masks.pinned = true;
    assert(!orb_memory_cache_admit(ORB_MEMORY_PAGE, 16u * 1024u));
    void *scene = orb_memory_alloc(ORB_MEMORY_LVGL, 256u * 1024u);
    assert(scene && s_free >= 32u * 1024u && s_failed == 0);
    printf("required envelopes: game=163840 scene=262144 success; final free=%zu no OOM\n", s_free);
    orb_memory_free(scene); orb_memory_free(game);
    raster.pinned = masks.pinned = false;
    /* Pressure is physical, independent of owner ceilings. Touching the first
     * cache makes the second the global oldest; pinning never loses its data. */
    raster.stamp = orb_memory_cache_touch();
    raster.pinned = true;
    s_free = orb_memory_cache_margin() + 32;
    assert(orb_memory_cache_admit(ORB_MEMORY_PAGE, 64));
    assert(!masks.data && raster.data && s_evictions == 1);
    orb_memory_release(ORB_MEMORY_PAGE, 64);
    /* Worker rejection performs no UI callback. The next safe UI slot evicts
     * the unpinned global victim, then the worker succeeds on the same heap. */
    raster.pinned = false;
    s_free = orb_memory_cache_margin() + 32;
    assert(!orb_memory_cache_reserve_worker(64) && s_evictions == 1);
    orb_memory_cache_service();
    assert(s_evictions == 2 && !raster.data);
    assert(orb_memory_cache_reserve_worker(64));
    orb_memory_release(ORB_MEMORY_GLASS, 64);
    /* A stale candidate cannot stop eviction of another eligible owner. */
    s_free = 2u * 1024u * 1024u;
    fill(&raster, ORB_MEMORY_RASTER, 64u * 1024u);
    fill(&masks, ORB_MEMORY_MASKS, 64u * 1024u);
    raster.raced = true;
    s_free = orb_memory_cache_margin() + 32;
    assert(orb_memory_cache_admit(ORB_MEMORY_PAGE, 64));
    assert(raster.data && !masks.data && s_evictions == 3);
    orb_memory_release(ORB_MEMORY_PAGE, 64);
    raster.raced = false;
    assert(orb_memory_cache_trim(SIZE_MAX) == 64u * 1024u);
    assert(!raster.data && orb_memory_cache_used() == 0);
    /* Both glass implementations share one owner without overwriting each
     * other's provider. Re-registration must not consume another slot. */
    entry_t first, second;
    s_free = 2u * 1024u * 1024u;
    fill(&first, ORB_MEMORY_GLASS, 128u * 1024u);
    fill(&second, ORB_MEMORY_GLASS, 64u * 1024u);
    orb_memory_cache_register(ORB_MEMORY_GLASS, oldest, evict, &first);
    first.stamp = orb_memory_cache_touch();
    assert(!orb_memory_cache_reserve_worker(64)); /* owner ceiling, plenty of heap */
    orb_memory_cache_service();
    assert(first.data && !second.data);
    assert(orb_memory_cache_reserve_worker(64));
    orb_memory_release(ORB_MEMORY_GLASS, 64);
    assert(orb_memory_cache_trim(SIZE_MAX) == 128u * 1024u);
    assert(orb_memory_cache_used() == 0);
    assert(orb_memory_cache_trim(SIZE_MAX) == 0);
    orb_memory_get(ORB_MEMORY_SOUND, &sound_stats);
    assert(sound_stats.used == 344008u); /* Trimming cannot evict the palette. */
    orb_memory_free(sound);
    orb_memory_get(ORB_MEMORY_SOUND, &sound_stats);
    assert(sound_stats.used == 0 && sound_stats.rejections == 1);
    orb_memory_free(scene_base); orb_memory_free(nav);
    assert(s_failed == 0);
    puts("policy: cross-cache LRU, pinned refusal, stale victim, worker handoff, balanced ownership passed");
    return 0;
}

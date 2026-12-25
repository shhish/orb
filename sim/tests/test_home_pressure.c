/* Exercise the device admission floor, including the observed Home resident. */
#include "orb_memory.h"
#include "esp_heap_caps.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static size_t s_available, s_home, s_cached;
static bool s_pinned;
static unsigned s_evictions;
void *heap_caps_malloc(size_t bytes, unsigned caps) { (void)caps; return malloc(bytes); }
void heap_caps_free(void *pointer) { free(pointer); }
size_t heap_caps_get_free_size(unsigned caps) { assert(caps == MALLOC_CAP_SPIRAM); return s_available; }
static uint64_t oldest(void *context) { (void)context; return s_pinned || !s_home ? UINT64_MAX : 1; }
static bool evict(void *context)
{
    (void)context;
    assert(!s_pinned && s_home);
    s_available += s_home; s_home = 0; s_evictions++;
    orb_memory_release(ORB_MEMORY_RASTER, s_cached); s_cached = 0;
    orb_memory_observe(ORB_MEMORY_HOME_RETAINED, 0);
    return true;
}
int main(void)
{
    s_home = 160 * 1024; s_available = orb_memory_cache_margin();
    orb_memory_cache_register(ORB_MEMORY_HOME_RETAINED, oldest, evict, NULL);
    orb_memory_observe(ORB_MEMORY_HOME_RETAINED, s_home);
    assert(!orb_memory_cache_used()); /* Resident backing is already charged. */
    s_pinned = true;
    assert(!orb_memory_cache_admit(ORB_MEMORY_RASTER, 64)); assert(!s_evictions);
    s_pinned = false;
    assert(orb_memory_cache_admit(ORB_MEMORY_RASTER, 64)); assert(s_evictions == 1 && !s_home);
    assert(orb_memory_cache_used() == 64);
    orb_memory_release(ORB_MEMORY_RASTER, 64);
    s_home = 160 * 1024;
    orb_memory_observe(ORB_MEMORY_HOME_RETAINED, s_home);
    assert(orb_memory_cache_trim(1) == 160 * 1024);
    assert(s_evictions == 2 && !orb_memory_cache_used());
    orb_memory_stats_t home; orb_memory_get(ORB_MEMORY_HOME_RETAINED, &home);
    assert(!home.used && home.peak == 160 * 1024 && !home.budget);
    s_home = 200; s_cached = 100;
    assert(orb_memory_cache_admit(ORB_MEMORY_RASTER, s_cached));
    orb_memory_observe_home(s_home, s_cached);
    assert(orb_memory_cache_trim(200) == 200); /* Never credit the raster subset twice. */
    puts("Home pressure: pinned refusal, evict-before-refuse, trim and non-additive accounting passed");
    return 0;
}

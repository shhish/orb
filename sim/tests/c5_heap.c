/* A finite payload heap for the real host UI. Fonts/SDL/host-only controller
 * mallocs are excluded. NAV/GAMES are charged by explicit device-envelope
 * proxies in the test. Both policies see precisely the same heap model. */
#include "c5_heap.h"
#include "orb_memory.h"
#include "esp_heap_caps.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdlib.h>

#define lv_malloc_core c5_unbounded_malloc
#define lv_free_core c5_unbounded_free
#define lv_realloc_core c5_unbounded_realloc
#include "../emu_memory.c"
#undef lv_malloc_core
#undef lv_free_core
#undef lv_realloc_core

static size_t s_limit = 16u * 1024u * 1024u, s_low = SIZE_MAX;
static size_t s_extra;
static unsigned s_failures;

size_t c5_heap_free(void)
{
    size_t lvgl = atomic_load_explicit(&s_live, memory_order_relaxed);
    orb_memory_observe(ORB_MEMORY_LVGL, lvgl);
    size_t used = lvgl + s_extra;
    return used < s_limit ? s_limit - used : 0;
}
static void sample(void)
{
    size_t available = c5_heap_free();
    if (available < s_low) s_low = available;
}
void c5_heap_limit(size_t bytes) { s_limit = bytes; s_low = SIZE_MAX; sample(); }
size_t c5_heap_low(void) { return s_low; }
unsigned c5_heap_failures(void) { return s_failures; }
void *lv_malloc_core(size_t bytes)
{
    if (bytes > c5_heap_free()) { s_failures++; return NULL; }
    void *p = c5_unbounded_malloc(bytes);
    sample();
    return p;
}
void lv_free_core(void *p) { c5_unbounded_free(p); sample(); }
void *lv_realloc_core(void *p, size_t bytes)
{
    size_t old = allocation_size(p);
    if (bytes > old && bytes - old > c5_heap_free()) { s_failures++; return NULL; }
    void *result = c5_unbounded_realloc(p, bytes);
    sample();
    return result;
}
void *c5_raw_alloc(size_t bytes)
{
    if (bytes > c5_heap_free()) { s_failures++; return NULL; }
    allocation_t *p = malloc(sizeof(*p) + bytes);
    assert(p);
    p->bytes = bytes;
    s_extra += bytes;
    sample();
    return p + 1;
}
void c5_raw_free(void *p)
{
    if (!p) return;
    allocation_t *a = (allocation_t *)p - 1;
    assert(s_extra >= a->bytes);
    s_extra -= a->bytes;
    free(a);
    sample();
}
void *c5_raster_alloc(size_t bytes, lv_color_format_t format)
{ (void)format; return c5_raw_alloc(bytes); }
void *heap_caps_malloc(size_t bytes, unsigned caps)
{
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    return c5_raw_alloc(bytes);
}
void heap_caps_free(void *p) { c5_raw_free(p); }
size_t heap_caps_get_free_size(unsigned caps)
{ assert(caps == MALLOC_CAP_SPIRAM); return c5_heap_free(); }
int64_t esp_timer_get_time(void)
{
    /* Deterministic preparation budget independent of host scheduling. */
    static int64_t time;
    return time += 40;
}
#ifdef C5_BASELINE
/* The baseline predates the safe draw-worker pressure handoff. */
void orb_memory_cache_service(void) {}
bool orb_memory_cache_reserve_worker(size_t bytes)
{ return orb_memory_reserve(ORB_MEMORY_GLASS, bytes); }
void orb_memory_cache_cancel_worker(void) {}
#endif

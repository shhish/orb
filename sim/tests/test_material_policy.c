/* Optional retained glass registers with global LRU alongside worker blur.
 * Hidden entries can disappear without deleting their semantic objects. */
#include "c5_heap.h"
#include "orb_memory.h"
#include "sim_display.h"
#include "src/core/lv_obj_material_private.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    lv_init();
    lv_display_t *display = sim_display_create(); assert(display);
    void *nav = orb_memory_alloc(ORB_MEMORY_NAV, 2u * 466u * 466u * 2u); assert(nav);
    c5_heap_limit(4u * 1024u * 1024u);
    lv_obj_t *a = lv_obj_create(lv_screen_active());
    lv_obj_t *b = lv_obj_create(lv_screen_active());
    lv_obj_t *c = lv_obj_create(lv_screen_active());
    lv_obj_set_size(a, 72, 72); lv_obj_set_size(b, 72, 72); lv_obj_set_size(c, 72, 72);
    lv_obj_set_pos(a, 100, 200); lv_obj_set_pos(b, 200, 200); lv_obj_set_pos(c, 300, 200);
    lv_obj_update_layout(lv_screen_active());
    assert(lv_obj_is_visible(a) && lv_obj_is_visible(b));
    assert(lv_obj_material_register(a, 72, 72, 4, c5_raw_alloc, c5_raw_free));
    assert(lv_obj_material_register(b, 72, 72, 4, c5_raw_alloc, c5_raw_free));
    assert(orb_memory_cache_trim(SIZE_MAX) == 0); /* visible materials pin */
    lv_obj_set_hidden(a, true);
    assert(orb_memory_cache_trim(1) > 0);
    assert(lv_obj_material_reclaim_bytes(a) == 0 && lv_obj_material_reclaim_bytes(b) > 0);
    assert(lv_obj_get_child_count(lv_screen_active()) == 3);
    lv_obj_set_hidden(b, true);
    size_t used = 4u * 1024u * 1024u - c5_heap_free();
    c5_heap_limit(used + orb_memory_cache_margin() + 32);
    /* This admission retires the final old material and its revision table;
     * the new table must be charged/allocated again before publication. */
    assert(lv_obj_material_register(c, 72, 72, 4, c5_raw_alloc, c5_raw_free));
    assert(lv_obj_material_reclaim_bytes(b) == 0 && lv_obj_material_reclaim_bytes(c) > 0);
    orb_memory_stats_t glass;
    orb_memory_get(ORB_MEMORY_GLASS, &glass);
    assert(glass.used == lv_obj_material_reclaim_bytes(c));
    assert(orb_memory_cache_trim(SIZE_MAX) == 0);
    lv_obj_material_unregister(c);
    assert(orb_memory_cache_used() == 0 && c5_heap_failures() == 0);
    lv_obj_delete(a); lv_obj_delete(b); lv_obj_delete(c);
    orb_memory_free(nav);
    lv_display_delete(display); lv_deinit();
    puts("material policy: shared owner, visible pin, hidden eviction, last-registry re-admission and semantic objects preserved");
    return 0;
}

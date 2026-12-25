/* ORB PATCH: read-only deletion closure, not a process-heap delta. Query only
 * between joined refreshes. Callback owners count their private allocations;
 * common LVGL storage is counted here once. Shared caches remain excluded. */
#include "lv_obj_private.h"
#include "lv_obj_style_private.h"
#include "lv_obj_raster_private.h"
#include "lv_obj_material_private.h"
#include "../misc/lv_event_private.h"
#include "../display/lv_display_private.h"
#include "../widgets/label/lv_label_private.h"
#include "../lvgl_public.h"

bool lv_event_reclaim_add(lv_event_t * e, size_t bytes)
{
    if(lv_event_get_code(e) != LV_EVENT_GET_RECLAIM_SIZE) return false;
    if(lv_event_get_current_target(e) == lv_event_get_target(e)) {
        lv_reclaim_t * query = lv_event_get_param(e);
        query->bytes += bytes;
    }
    return true;
}

void lv_event_reclaim_shared(lv_event_t * e, const void * key, size_t bytes)
{
    lv_reclaim_t * query = lv_event_get_param(e);
    for(unsigned i = 0; i < query->shared_count; i++) if(query->shared[i] == key) return;
    LV_ASSERT(query->shared_count < 128);
    if(query->shared_count == 128) return;
    query->shared[query->shared_count++] = key;
    query->bytes += bytes;
}

size_t lv_display_reclaim_callbacks(lv_event_t *e, lv_display_t *display, const void *context)
{
    size_t bytes = 0;
    if(display) for(unsigned i = 0; i < lv_display_get_event_count(display); i++) {
        lv_event_dsc_t *d = lv_display_get_event_dsc(display, i);
        if(lv_event_dsc_get_user_data(d) == context) bytes += lv_mem_get_size(d) + sizeof(void *);
    }
    if(bytes) {
        lv_array_t *array = &display->event_list.array;
        if(array->inner_alloc) lv_event_reclaim_shared(e, array->data,
            lv_mem_get_size(array->data) - array->size * sizeof(void *));
    }
    return bytes;
}

static void collect(lv_obj_t * obj, lv_reclaim_t * query)
{
    query->bytes += lv_mem_get_size(obj) + lv_mem_get_size(obj->styles);
    for(unsigned i = 0; i < obj->style_cnt; i++) {
        lv_obj_style_t * entry = &obj->styles[i];
        if(!entry->is_local && !entry->is_trans) continue;
        query->bytes += lv_mem_get_size(entry->style) + lv_mem_get_size(entry->style->values_and_props);
    }
    if(lv_obj_check_type(obj, &lv_label_class)) {
        lv_label_t * label = (lv_label_t *)obj;
        if(!label->static_txt) query->bytes += lv_mem_get_size(label->text);
    }
    if(obj->spec_attr) {
        lv_obj_spec_attr_t * attr = obj->spec_attr;
        query->bytes += lv_mem_get_size(attr) + lv_mem_get_size(attr->children);
        if(attr->event_list.array.inner_alloc) query->bytes += lv_mem_get_size(attr->event_list.array.data);
        for(unsigned i = 0; i < lv_obj_get_event_count(obj); i++)
            query->bytes += lv_mem_get_size(lv_obj_get_event_dsc(obj, i));
#if LV_DRAW_TRANSFORM_USE_MATRIX
        query->bytes += lv_mem_get_size(attr->matrix);
#endif
#if LV_USE_OBJ_NAME
        if(!attr->name_static) query->bytes += lv_mem_get_size(attr->name);
#endif
    }
    lv_obj_send_event(obj, LV_EVENT_GET_RECLAIM_SIZE, query);
    for(unsigned i = 0; i < lv_obj_get_child_count(obj); i++) collect(lv_obj_get_child(obj, i), query);
}

size_t lv_obj_reclaim_bytes(lv_obj_t * root)
{
    if(!root) return 0;
    lv_reclaim_t query = {.root = root};
    collect(root, &query);
    query.bytes += lv_obj_raster_reclaim_bytes(root) + lv_obj_material_reclaim_bytes(root);
    /* Removing the subtree also shrinks its parent's pointer array. */
    if(lv_obj_get_parent(root)) query.bytes += sizeof(lv_obj_t *);
    return query.bytes;
}

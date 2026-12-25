/* ORB PATCH: fixed storage, worker-safe counters, no user text or object names.
 * Stage times are inclusive wall time and overlap worker/native draw times.
 * Object totals combine native DRAW callbacks and SW task time (also inclusive).
 * The UI owner opens/closes frames after joining draws; workers only add data. */
#include "../../include/lvgl/core/lv_refr_profile.h"
#if defined(CONFIG_ORB_REFRESH_PROFILE) && CONFIG_ORB_REFRESH_PROFILE
#include "../lvgl_public.h"
#include "lv_obj_class_private.h"
#include "../draw/lv_draw_private.h"
#include <stdio.h>
#include <inttypes.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_attr.h"
#ifndef PROFILE_LOG
#define PROFILE_LOG(tag, line) ESP_LOGI(tag, "%s", line)
#endif
#else
#include <time.h>
#ifndef PROFILE_LOG
#define PROFILE_LOG(tag, line) printf("I %s %s\n", tag, line)
#endif
#endif
#ifdef ESP_PLATFORM
/* Match the renderer's worker counters: keep atomic updates in internal RAM. */
#define PROFILE_STORAGE DRAM_ATTR
#else
#define PROFILE_STORAGE
#endif
#define OBJECTS 128u
#define OWNERS 32u
#define SLOW_US 50000u
#define NO_OWNER 255u
typedef struct {
    lv_obj_t *obj; const char *class_name; uint32_t us; unsigned owner;
} object_t;
typedef struct {
    lv_obj_t *root; const char *owner, *request; int surface, request_surface;
    unsigned line, retired;
} owner_t;
typedef struct { uint32_t n, us, bytes; } counter_t;
static PROFILE_STORAGE struct {
    object_t objects[OBJECTS]; counter_t kinds[LV_REFR_PROF_COUNT];
    uint64_t started; uint32_t sequence, dropped, nested; bool active;
} s_frame;
static PROFILE_STORAGE owner_t s_owners[OWNERS];
static unsigned s_owner_dropped;
static int s_surface = -1;
void lv_refr_profile_surface(int surface) { s_surface = surface; }
uint64_t lv_refr_profile_now(void)
{
#ifdef ORB_REFR_PROFILE_CLOCK
    return ORB_REFR_PROFILE_CLOCK();
#elif defined(ESP_PLATFORM)
    return esp_timer_get_time();
#else
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000u + now.tv_nsec / 1000u;
#endif
}
uint64_t lv_refr_profile_start(void)
{
    return __atomic_load_n(&s_frame.active, __ATOMIC_RELAXED) ? lv_refr_profile_now() : 0;
}
static unsigned owner_of(lv_obj_t *obj)
{
    for(lv_obj_t *p = obj; p; p = lv_obj_get_parent(p))
        for(unsigned i = 0; i < OWNERS; i++) if(s_owners[i].root == p) return i;
    return NO_OWNER;
}
void lv_refr_profile_tag(lv_obj_t *root, const char *owner, int surface)
{
    if(!root) return;
    for(unsigned i = 0; i < OWNERS; i++) if(s_owners[i].root == root) {
        s_owners[i].owner = owner; s_owners[i].surface = surface; return;
    }
    for(unsigned i = 0; i < OWNERS; i++) if(!s_owners[i].root &&
        (!s_frame.active || s_owners[i].retired != s_frame.sequence)) {
        s_owners[i] = (owner_t){.root = root, .owner = owner, .surface = surface, .request_surface = -1}; return;
    }
    s_owner_dropped++;
}
void lv_refr_profile_untag(lv_obj_t *root)
{
    for(unsigned i = 0; i < OWNERS; i++) if(s_owners[i].root == root) {
        s_owners[i].root = NULL; s_owners[i].retired = s_frame.sequence;
    }
}
static void object_add(lv_obj_t *obj, uint32_t us)
{
    if(!obj || !us) return;
    unsigned slot = ((uintptr_t)obj >> 3) & (OBJECTS - 1);
    for(unsigned n = 0; n < OBJECTS; n++, slot = (slot + 1) & (OBJECTS - 1)) {
        object_t *o = &s_frame.objects[slot];
        lv_obj_t *key = __atomic_load_n(&o->obj, __ATOMIC_RELAXED);
        if(key == obj) { __atomic_fetch_add(&o->us, us, __ATOMIC_RELAXED); return; }
        if(!key && __atomic_compare_exchange_n(&o->obj, &key, obj, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            const lv_obj_class_t *cls = lv_obj_get_class(obj);
            o->class_name = cls && cls->name ? cls->name : "other";
            o->owner = owner_of(obj);
            __atomic_fetch_add(&o->us, us, __ATOMIC_RELAXED); return;
        }
        /* Another worker may have installed this same object. */
        if(key == obj) { __atomic_fetch_add(&o->us, us, __ATOMIC_RELAXED); return; }
    }
    __atomic_fetch_add(&s_frame.dropped, 1, __ATOMIC_RELAXED);
}
void lv_refr_profile_record(lv_refr_profile_kind_t kind, lv_obj_t *obj, uint64_t started, uint32_t bytes)
{
    if(!started || (unsigned)kind >= LV_REFR_PROF_COUNT) return;
    uint32_t us = (uint32_t)(lv_refr_profile_now() - started);
    counter_t *c = &s_frame.kinds[kind];
    __atomic_fetch_add(&c->n, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&c->us, us, __ATOMIC_RELAXED);
    __atomic_fetch_add(&c->bytes, bytes, __ATOMIC_RELAXED);
    if(kind == LV_REFR_PROF_MASK_PREPARE) __atomic_fetch_add(&s_frame.kinds[LV_REFR_PROF_MASK_BUILD].us, us, __ATOMIC_RELAXED);
    if(kind == LV_REFR_PROF_SYNC_DRAW) object_add(obj, us);
}
void lv_refr_profile_hit(lv_refr_profile_kind_t kind, lv_obj_t *obj)
{
    (void)obj;
    if((unsigned)kind < LV_REFR_PROF_COUNT && __atomic_load_n(&s_frame.active, __ATOMIC_RELAXED))
        __atomic_fetch_add(&s_frame.kinds[kind].n, 1, __ATOMIC_RELAXED);
}
void lv_refr_profile_scope_end(lv_refr_profile_scope_t *s) { lv_refr_profile_record(s->kind, s->obj, s->started, 0); }
void lv_refr_profile_draw_event(lv_obj_t *obj, uint64_t started)
{ lv_refr_profile_record(LV_REFR_PROF_SYNC_DRAW, obj, started, 0); }
void lv_refr_profile_task(const lv_draw_task_t *task, uint64_t started)
{
    if(!started) return;
    lv_refr_profile_kind_t kind = LV_REFR_PROF_OTHER;
    switch(task->type) {
        case LV_DRAW_TASK_TYPE_LABEL: case LV_DRAW_TASK_TYPE_LETTER: kind = LV_REFR_PROF_LABEL; break;
        case LV_DRAW_TASK_TYPE_IMAGE: kind = LV_REFR_PROF_IMAGE; break;
        case LV_DRAW_TASK_TYPE_LAYER: kind = LV_REFR_PROF_LAYER_DRAW; break;
        case LV_DRAW_TASK_TYPE_BLUR: kind = LV_REFR_PROF_GLASS_DRAW; break;
        default: break;
    }
    const lv_draw_dsc_base_t *base = task->draw_dsc;
    lv_obj_t *obj = base ? base->obj : NULL;
    uint32_t us = (uint32_t)(lv_refr_profile_now() - started);
    counter_t *c = &s_frame.kinds[kind];
    __atomic_fetch_add(&c->n, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&c->us, us, __ATOMIC_RELAXED);
    object_add(obj, us);
}
bool lv_refr_profile_begin(lv_display_t *display)
{
    (void)display;
    if(s_frame.active) { s_frame.nested++; return false; }
    uint64_t started = lv_refr_profile_now();
    lv_draw_wait_for_finish();
    uint32_t waited = (uint32_t)(lv_refr_profile_now() - started);
    unsigned next = s_frame.sequence + 1;
    lv_memzero(&s_frame, sizeof(s_frame)); s_frame.sequence = next;
    s_frame.started = started;
    s_frame.kinds[LV_REFR_PROF_WAIT] = (counter_t){.n = 1, .us = waited};
    __atomic_store_n(&s_frame.active, true, __ATOMIC_RELAXED); return true;
}
void lv_refr_profile_end(bool owned)
{
    if(!owned) return;
    uint64_t wait_started = lv_refr_profile_now();
    lv_draw_wait_for_finish();
    lv_refr_profile_record(LV_REFR_PROF_WAIT, NULL, wait_started, 0);
    __atomic_store_n(&s_frame.active, false, __ATOMIC_RELAXED);
    uint64_t elapsed = lv_refr_profile_now() - s_frame.started;
    if(elapsed <= SLOW_US) return;
    char line[1536];
    size_t at = snprintf(line, sizeof(line), "seq=%u surface=%d total_us=%" PRIu64 " nested=%u object_drops=%u tag_drops=%u",
        (unsigned)s_frame.sequence, s_surface, elapsed, (unsigned)s_frame.nested, (unsigned)s_frame.dropped, (unsigned)s_owner_dropped);
    static const char *const names[LV_REFR_PROF_COUNT] = {"glass_draw", "glass_build", "mask_prepare", "mask_build", "mask_fallback",
        "round_prepare", "raster_prepare", "text", "image", "layer_draw", "layer_alloc", "other_draw", "sync_draw", "layout", "wait"};
    for(unsigned i = 0; i < LV_REFR_PROF_COUNT && at < sizeof(line); i++)
        at += snprintf(line + at, sizeof(line) - at, " %s_n=%u %s_us=%u", names[i], (unsigned)s_frame.kinds[i].n, names[i], (unsigned)s_frame.kinds[i].us);
    if(at < sizeof(line)) at += snprintf(line + at, sizeof(line) - at, " layer_bytes=%u", (unsigned)s_frame.kinds[LV_REFR_PROF_LAYER_ALLOC].bytes);
    for(unsigned top = 0; top < 5 && at < sizeof(line); top++) {
        object_t *best = NULL;
        for(unsigned i = 0; i < OBJECTS; i++) if(s_frame.objects[i].us && (!best || s_frame.objects[i].us > best->us)) best = &s_frame.objects[i];
        if(!best) break;
        owner_t *owner = best->owner < OWNERS ? &s_owners[best->owner] : NULL;
        at += snprintf(line + at, sizeof(line) - at, " top%u=%s/%s:%d/%u", top + 1,
            best->class_name, owner ? owner->owner : "lvgl", owner ? owner->surface : -1, (unsigned)best->us);
        best->us = 0;
    }
    line[sizeof(line) - 1] = 0; PROFILE_LOG("refr_prof", line);
}
void lv_refr_profile_request(lv_obj_t *root, int surface, const char *caller, unsigned line)
{
    unsigned i = owner_of(root);
    if(i == NO_OWNER) { lv_refr_profile_tag(root, "shell", surface); i = owner_of(root); }
    if(i < OWNERS && s_owners[i].root == root && s_owners[i].owner && !strcmp(s_owners[i].owner, "shell")) s_owners[i].surface = surface;
    if(i < OWNERS && !strcmp(s_owners[i].owner, "shell")) s_surface = surface;
    if(i < OWNERS) { s_owners[i].request = caller; s_owners[i].line = line; s_owners[i].request_surface = surface; }
}
static void structural(const char *phase, lv_obj_t *root, int surface, const char *caller, unsigned line, uint64_t us)
{
    unsigned i = owner_of(root); owner_t *o = i < OWNERS ? &s_owners[i] : NULL;
    char text[320];
    snprintf(text, sizeof(text), "phase=%s owner=%s:%d surface=%d request=%s:%u request_surface=%d execute=%s:%u total_us=%" PRIu64,
        phase, o ? o->owner : "lvgl", o ? o->surface : -1, surface, o && o->request ? o->request : "unrequested", o ? (unsigned)o->line : 0u,
        o ? o->request_surface : -1, caller, line, us);
    PROFILE_LOG("render_prof", text);
}
void lv_refr_profile_page(lv_obj_t *root, int surface, const char *caller, unsigned line)
{ structural("page_replace", root, surface, caller, line, 0); }
void lv_refr_profile_render_end(lv_refr_profile_render_t *scope)
{ structural("render_now", scope->root, scope->surface, scope->caller, scope->line, lv_refr_profile_now() - scope->started); }
void lv_refr_profile_note(const char *owner, int surface, const char *reason, unsigned flags, unsigned old, unsigned next)
{
    char text[256]; snprintf(text, sizeof(text), "owner=%s surface=%d reason=%s flags=%u old=%u new=%u", owner, surface, reason, flags, old, next);
    PROFILE_LOG("render_prof", text);
}
#endif

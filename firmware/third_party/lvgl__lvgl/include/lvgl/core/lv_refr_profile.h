/* ORB PATCH: allocation-free, opt-in attribution of slow display refreshes. */
#ifndef LV_REFR_PROFILE_H
#define LV_REFR_PROFILE_H
/* Config first: its custom SIMD include needs lv_types.h to complete afterwards. */
#include "../config/lv_conf_internal.h"
#include "../lv_types.h"
#include <stdint.h>
#include <stdbool.h>
typedef enum {
    LV_REFR_PROF_GLASS_DRAW, LV_REFR_PROF_GLASS_BUILD, LV_REFR_PROF_MASK_PREPARE,
    LV_REFR_PROF_MASK_BUILD, LV_REFR_PROF_MASK_FALLBACK, LV_REFR_PROF_ROUND,
    LV_REFR_PROF_RASTER, LV_REFR_PROF_LABEL, LV_REFR_PROF_IMAGE,
    LV_REFR_PROF_LAYER_DRAW, LV_REFR_PROF_LAYER_ALLOC, LV_REFR_PROF_OTHER,
    LV_REFR_PROF_SYNC_DRAW, LV_REFR_PROF_LAYOUT, LV_REFR_PROF_WAIT, LV_REFR_PROF_COUNT
} lv_refr_profile_kind_t;
typedef struct { uint64_t started; lv_obj_t *obj; lv_refr_profile_kind_t kind; } lv_refr_profile_scope_t;
typedef struct {
    uint64_t started; lv_obj_t *root; const char *caller; unsigned line; int surface;
} lv_refr_profile_render_t;
#if defined(CONFIG_ORB_REFRESH_PROFILE) && CONFIG_ORB_REFRESH_PROFILE
uint64_t lv_refr_profile_now(void);
uint64_t lv_refr_profile_start(void);
bool lv_refr_profile_begin(lv_display_t *display);
void lv_refr_profile_end(bool owned);
void lv_refr_profile_record(lv_refr_profile_kind_t kind, lv_obj_t *obj, uint64_t started, uint32_t bytes);
void lv_refr_profile_hit(lv_refr_profile_kind_t kind, lv_obj_t *obj);
void lv_refr_profile_task(const lv_draw_task_t *task, uint64_t started);
void lv_refr_profile_draw_event(lv_obj_t *obj, uint64_t started);
void lv_refr_profile_tag(lv_obj_t *root, const char *owner, int surface);
void lv_refr_profile_untag(lv_obj_t *root);
void lv_refr_profile_surface(int surface);
void lv_refr_profile_request(lv_obj_t *root, int surface, const char *caller, unsigned line);
void lv_refr_profile_page(lv_obj_t *root, int surface, const char *caller, unsigned line);
void lv_refr_profile_note(const char *owner, int surface, const char *reason, unsigned flags, unsigned old, unsigned next);
void lv_refr_profile_render_end(lv_refr_profile_render_t *scope);
void lv_refr_profile_scope_end(lv_refr_profile_scope_t *scope);
#else
static inline uint64_t lv_refr_profile_start(void) { return 0; }
static inline bool lv_refr_profile_begin(lv_display_t *d) { (void)d; return false; }
static inline void lv_refr_profile_end(bool owned) { (void)owned; }
static inline void lv_refr_profile_record(lv_refr_profile_kind_t k, lv_obj_t *o, uint64_t s, uint32_t b)
{ (void)k; (void)o; (void)s; (void)b; }
static inline void lv_refr_profile_hit(lv_refr_profile_kind_t k, lv_obj_t *o) { (void)k; (void)o; }
static inline void lv_refr_profile_task(const lv_draw_task_t *t, uint64_t s) { (void)t; (void)s; }
static inline void lv_refr_profile_draw_event(lv_obj_t *o, uint64_t s) { (void)o; (void)s; }
static inline void lv_refr_profile_tag(lv_obj_t *r, const char *o, int s) { (void)r; (void)o; (void)s; }
static inline void lv_refr_profile_untag(lv_obj_t *r) { (void)r; }
static inline void lv_refr_profile_surface(int s) { (void)s; }
static inline void lv_refr_profile_request(lv_obj_t *r, int s, const char *c, unsigned l)
{ (void)r; (void)s; (void)c; (void)l; }
static inline void lv_refr_profile_page(lv_obj_t *r, int s, const char *c, unsigned l)
{ (void)r; (void)s; (void)c; (void)l; }
static inline void lv_refr_profile_note(const char *o, int s, const char *r, unsigned f, unsigned a, unsigned b)
{ (void)o; (void)s; (void)r; (void)f; (void)a; (void)b; }
#endif
#define LV_REFR_PROF_JOIN_(a,b) a##b
#define LV_REFR_PROF_JOIN(a,b) LV_REFR_PROF_JOIN_(a,b)
#if defined(CONFIG_ORB_REFRESH_PROFILE) && CONFIG_ORB_REFRESH_PROFILE
#define LV_REFR_PROFILE_SCOPE_FROM(kind_, obj_, started_) \
    lv_refr_profile_scope_t LV_REFR_PROF_JOIN(refr_scope_,__LINE__) \
    __attribute__((cleanup(lv_refr_profile_scope_end))) = {(started_), (obj_), (kind_)}
#define LV_REFR_PROFILE_SCOPE(kind_, obj_) LV_REFR_PROFILE_SCOPE_FROM(kind_, obj_, lv_refr_profile_start())
#define LV_REFR_PROFILE_RENDER(root_, surface_, caller_, line_) \
    lv_refr_profile_render_t LV_REFR_PROF_JOIN(render_scope_,__LINE__) \
    __attribute__((cleanup(lv_refr_profile_render_end))) = {lv_refr_profile_now(), (root_), (caller_), (line_), (surface_)}
#else
#define LV_REFR_PROFILE_SCOPE_FROM(kind_, obj_, started_) (void)(started_)
#define LV_REFR_PROFILE_SCOPE(kind_, obj_)
#define LV_REFR_PROFILE_RENDER(root_, surface_, caller_, line_)
#endif
#endif

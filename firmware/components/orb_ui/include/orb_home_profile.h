#pragma once
#include "lvgl.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

/* Exclusive buckets partition the entire host attach, including transient
 * geometry objects. Inclusive view/row totals help locate nested cold paths. */
typedef enum {
    ORB_HOME_PROF_OTHER, ORB_HOME_PROF_VIEW, ORB_HOME_PROF_SCENE,
    ORB_HOME_PROF_HEADER, ORB_HOME_PROF_LIST, ORB_HOME_PROF_GEOMETRY,
    ORB_HOME_PROF_ROW, ORB_HOME_PROF_TEXT, ORB_HOME_PROF_DISC,
    ORB_HOME_PROF_FINISH, ORB_HOME_PROF_LAYOUT, ORB_HOME_PROF_GLASS,
    ORB_HOME_PROF_SOURCE, ORB_HOME_PROF_COUNT
} orb_home_profile_stage_t;

#if defined(CONFIG_ORB_HOME_PROFILE) && CONFIG_ORB_HOME_PROFILE

typedef struct {
    uint64_t total_us, exclusive[ORB_HOME_PROF_COUNT], inclusive[ORB_HOME_PROF_COUNT];
    unsigned rows, objects;
    int64_t psram_delta_bytes;
    bool psram_sampled, retained;
} orb_home_profile_report_t;
typedef struct orb_home_profile_attach {
    orb_home_profile_report_t report;
    struct orb_home_profile_attach *previous;
    lv_obj_t *screen;
    uint64_t started, changed;
    size_t psram_before;
    orb_home_profile_stage_t stage;
} orb_home_profile_attach_t;
typedef struct {
    orb_home_profile_attach_t *attach;
    uint64_t started;
    orb_home_profile_stage_t previous, stage;
} orb_home_profile_scope_t;

void orb_home_profile_begin(orb_home_profile_attach_t *attach, lv_obj_t *page);
void orb_home_profile_end(orb_home_profile_attach_t *attach);
orb_home_profile_scope_t orb_home_profile_enter(orb_home_profile_stage_t stage);
void orb_home_profile_leave(orb_home_profile_scope_t *scope);
void orb_home_profile_row_built(void);
void orb_home_profile_layout(lv_obj_t *object);
const orb_home_profile_report_t *orb_home_profile_last(void);

#define ORB_HOME_PROF_JOIN_(a, b) a##b
#define ORB_HOME_PROF_JOIN(a, b) ORB_HOME_PROF_JOIN_(a, b)
#define ORB_HOME_PROFILE_ATTACH(page) \
    orb_home_profile_attach_t orb_home_attach_profile __attribute__((cleanup(orb_home_profile_end))); \
    orb_home_profile_begin(&orb_home_attach_profile, page)
#define ORB_HOME_PROFILE_STAGE(stage) \
    orb_home_profile_scope_t ORB_HOME_PROF_JOIN(orb_home_stage_, __LINE__) \
        __attribute__((cleanup(orb_home_profile_leave))) = orb_home_profile_enter(stage)
#else
#define ORB_HOME_PROFILE_ATTACH(page) ((void)0)
#define ORB_HOME_PROFILE_STAGE(stage) ((void)0)
#define orb_home_profile_row_built() ((void)0)
#define orb_home_profile_layout lv_obj_update_layout
#endif

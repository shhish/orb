#pragma once
#include "stack_screen.h"
#include "orb_build.h"
#include "orb_kit.h"
#include "orb_notification_history.h"

enum {
    ACT_PAGE_NEXT = 103, ACT_CARD = 160, ACT_HOME_OFF = 384, ACT_TIME = 480,
    ACT_STACK_SCENES = 489, ACT_MEDIA_PREVIOUS = 580, ACT_MEDIA_TOGGLE, ACT_MEDIA_NEXT,
};

typedef struct { uint32_t wait_started, sync_started; bool waiting, syncing; } stack_context_t;

typedef struct {
    orb_stack_source_t source;
    orb_build_plan_t plan;
    bool building, build_projected;
    orb_stack_read_t build_projection;
    uint64_t build_model_revision, build_home_revision;
    orb_time_snapshot_t build_time;
    char build_clock[16], build_date[32], build_card[ORB_MODEL_CARD_ID_MAX + 1], build_notice[96];
    lv_obj_t *container;
    orb_screen_instance_t *instance;
    /* These read views exist only during composition or an explicit refresh.
     * The source callback always borrows this workspace's current COW generation. */
    const orb_model_snapshot_t *model;
    const orb_home_snapshot_t *home;
    orb_time_snapshot_t time;
    struct { const char *clock_time, *clock_date; } status;
    const char *notice, *card;
    unsigned page_index;
    int clock_hour;
    lv_obj_t *page, *heading, *list, *time_value, *time_status;
    lv_obj_t *stack_neighbors[2], *stack_hero, *stack_detail;
    orb_stack_entry_t entries[ORB_STACK_MAX];
    unsigned entry_count;
    uint64_t entries_key;
    lv_obj_t *card_title, *card_body, *media_controls[3], *home_off, *home_scenes;
    bool home_room, rebuild, stack_surface, compact_time, waiting, syncing;
    uint32_t wait_started, sync_started;
    lv_obj_t *sync_caption;
} stack_state_t;


bool orb_stack_data_stack_date_known(const stack_state_t *w);
unsigned orb_stack_data_stack_entries(const stack_state_t *w, orb_stack_entry_t *entries);
unsigned orb_stack_data_stack_count(const stack_state_t *w);
orb_stack_entry_t orb_stack_data_stack_selected(const stack_state_t *w);
const orb_card_t *orb_stack_data_selected_card(stack_state_t *w);
const orb_session_t *orb_stack_data_card_session(stack_state_t *w, const orb_card_t *card);
bool orb_stack_data_home_light_on(const orb_home_accessory_t *a);
const orb_home_room_t *orb_stack_data_home_lit_room(const stack_state_t *w);
unsigned orb_stack_data_home_lit_room_count(const stack_state_t *w);
bool orb_stack_data_home_in_scope(const orb_home_room_t *room, const orb_home_accessory_t *a);
bool orb_stack_data_home_ready(const stack_state_t *w);
void orb_stack_data_time_stack_caption(const stack_state_t *w, char *value, size_t capacity,
                                char *detail, size_t detail_capacity);

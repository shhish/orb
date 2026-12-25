#pragma once
#include "orb_round_source.h"

/* A half-pixel center keeps odd/even row sizes symmetric about the panel. */
#define ROUND_CENTERS (ORB_SCREEN_D * 2 + 1)
#define ROUND_CHORD_STEP 4
#define ROUND_CHORD_BUCKETS (ORB_SCREEN_R / ROUND_CHORD_STEP + 2)

typedef struct round_shape {
    struct round_shape *next;
    int32_t width, height;
    bool used;
    uint16_t scale[ROUND_CENTERS];
    uint8_t opa[ROUND_CENTERS];
    uint16_t chord[ROUND_CHORD_BUCKETS];
} round_shape_t;

typedef struct round_chord_row round_chord_row_t;

typedef struct round_scroll_guard {
    struct round_scroll_guard *previous;
    bool deleted;
} round_scroll_guard_t;

typedef struct {
    orb_round_list_config_t config;
    round_shape_t *shapes;
    round_scroll_guard_t *scroll_guard;
    lv_timer_t *prepare_timer;
    lv_obj_t *obj;
    unsigned prepare_next;
    bool updating;
    bool scroll_owned;
    bool user_scroll;
    int32_t scroll_y;
    int scroll_direction;
    round_chord_row_t *rows;
    uint32_t source_builds, lookahead_builds;
    bool scrolling_update;
    bool preparing;
    bool cache_prepare;
    bool lookahead; /* Idle lookahead slices; any restart reruns the full update. */
    bool admitting; /* Retained presentation owns sliced source recovery. */
    size_t row_bytes; /* Largest retained row source seen: the admission estimate. */
} round_list_t;

void orb_round_list_reclaim_event(lv_event_t *);
unsigned orb_round_list_dot_refs(lv_obj_t *, const lv_draw_buf_t *);
void round_list_event(lv_event_t *);
void round_list_prepare_restart(round_list_t *);
/* Joined UI-owner cache retirement; preserves logical rows and configuration. */
void round_list_sources_clear(round_list_t *);

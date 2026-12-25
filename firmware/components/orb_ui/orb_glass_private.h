#pragma once
#include "orb_glass_fused.h"
#include "orb_glass_masks.h"
#include "orb_delight_motion.h"
typedef struct {
    lv_obj_t *obj;
    orb_glass_kind_t kind;
    lv_color_t tint;
    int32_t w, h;                 /* at rest */
    float swell;                  /* 0 at rest, 1 fully pressed */
    float amount, target, start_amount;
    orb_delight_spring_t material;
    lv_obj_t *material_owner;     /* parent that holds the material clock */
    lv_opa_t rest_opa, rest_text_opa, tint_opa;
    bool material_started, material_reduced, kit_press;
    unsigned mask_failed, prepared_steps;
    bool visible, admission;
    uint8_t *backdrop;
    size_t backdrop_capacity;
    lv_area_t backdrop_area;
    bool backdrop_ready;
#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
    orb_glass_fused_t fused;
    bool fused_attempted, fused_ready, fused_drawn;
#endif
    orb_glass_masks_t *mask;
} glass_t;

bool orb_glass_reclaim(lv_event_t *, glass_t *, glass_t *const *, unsigned, lv_timer_t *);

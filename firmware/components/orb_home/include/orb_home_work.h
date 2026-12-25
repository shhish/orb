#pragma once
#include "lvgl.h"

/* UI-owner-only nested admission scope. The outer callback owns the deadline;
 * deterministic work units also bound hosts whose CPU is much faster. One
 * bookkeeping unit does not block the first indivisible preparation step. */
void orb_home_work_begin(void);
void orb_home_work_end(void);
bool orb_home_work_more(unsigned reserve_us, unsigned units);
void orb_home_work_charge(unsigned units);

/* One missing composed row or raster; caller owns the elapsed/work scope. */
bool orb_home_sources_step(lv_obj_t *root);

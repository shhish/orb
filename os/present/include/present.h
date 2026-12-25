#pragma once

/* Gets a gfx frame onto the panel: changed bands only, drawn on both cores. */

#include <stdbool.h>

#include "gfx.h"

typedef struct {
    uint32_t bands;     /* bands that changed */
    uint32_t bytes;
    uint32_t render_us; /* summed over both workers */
    uint32_t te_wait_us;
    uint32_t refresh;   /* which panel refresh it started on; 0 if unsent */
    uint32_t total_us;  /* from present() to the last pixel on the wire */
} present_stats_t;

void present_init(void);
/* Starts showing f and returns once the previous frame is drawn. f must stay
 * untouched until the next call returns. */
void present_frame(const gfx_frame_t *f, present_stats_t *stats);
/* Forget what the panel holds, so the next frame is sent whole. */
void present_invalidate(void);
void present_brightness(int pct);
/* The panel's own sleep: far less power than a black picture. Waking takes
 * about 120 ms and needs the next frame sent whole (it is). */
/* True once the panel has made the change. */
bool present_power(bool on);
/* The panel's refresh period, measured from its tearing-effect line. */
float present_period(void);

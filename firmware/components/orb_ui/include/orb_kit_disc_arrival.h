#pragma once

#include "orb_kit_effects.h"

/* Flat, centred identity disc with one raster glyph. Keeps the logical hit
 * rectangle while drawing the spring geometrically, without a group layer.
 * Other shapes retain the ordinary Pop renderer. */
void orb_kit_disc_arrival(lv_obj_t *disc);

#pragma once

/* Renderer workloads, shared by the Mac harness and the board bench. */

#include "gfx.h"

typedef enum { SCENE_FACE, SCENE_LIST, SCENE_GLASS, SCENE_COUNT } scene_t;

/* t: seconds; scroll: list offset in pixels. */
void scene_draw(gfx_frame_t *f, scene_t scene, float t, float scroll);
const char *scene_name(scene_t scene);

#pragma once

/*
 * The USB development link: screenshots of the frame being shown, injected
 * touch, and app commands, as text lines on the console. Driven by os/orb.
 *
 *   shot                      the current frame, base64 between @@SHOT lines
 *   tap X Y                   a 60 ms touch
 *   swipe X0 Y0 X1 Y1 [MS]    a moving touch (default 200 ms)
 *   anything else             handed to the app
 */

#include <stdbool.h>
#include <stdint.h>

#include "gfx.h"

typedef void (*devlink_command_t)(const char *line);

void devlink_start(devlink_command_t app_command);

/* Injected touch, if one is running: true while down. */
bool devlink_touch(int *x, int *y);

/* True while a screenshot is being sent: keep other printing quiet. */
bool devlink_shooting(void);

/* Call once per frame from the task that owns f: serves a pending shot. */
void devlink_poll(const gfx_frame_t *f);

/*
 * The same tools over Wi-Fi, for the hub link. A command line as if typed on
 * USB; and a whole-panel screenshot, RGB565 little-endian in PSRAM
 * (DEVLINK_SHOT_BYTES), taken on the next frame. devlink_shot_take returns it
 * once ready (the caller frees it), NULL until then.
 */
#define DEVLINK_SHOT_BYTES (GFX_SIZE * GFX_SIZE * 2)
void devlink_command(const char *line);
void devlink_shot_request(void);
uint8_t *devlink_shot_take(void);

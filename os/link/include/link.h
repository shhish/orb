#pragma once

/*
 * The connection to the Orb hub on the Mac (docs/protocol.md, v1.1), using
 * the pairing the previous build stored in NVS: a pinned-TLS WebSocket that
 * keeps world_t up to date and sends the owner's answers to cards.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "world.h"

typedef struct {
    int battery_pct, battery_mv;
    bool charging, usb;
    bool dimmed, dark;
} link_power_t;

/* Starts once the network is up. ESP_ERR_NOT_FOUND if never paired. */
esp_err_t link_start(void);
/* Copies the latest world; true if it changed since the last call. */
bool link_world(world_t *out);
/* The owner's answer to the pending card. */
void link_answer(const char *card_id, const char *option_id);
/* The owner switched a Home light on or off. */
void link_switch(const char *light_id, bool on);
/* The current room: its lights to a level (0 off, -1 on as they were), a scene, a room picked by
 * hand, and a carry (picked up, then set down) for the hub to place. */
void link_room_level(int level);
void link_scene(const char *scene_id);
void link_light_level(const char *light_id, int level);
void link_room_pick(const char *room_id);
void link_room_moved(unsigned carried_ms);
void link_set_power(const link_power_t *power);
/* Now Playing: "playpause", "next", "previous", or "volume" with a value. */
void link_music(const char *action, int value);
/* Voice: start, feed 16 kHz mono while listening, then stop, review, send.
 * A NULL feed ends the recording. Text goes to an agent only from send. */
void link_voice_start(const char *target, const char *to);
void link_voice_audio(const int16_t *pcm, size_t samples, float level);
void link_voice_stop(void);
void link_voice_send(void);
void link_voice_cancel(void);
/* The radio is going off, or coming back on. Until the link returns, or twelve
 * seconds pass, speech is recorded and waits. */
void link_rest(bool resting);
/* Puts the hub's own messages for a to-do and a full day through the parser, to see them on the panel. */
void link_show_samples(void);
/* The to-do on screen: "move" it to another day, "undo" it, or "keep" it. The
 * hub keeps it by itself if this never arrives. */
void link_todo(const char *action, int stop);
/* The speaker for spoken replies, set before link_start. done is called on
 * the speaker's own task with why the reply ended. */
typedef struct {
    bool (*begin)(unsigned rate, void (*done)(const char *why));
    bool (*feed)(const int16_t *pcm, size_t samples);
    void (*end)(void);
    void (*stop)(void);
} link_speaker_t;
void link_set_speaker(const link_speaker_t *speaker);
/* Developer tools over Wi-Fi for a dev-channel Orb: a USB command line, and
 * a whole-panel screenshot (see devlink.h). Set before link_start. */
typedef struct {
    void (*command)(const char *line);
    void (*shot_request)(void);
    uint8_t *(*shot_take)(void);
} link_devtools_t;
void link_set_devtools(const link_devtools_t *tools);
/* Copies every console line to the hub's per-device log too. Call first. */
void link_capture_console(void);
/* One line about the link, for the console. */
void link_describe(char *out, unsigned size);

#pragma once

/*
 * The speaker. The codec is opened only while something plays, so it costs no
 * internal RAM or power the rest of the time. Calls never block.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void sound_chime(void);
/* Both codecs off. They keep their state across a restart, and start up drawing current. */
void sound_codecs_off(void);
/* Rings until told to stop, or for two minutes. */
void sound_alarm(bool on);
/* 0-100. */
void sound_volume(unsigned volume);
/* While a game is on screen the speaker stays open, so effects are
 * immediate. cues are the game's CUE_ bits; combo raises the pitch. */
void sound_game(bool on);
void sound_effects(unsigned cues, int combo);

/* 16 kHz mono from the microphones, about 32 ms at a time, with its loudness
 * 0-1; one last call with NULL when recording has ended. */
typedef void (*sound_sink_t)(const int16_t *pcm, size_t samples, float level);
/* The microphone is on while asked, for at most a minute. */
void sound_record(bool on, sound_sink_t sink);

/* A spoken reply from the Mac, mono PCM16 at rate (16000 or 24000): begin,
 * feed as it arrives (false: no room, or not speaking), end when it has all
 * come, or stop at once. done gets why it ended: "complete", "stop", "talk",
 * "underrun" or "bad_audio", on the sound task. */
typedef void (*sound_done_t)(const char *why);
bool sound_speech_begin(unsigned rate, sound_done_t done);
bool sound_speech_feed(const int16_t *pcm, size_t samples);
void sound_speech_end(void);
void sound_speech_stop(void);

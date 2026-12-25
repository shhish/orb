#include "sound.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "orb_board.h"
#include "tones.h"

#define CHUNK 160                       /* 5 ms */
#define MIC_RATE 16000
#define MIC_CHUNK 512                   /* 32 ms: one protocol frame */
#define MIC_SAMPLES (60 * MIC_RATE)
#define ALARM_SAMPLES (120 * TONE_RATE) /* nobody is coming: stop ringing */

static atomic_bool s_chime, s_alarm;
static atomic_bool s_asked;     /* the caller's last word on the alarm */
static atomic_uint s_volume = 45;
static atomic_bool s_record, s_record_asked;
#define GAME_VOLUME 34
#define ALARM_VOLUME 45         /* at least: muting the Orb does not mute a timer that was asked for */
static atomic_bool s_game, s_game_asked;
static atomic_int s_effect = -1;        /* tone_t waiting to play */
static atomic_int s_combo;
static sound_sink_t s_sink;
/* Speech from the Mac: PCM waits in PSRAM between the link and the speaker. */
#define SPEECH_BUFFER (48 * 1024)       /* a second at 24 kHz */
static StreamBufferHandle_t s_speech;
static atomic_bool s_speaking, s_speech_ended;
static atomic_uint s_speech_rate;
static sound_done_t s_speech_done;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_running;

static bool open_codecs(uint32_t rate, unsigned volume, esp_codec_dev_handle_t *speaker,
                        esp_codec_dev_handle_t *mic)
{
    if (orb_board_audio_new(rate, speaker, mic) != ESP_OK) {
        return false;
    }
    /* The board's resume call wants both ends open; the microphone is read
     * only while recording, and closes with the speaker. */
    esp_codec_dev_sample_info_t out = { .sample_rate = rate, .bits_per_sample = 16, .channel = 1,
                                        .channel_mask = 1 };
    esp_codec_dev_sample_info_t in = { .sample_rate = rate, .bits_per_sample = 16, .channel = 2,
                                       .channel_mask = 3 };
    if (esp_codec_dev_open(*speaker, &out) == ESP_CODEC_DEV_OK && esp_codec_dev_open(*mic, &in) == ESP_CODEC_DEV_OK &&
        orb_board_audio_set_mic_gain() == ESP_OK && orb_board_audio_set_volume(volume) == ESP_OK &&
        orb_board_audio_idle(false) == ESP_OK) {
        return true;
    }
    orb_board_audio_delete(*speaker, *mic);
    return false;
}

static bool wanted(void)
{
    return atomic_load(&s_chime) || atomic_load(&s_alarm) || atomic_load(&s_record) || atomic_load(&s_game) ||
           atomic_load(&s_speaking);
}

static void start(void);

void sound_codecs_off(void)
{
    esp_codec_dev_handle_t speaker, mic;
    portENTER_CRITICAL(&s_lock);
    bool ours = !s_running;
    s_running = true;           /* nothing opens them meanwhile; asked now, it starts again below */
    portEXIT_CRITICAL(&s_lock);
    if (!ours) {
        return;                 /* in use: they go off when that ends */
    }
    if (orb_board_audio_new(TONE_RATE, &speaker, &mic) == ESP_OK) {
        orb_board_audio_delete(speaker, mic);       /* the amplifier never comes on */
    }
    portENTER_CRITICAL(&s_lock);
    s_running = false;
    portEXIT_CRITICAL(&s_lock);
    if (wanted()) {
        start();                /* asked for meanwhile, and its own start() was turned away */
    }
}

static void play(esp_codec_dev_handle_t speaker, bool loud)
{
    int16_t pcm[CHUNK];
    for (;;) {
        bool alarm = atomic_load(&s_alarm);
        if (atomic_load(&s_record) || (alarm && !loud) || (!alarm && !atomic_exchange(&s_chime, false))) {
            break;              /* an alarm during a quiet chime: open again, loud enough */
        }
        tone_t tone = alarm ? TONE_ALARM : TONE_CHIME;
        for (size_t at = 0;; at += CHUNK) {
            if (alarm && (!atomic_load(&s_alarm) || at >= ALARM_SAMPLES)) {
                atomic_store(&s_alarm, false);
                break;
            }
            size_t n = tone_render(tone, 1, at, pcm, CHUNK), written = 0;
            if (!n) {
                break;
            }
            memset(pcm + n, 0, (CHUNK - n) * sizeof(pcm[0]));
            if (orb_board_audio_write(speaker, pcm, sizeof(pcm), &written, 50) != ESP_OK) {
                atomic_store(&s_alarm, false);
                return;
            }
        }
    }
    /* Push the last of it past the DMA buffers before the amplifier goes off. */
    memset(pcm, 0, sizeof(pcm));
    for (int i = 0; i < 4; i++) {
        size_t written = 0;
        orb_board_audio_write(speaker, pcm, sizeof(pcm), &written, 50);
    }
}

/*
 * A spoken reply: wait for 150 ms of it, then play as it comes. Running dry
 * plays silence and waits again; a second without anything gives up. The
 * microphone and the alarm come first.
 */
static const char *speak(esp_codec_dev_handle_t speaker)
{
    int16_t pcm[CHUNK];
    unsigned rate = atomic_load(&s_speech_rate);
    size_t prebuffer = rate * 150 / 1000 * sizeof(int16_t);
    bool started = false;
    int dry = 0;
    while (atomic_load(&s_speaking)) {
        if (atomic_load(&s_record) || atomic_load(&s_alarm)) {
            return "talk";
        }
        bool ended = atomic_load(&s_speech_ended);
        size_t waiting = xStreamBufferBytesAvailable(s_speech);
        if (!started && waiting < prebuffer && !ended) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        started = true;
        size_t n = xStreamBufferReceive(s_speech, pcm, sizeof(pcm), 0);
        if (!n && ended) {
            return "complete";
        }
        if (!n) {
            /* Ran dry: silence, then wait for the prebuffer again. */
            if (++dry * CHUNK > (int)rate) {
                return "underrun";
            }
            started = false;
            memset(pcm, 0, sizeof(pcm));
            n = sizeof(pcm);
        } else {
            dry = 0;
            memset((uint8_t *)pcm + n, 0, sizeof(pcm) - n);
        }
        size_t written = 0;
        if (orb_board_audio_write(speaker, pcm, sizeof(pcm), &written, 50) != ESP_OK) {
            return "bad_audio";
        }
    }
    return "stop";
}

/* Effects as they come, a newer one cutting off an older, until the game ends
 * or something more important wants the speaker. */
static void effects(esp_codec_dev_handle_t speaker)
{
    int16_t pcm[CHUNK];
    int tone = -1;
    size_t at = 0;
    float pitch = 1;
    while (atomic_load(&s_game) && !atomic_load(&s_alarm) && !atomic_load(&s_record) && !atomic_load(&s_chime)) {
        int next = atomic_exchange(&s_effect, -1);
        if (next >= 0) {
            tone = next;
            at = 0;
            int combo = atomic_load(&s_combo);
            pitch = powf(2, (combo > 12 ? 12 : combo) / 12.0f);
        }
        if (tone < 0) {
            vTaskDelay(pdMS_TO_TICKS(8));
            continue;
        }
        size_t n = tone_render((tone_t)tone, pitch, at, pcm, CHUNK), written = 0;
        memset(pcm + n, 0, (CHUNK - n) * sizeof(pcm[0]));
        if (orb_board_audio_write(speaker, pcm, sizeof(pcm), &written, 50) != ESP_OK) {
            return;
        }
        at += CHUNK;
        tone = n < CHUNK ? -1 : tone;
    }
}

/* Both microphones averaged; the loudness is for the screen. */
static void record(esp_codec_dev_handle_t mic)
{
    int16_t *stereo = heap_caps_malloc(MIC_CHUNK * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    int16_t *mono = heap_caps_malloc(MIC_CHUNK * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    for (size_t at = 0; stereo && mono && atomic_load(&s_record) && !atomic_load(&s_alarm) && at < MIC_SAMPLES; at += MIC_CHUNK) {
        size_t got = 0, want = MIC_CHUNK * 2 * sizeof(int16_t);
        if (orb_board_audio_read(mic, stereo, want, &got, 200) != ESP_OK || got != want) {
            break;
        }
        float sum = 0;
        for (int i = 0; i < MIC_CHUNK; i++) {
            mono[i] = (int16_t)((stereo[2 * i] + stereo[2 * i + 1]) / 2);
            sum += (float)mono[i] * mono[i];
        }
        float level = sqrtf(sum / MIC_CHUNK) / 6000;
        s_sink(mono, MIC_CHUNK, level > 1 ? 1 : level);
    }
    free(stereo);
    free(mono);
    atomic_store(&s_record, false);
    s_sink(NULL, 0, 0);
}

static void sound_task(void *arg)
{
    for (;;) {
        esp_codec_dev_handle_t speaker = NULL, mic = NULL;
        bool listening = atomic_load(&s_record);
        /* Recording plays nothing: volume 0 keeps the amplifier off. */
        bool speech = !listening && atomic_load(&s_speaking) && !atomic_load(&s_alarm);
        bool game = !listening && !speech && atomic_load(&s_game) && !atomic_load(&s_alarm) && !atomic_load(&s_chime);
        unsigned volume = listening ? 0 : game ? GAME_VOLUME : atomic_load(&s_volume);
        bool alarm = !listening && !speech && !game && atomic_load(&s_alarm);
        if (alarm && volume < ALARM_VOLUME) {
            volume = ALARM_VOLUME;
        }
        uint32_t rate = listening ? MIC_RATE : speech ? atomic_load(&s_speech_rate) : TONE_RATE;
        if (open_codecs(rate, volume, &speaker, &mic)) {
            if (listening) {
                record(mic);
            } else if (speech) {
                const char *why = speak(speaker);
                atomic_store(&s_speaking, false);
                if (s_speech_done) {
                    s_speech_done(why);
                }
            } else if (game) {
                effects(speaker);
            } else {
                play(speaker, volume >= ALARM_VOLUME);
            }
            /* Amplifier off first, then both codecs powered down. */
            orb_board_audio_delete(speaker, mic);
            printf("SOUND done, stack left %u\n", (unsigned)uxTaskGetStackHighWaterMark(NULL));
        } else {
            printf("SOUND unavailable\n");
            if (atomic_exchange(&s_record, false)) {
                s_sink(NULL, 0, 0);
            }
            atomic_store(&s_chime, false);
            atomic_store(&s_alarm, false);
            atomic_store(&s_game, false);
            if (atomic_exchange(&s_speaking, false) && s_speech_done) {
                s_speech_done("bad_audio");
            }
        }
        /* Asked again while closing: go round rather than lose it. */
        portENTER_CRITICAL(&s_lock);
        bool again = wanted();
        s_running = again;
        portEXIT_CRITICAL(&s_lock);
        if (!again) {
            break;
        }
    }
    vTaskDelete(NULL);
}

static void start(void)
{
    portENTER_CRITICAL(&s_lock);
    bool running = s_running;
    s_running = true;
    portEXIT_CRITICAL(&s_lock);
    if (!running && xTaskCreatePinnedToCore(sound_task, "sound", 4096, NULL, 8, NULL, 0) != pdPASS) {
        s_running = false;      /* no memory now: the screen still says it */
        if (atomic_exchange(&s_record, false)) {
            s_sink(NULL, 0, 0);
        }
        atomic_store(&s_chime, false);
        atomic_store(&s_alarm, false);
    }
}

void sound_chime(void)
{
    atomic_store(&s_chime, true);
    start();
}

void sound_alarm(bool on)
{
    /* Only a change counts: callers repeat themselves every frame, and an alarm
     * that gave up, or found no speaker, must not start again by itself. */
    if (atomic_exchange(&s_asked, on) == on) {
        return;
    }
    atomic_store(&s_alarm, on);
    if (on) {
        start();
    }
}

void sound_record(bool on, sound_sink_t sink)
{
    if (atomic_exchange(&s_record_asked, on) == on) {
        return;
    }
    if (on) {
        s_sink = sink;
    }
    atomic_store(&s_record, on);
    if (on) {
        start();
    }
}

void sound_game(bool on)
{
    if (atomic_exchange(&s_game_asked, on) == on) {
        return;
    }
    atomic_store(&s_effect, -1);
    atomic_store(&s_game, on);
    if (on) {
        start();
    }
}

void sound_effects(unsigned cues, int combo)
{
    /* The weightiest of what happened is the one heard. */
    int tone = cues & 16 ? TONE_OVER : cues & 8 ? TONE_HURT : cues & 4 ? TONE_BONUS : cues & 2 ? TONE_PERFECT
             : cues & 128 ? TONE_NOTE : cues & 1 ? TONE_HIT : cues & 32 ? TONE_LAUNCH : cues & 64 ? TONE_TICK : -1;
    if (tone >= 0 && atomic_load(&s_game)) {
        atomic_store(&s_combo, combo);
        atomic_store(&s_effect, tone);
    }
}

void sound_volume(unsigned volume)
{
    atomic_store(&s_volume, volume > 100 ? 100 : volume);
}

bool sound_speech_begin(unsigned rate, sound_done_t done)
{
    if (!s_speech) {
        s_speech = xStreamBufferCreateWithCaps(SPEECH_BUFFER, 1, MALLOC_CAP_SPIRAM);
        if (!s_speech) {
            return false;
        }
    }
    /* A newer reply replaces the one playing: let it leave the buffer first. */
    if (atomic_exchange(&s_speaking, false)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    xStreamBufferReset(s_speech);
    s_speech_done = done;
    atomic_store(&s_speech_rate, rate);
    atomic_store(&s_speech_ended, false);
    atomic_store(&s_speaking, true);
    start();
    return true;
}

bool sound_speech_feed(const int16_t *pcm, size_t samples)
{
    size_t bytes = samples * sizeof(*pcm);
    if (!s_speech || !atomic_load(&s_speaking) || xStreamBufferSpacesAvailable(s_speech) < bytes) {
        return false;
    }
    xStreamBufferSend(s_speech, pcm, bytes, 0);
    return true;
}

void sound_speech_end(void)
{
    atomic_store(&s_speech_ended, true);
}

void sound_speech_stop(void)
{
    atomic_store(&s_speaking, false);
}

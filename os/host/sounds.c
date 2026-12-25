/* The board's sounds as WAV files, from the same code, with a few checks. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "tones.h"

static void le(FILE *f, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++) {
        fputc((int)(v >> 8 * i & 255), f);
    }
}

static int save(const char *dir, const char *name, tone_t tone, size_t limit)
{
    int16_t *pcm = malloc(limit * sizeof(*pcm));
    size_t n = 0, got = 160;
    while (got == 160 && n + 160 <= limit) {
        got = tone_render(tone, 1, n, pcm + n, 160);
        n += got;
    }
    int peak = 0, step = 0, last = 0;
    for (size_t i = 0; i < n; i++) {
        int v = pcm[i];
        peak = abs(v) > peak ? abs(v) : peak;
        step = abs(v - last) > step ? abs(v - last) : step;
        last = v;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.wav", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(pcm);
        return 1;
    }
    fputs("RIFF", f);
    le(f, 36 + (uint32_t)n * 2, 4);
    fputs("WAVEfmt ", f);
    le(f, 16, 4), le(f, 1, 2), le(f, 1, 2), le(f, TONE_RATE, 4), le(f, TONE_RATE * 2, 4), le(f, 2, 2), le(f, 16, 2);
    fputs("data", f);
    le(f, (uint32_t)n * 2, 4);
    for (size_t i = 0; i < n; i++) {
        le(f, (uint16_t)pcm[i], 2);
    }
    fclose(f);
    free(pcm);
    /* Not clipped, no click (a jump of a third of full scale), ends quiet. */
    int bad = peak >= 32000 || peak < 4000 || step > 11000 || abs(last) > 200;
    printf("%-6s %5.2f s peak %5d step %5d end %4d%s\n", name, (double)n / TONE_RATE, peak, step, last,
           bad ? "  FAIL" : "");
    return bad;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    static const char *const NAMES[] = { "chime", "alarm", "hit", "perfect", "bonus", "hurt", "over", "launch" };
    int bad = 0;
    for (int t = 0; t < TONE_COUNT; t++) {
        bad |= save(dir, NAMES[t], (tone_t)t, t == TONE_ALARM ? 44 * TONE_RATE / 10 : 2 * TONE_RATE);
    }
    return bad;
}

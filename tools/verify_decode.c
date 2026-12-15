/* cc -O2 -Icats-codec -DCATS_AUDIO_DECODE_BITS=32 tools/verify_decode.c -lm -o /tmp/verify_decode */
#include <stdio.h>
#include <math.h>
#include "cats_flac.h"
#include "cats_aac.h"
#include "cats_vorbis.h"
#include "cats_wma.h"
#include "cats_ac3.h"

#define CODEC(name) {#name, cats_##name##_audio_encode, cats_##name##_audio_decode}
static const struct {
    const char *name;
    int (*encode)(const cats_audio *, const cats_options *, uint8_t **, size_t *);
    int (*decode)(const uint8_t *, size_t, cats_audio *);
} codecs[] = {CODEC(aac), CODEC(vorbis), CODEC(wma), CODEC(ac3), CODEC(eac3),
              {"m4a", cats_aac_m4a_audio_encode, cats_aac_audio_decode}};

int main(void)
{
    int32_t samples[16384];
    cats_audio in = {0};
    in.channels = 2;
    in.sample_rate = 48000;
    in.frames = 8192;
    in.bits = 16;
    in.pcm = samples;
    for (size_t i = 0; i < in.frames; i++) {
        samples[2*i] = (int32_t)(8000 * sin(i * 0.13));
        samples[2*i+1] = (int32_t)(6000 * cos(i * 0.17));
    }
    int failed = 0;
    for (size_t i = 0; i < sizeof codecs / sizeof codecs[0]; i++) {
        uint8_t *bytes = NULL;
        size_t n = 0, fine = 0;
        cats_audio out = {0};
        int rc = codecs[i].encode(&in, NULL, &bytes, &n);
        if (!rc) rc = codecs[i].decode(bytes, n, &out);
        free(bytes);
        if (rc || out.channels != in.channels || out.sample_rate != in.sample_rate ||
            !out.frames || out.bits != CATS_AUDIO_DECODE_BITS) {
            fprintf(stderr, "%s failed rc=%d bytes=%zu\n", codecs[i].name, rc, n);
            failed = 1;
            free(out.pcm);
            continue;
        }
        size_t count = out.frames * out.channels;
        double energy = 0;
        for (size_t j = 0; j < count; j++) {
            double v = ldexp(out.pcm[j], 16 - (int)out.bits);
            fine += v != floor(v);
            energy += v*v;
        }
        double rms = sqrt(energy / count);
        printf("%s %zu samples RMS %.6f fractional %zu\n", codecs[i].name, count, rms, fine);
        if (rms < 1000 || rms > 10000 || (out.bits > 16 && fine < count/2)) failed = 1;
        free(out.pcm);
    }
    return failed;
}

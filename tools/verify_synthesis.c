/* cc -O1 -Icats-codec tools/verify_synthesis.c -lm -o /tmp/verify_synthesis */
#include <assert.h>
#include <stdio.h>
#define CATS_AUDIO_DECODE_BITS 32
#include "cats_flac.h"
#include "cats_wmav.h"
#include "cats_ac3.h"

/* Feed the same fixed blocks through the general WMA v2 packet decoder
 * and the independent fixed-block path, accounting for encoder delay. */
static void wma(const cats_audio *in)
{
    cats_audio ref;
    cats_wma_config cfg;
    uint8_t *file, *blocks;
    size_t bytes, count;
    unsigned align;
    assert(!cats_wma_audio_encode(in, NULL, &file, &bytes));
    assert(!cats_wma_audio_decode(file, bytes, &ref));
    assert(!cats_wma__demux(file, bytes, &cfg, &align, &blocks, &count));
    const uint8_t extra[] = {0, 0, 0, 0, 1, 0};
    cats_wmav *d = cats_wmav_new(extra, sizeof extra, cfg.channels, cfg.sample_rate, cfg.bitrate, align);
    assert(d && count > 2 && (count - 2) * d->frame_len == ref.frames);
    double worst = 0;
    for (size_t k = 0; k < count; k++) {
        const double *v;
        int got = cats_wmav_packet_f64(d, blocks + k * align, align, &v);
        assert(got == d->frame_len);
        if (k < 2) continue;
        size_t n = (size_t)got * cfg.channels;
        for (size_t j = 0; j < n; j++) {
            double error = fabs(ref.pcm[(k-2)*n+j] - v[j] * 2147483648.0);
            assert(isfinite(error) && error <= 0.5001);
            worst = fmax(worst, error);
        }
    }
    d->noise_index = 37;
    cats_wmav_reset(d);
    assert(!d->noise_index);
    for (size_t k = 0; k < count; k++) {
        const float *v;
        int got = cats_wmav_packet(d, blocks + k * align, align, &v);
        assert(got == d->frame_len);
        for (size_t j = 0; j < (size_t)got * cfg.channels; j++)
            assert(v[j] == (float)d->pcm64[j]);
    }
    printf("WMA v2 maximum difference %.8f S32 units\n", worst);
    cats_wmav_free(d);
    free(blocks);
    free(file);
    free(ref.pcm);
}

/* Check every configured WMA block length against a direct cosine sum. */
static void variable_blocks(void)
{
    const uint8_t extra[] = {0, 0, 0, 0, 5, 0};
    cats_wmav *d = cats_wmav_new(extra, sizeof extra, 2, 48000, 128000, 683);
    assert(d && d->use_var && d->nsizes == 4);
    double worst = 0;
    for (int sz = 0; sz < d->nsizes; sz++) {
        int n = d->frame_len >> sz;
        for (int i = 0; i < n; i++) d->coefs[0][i] = 0.001 * sin(i * 0.21);
        cats_wmav__imdct(d, sz, d->coefs[0], d->output, 1.0);
        for (int j = 0; j < 2*n; j += 97) {
            long double angle = acosl(-1.L) / n * (j + 0.5L + n/2);
            long double sum = 0;
            for (int i = 0; i < n; i++) sum += d->coefs[0][i] * cosl(angle * (i + 0.5L));
            double delta = fabs(d->output[j] - (double)sum);
            assert(delta < 1e-10);
            worst = fmax(worst, delta);
        }
    }
    printf("WMA v2 %d block sizes, maximum transform error %.8g\n", d->nsizes, worst);
    cats_wmav_free(d);
}

/* Reference the transform directly, without the cosine recurrence. */
static void synthesis(unsigned short_block)
{
    cats_ac3_decoder d;
    cats_ac3_decoder_init(&d);
    double win[512], out[256];
    int32_t c[256];
    cats_ac3__window(win);
    for (int i = 0; i < 256; i++) c[i] = i * 7919 % 160001 - 80000;
    cats_ac3__synth(&d, 0, c, short_block, win, out, 1, 0);
    unsigned n = short_block ? 128 : 256;
    double worst = 0;
    for (unsigned j = 0; j < 128; j++) {
        long double sum = 0;
        long double angle = acosl(-1.L) / n * (127 - j + n + 0.5L);
        for (unsigned i = 0; i < n; i++)
            sum += c[i * (1 + short_block)] * cosl(angle * (i + 0.5L));
        double error = fabs(out[j] - (double)(sum * win[j] / 4194304.L));
        assert(error < 1e-10);
        worst = fmax(worst, error);
    }
    printf("AC-3 %u coefficients, maximum transform error %.8g\n", n, worst);
}

static void ac3(const cats_audio *in, int enhanced)
{
    uint8_t *file;
    size_t bytes, count;
    float *f;
    cats_audio out;
    cats_ac3_decode_info info;
    assert(!(enhanced ? cats_eac3_audio_encode : cats_ac3_audio_encode)(in, NULL, &file, &bytes));
    assert(!(enhanced ? cats_eac3_audio_decode : cats_ac3_audio_decode)(file, bytes, &out));
    assert(!cats_ac3_decode(file, bytes, 1u << 24, &f, &count, &info));
    assert(count == out.frames * out.channels && info.channels == in->channels && out.bits == 32);
    size_t finer = 0;
    for (size_t i = 0; i < count; i++) {
        double value = f[i] * 2147483648.0;
        assert(fabs(out.pcm[i] - value) <= 65);
        finer += out.pcm[i] != floor(value + 0.5);
    }
    assert(finer > count / 2);
    printf("%s %zu/%zu samples retain extra precision\n", enhanced ? "E-AC-3" : "AC-3", finer, count);
    free(f);
    free(file);
    free(out.pcm);
}

int main(void)
{
    int32_t samples[16384];
    cats_audio in = {0};
    in.frames = 8192;
    in.channels = 2;
    in.sample_rate = 48000;
    in.bits = 16;
    in.pcm = samples;
    for (int i = 0; i < 8192; i++) {
        samples[2*i] = (int32_t)(9000 * sin(i * .12));
        samples[2*i+1] = (int32_t)(7000 * cos(i * .063));
    }
    wma(&in);
    variable_blocks();
    for (unsigned i = 0; i < 2; i++) {
        synthesis(i);
        ac3(&in, i);
    }
    return 0;
}

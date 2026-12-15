/* cc -O1 -Icats-codec tools/verify_formats.c -lm -o /tmp/verify_formats */
#include <assert.h>
#include <stdio.h>
#include "cats_dts.h"
#include "cats_qoa.h"
#include "cats_gsm.h"
#define CATS_MP3_PCM_BITS 32
#include "cats_mpeg_audio.h"

static void xll(unsigned bits, unsigned rate, unsigned channels)
{
    cats_dts_xll_config c = {rate, channels, bits, 0};
    size_t frames = 2 * cats_dts_xll_frame_samples(rate);
    size_t count = frames * channels;
    int32_t *x = malloc(count * sizeof *x);
    assert(x);
    for (size_t i = 0; i < count; i++) x[i] = (int32_t)(i * 2654435761u) >> (32 - bits);
    uint8_t *p;
    size_t n;
    cats_audio a;
    assert(!cats_dts_xll_encode(x, count, &c, &p, &n, NULL));
    assert(!cats_dts_audio_decode(p, n, &a));
    assert(a.channels == channels && a.frames == frames && a.sample_rate == rate && a.bits == bits);
    assert(!memcmp(x, a.pcm, count * sizeof *x));
    free(a.pcm);
    assert(cats_dts_audio_decode(p, n - 1, &a) && !a.pcm);
    free(p);
    free(x);
    printf("XLL %u Hz, %u bits, %u channels OK\n", rate, bits, channels);
}

static void core_xll(void)
{
    cats_dts_core_xll_config_v1672 c = {0};
    c.core.codec.sample_rate = c.source_rate = 48000;
    c.core.codec.channels = c.source_channels = 2;
    c.core.codec.bitrate = 768000;
    c.bits = 24;
    cats_dts_core_xll_stream_v1672 *s = calloc(1, sizeof *s);
    assert(s && !cats_dts_core_xll_stream_init_v1672(s, &c));
    int32_t x[1024];
    for (int i = 0; i < 1024; i++) x[i] = i * 14873 - 8000000;
    size_t cap = 2 * CATS_DTS_CORE_XLL_MAX_PACKET_V1672;
    uint8_t *p = malloc(cap);
    cats_dts_core_xll_packet_v1672 first, last;
    assert(p && !cats_dts_core_xll_stream_push_v1672(s, x, 512, 0, p, cap, &first));
    assert(!cats_dts_core_xll_stream_push_v1672(s, NULL, 0, 1, p+first.bytes, cap-first.bytes, &last));
    cats_audio a;
    assert(!cats_dts_audio_decode(p, first.bytes + last.bytes, &a));
    assert(a.frames == first.priming + 512 && a.bits == 24 && a.channels == 2);
    assert(!memcmp(a.pcm + first.priming*2, x, sizeof x));
    free(a.pcm);
    assert(cats_dts_audio_decode(p, first.core_bytes, &a) && !a.pcm);
    free(p);
    free(s);
    puts("Core + XLL OK");
}

int main(void)
{
    xll(16, 44100, 1);
    xll(20, 48000, 2);
    xll(24, 96000, 2);
    xll(24, 48000, 6);
    core_xll();
    int16_t x[10246], ref[10246];
    for (int i = 0; i < 10246; i++) x[i] = (int16_t)(12000*sin(0.041*i) + 6000*cos(0.19*i));
    cats_audio a;
    size_t n;
    uint8_t *p;
    for (int wav = 0; wav < 2; wav++) {
        size_t got;
        int16_t *y;
        if (wav) {
            assert(!cats_gsm_encode_wav(x, 1237, &p, &n));
            assert(!cats_gsm_decode_wav(p, n, 1600, &y, &got) && got == 1237);
        } else {
            assert(!cats_gsm_encode(x, 1280, 0, &p, &n));
            assert(!cats_gsm_decode(p, n, 0, 1600, &y, &got) && got == 1280);
        }
        assert(!cats_gsm_audio_decode(p, n, &a));
        assert(a.sample_rate == 8000 && a.frames == got && a.bits == 16 && a.channels == 1);
        for (size_t i = 0; i < got; i++) assert(y[i] == a.pcm[i]);
        free(a.pcm);
        free(y);
        free(p);
    }
    puts("GSM and WAV49 OK");
    cats_qoa_info info;
    assert(!cats_qoa_encode(x, 5123, 48000, 2, NULL, 0, &n));
    p = malloc(n);
    assert(p && !cats_qoa_encode(x, 5123, 48000, 2, p, n, &n));
    assert(!cats_qoa_decode(p, n, ref, 10246, &info));
    assert(!cats_qoa_audio_decode(p, n, &a) && a.frames == 5123 && a.channels == 2);
    for (int i = 0; i < 10246; i++) assert(a.pcm[i] == ref[i]);
    free(a.pcm);
    free(p);
    puts("QOA OK");
    for (int layer = 1; layer <= 2; layer++) {
        cats_mpeg_audio_config c = {48000, 2, 192000};
        cats_mpeg_audio_stats st;
        assert(!(layer == 1 ? cats_mpeg_audio_encode_mp1 : cats_mpeg_audio_encode_mp2)(x, 10246, &c, &p, &n, &st));
        assert(!cats_mpeg_audio_audio_decode24(p, n, &a));
        assert(a.frames == 5123 + st.priming_samples + st.end_padding && a.bits == 32 && a.channels == 2);
        free(a.pcm);
        free(p);
    }
    puts("MP1 and MP2 OK");
    return 0;
}

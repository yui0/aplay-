/* cc -O2 -Icats-codec -Icodec tools/verify_mp3_stereo.c -lm -o /tmp/mp3_stereo */
#include <assert.h>
#include <stdio.h>
#define DR_MP3_FLOAT_OUTPUT
#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"
#include "cats_flac.h"
#include "cats_mpeg_audio.h"

/* A single nonzero Huffman pair on the left and only scale factors on the right. */
static double compare(unsigned version, unsigned mode, unsigned block, unsigned width, unsigned position)
{
    uint8_t data[12 * 420] = {255, 227 + 8 * version, 128, 64 + mode * 16};
    size_t size = 72000 * 64 / (version ? 22050 : 11025);
    unsigned bands = block == 0 ? 7 : block == 1 ? 12 : 6;
    cats_mpeg_audio__bw w = {data, 32 + 10, size * 8, 0};
    for (unsigned right = 0; right < 2; right++) {
        cats_mpeg_audio__put(&w, 12, right ? bands * width : 3);
        cats_mpeg_audio__put(&w, 9, !right);
        cats_mpeg_audio__put(&w, 8, 186);
        cats_mpeg_audio__put(&w, 9, right * width * 72);
        cats_mpeg_audio__put(&w, 1, block != 0);
        if (block) cats_mpeg_audio__put(&w, 3, 4 + (block == 2));
        for (unsigned i = 0; i < (block ? 2 : 3); i++) cats_mpeg_audio__put(&w, 5, 1);
        cats_mpeg_audio__put(&w, block ? 11 : 9, 0);
    }
    assert(w.bit == 21 * 8);
    cats_mpeg_audio__put(&w, 3, 2);
    for (unsigned i = 0; i < bands; i++) cats_mpeg_audio__put(&w, width, position);
    assert(!w.bad);
    for (unsigned i = 1; i < 12; i++) memcpy(data + i * size, data, size);

    drmp3_config cfg;
    drmp3_uint64 frames;
    float *ref = drmp3_open_memory_and_read_pcm_frames_f32(data, size * 12, &cfg, &frames, NULL);
    cats_audio info = {0};
    cats_mp3_stream *s = cats_mp3_stream_open(data, size * 12, &info);
    assert(ref && s && cfg.channels == 2 && info.channels == 2 && frames == 12 * 576 && info.frames == frames);
    double pcm[12 * 576 * 2];
    size_t got = cats_mp3_stream_read_f64(s, frames, pcm);
    assert(got == frames);
    double error = 0, power = 0;
    for (size_t i = 0; i < 2 * got; i++) {
        double delta = pcm[i] - ref[i];
        error += delta * delta;
        power += ref[i] * ref[i];
    }
    drmp3_free(ref, NULL);
    cats_mp3_stream_close(s);
    assert(power > 0 && isfinite(error));
    return sqrt(error / power);
}

static void top_band(unsigned version, unsigned short_block)
{
    cats_mpeg_audio__mp3_side l = {0}, r = {0};
    cats_mpeg_audio_mp3_info h = {0};
    h.version = version;
    h.mode_ext = 1;
    h.rate_index = version == 3 ? 0 : 3;
    l.long_end = r.long_end = short_block ? 0 : 22;
    l.short_start = r.short_start = short_block ? 0 : 13;
    unsigned width = short_block ? cats_mpeg_audio__sfbshort3[h.rate_index][12] : cats_mpeg_audio__sfb3[h.rate_index][21];
    unsigned prev = short_block ? cats_mpeg_audio__sfbshort3[h.rate_index][11] : cats_mpeg_audio__sfb3[h.rate_index][20];
    unsigned windows = short_block ? 3 : 1;
    for (unsigned w = 0; w < windows; w++) {
        unsigned i = 576 - windows * width + w * width;
        l.x[i] = 1;
        r.sf[short_block ? 33 + w : 20] = 6;
        if (w != 1) r.x[576 - windows * width - (windows - w) * prev] = 1;
    }
    int rc = cats_mpeg_audio__mp3_stereo(&l, &r, &h);
    assert(!rc);
    for (unsigned w = 0; w < windows; w++) {
        unsigned i = 576 - windows * width + w * width;
        double expected = w == 1 ? (version == 3 ? 0 : exp2(-0.75)) : (version == 3 ? 0.5 : 1);
        assert(fabs(r.x[i] - expected) < 1e-12);
    }
}

int main(void)
{
    unsigned count = 0;
    double worst = 0;
    for (unsigned v = 0; v <= 2; v += 2)
        for (unsigned m = 1; m <= 3; m += 2)
            for (unsigned b = 0; b < 3; b++)
                for (unsigned w = 0; w <= 4; w++)
                    for (unsigned p = 0; p < (1u << w); p++) {
                        double e = compare(v, m, b, w, p);
                        if (e > worst) worst = e;
                        count++;
                    }
    for (unsigned v = 2; v <= 3; v++)
        for (unsigned b = 0; b < 2; b++) top_band(v, b);
    printf("%u streams, worst relative RMS error %.9g\n", count, worst);
    return worst > 1e-5;
}

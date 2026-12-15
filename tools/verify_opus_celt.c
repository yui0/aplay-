/* cc -O1 -Icats-codec tools/verify_opus_celt.c -lopus -lm -o /tmp/verify_opus_celt
 * libopus is used only as a test encoder and PCM reference. Use upstream libopus for independent verification. */
#include <assert.h>
#include <stdio.h>
#include <math.h>
#include <opus/opus.h>
#include "cats_flac.h" /* match the player's include order */
#include "cats_opus.h"

static void check(int channels, int frames, int rate, int switching)
{
    enum { packets = 20 };
    unsigned char data[packets][1500], ogg[65536];
    float x[1920], ref[packets * 1920];
    cats_opus_packet items[packets];
    int err, skip;
    OpusEncoder *enc = opus_encoder_create(48000, channels, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    assert(enc && !err);
    OpusDecoder *dec = opus_decoder_create(48000, channels, &err);
    assert(dec && !err);
    assert(!opus_encoder_ctl(enc, OPUS_SET_BITRATE(rate)));
    assert(!opus_encoder_ctl(enc, OPUS_GET_LOOKAHEAD(&skip)));
    for (int k = 0; k < packets; k++) {
        for (int i = 0; i < frames * channels; i++) {
            int t = k * frames + i / channels;
            x[i] = .4 * sin(t * (.06 + .015 * (i % channels))) + .17 * cos(t * .157);
        }
        /* OPUS_SET_FORCE_CHANNELS is absent from some compatibility headers. */
        if (switching) assert(!opus_encoder_ctl(enc, 4022, 1 + (k / 4) % 2));
        int bytes = opus_encode_float(enc, x, frames, data[k], sizeof data[k]);
        assert(bytes > 0 && (data[k][0] >> 3) >= 16);
        items[k].data = data[k];
        items[k].bytes = bytes;
        assert(opus_decode_float(dec, data[k], bytes, ref + k * frames * channels, frames, 0) == frames);
    }
    opus_encoder_destroy(enc);
    opus_decoder_destroy(dec);
    size_t n, end = packets * frames - 17;
    assert(!cats_opus_ogg_mux(items, packets, channels, skip, 123, end, ogg, sizeof ogg, &n));
    cats_audio a;
    assert(!cats_opus_audio_decode(ogg, n, &a));
    assert(a.frames == end - skip && a.channels == channels && a.bits == 32);
    double power = 0, error = 0;
    for (size_t i = 0; i < a.frames * channels; i++) {
        double v = ref[skip * channels + i];
        double delta = v - a.pcm[i] / 2147483648.0;
        power += v * v;
        error += delta * delta;
    }
    printf("%s%d ch, %d samples, %d bps, relative RMS %.3g\n", switching ? "switching " : "", channels, frames, rate, sqrt(error / power));
    assert(power > 0 && error < power * 1e-8);
    free(a.pcm);
}
int main(void)
{
    const char *version = opus_get_version_string();
    puts(version);
    int compat = strstr(version, "CATS") != NULL;
    for (int ch = 1; ch <= 2; ch++)
        for (int n = 120; n <= 960; n *= 2)
            for (int rate = 32000; rate <= 128000; rate *= 2) {
                if (compat && n * rate < 48000 * 8 * 16 * ch) continue;
                check(ch, n, rate, 0);
                if (!compat && ch == 2) check(ch, n, rate, 1);
            }
    return 0;
}

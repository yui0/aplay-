/* cc -O1 -Icats-codec tools/verify_mp3_seek.c -lm -o /tmp/verify_mp3_seek */
#include <assert.h>
#include <stdio.h>
#include "cats_mpeg_audio.h"

static void check(const uint8_t *src, size_t n, size_t frames, int tagged)
{
    double *ref = NULL, chunk[2304];
    size_t count;
    cats_audio info;
    assert(!cats_mpeg_audio_mp3_decode_gapless(src, n, frames * 4, &ref, &count, NULL, NULL));
    cats_mp3_stream *s = cats_mp3_stream_open(src, n, &info);
    assert(s && info.frames == frames && count == frames * 2);
    if (tagged) assert(s->trim > 0);
    assert(cats_mp3_stream_tell(s) == 0);
    assert(cats_mp3_stream_read_f64(s, 1152, chunk) == 1152);
    assert(!memcmp(chunk, ref, sizeof chunk));
    for (size_t i = 0; i < 64; ++i) {
        size_t pos = (frames - 577 + i * 7919) % frames;
        size_t len = frames - pos < 1152 ? frames - pos : 1152;
        assert(!cats_mp3_stream_seek(s, pos));
        assert(cats_mp3_stream_read_f64(s, 1152, chunk) == len);
        assert(!memcmp(chunk, ref + 2 * pos, len * 2 * sizeof(double)));
        assert(cats_mp3_stream_tell(s) == pos + len);
    }
    assert(!cats_mp3_stream_seek(s, UINT64_MAX));
    assert(cats_mp3_stream_tell(s) == frames && !cats_mp3_stream_read_f64(s, 1, chunk));
    free(ref);
    cats_mp3_stream_close(s);
}

static void reservoir(unsigned crc)
{
    /* MPEG-2 8 kbps stereo at 24 kHz. Only 3 bytes (1 with CRC) carry main data.
     * After 40 silent frames the first coded pair references frame zero. */
    uint8_t data[96 * 24] = {0};
    for (int i = 0; i < 96; ++i) {
        uint8_t *p = data + 24*i;
        p[0] = 255; p[1] = 243 - crc; p[2] = 20;
        if (i >= 40) {
            p[4 + 2*crc] = crc ? 40 : 120;
            cats_mpeg_audio__bw w = {p, 42 + 16*crc, 168 + 16*crc, 0};
            cats_mpeg_audio__put(&w, 12, 3);
            cats_mpeg_audio__put(&w, 9, 1);
            cats_mpeg_audio__put(&w, 8, 186);
            cats_mpeg_audio__put(&w, 10, 0);
            cats_mpeg_audio__put(&w, 5, 1);
            assert(!w.bad);
        }
        if (crc) {
            unsigned sum = cats_mpeg_audio__crc16(p, 16, 16, 65535);
            sum = cats_mpeg_audio__crc16(p, 48, 136, sum);
            p[4] = sum >> 8;
            p[5] = sum & 255;
        }
        p[21 + 2*crc] = i & 1 ? 0x60 : 0x40;
    }
    check(data, sizeof data, 96*576, 0);
}

int main(void)
{
    reservoir(0);
    reservoir(1);
    puts("Layer III reservoir seek with and without CRC OK");
    int32_t pcm[32000];
    for (int i = 0; i < 32000; ++i) pcm[i] = (int32_t)(12000*sin(.07*i));
    cats_audio input = {0};
    input.pcm = pcm; input.frames = 16000; input.sample_rate = 44100;
    input.channels = 2; input.bits = 16;
    uint8_t *mp3;
    size_t bytes;
    assert(!cats_mpeg_audio_audio_encode(&input, NULL, &mp3, &bytes));
    check(mp3, bytes, input.frames, 1);
    free(mp3);
    puts("Gapless open and seek OK");
}

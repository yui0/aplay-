/* cc -O1 -Icats-codec tools/verify_lossless.c -lm -o /tmp/verify_lossless */
#include <stdio.h>
#include <assert.h>
#include "cats_wavpack.h"
#include "cats_tta.h"
#include "cats_ape.h"

static const uint8_t tag[] = {'I','D','3',4,0,16,0,0,0,4,0,0,0,0,'3','D','I',4,0,16,0,0,0,4};

static uint8_t *tagged(const uint8_t *p, size_t n)
{
    uint8_t *q = malloc(sizeof tag + n);
    assert(q);
    memcpy(q, tag, sizeof tag);
    memcpy(q + sizeof tag, p, n);
    return q;
}

static void integers(unsigned bits)
{
    cats_audio in = {0}, out;
    in.sample_rate = 44100;
    in.frames = 46101;
    in.bits = bits;
    in.channels = 2;
    size_t bytes = in.frames * 2 * sizeof(int32_t);
    in.pcm = malloc(bytes);
    assert(in.pcm);
    for (size_t i = 0; i < in.frames * 2; i++)
        in.pcm[i] = (int32_t)(i * 2654435761u) >> (32-bits);
    for (int tta = 0; tta <= (bits <= 24); tta++) {
        uint8_t *file;
        size_t n;
        assert(!(tta ? cats_tta_audio_encode : cats_wavpack_audio_encode)(&in, NULL, &file, &n));
        uint8_t *p = tagged(file, n);
        int (*decode)(const uint8_t *, size_t, cats_audio *) = tta ? cats_tta_audio_decode : cats_wavpack_audio_decode;
        assert(!decode(p, n + sizeof tag, &out));
        assert(out.frames == in.frames && out.bits == bits && out.channels == 2 && !memcmp(out.pcm, in.pcm, bytes));
        free(out.pcm);
        p[6] = 128;
        assert(decode(p, n + sizeof tag, &out) != 0);
        free(p);
        free(file);
    }
    free(in.pcm);
    printf("Tagged integer PCM %u OK\n", bits);
}

static void hybrid(unsigned bits)
{
    cats_wavpack_format f = {48000, 2, bits, 1024, 0};
    cats_wavpack_hybrid_options opt = {768, 1, 0, 0};
    int32_t x[8198];
    for (unsigned i = 0; i < 8198; i++) x[i] = (int32_t)(i * 2654435761u) >> (33-bits);
    uint8_t *p, *c;
    size_t n, cn;
    cats_audio a;
    assert(!cats_wavpack_encode_hybrid(x, 4099, &f, &opt, &p, &n, &c, &cn, NULL));
    assert(!cats_wavpack_audio_decode(p, n, &a));
    assert(a.frames == 4099 && a.bits == bits && memcmp(x, a.pcm, sizeof x));
    free(a.pcm);
    assert(!cats_wavpack_audio_decode_pair(p, n, c, cn, &a));
    assert(a.frames == 4099 && a.bits == bits && !memcmp(x, a.pcm, sizeof x));
    free(a.pcm);
    assert(cats_wavpack_audio_decode_pair(p, n, c, cn-1, &a) != 0 && !a.pcm);
    c[28] ^= 1;
    assert(cats_wavpack_audio_decode_pair(p, n, c, cn, &a) != 0 && !a.pcm);
    free(p);
    free(c);
    printf("Hybrid %u OK\n", bits);
}

static void floating(void)
{
    cats_wavpack_format f = {48000, 2, 32, 1024, 0};
    float x[] = {0, -0.0f, 1, -1, 1.25f, -1.25f, 0x1p-31f, -0x1p-31f, 0.125f, -0.25f};
    int32_t raw[10];
    memcpy(raw, x, sizeof raw);
    uint8_t *p;
    size_t n;
    cats_audio a;
    assert(!cats_wavpack_encode_float_bits(raw, 5, &f, &p, &n));
    assert(!cats_wavpack_audio_decode(p, n, &a));
    assert(a.frames == 5 && a.bits == 32);
    for (unsigned i = 0; i < 10; i++)
        assert(a.pcm[i] == fmax(INT32_MIN, fmin(INT32_MAX, floor(x[i]*2147483648.0+0.5))));
    free(a.pcm);
    cats_wv_block block;
    assert(!cats_wv_parse(p, n, &block));
    size_t norm = block.m[8].p - p + 3;
    for (unsigned exp = 126; exp <= 150; exp += 2) {
        p[norm] = exp;
        int32_t *decoded;
        size_t frames;
        cats_wavpack_format fmt;
        assert(!cats_wavpack_decode_float_bits(p, n, 10, &decoded, &frames, &fmt));
        assert(frames == 5 && !memcmp(decoded, raw, sizeof raw));
        free(decoded);
        assert(!cats_wavpack_audio_decode(p, n, &a));
        for (unsigned i = 0; i < 10; ++i) {
            double q = floor(ldexp((double)x[i], 158 - (int)exp) + 0.5);
            assert(a.pcm[i] == fmax(INT32_MIN, fmin(INT32_MAX, q)));
        }
        free(a.pcm);
    }
    p = realloc(p, n + 6);
    assert(p);
    cats_wv_w32(p+4, (uint32_t)n-2);
    cats_wv_w32(p+24, cats_wv_r32(p+24) | 0x10000000u);
    uint32_t sum = UINT32_MAX;
    for (size_t i = 0; i < n; i += 2) sum = sum * 3u + cats_wv_r16(p+i);
    p[n] = 0x2f; p[n+1] = 2; cats_wv_w32(p+n+2, sum);
    assert(!cats_wavpack_audio_decode(p, n+6, &a));
    free(a.pcm);
    p[norm] ^= 1;
    assert(cats_wavpack_audio_decode(p, n+6, &a) != 0 && !a.pcm);
    free(p);
    puts("Float normalization and checksum OK");
}

static void tta_stream(unsigned bits, unsigned ch)
{
    cats_tta_config c = {48000, ch, bits};
    size_t full = cats_tta_packet_frames(&c), frames = 2 * full + 133, n;
    int32_t *x = malloc(frames * ch * sizeof *x), *y = malloc(frames * ch * sizeof *y);
    assert(x && y);
    for (size_t i = 0; i < frames * ch; ++i) x[i] = (int32_t)(i*2654435761u) >> (32-bits);
    uint8_t *p;
    assert(!cats_tta_encode(x, frames, &c, &p, &n, NULL));
    cats_audio a;
    cats_tta_stream *s = cats_tta_stream_open(p, n, &a);
    assert(s && a.frames == frames && a.bits == bits && a.channels == ch);
    assert(cats_tta_stream_read(s, frames, y) == frames && !memcmp(x, y, frames * ch * sizeof *x));
    for (unsigned i = 0; i < 16; ++i) {
        size_t at = (full - 9 + i * 7919u) % frames, len = frames-at < 513 ? frames-at : 513;
        assert(!cats_tta_stream_seek(s, at));
        assert(cats_tta_stream_read(s, 513, y) == len && !memcmp(x+at*ch, y, len*ch*sizeof *y));
        assert(cats_tta_stream_tell(s) == at + len);
    }
    size_t off = s->offset[1];
    cats_tta_stream_close(s);
    p[off] ^= 1;
    assert(cats_tta_audio_decode(p, n, &a) != 0 && !a.pcm);
    s = cats_tta_stream_open(p, n, &a);
    assert(s && cats_tta_stream_read(s, frames, y) == full);
    assert(!memcmp(x, y, full*ch*sizeof *y));
    assert(!cats_tta_stream_seek(s, 2*full));
    assert(cats_tta_stream_read(s, 513, y) == 133 && !memcmp(x+2*full*ch, y, 133*ch*sizeof *y));
    cats_tta_stream_close(s);
    p[22] ^= 1;
    assert(!cats_tta_stream_open(p, n, &a));
    free(x); free(y); free(p);
    printf("TTA %u bit %u channels OK\n", bits, ch);
}

/* Two silent APE 3.99 frames with offsets relative to MAC, including a short tail. */
static void ape(void)
{
    uint8_t file[108] = {'M','A','C',' ',0x96,0x0f};
    file[8] = 52; file[12] = 24; file[16] = 8; file[24] = 24;
    file[52] = 0xe8; file[53] = 3;
    file[56] = 16; file[60] = 3; file[64] = 2;
    file[68] = 24; file[70] = 2; file[72] = 0x80; file[73] = 0xbb;
    file[76] = 84; file[80] = 96;
    file[87] = file[99] = 128;
    file[88] = file[100] = 3;
    uint8_t *p = tagged(file, sizeof file);
    size_t n = sizeof file + sizeof tag;
    cats_audio a;
    assert(!cats_ape_audio_decode(p, n, &a));
    assert(a.frames == 19 && a.bits == 24 && a.channels == 2);
    for (unsigned i = 0; i < 38; i++) assert(!a.pcm[i]);
    free(a.pcm);
    cats_ape_stream *s = cats_ape_stream_open(p, n, &a);
    assert(s);
    cats_ape_stream_seek(s, 15);
    int32_t tail[10];
    assert(cats_ape_stream_read(s, 5, tail) == 4);
    for (unsigned i = 0; i < 8; i++) assert(!tail[i]);
    cats_ape_stream_close(s);
    p[sizeof tag + 60] = 17;
    assert(!cats_ape_stream_open(p, n, &a));
    free(p);
    puts("Tagged APE and seek OK");
}

int main(void)
{
    for (unsigned bits = 8; bits <= 32; bits += 8) integers(bits);
    hybrid(16);
    hybrid(24);
    hybrid(32);
    floating();
    tta_stream(8, 1); tta_stream(16, 2); tta_stream(24, 6);
    ape();
    return 0;
}

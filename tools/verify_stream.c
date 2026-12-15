/* cc -O1 -Icats-codec tools/verify_stream.c -lm -o /tmp/verify_stream */
#include <assert.h>
#include <stdio.h>
#define CATS_AUDIO_DECODE_BITS 32
#include "cats_flac.h"
#include "cats_aac.h"
#include "cats_vorbis.h"

static int ogg(cats_audio in)
{
    uint8_t *p = NULL;
    size_t n, count;
    double *ref = NULL, buf[257 * 2];
    cats_audio info;
    cats_vorbis_decode_info vi;
    assert(!cats_vorbis_audio_encode(&in, NULL, &p, &n));
    assert(!cats_vorbis_decode_ogg_f64(p, n, 65536, &ref, &count, &vi));
    cats_vorbis_stream *s = cats_vorbis_stream_open(p, n, &info);
    assert(s && info.frames == in.frames && count == in.frames * 2);
    size_t errors = 0;
    for (size_t at = 0; at < in.frames;) {
        size_t got = cats_vorbis_stream_read_f64(s, 257, buf);
        assert(got && got <= in.frames - at);
        for (size_t i = 0; i < got * 2; i++) errors += buf[i] != ref[at * 2 + i];
        at += got;
    }
    assert(!cats_vorbis_stream_seek(s, 0));
    assert(cats_vorbis_stream_read_f64(s, 1, buf) == 1);
    errors += memcmp(buf, ref, 2 * sizeof(double)) != 0;
    for (unsigned j = 0; j < 32; ++j) {
        size_t at = (7919u*j + 31) % in.frames;
        size_t take = in.frames - at < 257 ? in.frames - at : 257;
        assert(!cats_vorbis_stream_seek(s, at));
        assert(cats_vorbis_stream_read_f64(s, 257, buf) == take);
        errors += memcmp(buf, ref + 2*at, take * 2 * sizeof(double)) != 0;
    }
    printf("Vorbis %zu frames: %zu mismatches including rewind\n", (size_t)in.frames, errors);
    cats_vorbis_stream_close(s);
    if (in.frames == 8192) {
        /* A cut Ogg stream keeps the original nonzero granule origin. */
        for (size_t off = 0; off < n;) {
            uint8_t *page = p + off;
            size_t size = 27 + page[26];
            for (unsigned j = 0; j < page[26]; ++j) size += page[27+j];
            uint64_t g = cats_vorbis__le(page + 6, 8);
            if (g && g != UINT64_MAX) {
                cats_vorbis__write_le(page+6, g+137, 8);
                cats_vorbis__write_le(page+22, cats_vorbis__page_crc(page,size), 4);
            }
            off += size;
        }
        s = cats_vorbis_stream_open(p,n,&info);
        assert(s && s->goff == 137 && info.frames == in.frames);
        double *cut = NULL;
        assert(!cats_vorbis_decode_ogg_f64(p,n,65536,&cut,&count,&vi));
        assert(count == in.frames*2 && !memcmp(cut, ref, count*sizeof *ref));
        free(cut);
        assert(!cats_vorbis_stream_seek(s, in.frames-127));
        assert(cats_vorbis_stream_read_f64(s,257,buf) == 127);
        assert(!memcmp(buf,ref+count-254,254*sizeof *ref));
        cats_vorbis_stream_close(s);
    }
    free(p);
    free(ref);
    return errors != 0;
}

static void adts(cats_audio in)
{
    uint8_t *p;
    size_t n, first;
    unsigned fi, cfg;
    assert(!cats_aac_audio_encode(&in, NULL, &p, &n));
    assert(!cats_aac__adts_header(p, n, &fi, &cfg, &first));
    const uint8_t tag[] = {'I','D','3',4,0,16,0,0,0,1,0,'3','D','I',4,0,16,0,0,0,1};
    size_t bytes = n + 2*sizeof tag + 128;
    uint8_t *file = calloc(bytes, 1);
    assert(file);
    memcpy(file, tag, sizeof tag);
    memcpy(file + sizeof tag, p, first);
    memcpy(file + sizeof tag + first, tag, sizeof tag);
    memcpy(file + 2*sizeof tag + first, p+first, n-first);
    memcpy(file + bytes - 128, "TAG", 3);
    cats_audio plain, tagged;
    assert(!cats_aac_audio_decode(p, n, &plain));
    assert(!cats_aac_audio_decode(file, bytes, &tagged));
    assert(tagged.frames == plain.frames && !memcmp(plain.pcm, tagged.pcm, plain.frames*2*sizeof(int32_t)));
    cats_m4s_audio *s = cats_m4s_audio_open_adts(file, bytes);
    assert(s && s->length == plain.frames && s->ch == 2);
    double buf[514];
    for (size_t i = 0; i < 64; ++i) {
        size_t at = (i*7919) % plain.frames;
        size_t len = plain.frames-at < 257 ? plain.frames-at : 257;
        if (i) cats_m4s_audio_seek(s, at);
        assert(cats_m4s_audio_read_f64(s, buf, 257) == len);
        for (size_t j = 0; j < len*2; ++j) {
            double q = floor(buf[j]*2147483648.0+0.5);
            assert(plain.pcm[2*at+j] == fmax(INT32_MIN, fmin(INT32_MAX, q)));
        }
    }
    cats_m4s_audio_close(s);
    file[6] = 128;
    assert(!cats_m4s_audio_open_adts(file, bytes));
    free(plain.pcm); free(tagged.pcm); free(file); free(p);
    puts("Tagged ADTS and 64 seeks OK");
}

static int m4a(cats_audio in)
{
    uint8_t *p = NULL;
    size_t n;
    assert(!cats_aac_m4a_audio_encode(&in, NULL, &p, &n));
    /* No edit list: expose the first overlap block as on an untrimmed track. */
    for (size_t i = 4; i + 4 <= n; i++) {
        if (!memcmp(p + i, "edts", 4)) { memcpy(p + i, "free", 4); break; }
    }
    cats_m4s_audio *s = cats_m4s_audio_open(p, n);
    assert(s && s->start == 0 && s->ch == 2);
    size_t frames = cats_m4s_audio_frames(s);
    double *ref = malloc(frames * 2 * sizeof(double)), buf[2048];
    assert(ref && cats_m4s_audio_read_f64(s, ref, frames) == frames);
    cats_m4s_audio_seek(s, frames / 2);
    assert(cats_m4s_audio_read_f64(s, buf, 1024) == 1024);
    cats_m4s_audio_seek(s, 0);
    assert(cats_m4s_audio_read_f64(s, buf, 1024) == 1024);
    size_t rewind = 0, errors = 0;
    for (size_t i = 0; i < 2048; i++) rewind += buf[i] != ref[i];
    cats_audio out;
    assert(!cats_aac_audio_decode(p, n, &out) && out.frames == frames && out.bits == 32);
    for (size_t i = 0; i < frames * 2; i++) {
        double q = floor(ref[i] * 2147483648.0 + 0.5);
        errors += out.pcm[i] != fmax(INT32_MIN, fmin(INT32_MAX, q));
    }
    printf("AAC %zu frames: %zu rewind mismatches, %zu S32 mismatches\n", frames, rewind, errors);
    free(out.pcm);
    free(ref);
    cats_m4s_audio_close(s);
    free(p);
    return rewind || errors;
}

static void pns(unsigned sparse)
{
    uint8_t adts[32 * 14] = {0};
    for (unsigned k = 0; k < 32; ++k) {
        uint8_t *p = adts + 14*k;
        cats_aac__adts(p, 3, 1, 14);
        cats_aac__bw b = {p+7, 7, 0, 0};
        cats_aac__put(&b, 7, 0);
        cats_aac__put(&b, 8, 160);
        cats_aac__put(&b, 11, 2);
        /* One long-window noise band, interspersed with silent AUs. */
        if (sparse && k % 5 != 3) {
            cats_aac__put(&b, 4, 0);
            cats_aac__put(&b, 5, 1);
            cats_aac__put(&b, 3, 0);
            cats_aac__put(&b, 3, 6); /* one-byte fill element */
            cats_aac__put(&b, 4, 1);
            cats_aac__put(&b, 8, 0);
            cats_aac__put(&b, 3, 7);
            continue;
        }
        cats_aac__put(&b, 4, 13);
        cats_aac__put(&b, 5, 1);
        cats_aac__put(&b, 9, 256);
        cats_aac__put(&b, 3, 0);
        cats_aac__put(&b, 3, 7);
        assert(!b.bad);
    }
    uint8_t *file;
    size_t bytes;
    assert(!cats_aac_mux_m4a(adts, sizeof adts, 0, 0, &file, &bytes, NULL));
    cats_m4s_audio *s = cats_m4s_audio_open(file, bytes);
    assert(s && s->length == 32768);
    double ref[32768], buf[6144];
    assert(cats_m4s_audio_read_f64(s, ref, 32768) == 32768);
    cats_m4s_audio_close(s);
    s = cats_m4s_audio_open(file, bytes);
    assert(s);
    for (unsigned i = 0; i < 64; i++) {
        unsigned at = (19001 + 7919*i) % 26624;
        cats_m4s_audio_seek(s, at);
        assert(cats_m4s_audio_read_f64(s, buf, 6144) == 6144);
        assert(!memcmp(buf, ref+at, sizeof buf));
    }
    cats_m4s_audio_close(s);
    free(file);
    puts("AAC PNS seek OK");
}

int main(void)
{
    pns(0);
    pns(1);
    int32_t samples[16384];
    cats_audio in = {0};
    in.channels = 2;
    in.sample_rate = 48000;
    in.bits = 16;
    in.pcm = samples;
    for (size_t i = 0; i < 8192; i++) {
        samples[2*i] = (int32_t)(9000 * cos(i * 0.091));
        samples[2*i+1] = (int32_t)(6000 * sin(i * 0.13));
    }
    const size_t lengths[] = {127, 767, 1024, 1025, 4097, 8192};
    int failed = 0;
    for (size_t i = 0; i < sizeof lengths / sizeof *lengths; i++) {
        in.frames = lengths[i];
        failed |= ogg(in);
    }
    adts(in);
    return failed | m4a(in);
}

/* cc -O1 -Icats-codec tools/verify_containers.c -lm -o /tmp/verify_containers */
#include <stdio.h>
#include <assert.h>
#include "cats_opus.h"
#include "cats_alac.h"
#include "cats_caf.h"
#include "cats_speex.h"

static uint8_t file[65536];
static size_t bytes;
static int page(void *unused, const uint8_t *p, size_t n)
{
  (void)unused;
  assert(n <= sizeof file - bytes);
  memcpy(file + bytes, p, n);
  bytes += n;
  return 0;
}
static void caf(unsigned bits, unsigned width, unsigned floating, unsigned be)
{
  cats_caf_pcm_config_v1755 c = {48000, 2, bits, floating, be, width, 0};
  size_t len;
  assert(!cats_caf_pcm_header_v1755(&c, 64, file, sizeof file, &len));
  int32_t expected[128];
  for (unsigned i = 0; i < 128; i++) {
    uint64_t raw;
    if (floating) {
      double v = (int)(i - 64) / 64.0 + 0.000000003;
      if (bits == 32) {
        float f = (float)v;
        uint32_t u;
        memcpy(&u, &f, 4);
        raw = u;
        v = f;
      } else memcpy(&raw, &v, 8);
      expected[i] = (int32_t)floor(v * 2147483648.0 + 0.5);
    } else {
      int64_t sign = INT64_C(1) << (bits-1);
      int64_t value = i == 0 ? -sign : i == 1 ? sign-1 : i == 2 ? -1 : i == 3 ? 1 :
          (int64_t)((i * 2654435761u) & (2*sign-1)) - sign;
      expected[i] = (int32_t)value;
      raw = (uint64_t)value << (8*width-bits);
    }
    for (unsigned j = 0; j < width; j++) file[len++] = (uint8_t)(raw >> (8 * (be ? width-1-j : j)));
  }
  cats_audio a;
  assert(!cats_caf_audio_decode(file, len, &a));
  assert(a.frames == 64 && a.channels == 2 && a.bits == (floating ? 32 : bits));
  assert(!memcmp(a.pcm, expected, sizeof expected));
  free(a.pcm);
  assert(cats_caf_audio_decode(file, len-1, &a) != 0);
}

static void alac(unsigned bits)
{
  cats_audio in = {0}, out;
  int32_t x[8198], tail[10];
  in.channels = 2;
  in.frames = 4099;
  in.bits = bits;
  in.sample_rate = 48000;
  in.pcm = x;
  for (unsigned i = 0; i < 8198; i++) x[i] = (int32_t)(i*2654435761u) >> (32-bits);
  uint8_t *p;
  size_t n;
  assert(!cats_alac_audio_encode(&in, NULL, &p, &n));
  assert(!cats_alac_audio_decode(p, n, &out));
  assert(out.bits == bits && out.frames == in.frames && !memcmp(x, out.pcm, sizeof x));
  free(out.pcm);
  cats_alac_stream *s = cats_alac_stream_open(p, n, &out);
  assert(s && !cats_alac_stream_seek(s, 4094));
  assert(cats_alac_stream_read(s, 5, tail) == 5 && !memcmp(x+8188, tail, sizeof tail));
  cats_alac_stream_close(s);
  free(p);
}

static int write_alac(void *ctx, uint64_t offset, const uint8_t *data, size_t n)
{
  (void)ctx;
  if (offset > sizeof file || n > sizeof file - offset) return -1;
  memcpy(file + offset, data, n);
  if (offset + n > bytes) bytes = offset + n;
  return 0;
}

static void alac_variable(unsigned bits, unsigned format)
{
  const unsigned sizes[] = {512, 137, 1, 512, 255, 33};
  int32_t x[2900], buf[2900];
  cats_alac_config cfg = {48000, 2, bits, 512};
  cats_alac_file_encoder *enc;
  bytes = 0;
  assert(!cats_alac_file_init(&enc, &cfg, format, 0, 0, write_alac, NULL));
  size_t frames = 0;
  for (unsigned i = 0; i < 2900; i++) x[i] = (int32_t)(i*2654435761u) >> (32-bits);
  for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++) {
    assert(!cats_alac_file_push(enc, x + frames*2, sizes[i]*2));
    frames += sizes[i];
  }
  assert(!cats_alac_file_finish(enc, NULL));
  cats_alac_file_destroy(enc);
  cats_audio a;
  assert(!cats_alac_audio_decode(file, bytes, &a));
  assert(a.frames == frames && a.bits == bits && !memcmp(a.pcm, x, sizeof x));
  free(a.pcm);
  if (format == CATS_ALAC_FILE_M4A) {
    cats_alac_stream *s = cats_alac_stream_open(file, bytes, &a);
    assert(s && a.frames == frames);
    assert(cats_alac_stream_read(s, frames, buf) == frames && !memcmp(buf, x, sizeof x));
    for (size_t i = 0; i < frames; i += 17) {
      size_t at = (i * 137) % frames, len = frames-at < 97 ? frames-at : 97;
      assert(!cats_alac_stream_seek(s, at));
      assert(cats_alac_stream_read(s, 97, buf) == len);
      assert(!memcmp(buf, x+at*2, len*2*sizeof *buf));
    }
    cats_alac_stream_close(s);
  }
  bytes = 0;
}

static void caf_gapless(void)
{
  const int high[] = {16818, 18500, 20350, 22385, 24623};
  for (int i = 0; i < 5; ++i) assert(cats_native_ima_qt_steps()[81+i] == high[i]);
  cats_native_ima_qt_state st = {32760, 88, 1};
  assert(cats_native_ima_qt_nibble(&st, 7) == 32767 && st.predictor == 32767);
  st.predictor = -32760;
  assert(cats_native_ima_qt_nibble(&st, 15) == -32768 && st.predictor == -32768);
  int16_t x[384];
  for (int i = 0; i < 384; ++i) x[i] = (int16_t)(i * 319);
  for (int mode = 0; mode < 4; ++mode) {
    size_t n;
    cats_audio all, cut;
    if (!mode) assert(!cats_caf_encode_ima4(x, 192, 2, 44100, file, sizeof file, &n));
    else if (mode == 3) assert(!cats_caf_encode(x, 192, 2, 44100, file, sizeof file, &n));
    else assert(!cats_caf_encode_g711(x, 192, 2, 44100, mode-1, file, sizeof file, &n));
    assert(!cats_caf_audio_decode(file, n, &all) && all.frames == 192);
    if (mode == 1 || mode == 2) file[51] = 0;
    size_t at = mode & 1 ? 52 : n;
    memmove(file + at + 36, file + at, n - at);
    uint8_t *p = file + at;
    memcpy(p, "pakt", 4);
    cats_caf_pcm_put_v1755(p+4, 8, 24);
    cats_caf_pcm_put_v1755(p+12, 8, mode ? 192 : 3);
    cats_caf_pcm_put_v1755(p+20, 8, 109);
    cats_caf_pcm_put_v1755(p+28, 4, 69);
    cats_caf_pcm_put_v1755(p+32, 4, 14);
    assert(!cats_caf_audio_decode(file, n+36, &cut) && cut.frames == 109);
    assert(!memcmp(cut.pcm, all.pcm+138, 218*sizeof *cut.pcm));
    free(cut.pcm);
    p[35]++;
    assert(!cats_caf_audio_decode(file, n+36, &cut) && cut.frames == 192);
    assert(!memcmp(cut.pcm, all.pcm, 384*sizeof *cut.pcm));
    free(cut.pcm);
    free(all.pcm);
  }
  puts("CAF packet trimming OK");
}

int main(void)
{
  caf_gapless();
  cats_audio a;
  for (unsigned be = 0; be < 2; be++) {
    caf(16,2,0,be); caf(20,3,0,be); caf(24,3,0,be); caf(24,4,0,be);
    caf(32,4,0,be); caf(32,4,1,be); caf(64,8,1,be);
  }
  puts("CAF OK");
  for (unsigned b = 16; b <= 32; b += b == 24 ? 8 : 4) {
    alac_variable(b, CATS_ALAC_FILE_M4A);
    alac_variable(b, CATS_ALAC_FILE_CAF);
  }
  alac(16); alac(20); alac(24); alac(32);
  puts("ALAC OK");
  float x[1237], ref[1237];
  int16_t y[1237], decoded[1237];
  for (int i = 0; i < 1237; i++) {
    x[i] = (float)(0.25 * sin(i * 0.1));
    y[i] = (int16_t)(x[i] * 32768);
  }
  size_t got;
  cats_opus_ogg_info info;
  assert(!cats_opus_encode_mono_ogg_nb2p5_f32(x, 1237, 64, 123, file, sizeof file, &bytes));
  assert(!cats_opus_ogg_decode_f32(file, bytes, ref, 1237, &got, &info));
  assert(!cats_opus_audio_decode(file, bytes, &a));
  assert(got == 1237 && a.frames == got && a.channels == 1 && a.sample_rate == 48000 && a.bits == 32);
  for (size_t i = 0; i < got; i++) assert(a.pcm[i] == floor(ref[i] * 2147483648.0 + 0.5));
  free(a.pcm);
  float pair[2474], stereo[2474];
  for (size_t i = 0; i < 1237; i++) { pair[2*i] = x[i]; pair[2*i+1] = -x[i]; }
  assert(!cats_opus_encode_stereo_ogg_profile2p5_group_f32(pair, 1237, 2, 64, 13, 456, file, sizeof file, &bytes));
  assert(!cats_opus_ogg_decode_f32(file, bytes, stereo, 2474, &got, &info));
  assert(!cats_opus_audio_decode(file, bytes, &a));
  assert(got == 1237 && a.frames == got && a.channels == 2 && a.sample_rate == 48000);
  for (size_t i = 0; i < 2474; i++) assert(a.pcm[i] == floor(stereo[i] * 2147483648.0 + 0.5));
  free(a.pcm);
  puts("Opus OK");
  unsigned modes[] = {1,2,3,4,8};
  for (unsigned k = 0; k < 5; k++) {
    bytes = 0;
    assert(!cats_speex_encode(y, 1237, modes[k], 345, page, NULL));
    assert(!cats_speex_decode(file, bytes, modes[k], decoded, 1237, &got));
    assert(!cats_speex_audio_decode(file, bytes, &a));
    assert(got == 1237 && a.frames == got && a.channels == 1 && a.sample_rate == 8000 && a.bits == 16);
    for (size_t i = 0; i < got; i++) assert(a.pcm[i] == decoded[i]);
    free(a.pcm);
    printf("Speex %u OK\n", modes[k]);
  }
  return 0;
}

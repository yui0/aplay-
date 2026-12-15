/* cc -O1 -Icats-codec tools/verify_flac.c -lm -o /tmp/verify_flac */
#include <assert.h>
#include <stdio.h>
#include "cats_flac.h"

static uint8_t file[500000], packet[200000];
static int32_t x[40000], y[40000];

static void check(unsigned bits)
{
  size_t n;
  cats_audio a;
  for (unsigned i = 0; i < 40000; ++i)
    x[i] = (int32_t)(i*i*2654435761u) >> (32-bits);
  assert(!cats_flac_ogg_encode(x, 20000, 2, bits, 96000, 16384, 0, 42,
                              packet, sizeof packet, file, sizeof file, &n));
  assert(!cats_flac_audio_decode(file, n, &a));
  assert(a.frames == 20000 && a.bits == bits && a.channels == 2 && a.sample_rate == 96000);
  assert(!memcmp(a.pcm, x, sizeof x));
  free(a.pcm);
  /* libFLAC can leave the number of following header packets unknown. */
  cats_native_ogg_page page;
  assert(!cats_native_ogg_parse(file, n, &page, 1));
  file[page.header_size + 7] = file[page.header_size + 8] = 0;
  uint32_t crc = cats_native_ogg_crc(file, page.page_size);
  for (unsigned i = 0; i < 4; ++i) file[22+i] = (uint8_t)(crc >> (8*i));
  assert(!cats_flac_audio_decode(file, n, &a));
  assert(a.frames == 20000 && !memcmp(a.pcm, x, sizeof x));
  free(a.pcm);
  file[n-1] ^= 1;
  assert(cats_flac_audio_decode(file, n, &a) != 0 && !a.pcm);
  const uint8_t tags[] = {'I','D','3',3,0,0,0,0,0,1,0,
                          'I','D','3',4,0,16,0,0,0,0,'3','D','I',4,0,16,0,0,0,0};
  memcpy(file, tags, sizeof tags);
  assert(!cats_flac_encode(x, 20000, 2, bits, 96000, 4096, 0,
                          file + sizeof tags, sizeof file - sizeof tags, &n));
  n += sizeof tags;
  assert(!cats_flac_audio_decode(file, n, &a));
  assert(a.frames == 20000 && !memcmp(a.pcm, x, sizeof x));
  free(a.pcm);
  cats_flac_stream *s = cats_flac_stream_open(file, n, &a);
  assert(s && cats_flac_stream_read(s, 20000, y) == 20000 && !memcmp(y, x, sizeof x));
  for (unsigned i = 0; i < 64; ++i) {
    size_t pos = (i * 7919u) % 20000, len = 20000-pos < 513 ? 20000-pos : 513;
    assert(!cats_flac_stream_seek(s, pos));
    assert(cats_flac_stream_read(s, 513, y) == len && !memcmp(y, x+2*pos, 2*len*sizeof *y));
  }
  cats_flac_stream_close(s);
  s = cats_flac_stream_open(file, n-1, &a);
  assert(s && cats_flac_stream_read(s, 20000, y) == 16384);
  assert(!memcmp(y, x, 32768*sizeof *y) && !cats_flac_stream_read(s, 1, y));
  cats_flac_stream_close(s);
  /* MP4 keeps the FLAC frames unchanged, including their CRCs. */
  size_t mp4_n, restored;
  static uint8_t mp4[500000];
  assert(!cats_flac_mp4_wrap(file + sizeof tags, n - sizeof tags, mp4, sizeof mp4, &mp4_n));
  assert(!cats_flac_mp4_unwrap(mp4, mp4_n, packet, sizeof packet, &restored));
  assert(restored == n - sizeof tags && !memcmp(packet, file + sizeof tags, restored));
  assert(!cats_flac_audio_decode(mp4, mp4_n, &a));
  assert(a.frames == 20000 && a.bits == bits && a.channels == 2 && a.sample_rate == 96000);
  assert(!memcmp(a.pcm, x, sizeof x));
  free(a.pcm);
  cats_fmp4_span src = {mp4, mp4_n}, meta, table, media;
  unsigned scale;
  assert(!cats_fmp4_track(src, &table, &meta, &scale));
  size_t hash = (size_t)(meta.p - mp4) + 22;
  mp4[hash] ^= 1;
  assert(cats_flac_audio_decode(mp4, mp4_n, &a) != 0 && !a.pcm && !a.frames);
  mp4[hash] ^= 1;
  assert(!cats_fmp4_find(src, "mdat", &media));
  mp4[media.p - mp4 + media.n - 1] ^= 1;
  assert(cats_flac_audio_decode(mp4, mp4_n, &a) != 0 && !a.pcm && !a.frames);
  file[21] = 0;
  assert(!cats_flac_stream_open(file, n, &a));
  printf("FLAC %u bit OK\n", bits);
}
int main(void)
{
  check(16); check(20); check(24); check(32);
}

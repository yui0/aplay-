// asf_demux.h - minimal ASF (WMA) demuxer: finds the audio stream's WAVEFORMATEX and
// reassembles the media objects (one WMA block each) from the data packets.
// MPL-2.0.  Single header; define nothing, just include.
#ifndef ASF_DEMUX_H
#define ASF_DEMUX_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	unsigned tag, channels, rate, avg_bytes, align, bits, extra_size;
	const uint8_t *extra;
	uint64_t duration_100ns; /* play duration from File Properties (0 if unknown) */
	/* media objects: offsets into one malloc'd buffer */
	uint8_t *buf;
	size_t *off, *len;
	size_t count, cap, used;
} asf_audio;

static const uint8_t asf_g_header[16] = {0x30,0x26,0xb2,0x75,0x8e,0x66,0xcf,0x11,0xa6,0xd9,0x00,0xaa,0x00,0x62,0xce,0x6c};
static const uint8_t asf_g_fileprop[16] = {0xa1,0xdc,0xab,0x8c,0x47,0xa9,0xcf,0x11,0x8e,0xe4,0x00,0xc0,0x0c,0x20,0x53,0x65};
static const uint8_t asf_g_stream[16] = {0x91,0x07,0xdc,0xb7,0xb7,0xa9,0xcf,0x11,0x8e,0xe6,0x00,0xc0,0x0c,0x20,0x53,0x65};
static const uint8_t asf_g_audio[16] = {0x40,0x9e,0x69,0xf8,0x4d,0x5b,0xcf,0x11,0xa8,0xfd,0x00,0x80,0x5f,0x5c,0x44,0x2b};
static const uint8_t asf_g_data[16] = {0x36,0x26,0xb2,0x75,0x8e,0x66,0xcf,0x11,0xa6,0xd9,0x00,0xaa,0x00,0x62,0xce,0x6c};

static uint64_t asf__le(const uint8_t *p, int n)
{
	uint64_t v = 0;
	while (n--) v = (v << 8) | p[n];
	return v;
}
static int asf__tsz(int t) { return t == 3 ? 4 : t; } /* 0,1,2 bytes / 3 = DWORD */

static void asf_free(asf_audio *a)
{
	free(a->buf);
	free(a->off);
	free(a->len);
	memset(a, 0, sizeof *a);
}

/* Returns 0 on success.  The media objects stay owned by `a` (asf_free). */
static int asf_demux(const uint8_t *d, size_t n, asf_audio *a)
{
	size_t pos, hdr_end, pk = 0, stream_off = 0;
	unsigned astream = 0;
	uint64_t packets = 0, i;
	memset(a, 0, sizeof *a);
	if (n < 30 + 50 || memcmp(d, asf_g_header, 16)) return -1;
	hdr_end = (size_t)asf__le(d + 16, 8);
	if (hdr_end > n) return -1;
	for (pos = 30; pos + 24 <= hdr_end;) {
		size_t sz = (size_t)asf__le(d + pos + 16, 8);
		if (sz < 24 || pos + sz > hdr_end) break;
		if (!memcmp(d + pos, asf_g_fileprop, 16) && sz >= 104) {
			a->duration_100ns = asf__le(d + pos + 64, 8);
			pk = (size_t)asf__le(d + pos + 92, 4);
		} else if (!memcmp(d + pos, asf_g_stream, 16) && sz >= 78 + 18 && !memcmp(d + pos + 24, asf_g_audio, 16) && !a->tag) {
			const uint8_t *f = d + pos + 78;
			a->tag = (unsigned)asf__le(f, 2);
			a->channels = (unsigned)asf__le(f + 2, 2);
			a->rate = (unsigned)asf__le(f + 4, 4);
			a->avg_bytes = (unsigned)asf__le(f + 8, 4);
			a->align = (unsigned)asf__le(f + 12, 2);
			a->bits = (unsigned)asf__le(f + 14, 2);
			a->extra_size = (unsigned)asf__le(f + 16, 2);
			if (18 + a->extra_size > sz - 78) a->extra_size = 0;
			a->extra = f + 18;
			astream = (unsigned)asf__le(d + pos + 72, 2) & 0x7f;
		}
		pos += sz;
	}
	if (!a->tag || !pk || !a->align) return -1;
	/* data object follows the header */
	if (hdr_end + 50 > n || memcmp(d + hdr_end, asf_g_data, 16)) return -1;
	packets = asf__le(d + hdr_end + 40, 8);
	stream_off = hdr_end + 50;
	a->cap = 1024;
	a->off = (size_t *)malloc(a->cap * sizeof *a->off);
	a->len = (size_t *)malloc(a->cap * sizeof *a->len);
	a->buf = (uint8_t *)malloc(n); /* media payload is never larger than the file */
	if (!a->off || !a->len || !a->buf) { asf_free(a); return -1; }
	{
		size_t cur_start = 0, cur_len = 0, cur_size = 0;
		int cur_obj = -1;
		for (i = 0; (!packets || i < packets) && stream_off + pk <= n; i++, stream_off += pk) {
			const uint8_t *p = d + stream_off;
			size_t q = 0, end = pk, padding = 0;
			unsigned lflags, pflags, count = 1, ltype = 0;
			if (p[0] & 0x80) q = 1 + (p[0] & 0x0f);
			lflags = p[q++];
			pflags = p[q++];
			q += asf__tsz((lflags >> 5) & 3);  /* packet length */
			q += asf__tsz((lflags >> 1) & 3);  /* sequence */
			padding = (size_t)asf__le(p + q, asf__tsz((lflags >> 3) & 3));
			q += asf__tsz((lflags >> 3) & 3);
			q += 6; /* send time + duration */
			if (padding > pk) padding = 0;
			end = pk - padding;
			if (lflags & 1) {
				unsigned pf = p[q++];
				count = pf & 0x3f;
				ltype = (pf >> 6) & 3;
			}
			while (count--) {
				unsigned sn, objn;
				size_t offset, replen, plen;
				if (q + 1 > end) break;
				sn = p[q++] & 0x7f;
				objn = (unsigned)asf__le(p + q, asf__tsz((pflags >> 4) & 3));
				q += asf__tsz((pflags >> 4) & 3);
				offset = (size_t)asf__le(p + q, asf__tsz((pflags >> 2) & 3));
				q += asf__tsz((pflags >> 2) & 3);
				replen = (size_t)asf__le(p + q, asf__tsz(pflags & 3));
				q += asf__tsz(pflags & 3);
				if (q + replen > end) break;
				if (replen == 1) { q += replen; plen = 0; goto skip; } /* compressed payloads: unsupported */
				{
					size_t objsize = replen >= 8 ? (size_t)asf__le(p + q, 4) : 0;
					q += replen;
					if (lflags & 1) {
						plen = (size_t)asf__le(p + q, asf__tsz(ltype));
						q += asf__tsz(ltype);
					} else plen = end - q;
					if (q + plen > end) break;
					if (sn == astream) {
						if ((int)objn != cur_obj || offset == 0) {
							cur_obj = (int)objn;
							cur_start = a->used;
							cur_len = 0;
							cur_size = objsize;
						}
						if (offset == cur_len) {
							memcpy(a->buf + a->used, p + q, plen);
							a->used += plen;
							cur_len += plen;
							if (cur_len >= cur_size && cur_size) {
								if (a->count == a->cap) {
									a->cap *= 2;
									a->off = (size_t *)realloc(a->off, a->cap * sizeof *a->off);
									a->len = (size_t *)realloc(a->len, a->cap * sizeof *a->len);
								}
								a->off[a->count] = cur_start;
								a->len[a->count++] = cur_len;
								cur_obj = -1;
							}
						}
					}
				}
			skip:
				q += plen;
			}
		}
	}
	return a->count ? 0 : (asf_free(a), -1);
}
#endif

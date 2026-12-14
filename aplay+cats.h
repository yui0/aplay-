// aplay+cats.h - FLAC / MP3 / Vorbis / AAC decoding through cats-codec.
//
// Included from aplay+engine.h (implementation part) when one of
//   USE_CATS_CODEC (all)  USE_CATS_FLAC  USE_CATS_MP3  USE_CATS_VORBIS  USE_CATS_AAC  USE_CATS_WMA
// is defined (see `make CODEC=cats`).  The file is decoded completely into memory by
// cats_<codec>_audio_decode() and played from that buffer, so seeking is exact.
// Used to listen-check the cats-codec decoders against the codec/ implementations.
#ifndef APLAY_CATS_H
#define APLAY_CATS_H

#if defined(USE_CATS_FLAC) || defined(USE_CATS_MP3) || defined(USE_CATS_VORBIS) || defined(USE_CATS_AAC) || defined(USE_CATS_WMA) || defined(USE_CATS_EXTRA)

#include "cats-codec/cats_flac.h"
#include "cats-codec/cats_mpeg_audio.h"
#include "cats-codec/cats_vorbis.h"
#include "cats-codec/cats_aac.h"
#include "cats-codec/cats_wma.h"
#include "cats-codec/cats_wmav.h"
#include "cats-codec/cats_stereo.h"
#include "cats-codec/cats_bwe.h"
#ifdef USE_CATS_EXTRA
#include "cats-codec/cats_ape.h"
#endif

static uint8_t *aplay_cats_slurp(const char *name, size_t *len)
{
	FILE *f = fopen(name, "rb");
	long n;
	uint8_t *buf;
	*len = 0;
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET)) {
		fclose(f);
		return NULL;
	}
	buf = (uint8_t *)malloc((size_t)n);
	if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*len = (size_t)n;
	return buf;
}

/* Streaming playback (FLAC / MP3): the player reads straight from a cats stream instead of a
 * fully decoded image, so playback starts at once.  Only one stream is open at a time. */
/* Sample width the codecs hand to the output stage: 32 widens every decoder to full-scale int32
 * (lossless sources are shifted up exactly, lossy float decoders are scaled to 2^31); 24 keeps the
 * native widths (lossy decoders at 24 bit).  All bit reduction happens in aplay_cats_chunk. */
#ifndef APLAY_PCM_BITS
#define APLAY_PCM_BITS 32
#endif
static struct {
	unsigned srcbits;   /* significant bits of the decoder output */
	int exact;          /* integer source of 16 bit or less: reaches a 16 bit device unchanged */
	void *s;           /* cats_flac_stream* or cats_mp3_stream* */
	int kind;          /* 1 flac, 2 mp3 */
	uint8_t *data;     /* file image (owned) */
	int32_t *buf;      /* read buffer */
	double *dbuf;      /* double read buffer: the player processes double samples */
	size_t dcap;
	size_t bufcap;
	uint64_t pos;      /* next frame (AAC) */
	uint64_t base;     /* first frame of the segment being played (CUE track) */
} aplay_st;

/* PCM WAV image (CUE): samples are read in place from the file image, no decoding */
typedef struct { const uint8_t *pcm; uint64_t frames; unsigned ch, bps; } aplay_wavs;

static void aplay_stream_close(void)
{
	if (!aplay_st.s && !aplay_st.data) return;
#ifdef USE_CATS_FLAC
	if (aplay_st.kind == 1) cats_flac_stream_close((cats_flac_stream *)aplay_st.s);
#endif
#ifdef USE_CATS_MP3
	if (aplay_st.kind == 2) cats_mp3_stream_close((cats_mp3_stream *)aplay_st.s);
#endif
#ifdef USE_CATS_VORBIS
	if (aplay_st.kind == 3) cats_vorbis_stream_close((cats_vorbis_stream *)aplay_st.s);
#endif
#ifdef USE_CATS_AAC
	if (aplay_st.kind == 4) cats_m4s_audio_close((cats_m4s_audio *)aplay_st.s);
#endif
#ifdef USE_CATS_EXTRA
	if (aplay_st.kind == 5) cats_alac_stream_close((cats_alac_stream *)aplay_st.s);
#endif
	if (aplay_st.kind == 6) free(aplay_st.s);
#ifdef USE_CATS_EXTRA
	if (aplay_st.kind == 7) cats_ape_stream_close((cats_ape_stream *)aplay_st.s);
#endif
	free(aplay_st.data);
	free(aplay_st.buf);
	free(aplay_st.dbuf);
	memset(&aplay_st, 0, sizeof aplay_st);
}

/* Open a stream for FLAC / MP3.  On success au->pcm is a dummy allocation (frames/rate/bits are real). */
static int aplay_stream_open(uint8_t *d, size_t len, const char *ext, cats_audio *au, const char **label)
{
	void *s = NULL;
	int kind = 0;
	aplay_stream_close();
#ifdef USE_CATS_FLAC
	if (!strcasecmp(ext, "flac") || !strcasecmp(ext, "fla")) {
		s = cats_flac_stream_open(d, len, au);
		kind = 1;
		*label = "FLAC";
	}
#endif
#ifdef USE_CATS_MP3
	if (!s && !strcasecmp(ext, "mp3")) {
		s = cats_mp3_stream_open(d, len, au);
		kind = 2;
		*label = "MP3";
	}
#endif
#ifdef USE_CATS_VORBIS
	if (!s && (!strcasecmp(ext, "ogg") || !strcasecmp(ext, "oga"))) {
		s = cats_vorbis_stream_open(d, len, au);   /* NULL for Opus / Speex: those use the whole-file path */
		kind = 3;
		*label = "Vorbis";
	}
#endif
#ifdef USE_CATS_AAC
	if (!s && (!strcasecmp(ext, "m4a") || !strcasecmp(ext, "mp4") || !strcasecmp(ext, "m4b"))) {
		cats_m4s_audio *m = cats_m4s_audio_open(d, len);   /* NULL for ALAC and other non-AAC tracks */
		if (m) {
			memset(au, 0, sizeof *au);
			au->frames = (size_t)cats_m4s_audio_frames(m);
			au->channels = m->ch;
			au->sample_rate = m->rate;
			au->bits = 24;
			s = m;
			kind = 4;
						*label = "AAC";
		}
	}
#endif
#ifdef USE_CATS_EXTRA
	if (!s && (!strcasecmp(ext, "m4a") || !strcasecmp(ext, "mp4") || !strcasecmp(ext, "m4b"))) {
		s = cats_alac_stream_open(d, len, au);
		kind = 5;
		*label = "ALAC";
	}
#endif
	if (!s && !strcasecmp(ext, "wav") && len > 44 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4)) {
		size_t at = 12;
		unsigned tag = 0, ch = 0, bits = 0, rate = 0;
		while (at + 8 <= len) {
			uint64_t cl = d[at + 4] | (d[at + 5] << 8) | (d[at + 6] << 16) | ((uint32_t)d[at + 7] << 24);
			if (!memcmp(d + at, "fmt ", 4) && cl >= 16 && at + 8 + 16 <= len) {
				const uint8_t *f = d + at + 8;
				tag = f[0] | (f[1] << 8); ch = f[2] | (f[3] << 8);
				rate = f[4] | (f[5] << 8) | (f[6] << 16) | ((uint32_t)f[7] << 24); bits = f[14] | (f[15] << 8);
				if (tag == 0xfffe && cl >= 26) tag = f[24] | (f[25] << 8);
			} else if (!memcmp(d + at, "data", 4)) {
				aplay_wavs *w;
				at += 8;
				if (cl > len - at) cl = len - at;   /* streamed / truncated header */
				if (tag != 1 || !ch || ch > 8 || (bits != 16 && bits != 24 && bits != 32)) break;
				w = (aplay_wavs *)malloc(sizeof *w);
				if (!w) break;
				w->pcm = d + at; w->ch = ch; w->bps = bits / 8; w->frames = cl / (w->bps * ch);
				memset(au, 0, sizeof *au);
				au->frames = (size_t)w->frames; au->channels = ch; au->sample_rate = rate; au->bits = bits;
				s = w; kind = 6; *label = "WAV";
				break;
			}
			at += 8 + cl + (cl & 1);
		}
	}
#ifdef USE_CATS_EXTRA
	if (!s && !strcasecmp(ext, "ape")) {
		s = cats_ape_stream_open(d, len, au);   /* NULL for <= 3.97 and 8 bit: whole-file path reports it */
		kind = 7;
		*label = "APE";
	}
#endif
	if (!s) return 0;
	au->pcm = (int32_t *)malloc(4);  /* never read; keeps "has pcm" checks and cats_audio_free valid */
	if (!au->pcm) { aplay_st.s = s; aplay_st.kind = kind; aplay_st.data = NULL; aplay_stream_close(); return 0; }
	aplay_st.srcbits = au->bits ? au->bits : 16;
	aplay_st.exact = kind != 2 && kind != 3 && kind != 4 && aplay_st.srcbits <= 16;
	aplay_st.s = s;
	aplay_st.kind = kind;
	aplay_st.data = d;
	return 1;
}

/* read n frames at `at` from the open stream into aplay_st.buf (zero padded) */
static const int32_t *aplay_stream_read(uint64_t at, size_t n, unsigned ch)
{
	size_t got = 0;
	at += aplay_st.base;
	if (aplay_st.bufcap < n * ch) {
		int32_t *t = (int32_t *)realloc(aplay_st.buf, n * ch * sizeof(int32_t));
		if (!t) return NULL;
		aplay_st.buf = t;
		aplay_st.bufcap = n * ch;
	}
#ifdef USE_CATS_FLAC
	if (aplay_st.kind == 1) {
		cats_flac_stream *s = (cats_flac_stream *)aplay_st.s;
		if (cats_flac_stream_tell(s) != at) cats_flac_stream_seek(s, at);
		got = cats_flac_stream_read(s, n, aplay_st.buf);
	}
#endif
#ifdef USE_CATS_MP3
	if (aplay_st.kind == 2) {
		cats_mp3_stream *s = (cats_mp3_stream *)aplay_st.s;
		if (cats_mp3_stream_tell(s) != at) cats_mp3_stream_seek(s, at);
		got = cats_mp3_stream_read(s, n, aplay_st.buf);
	}
#endif
#ifdef USE_CATS_VORBIS
	if (aplay_st.kind == 3) {
		cats_vorbis_stream *s = (cats_vorbis_stream *)aplay_st.s;
		if (cats_vorbis_stream_tell(s) != at) cats_vorbis_stream_seek(s, at);
		got = cats_vorbis_stream_read(s, n, aplay_st.buf);
	}
#endif
#ifdef USE_CATS_EXTRA
	if (aplay_st.kind == 5) {
		cats_alac_stream *s = (cats_alac_stream *)aplay_st.s;
		if (cats_alac_stream_tell(s) != at) cats_alac_stream_seek(s, at);
		got = cats_alac_stream_read(s, n, aplay_st.buf);
	}
#endif
#ifdef USE_CATS_EXTRA
	if (aplay_st.kind == 7) {
		cats_ape_stream *s = (cats_ape_stream *)aplay_st.s;
		if (cats_ape_stream_tell(s) != at) cats_ape_stream_seek(s, at);
		got = cats_ape_stream_read(s, n, aplay_st.buf);
	}
#endif
	if (aplay_st.kind == 6) {
		const aplay_wavs *w = (const aplay_wavs *)aplay_st.s;
		size_t i;
		got = at >= w->frames ? 0 : (w->frames - at < n ? (size_t)(w->frames - at) : n);
		for (i = 0; i < got * ch; i++) {
			const uint8_t *p = w->pcm + ((size_t)at * ch + i) * w->bps;
			aplay_st.buf[i] = w->bps == 2 ? (int16_t)(p[0] | (p[1] << 8))
				: w->bps == 3 ? (int32_t)((p[0] << 8 | p[1] << 16 | (uint32_t)p[2] << 24)) >> 8
				: (int32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24));
		}
	}
	if (got < n) memset(aplay_st.buf + got * ch, 0, (n - got) * ch * sizeof(int32_t));
	return aplay_st.buf;
}

/* read n frames at `at` as double (+-1.0) from a lossy decoder (MP3 / Vorbis / AAC), which hands over its double
 * result untouched.  The integer codecs (FLAC, ALAC, APE, WAV ...) stay int32: see aplay_stream_read.  Zero padded to n. */
static const double *aplay_stream_read_d(uint64_t at, size_t n, unsigned ch)
{
	size_t got = 0, i;
	if (aplay_st.dcap < n * ch) {
		double *t = (double *)realloc(aplay_st.dbuf, n * ch * sizeof(double));
		if (!t) return NULL;
		aplay_st.dbuf = t;
		aplay_st.dcap = n * ch;
	}
	at += aplay_st.base;
	if (aplay_st.kind == 2 || aplay_st.kind == 3 || aplay_st.kind == 4) {
#ifdef USE_CATS_MP3
		if (aplay_st.kind == 2) {
			cats_mp3_stream *s = (cats_mp3_stream *)aplay_st.s;
			if (cats_mp3_stream_tell(s) != at) cats_mp3_stream_seek(s, at);
			got = cats_mp3_stream_read_f64(s, n, aplay_st.dbuf);
		}
#endif
#ifdef USE_CATS_VORBIS
		if (aplay_st.kind == 3) {
			cats_vorbis_stream *s = (cats_vorbis_stream *)aplay_st.s;
			if (cats_vorbis_stream_tell(s) != at) cats_vorbis_stream_seek(s, at);
			got = cats_vorbis_stream_read_f64(s, n, aplay_st.dbuf);
		}
#endif
#ifdef USE_CATS_AAC
		if (aplay_st.kind == 4) {
			cats_m4s_audio *s = (cats_m4s_audio *)aplay_st.s;
			if (aplay_st.pos != at) { cats_m4s_audio_seek(s, at); aplay_st.pos = at; }
			got = cats_m4s_audio_read_f64(s, aplay_st.dbuf, n);
			aplay_st.pos += got;
		}
#endif
	}
	if (got < n) memset(aplay_st.dbuf + got * ch, 0, (n - got) * ch * sizeof(double));
	return aplay_st.dbuf;
}

/* interleaved int32 at `bits` significant bits -> s16 / float.
 * Reduction to 16 bit rounds (no truncation bias) and adds TPDF dither (+-1 LSB) so the
 * quantisation error of 24-bit sources / the MP3 float decode stays uncorrelated noise. */
static uint32_t aplay_dither_state = 0x9e3779b9u;
static inline int32_t aplay_tpdf(void)
{
	uint32_t x = aplay_dither_state;
	int32_t a, b;
	x ^= x << 13; x ^= x >> 17; x ^= x << 5;
	a = (int32_t)(x & 0xffff);
	x ^= x << 13; x ^= x >> 17; x ^= x << 5;
	b = (int32_t)(x & 0xffff);
	aplay_dither_state = x;
	return a + b - 65535; /* triangular, +-65535 (1.0 LSB = 65536) */
}
static double aplay_ns_err[16];   /* noise shaping state, per channel, in 16 bit LSB */
/* Internal sample format is double (+-1.0): every decoder width up to 32 bit converts to it exactly, so
 * volume / dither / noise shaping run at full precision and only the last step reduces the width. */
/* Bandwidth extension (on unless -B): cats_bwe.h on the double stream of MP3 / Vorbis / AAC.  Pull style: the stream is read
 * sequentially into the filter, which releases frames a little later; after a seek 2048 frames of lead-in are
 * fed first so the added band is complete from the wanted position on. */
static struct {
	cats_bwe *b;
	uint64_t next, fed;
	size_t skip, ocap;
	double *out;
	int valid, on;
} aplay_bwe;

static void aplay_bwe_reset(unsigned rate, unsigned ch)
{
	cats_bwe_free(aplay_bwe.b);
	aplay_bwe.b = aplay_bwe.on ? cats_bwe_new(rate, ch) : NULL;
	aplay_bwe.valid = 0;
}

static const double *aplay_bwe_read(uint64_t at, size_t n, unsigned ch)
{
	if (!aplay_bwe.b || aplay_bwe.b->channels != ch) return aplay_stream_read_d(at, n, ch);
	if (!aplay_bwe.valid || aplay_bwe.next != at) {
		uint64_t st = at > CATS_BWE_N ? at - CATS_BWE_N : 0;
		cats_bwe_reset_at(aplay_bwe.b, st);
		aplay_bwe.fed = st;
		aplay_bwe.skip = (size_t)(at - st);
		aplay_bwe.valid = 1;
	}
	if (aplay_bwe.ocap < (aplay_bwe.skip > n ? aplay_bwe.skip : n) * ch) {
		size_t c = (aplay_bwe.skip > n ? aplay_bwe.skip : n) * ch;
		double *t = (double *)realloc(aplay_bwe.out, c * sizeof(double));
		if (!t) { aplay_bwe.valid = 0; return aplay_stream_read_d(at, n, ch); }
		aplay_bwe.out = t; aplay_bwe.ocap = c;
	}
	while (cats_bwe_ready(aplay_bwe.b) < aplay_bwe.skip + n) {
		const double *d = aplay_stream_read_d(aplay_bwe.fed, 1024, ch);
		if (!d || cats_bwe_push(aplay_bwe.b, d, 1024)) { aplay_bwe.valid = 0; return NULL; }
		aplay_bwe.fed += 1024;
	}
	if (aplay_bwe.skip) { cats_bwe_pull(aplay_bwe.b, aplay_bwe.out, aplay_bwe.skip); aplay_bwe.skip = 0; }
	cats_bwe_pull(aplay_bwe.b, aplay_bwe.out, n);
	aplay_bwe.next = at + n;
	return aplay_bwe.out;
}

/* the lossy sample source: the decoder itself, or the decoder plus the pseudo high band */
static const double *aplay_src_read(uint64_t at, size_t n, unsigned ch)
{
	return aplay_bwe.on ? aplay_bwe_read(at, n, ch) : aplay_stream_read_d(at, n, ch);
}

/* AAC (m4a / mp4 / m4b) and MP3 can legitimately go beyond full scale (loud masters, codec overshoot); Vorbis stays
 * untouched.  Clipping or a waveshaper would distort, and measuring the peak up front would mean decoding the track
 * twice.  Instead a look-ahead gain: when a peak over the ceiling shows up within the next APLAY_LIM_L (512) frames
 * the gain eases down to fit it, smoothly (no sample is changed on its own), and then STAYS there: the lowest gain
 * found so far applies to the rest of the track (and to anything played again after a seek).  A track that never
 * goes over is passed through untouched. */
#define APLAY_LIM_L 512
#define APLAY_LIM_T 0.9999   /* ceiling: the peak envelope never reaches 1.0 */

/* Gain for a look-ahead peak p: only what would go over the ceiling is brought down to it. */
static double aplay_lim_gain(double p)
{
	return p <= APLAY_LIM_T ? 1.0 : APLAY_LIM_T / p;
}

static struct {
	double *x, *out, *g, *m;
	size_t cap, ocap, wcap;
	uint64_t at0, next;   /* frame of x[0]; the frame the next call must ask for */
	size_t cnt;
	unsigned ch;
	int valid;
} aplay_lim;

static int aplay_lim_off;   /* -L */

static double aplay_lim_g = 1.0;   /* the track gain: once something has gone over it only ever goes down */

static void aplay_limit_reset(void) { aplay_lim.valid = 0; aplay_lim_g = 1.0; }

static const double *aplay_limit_read(uint64_t at, size_t n, unsigned ch)
{
	const size_t L = APLAY_LIM_L;
	size_t o, hist, W, i, j, c;
	int over = 0;
	if (!aplay_lim.valid || aplay_lim.next != at || aplay_lim.ch != ch) {
		aplay_lim.at0 = at; aplay_lim.cnt = 0; aplay_lim.ch = ch; aplay_lim.valid = 1;
	}
	uint64_t need = at + n + L, have = aplay_lim.at0 + aplay_lim.cnt;
	if (need > have) {
		size_t add = (size_t)(need - have);
		if ((aplay_lim.cnt + add) * ch > aplay_lim.cap) {
			size_t nc = (aplay_lim.cnt + add) * ch * 2;
			double *t = (double *)realloc(aplay_lim.x, nc * sizeof(double));
			if (!t) { aplay_lim.valid = 0; return aplay_stream_read_d(at, n, ch); }
			aplay_lim.x = t; aplay_lim.cap = nc;
		}
		const double *d = aplay_src_read(have, add, ch);
		if (!d) { aplay_lim.valid = 0; return NULL; }
		memcpy(aplay_lim.x + aplay_lim.cnt * ch, d, add * ch * sizeof(double));
		aplay_lim.cnt += add;
	}
	o = (size_t)(at - aplay_lim.at0);
	hist = o < 2 * L ? o : 2 * L;
	W = hist + n + L;
	const double *x = aplay_lim.x + (o - hist) * ch;   /* window start */
	for (i = 0; i < W * ch && !over; i++) over = x[i] > APLAY_LIM_T || x[i] < -APLAY_LIM_T;
	if (!over) {
		aplay_lim.next = at + n;
		goto trim;
	}
	if (aplay_lim.wcap < W) {
		double *t = (double *)realloc(aplay_lim.g, W * 2 * sizeof(double));
		double *u = t ? (double *)realloc(aplay_lim.m, W * 2 * sizeof(double)) : NULL;
		if (t) aplay_lim.g = t;
		if (u) aplay_lim.m = u;
		if (!t || !u) { aplay_lim.valid = 0; return aplay_stream_read_d(at, n, ch); }
		aplay_lim.wcap = W * 2;
	}
	if (aplay_lim.ocap < n * ch) {
		double *t = (double *)realloc(aplay_lim.out, n * ch * sizeof(double));
		if (!t) { aplay_lim.valid = 0; return aplay_stream_read_d(at, n, ch); }
		aplay_lim.out = t; aplay_lim.ocap = n * ch;
	}
	for (j = 0; j < W; j++) {
		double pk = 0;
		for (c = 0; c < ch; c++) { double a = x[j * ch + c]; a = a < 0 ? -a : a; if (a > pk) pk = a; }
		aplay_lim.g[j] = aplay_lim_gain(pk);
	}
	for (j = hist > L ? hist - L : 0; j < hist + n; j++) {   /* min over [j-L, j+L] */
		size_t lo = j > L ? j - L : 0, hi = j + L < W ? j + L : W - 1;
		double mn = 1.0;
		for (i = lo; i <= hi; i++) if (aplay_lim.g[i] < mn) mn = aplay_lim.g[i];
		aplay_lim.m[j] = mn;
	}
	for (i = 0; i < n; i++) {   /* mean of m over the L+1 frames up to this one */
		size_t e = hist + i, lo = e > L ? e - L : 0, cntm = e - lo + 1;
		double sum = 0;
		for (j = lo; j <= e; j++) sum += aplay_lim.m[j];
		sum /= (double)cntm;
		if (sum < aplay_lim_g) aplay_lim_g = sum;   /* keep the lowest gain: the whole track follows it */
		for (c = 0; c < ch; c++) aplay_lim.out[i * ch + c] = x[e * ch + c] * aplay_lim_g;
	}
	aplay_lim.next = at + n;
trim:
	{
		const double *r = over ? aplay_lim.out : aplay_lim.x + o * ch;
		if (!over) {
			/* the pass-through pointer must survive the trim below: copy only when it would move */
			if (aplay_lim.ocap < n * ch) {
				double *t = (double *)realloc(aplay_lim.out, n * ch * sizeof(double));
				if (!t) { aplay_lim.valid = 0; return NULL; }
				aplay_lim.out = t; aplay_lim.ocap = n * ch;
			}
			if (aplay_lim_g < 1.0) for (size_t q = 0; q < n * ch; q++) aplay_lim.out[q] = r[q] * aplay_lim_g;
			else memcpy(aplay_lim.out, r, n * ch * sizeof(double));
			r = aplay_lim.out;
		}
		if (o + n > 2 * L) {
			size_t drop = o + n - 2 * L;
			memmove(aplay_lim.x, aplay_lim.x + drop * ch, (aplay_lim.cnt - drop) * ch * sizeof(double));
			aplay_lim.at0 += drop; aplay_lim.cnt -= drop;
		}
		return r;
	}
}

static void aplay_cats_chunk(const cats_audio *au, uint64_t at, size_t n, int float_output, void *out)
{
	const int lossy = aplay_st.s && (aplay_st.kind == 2 || aplay_st.kind == 3 || aplay_st.kind == 4);
	const double *xd = lossy ? ((aplay_st.kind == 4 || aplay_st.kind == 2) && !aplay_lim_off ? aplay_limit_read(at, n, au->channels) : aplay_src_read(at, n, au->channels)) : NULL;
	const int32_t *src = lossy ? NULL : aplay_st.s ? aplay_stream_read(at, n, au->channels) : au->pcm + (size_t)at * au->channels;
	if (lossy ? !xd : !src) return;
	size_t i, cnt = n * au->channels;
	const unsigned bits = au->bits ? au->bits : 16;
	const double k = ldexp(1.0, -(int)(aplay_st.s && !lossy ? (aplay_st.srcbits > 32 ? 31 : aplay_st.srcbits - 1) : (bits > 32 ? 31 : bits - 1)));   /* int32 at `bits` -> +-1.0 */
#define APLAY_X(i) (xd ? xd[i] : (double)src[i] * k)
	if (float_output) {
		float *o = (float *)out;
		for (i = 0; i < cnt; i++) o[i] = (float)APLAY_X(i);
	} else {
		int16_t *o = (int16_t *)out;
		const unsigned nch = au->channels > 16 ? 16 : au->channels;
		for (i = 0; i < cnt; i++) {
			/* x on the 16 bit grid + TPDF dither (+-1 LSB) - the previous error of this channel (noise transfer
			 * 1 - z^-1: the quantisation noise moves from the mid bands, where hearing is most sensitive, to
			 * the top of the spectrum), then round.  A source that already is 16 bit is passed exactly. */
			double x = APLAY_X(i) * 32768.0, q;
			if (!xd && (aplay_st.s ? aplay_st.exact : bits <= 16)) {
				q = x;
			} else {
				double *e = &aplay_ns_err[nch ? i % nch : 0];
				double v = x + (double)aplay_tpdf() * (1.0 / 65536.0) - *e;
				q = floor(v + 0.5);
				q = q > 32767.0 ? 32767.0 : q < -32768.0 ? -32768.0 : q;
				*e = q - v;
				if (*e > 1.0) *e = 1.0; else if (*e < -1.0) *e = -1.0;
			}
			o[i] = (int16_t)(q > 32767.0 ? 32767.0 : q < -32768.0 ? -32768.0 : q);
		}
	}
#undef APLAY_X
}

/* Segment playback (CUE tracks): frames [aplay_seg_start, aplay_seg_end) of the image.
 * aplay_keep: the caller owns the decoded image (it is reused for the next track). */
static uint64_t aplay_seg_start, aplay_seg_end;
static int aplay_keep;
static const char *aplay_disp;

static cats_stereo aplay_ps;   /* cats_stereo.h: mono -> left unchanged, right decorrelated */

static int aplay_cats_play(char *name, int format, int flag, const char *label, cats_audio *orig)
{
	cats_audio view = *orig, *au = &view;
	const int keep = aplay_keep;
	const char *disp = aplay_disp;
	const uint64_t seg0 = aplay_seg_start, seg1 = aplay_seg_end;
	aplay_keep = 0;
	aplay_disp = NULL;
	aplay_seg_start = aplay_seg_end = 0;
	aplay_st.base = aplay_st.s ? seg0 : 0;   /* stream positions are relative to the CUE track */
	if (orig->pcm && orig->channels && (seg0 || seg1)) {
		uint64_t e = seg1 && seg1 < orig->frames ? seg1 : orig->frames;
		if (seg0 < e) {
			view.pcm = orig->pcm + (size_t)seg0 * orig->channels;
			view.frames = e - seg0;
		}
	}
	aplay_limit_reset();
	aplay_lim_off = !!(flag & USE_NO_LIMIT);
	aplay_bwe.on = !(flag & USE_NO_BWE);
	aplay_bwe_reset(au->sample_rate, au->channels);
#define cats_audio_free(x) do { if (!keep) { aplay_stream_close(); cats_audio_free(orig); } } while (0)
	char codec_pcm[48], codec_dop[48], codec_mon[48];
	OutRouter router;
	CrosstalkCancel xtc;
	tui_state_t ts = {0};
	char dirbuf[PATH_MAX];
	uint64_t c = 0, last_render_ns = 0;
	const int float_output = format == SND_PCM_FORMAT_FLOAT_LE;
	void *pcm_buf;

	cats_stereo_init(&aplay_ps, au->sample_rate);
	if (!au->frames || !au->channels || !au->sample_rate || !au->pcm) {
		fprintf(stderr, "Failed to decode (%s): %s\n", label, name);
		cats_audio_free(au);
		return 1;
	}
	if (outr_init(&router, dev, au->sample_rate, au->channels == 1 ? 2 : au->channels, format,
	              (flag & USE_DSD_ENCODE) ? 1 : 0, (flag & USE_SUPER_RES) ? 1 : 0)) {
		cats_audio_free(au);
		return 1;
	}
	init_crosstalk_cancellation(&xtc, au->sample_rate, au->channels == 1 ? 2 : au->channels);   /* mono is sent as the same signal on both channels */
	pcm_buf = malloc((size_t)FRAMES * (au->channels == 1 ? 2 : au->channels) * (float_output ? sizeof(float) : sizeof(int16_t)));
	if (!pcm_buf) {
		outr_close(&router);
		free_crosstalk_cancellation(&xtc);
		cats_audio_free(au);
		return 1;
	}
	snprintf(codec_pcm, sizeof codec_pcm, "%s(cats)", label);
	snprintf(codec_dop, sizeof codec_dop, "%s(cats)->DSD(DoP)", label);
	snprintf(codec_mon, sizeof codec_mon, "%s(cats)->DSD(mon)", label);

	ts.track_index = track_index;
	ts.track_total = track_total;
	ts.filename = disp ? disp : get_basename(name);
	get_dirpart(name, dirbuf, sizeof(dirbuf));
	ts.dir = dirbuf;
	ts.codec = router.use_dsd ? (router.dsd.monitor_mode ? codec_mon : codec_dop) : codec_pcm;
	ts.rate = outr_output_rate(&router);
	ts.bits = float_output ? 32 : 16;
	ts.channels = au->channels;
	ts.device = dev;
	ts.use_time = 1;
	ts.total = (double)au->frames / au->sample_rate;
	ts.volume = volume;
	ts.loop_mode = loop_mode;
	ts.format_filter = fmt_filter;

	tui_open();
	if (outr_wait_open(&router, &ts) < 0) {
		tui_close();
		free(pcm_buf);
		outr_close(&router);
		free_crosstalk_cancellation(&xtc);
		cats_audio_free(au);
		return 1;
	}

	while (c < au->frames) {
		size_t n = au->frames - c < FRAMES ? (size_t)(au->frames - c) : FRAMES;
		int k;
		aplay_cats_chunk(au, c, n, float_output, pcm_buf);
		if (au->channels == 1) {   /* mono: left = the sample unchanged; right = the same (-P) or pseudo stereo */
			if (float_output) {
				float *o = (float *)pcm_buf;
				if (flag & USE_NO_PSEUDO) for (size_t m = n; m-- > 0; ) o[2 * m] = o[2 * m + 1] = o[m];
				else cats_stereo_f32(&aplay_ps, o, n, o);
			} else {
				int16_t *o = (int16_t *)pcm_buf;
				if (flag & USE_NO_PSEUDO) for (size_t m = n; m-- > 0; ) o[2 * m] = o[2 * m + 1] = o[m];
				else cats_stereo_i16(&aplay_ps, o, n, o);
			}
		}
		if (flag & USE_CROSSTALK)
			apply_crosstalk_cancellation(&xtc, pcm_buf, (int)n, au->channels == 1 ? 2 : au->channels, format);
		if (float_output) outr_feed_float(&router, (const float *)pcm_buf, n);
		else outr_feed_s16(&router, (const int16_t *)pcm_buf, n);

		k = key(outr_audio(&router), &ts);
		if (k == 'c') {
			flag ^= USE_CROSSTALK;
			g_flag_diff ^= USE_CROSSTALK;
		} else if (k == 's') {
			outr_toggle_super_res(&router);
			flag ^= USE_SUPER_RES;
			g_flag_diff ^= USE_SUPER_RES;
			ts.note = router.use_super_res ? "Super resolution on" : "Super resolution off";
			tui_render(&ts);
		} else if (k == 'e') {
			outr_toggle(&router);
			flag ^= USE_DSD_ENCODE;
			g_flag_diff ^= USE_DSD_ENCODE;
			ts.codec = router.use_dsd ? (router.dsd.monitor_mode ? codec_mon : codec_dop) : codec_pcm;
			ts.rate = outr_output_rate(&router);
			ts.note = outr_status_note(&router);
			tui_render(&ts);
		} else if (k == KEY_LEFT || k == KEY_RIGHT) {
			int64_t target = (int64_t)c + (int64_t)SEEK_SECONDS * au->sample_rate * (k == KEY_RIGHT ? 1 : -1);
			if (target < 0) target = 0;
			if ((uint64_t)target > au->frames) target = (int64_t)au->frames;
			outr_discard_queued(&router);
			c = (uint64_t)target;
			ts.cur = (double)c / au->sample_rate;
			ts.note = k == KEY_RIGHT ? ">> +10s" : "<< -10s";
			tui_render(&ts);
			continue;
		} else if (k) {
			outr_abort(&router);
			break;
		}

		c += n;
		ts.cur = (double)c / au->sample_rate;
		ts.xtc_on = (flag & USE_CROSSTALK) ? 1 : 0;
		ts.xtc_atten = xtc_attenuation;
		aplay_render_throttled(&ts, &last_render_ns);
	}
	tui_close();

	free(pcm_buf);
	outr_close(&router);
	free_crosstalk_cancellation(&xtc);
	cats_audio_free(au);
	return 0;
}
#undef cats_audio_free

typedef int (*aplay_cats_decode_fn)(const uint8_t *, size_t, cats_audio *);

static int aplay_cats_fmt(int flag) { return (flag & USE_FLOAT32) ? SND_PCM_FORMAT_FLOAT_LE : 0; }

#include <pthread.h>
#include "aplay+cue.h"

#ifdef USE_CATS_WMA
#include "codec/asf_demux.h"
/* Real-world WMA (variable block length, bit reservoir, noise coding): ASF demux +
 * uwma, decoded completely into a cats_audio.  Returns CATS_OK or an error. */
static int aplay_uwma_decode(const uint8_t *data, size_t len, cats_audio *au)
{
	asf_audio a;
	CodecContext cc;
	WMADecodeContext *s;
	int32_t *buf;
	int32_t *pcm = NULL;
	size_t i, k, ns = 0, cap = 0;
	memset(au, 0, sizeof *au);
	if (asf_demux(data, len, &a)) return CATS_ERR_FORMAT;
	if ((a.tag != 0x160 && a.tag != 0x161) || a.channels < 1 || a.channels > 2) { asf_free(&a); return CATS_ERR_UNSUPPORTED; }
	if (a.tag == 0x161) {
		/* WMA v2: cats_wmav (float, bit reservoir / variable blocks / noise substitution done right).  The fixed point
		 * uwma core below loses sync on some real encoder streams (level wobbles), so it only serves v1. */
		cats_wmav *w = cats_wmav_new(a.extra, a.extra_size, a.channels, a.rate, a.avg_bytes * 8, a.align);
		if (w) {
			const double sc = ldexp(1.0, APLAY_PCM_BITS == 32 ? 31 : 23);
			const double top = sc - 1.0;
			cap = (size_t)(a.duration_100ns / 10000000.0 * a.rate + 4096) * a.channels + 4096;
			pcm = (int32_t *)malloc(cap * sizeof *pcm);
			for (i = 0; pcm && i < a.count; i++) {
				const float *p;
				int n = cats_wmav_packet(w, a.buf + a.off[i], a.len[i], &p);
				size_t m = n > 0 ? (size_t)n * a.channels : 0;
				if (!m) continue;
				if (ns + m > cap) {
					int32_t *r;
					cap = (ns + m) * 2;
					r = (int32_t *)realloc(pcm, cap * sizeof *pcm);
					if (!r) break;
					pcm = r;
				}
				for (k = 0; k < m; k++) {
					double v = floor((double)p[k] * sc + 0.5);
					pcm[ns + k] = (int32_t)(v > top ? top : v < -sc ? -sc : v);
				}
				ns += m;
			}
			const unsigned wch = (unsigned)a.channels, wrate = (unsigned)a.rate;
			cats_wmav_free(w);
			asf_free(&a);
			if (!pcm || !ns) { free(pcm); return CATS_ERR_DECODE; }
			au->pcm = pcm;
			au->channels = wch;
			au->sample_rate = wrate;
			au->bits = APLAY_PCM_BITS == 32 ? 32 : 24;
			au->frames = ns / (size_t)au->channels;
			return CATS_OK;
		}
	}
	memset(&cc, 0, sizeof cc);
	cc.priv_data = calloc(1, sizeof(WMADecodeContext));
	cc.codec = a.tag == 0x160 ? &wmav1i_decoder : &wmav2i_decoder;
	cc.codec_id = a.tag;
	cc.channels = a.channels;
	cc.sample_rate = a.rate;
	cc.bit_rate = a.avg_bytes * 8;
	cc.block_align = a.align;
	cc.extradata = (uint8_t *)a.extra;
	cc.extradata_size = a.extra_size;
	if (!cc.priv_data || wma_decode_init_fixed(&cc) < 0) { free(cc.priv_data); asf_free(&a); return CATS_ERR_DECODE; }
	s = (WMADecodeContext *)cc.priv_data;
	s->out32 = APLAY_PCM_BITS == 32 ? 2 : 1;   /* the fixed point core keeps 16 fractional bits: 32 bit as is, or 24 bit rounded */
	buf = (int32_t *)malloc((size_t)a.channels * s->frame_len * MAX_WMA_SUBFRAMES * sizeof(int32_t) + 64);
	cap = (size_t)(a.duration_100ns / 10000000.0 * a.rate + 2 * s->frame_len) * a.channels + 4096;
	pcm = (int32_t *)malloc(cap * sizeof *pcm);
	if (!buf || !pcm) { free(buf); free(pcm); wma_decode_end(&cc); free(cc.priv_data); asf_free(&a); return CATS_ERR_NOMEM; }
	for (i = 0; i < a.count; i++) {
		int out = 0;
		size_t m;
		if (wma_decode_superframe(&cc, buf, &out, a.buf + a.off[i], (int)a.len[i]) <= 0 || out <= 0) continue;
		m = (size_t)out / sizeof(int32_t);
		if (ns + m > cap) {
			int32_t *r;
			cap = (ns + m) * 2;
			r = (int32_t *)realloc(pcm, cap * sizeof *pcm);
			if (!r) break;
			pcm = r;
		}
		for (k = 0; k < m; k++) pcm[ns + k] = buf[k];
		ns += m;
	}
	wma_decode_end(&cc);
	free(cc.priv_data);
	free(buf);
	asf_free(&a);
	if (!ns) { free(pcm); return CATS_ERR_DECODE; }
	au->pcm = pcm;
	au->channels = cc.channels;
	au->sample_rate = cc.sample_rate;
	au->bits = APLAY_PCM_BITS == 32 ? 32 : 24;
	au->frames = ns / cc.channels;
	return CATS_OK;
}
#endif

static const char *aplay_ext(const char *p)
{
	const char *d = strrchr(p, '.'), *s = strrchr(p, '/');
	return (d && (!s || d > s)) ? d + 1 : "";
}

/* extension table of the "extra" formats */
#ifdef USE_CATS_EXTRA
static const struct { const char *ext, *label; aplay_cats_decode_fn dec; } aplay_cats_extra[] = {
	{"opus", "Opus", cats_opus_audio_decode}, {"alac", "ALAC", cats_alac_audio_decode},
	{"wv", "WavPack", cats_wavpack_audio_decode}, {"tta", "TTA", cats_tta_audio_decode},
	{"ac3", "AC-3", cats_ac3_audio_decode}, {"eac3", "E-AC-3", cats_eac3_audio_decode},
	{"ec3", "E-AC-3", cats_eac3_audio_decode}, {"dts", "DTS", cats_dts_audio_decode},
	{"caf", "CAF", cats_caf_audio_decode}, {"spx", "Speex", cats_speex_audio_decode},
	{"qoa", "QOA", cats_qoa_audio_decode}, {"gsm", "GSM", cats_gsm_audio_decode},
};
#endif

/* Decode a whole file by its extension.  Returns CATS_OK or a CATS_ERR_*. */
static int aplay_cats_load_raw(const char *path, cats_audio *au, const char **label)
{
	size_t len;
	uint8_t *d;
	const char *x = aplay_ext(path);
	int rc = CATS_ERR_UNSUPPORTED;
	memset(au, 0, sizeof *au);
	*label = "";
	d = aplay_cats_slurp(path, &len);
	if (!d) return CATS_ERR_ARG;
	if (0) {
	}
#ifdef USE_CATS_FLAC
	else if (!strcasecmp(x, "flac") || !strcasecmp(x, "fla")) {
		*label = "FLAC";
		rc = cats_flac_audio_decode(d, len, au);
	}
#endif
#ifdef USE_CATS_MP3
	else if (!strcasecmp(x, "mp3") || !strcasecmp(x, "mp2")) {
		*label = "MP3";
		rc = cats_mpeg_audio_audio_decode24(d, len, au); /* keep the decoder's float precision */
	}
#endif
#ifdef USE_CATS_VORBIS
	else if (!strcasecmp(x, "ogg") || !strcasecmp(x, "oga")) {
		size_t k, lim = len < 512 ? len : 512;
		int kind = 0;
		for (k = 0; k + 8 <= lim; k++) {
			if (!memcmp(d + k, "OpusHead", 8)) { kind = 1; break; }
			if (!memcmp(d + k, "Speex   ", 8)) { kind = 2; break; }
			if (!memcmp(d + k + 1, "vorbis", 6)) break;
		}
#ifdef USE_CATS_EXTRA
		if (kind == 1) { *label = "Opus"; rc = cats_opus_audio_decode(d, len, au); }
		else if (kind == 2) { *label = "Speex"; rc = cats_speex_audio_decode(d, len, au); }
		else
#endif
		{ *label = "Vorbis"; rc = cats_vorbis_audio_decode(d, len, au); }
	}
#endif
#ifdef USE_CATS_AAC
	else if (!strcasecmp(x, "m4a") || !strcasecmp(x, "mp4") || !strcasecmp(x, "aac") || !strcasecmp(x, "m4b")) {
		*label = "AAC";
#ifdef USE_CATS_EXTRA
		if (memmem(d, len < 65536 ? len : 65536, "alac", 4) && (rc = cats_alac_audio_decode(d, len, au)) == CATS_OK) {
			*label = "ALAC";
		} else {
			cats_audio_free(au);
			memset(au, 0, sizeof *au);
			rc = cats_aac_audio_decode(d, len, au);
		}
#else
		rc = cats_aac_audio_decode(d, len, au);
#endif
	}
#endif
#ifdef USE_CATS_WMA
	else if (!strcasecmp(x, "wma")) {
		*label = "WMA";
		rc = cats_wma_audio_decode(d, len, au);
		if (rc != CATS_OK) { /* variable block length / bit reservoir etc.: ASF demux + uwma */
			cats_audio_free(au);
			rc = aplay_uwma_decode(d, len, au);
		}
	}
#endif
#ifdef USE_CATS_EXTRA
	else if (!strcasecmp(x, "ape")) {
		*label = "APE";
		rc = cats_ape_audio_decode(d, len, au);
	} else {
		size_t i;
		for (i = 0; i < sizeof aplay_cats_extra / sizeof *aplay_cats_extra; i++)
			if (!strcasecmp(x, aplay_cats_extra[i].ext)) {
				*label = aplay_cats_extra[i].label;
				rc = aplay_cats_extra[i].dec(d, len, au);
				break;
			}
	}
#endif
	free(d);
	if (rc != CATS_OK) {
		cats_audio_free(au);
		memset(au, 0, sizeof *au);
	}
	return rc;
}

static int aplay_cats_load(const char *path, cats_audio *au, const char **label)
{
	return aplay_cats_load_raw(path, au, label);
}

/* Like aplay_cats_load(), but FLAC / MP3 are streamed (playback starts at once). */
static int aplay_cats_load_prog(const char *path, cats_audio *au, const char **label)
{
	size_t len;
	uint8_t *d = aplay_cats_slurp(path, &len);
	if (d) {
		if (aplay_stream_open(d, len, aplay_ext(path), au, label)) return CATS_OK;
		free(d);
	}
	return aplay_cats_load(path, au, label);
}

static int aplay_cue_enabled; /* skip audio files covered by a .cue (set by the loop) */

static int aplay_cats_play_path(char *name, int flag)
{
	cats_audio au;
	const char *label = "";
	int rc;
	if (aplay_cue_enabled && cue_covers(name)) return 0; /* played through its .cue */
	fprintf(stderr, "\rLoading %s ...\033[K", get_basename(name));
	fflush(stderr);
	rc = aplay_cats_load_prog(name, &au, &label);
	fprintf(stderr, "\r\033[K");
#ifdef USE_CATS_AAC
	if (rc != CATS_OK) {   /* HE-AAC (SBR) is not in cats-codec yet: the Helix based decoder plays it */
		const char *x = aplay_ext(name);
		if (!strcasecmp(x, "m4a") || !strcasecmp(x, "mp4") || !strcasecmp(x, "m4b") || !strcasecmp(x, "aac"))
			return play_aac_uaac(name, flag);
	}
#endif
	if (rc != CATS_OK) {
		fprintf(stderr, "Error: cats-codec decode failed (%d): %s\n", rc, name);
		return 1;
	}
	return aplay_cats_play(name, aplay_cats_fmt(flag), flag, label, &au);
}

#ifdef USE_CATS_FLAC
void play_flac(char *name, int format, int flag) { (void)format; (void)aplay_cats_play_path(name, flag); }
#endif
#ifdef USE_CATS_MP3
int play_mp3(char *name, int format, int flag) { (void)format; return aplay_cats_play_path(name, flag); }
#endif
#ifdef USE_CATS_VORBIS
void play_ogg(char *name, int flag) { (void)aplay_cats_play_path(name, flag); }
#endif
#ifdef USE_CATS_AAC
int play_aac(char *name, int flag) { return aplay_cats_play_path(name, flag); }
#endif
#ifdef USE_CATS_WMA
int play_wma_uwma(char *name, int flag);
int play_wma(char *name, int flag) { return aplay_cats_play_path(name, flag); }
#endif

#ifdef USE_CATS_EXTRA
/* One .cue sheet: every track is a slice of its (decoded once) audio image. */
static int aplay_cue_play(char *cuepath, int flag)
{
	cue_sheet *cs = (cue_sheet *)malloc(sizeof *cs);
	cats_audio img;
	char imgpath[PATH_MAX] = "", disp[512];
	const char *label = "";
	int k, have = 0, saved_idx = track_index, saved_total = track_total;
	if (!cs) return 1;
	memset(&img, 0, sizeof img);
	if (cue_parse(cuepath, cs)) {
		fprintf(stderr, "Error: cannot read cue sheet: %s\n", cuepath);
		free(cs);
		return 1;
	}
	for (k = 0; k < cs->n; k++) {
		cue_track *t = &cs->t[k];
		double end_s = -1;
		uint64_t s0, s1 = 0;
		int j;
		if (!have || strcmp(imgpath, t->file)) {
			int rc;
			if (have) { aplay_stream_close(); cats_audio_free(&img); }
			have = 0;
			fprintf(stderr, "\rLoading %s ...\033[K", get_basename(t->file));
			fflush(stderr);
			rc = aplay_cats_load_prog(t->file, &img, &label);
			fprintf(stderr, "\r\033[K");
			if (rc != CATS_OK) {
				fprintf(stderr, "Error: cannot decode %s (%d)\n", t->file, rc);
				continue;
			}
			have = 1;
			snprintf(imgpath, sizeof imgpath, "%s", t->file);
		}
		for (j = k + 1; j < cs->n; j++) {
			if (strcmp(cs->t[j].file, t->file)) break;
			end_s = cs->t[j].start;
			break;
		}
		s0 = (uint64_t)(t->start * img.sample_rate);
		if (end_s >= 0) s1 = (uint64_t)(end_s * img.sample_rate);
		aplay_seg_start = s0;
		aplay_seg_end = s1;
		aplay_keep = 1;
		snprintf(disp, sizeof disp, "%02d %s%s%s", t->num, t->title[0] ? t->title : "(untitled)",
		         t->performer[0] ? " - " : "", t->performer);
		aplay_disp = disp;
		track_index = k + 1;
		track_total = cs->n;
		cmd = 0;
		(void)aplay_cats_play(t->file, aplay_cats_fmt(flag), flag, label, &img);
		if (cmd == 'q' || cmd == 0x1b || cmd == 'A' || cmd == 'd') break; /* leave to the playlist loop */
		if (cmd == '\\' || cmd == 'p' || cmd == 'b') {
			if (k == 0) break;   /* previous playlist entry */
			k -= 2;
		}
		cmd = 0;
	}
	if (have) { aplay_stream_close(); cats_audio_free(&img); }
	track_index = saved_idx;
	track_total = saved_total;
	free(cs);
	return 0;
}

/* Called for extensions the built-in dispatcher does not know.  Returns 1 if handled. */
static int aplay_extra_play(char *path, const char *e, int flag)
{
	size_t i;
	if (strstr(e, "cue")) {
		(void)aplay_cue_play(path, flag);
		return 1;
	}
	for (i = 0; i < sizeof aplay_cats_extra / sizeof *aplay_cats_extra; i++)
		if (strstr(e, aplay_cats_extra[i].ext)) {
			(void)aplay_cats_play_path(path, flag);
			return 1;
		}
	if (strstr(e, "aac") || strstr(e, "oga") || strstr(e, "ape")) {
		(void)aplay_cats_play_path(path, flag);
		return 1;
	}
	return 0;
}
#endif

#endif /* any USE_CATS_* */
#endif /* APLAY_CATS_H */

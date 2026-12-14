// aplay+cue.h - CUE sheet parsing for aplay+cats.h (included from there).
// Handles UTF-8 / Shift-JIS(CP932) sheets, several FILE entries per sheet and
// EAC-style FILE "x.wav" names whose real image is x.ape / x.flac / ...
#ifndef APLAY_CUE_H
#define APLAY_CUE_H
#include <iconv.h>
#include <dirent.h>
#include <ctype.h>
#include <limits.h>
#include <sys/stat.h>

#define CUE_MAX_TRACKS 256
typedef struct {
	char file[PATH_MAX];  /* as resolved on disk */
	char title[256], performer[256];
	int num;
	double start;         /* seconds from the start of `file` */
} cue_track;
typedef struct {
	cue_track t[CUE_MAX_TRACKS];
	int n;
	char album[256], performer[256];
} cue_sheet;

static int cue_utf8_ok(const char *s)
{
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		int n = *p < 0x80 ? 0 : (*p & 0xe0) == 0xc0 ? 1 : (*p & 0xf0) == 0xe0 ? 2 : (*p & 0xf8) == 0xf0 ? 3 : -1;
		if (n < 0) return 0;
		p++;
		while (n--) if ((*p++ & 0xc0) != 0x80) return 0;
	}
	return 1;
}

/* returns malloc'd UTF-8 text */
static char *cue_to_utf8(const char *raw, size_t len)
{
	char *in = (char *)malloc(len + 1), *out = NULL;
	if (!in) return NULL;
	memcpy(in, raw, len);
	in[len] = 0;
	if (len >= 3 && !memcmp(in, "\xef\xbb\xbf", 3)) memmove(in, in + 3, len - 2);
	if (cue_utf8_ok(in)) return in;
	{
		iconv_t cd = iconv_open("UTF-8", "CP932");
		size_t inleft, outleft, cap;
		char *ip = in, *op;
		if (cd == (iconv_t)-1) cd = iconv_open("UTF-8", "SHIFT_JIS");
		if (cd == (iconv_t)-1) return in;
		inleft = strlen(in);
		cap = inleft * 3 + 8;
		out = (char *)malloc(cap);
		if (!out) { iconv_close(cd); return in; }
		op = out;
		outleft = cap - 1;
		while (inleft) {
			if (iconv(cd, &ip, &inleft, &op, &outleft) == (size_t)-1) {
				if (inleft && outleft) { ip++; inleft--; *op++ = '?'; outleft--; } /* skip bad byte */
				else break;
			}
		}
		*op = 0;
		iconv_close(cd);
		free(in);
		return out;
	}
}

/* argument starting at s: "quoted" or bare token */
static void cue_arg(const char *s, char *dst, size_t cap)
{
	size_t n = 0;
	while (*s == ' ' || *s == '\t') s++;
	if (*s == '"') {
		s++;
		while (*s && *s != '"' && n + 1 < cap) dst[n++] = *s++;
	} else {
		while (*s && !isspace((unsigned char)*s) && n + 1 < cap) dst[n++] = *s++;
	}
	dst[n] = 0;
}

static int cue_exists(const char *p) { return access(p, R_OK) == 0; }

/* Sheet written with a broken encoding: every character that could not be converted became '_'
 * ("01. ______.flac" for "01. モゲ太のうた.flac").  '_' in `pat` matches one UTF-8 character of `name`. */
static int cue_wild_match(const char *pat, const char *name)
{
	while (*pat && *name) {
		if (*pat == '_') {
			name++;
			while (((unsigned char)*name & 0xc0) == 0x80) name++;   /* rest of a multi-byte character */
			pat++;
		} else if (*pat++ != *name++) return 0;
	}
	return !*pat && !*name;
}

/* The one file in `dir` that matches the pattern (only if it is unique). */
static int cue_wild_find(const char *dir, const char *pat, char *out)
{
	DIR *d = opendir(dir[0] ? dir : ".");
	struct dirent *e;
	int hits = 0;
	char found[PATH_MAX] = "";
	if (!d) return 0;
	while ((e = readdir(d))) {
		if (cue_wild_match(pat, e->d_name)) {
			if (hits++) break;
			snprintf(found, sizeof found, "%s", e->d_name);
		}
	}
	if (hits != 1) {
		/* still nothing: the same track number and extension ("08. xxx.flac"), if only one file has it */
		const char *px = strrchr(pat, '.');
		size_t nd = 0;
		hits = 0;
		while (isdigit((unsigned char)pat[nd])) nd++;
		rewinddir(d);
		while (nd && px && (e = readdir(d))) {
			const char *ex = strrchr(e->d_name, '.');
			size_t k = 0;
			while (isdigit((unsigned char)e->d_name[k])) k++;
			if (k == nd && !strncmp(e->d_name, pat, nd) && ex && !strcasecmp(ex, px)) {
				if (hits++) break;
				snprintf(found, sizeof found, "%s", e->d_name);
			}
		}
	}
	closedir(d);
	if (hits != 1) return 0;
	snprintf(out, PATH_MAX, "%s%s", dir, found);
	return 1;
}

static void cue_resolve(const char *cuepath, const char *name, char *out)
{
	static const char *alt[] = {"flac", "ape", "wv", "tta", "wma", "m4a", "ogg", "opus", "mp3", "wav", NULL};
	char dir[PATH_MAX], base[PATH_MAX], *dot;
	const char *sl = strrchr(cuepath, '/');
	size_t dl = sl ? (size_t)(sl - cuepath + 1) : 0;
	int i, pass;
	memcpy(dir, cuepath, dl);
	dir[dl] = 0;
	snprintf(out, PATH_MAX, "%s%s", dir, name);
	if (cue_exists(out)) return;
	{ /* mangled name: '_' stands for a character the sheet's encoding lost */
		char sub[PATH_MAX], pat[PATH_MAX];
		const char *bs = strrchr(name, '/');
		snprintf(sub, sizeof sub, "%s", dir);
		if (bs) { strncat(sub, name, (size_t)(bs - name + 1)); snprintf(pat, sizeof pat, "%s", bs + 1); }
		else snprintf(pat, sizeof pat, "%s", name);
		if (cue_wild_find(sub, pat, out)) return;
		snprintf(out, PATH_MAX, "%s%s", dir, name);
	}
	/* same name, other extension; then the sheet's own name with other extensions */
	for (pass = 0; pass < 2; pass++) {
		if (pass == 0) snprintf(base, sizeof base, "%s%s", dir, name);
		else snprintf(base, sizeof base, "%s", cuepath);
		dot = strrchr(base, '.');
		if (dot && dot > strrchr(base, '/')) *dot = 0;
		for (i = 0; alt[i]; i++) {
			snprintf(out, PATH_MAX, "%s.%s", base, alt[i]);
			if (cue_exists(out)) return;
		}
	}
	snprintf(out, PATH_MAX, "%s%s", dir, name); /* unresolved */
}

static int cue_parse(const char *path, cue_sheet *cs)
{
	FILE *f = fopen(path, "rb");
	long n;
	char *raw, *txt, *line, *save = NULL, curfile[PATH_MAX] = "";
	cue_track *cur = NULL;
	memset(cs, 0, sizeof *cs);
	if (!f) return -1;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n <= 0 || n > (8 << 20)) { fclose(f); return -1; }
	raw = (char *)malloc((size_t)n + 1);
	if (!raw || fread(raw, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(raw); return -1; }
	fclose(f);
	txt = cue_to_utf8(raw, (size_t)n);
	free(raw);
	if (!txt) return -1;
	for (line = strtok_r(txt, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
		const char *p = line;
		while (*p == ' ' || *p == '\t') p++;
		if (!strncasecmp(p, "FILE ", 5)) {
			char nm[PATH_MAX];
			cue_arg(p + 5, nm, sizeof nm);
			cue_resolve(path, nm, curfile);
		} else if (!strncasecmp(p, "TRACK ", 6)) {
			if (cs->n >= CUE_MAX_TRACKS) break;
			cur = &cs->t[cs->n++];
			cur->num = atoi(p + 6);
			cur->start = -1;
			snprintf(cur->file, sizeof cur->file, "%s", curfile);
		} else if (!strncasecmp(p, "TITLE ", 6)) {
			if (cur) cue_arg(p + 6, cur->title, sizeof cur->title);
			else cue_arg(p + 6, cs->album, sizeof cs->album);
		} else if (!strncasecmp(p, "PERFORMER ", 10)) {
			if (cur) cue_arg(p + 10, cur->performer, sizeof cur->performer);
			else cue_arg(p + 10, cs->performer, sizeof cs->performer);
		} else if (!strncasecmp(p, "INDEX 01 ", 9) && cur) {
			int mm = 0, ss = 0, ff = 0;
			if (sscanf(p + 9, "%d:%d:%d", &mm, &ss, &ff) == 3) cur->start = mm * 60.0 + ss + ff / 75.0;
		}
	}
	free(txt);
	{ /* drop tracks without INDEX 01 */
		int i, w = 0;
		for (i = 0; i < cs->n; i++)
			if (cs->t[i].start >= 0) cs->t[w++] = cs->t[i];
		cs->n = w;
	}
	return cs->n ? 0 : -1;
}

/* ---- audio files covered by a sheet in the same directory (skip them as plain files) ---- */
static char cue_cache_dir[PATH_MAX];
static char (*cue_cache_files)[PATH_MAX];
static int cue_cache_n;

static void cue_cache_build(const char *dir)
{
	DIR *d;
	struct dirent *e;
	free(cue_cache_files);
	cue_cache_files = NULL;
	cue_cache_n = 0;
	snprintf(cue_cache_dir, sizeof cue_cache_dir, "%s", dir);
	d = opendir(*dir ? dir : ".");
	if (!d) return;
	cue_cache_files = (char (*)[PATH_MAX])malloc(256 * PATH_MAX);
	while ((e = readdir(d)) && cue_cache_files && cue_cache_n < 240) {
		size_t l = strlen(e->d_name);
		if (l > 4 && !strcasecmp(e->d_name + l - 4, ".cue")) {
			char p[PATH_MAX];
			cue_sheet *cs = (cue_sheet *)malloc(sizeof *cs);
			int i, j;
			snprintf(p, sizeof p, "%s%s%s", dir, *dir ? "/" : "", e->d_name);
			if (cs && !cue_parse(p, cs)) {
				for (i = 0; i < cs->n && cue_cache_n < 250; i++) {
					for (j = 0; j < cue_cache_n; j++)
						if (!strcmp(cue_cache_files[j], cs->t[i].file)) break;
					if (j == cue_cache_n && cue_exists(cs->t[i].file))
						snprintf(cue_cache_files[cue_cache_n++], PATH_MAX, "%s", cs->t[i].file);
				}
			}
			free(cs);
		}
	}
	closedir(d);
}

static int cue_covers(const char *path)
{
	char dir[PATH_MAX];
	const char *sl = strrchr(path, '/');
	size_t dl = sl ? (size_t)(sl - path) : 0;
	int i;
	memcpy(dir, path, dl);
	dir[dl] = 0;
	/* cue_resolve() builds "<dir>/<name>" with the sheet's own directory prefix */
	if (strcmp(dir, cue_cache_dir) || !cue_cache_files) cue_cache_build(dir);
	for (i = 0; i < cue_cache_n; i++) {
		if (!strcmp(cue_cache_files[i], path)) return 1;
		{ /* same inode (case-insensitive file systems, symlinks) */
			struct stat sa, sb;
			if (!stat(cue_cache_files[i], &sa) && !stat(path, &sb) && sa.st_ino == sb.st_ino && sa.st_dev == sb.st_dev) return 1;
		}
	}
	return 0;
}
#endif

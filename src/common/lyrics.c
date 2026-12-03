#include <disc/charset.h>
#include <disc/doc.h>
#include <disc/lyrics.h>
#include <disc/tagread.h>
#include <disc/text.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define SIDECAR_CAP (512 << 10)
#define DOC_CAP (1 << 20)
#define CACHE_DIRS 32
#define KEY 256

struct ent {
	char *name;
	bool dir;
};

struct dcache {
	char *path;
	time_t mtime;
	struct ent *e;
	int n;
	unsigned age;
};

struct lyr_ctx {
	struct dcache d[CACHE_DIRS];
	unsigned age;
	char last_dir[1024];
	int last_fam;
};

enum { W_SAME, W_SUB, W_PAR, W_GLOBAL, W_ARTIST };
enum { M_NONE, M_IMAGE, M_DIGITS, M_TITLE, M_STEM };

struct cand {
	char *path;
	int where, match, ext;
	bool doc;
};

struct cands {
	struct cand *v;
	int n;
};

struct section {
	const char *title;
	int track;
	char **others;
	int n;
};

static const char *const lyric_dirs[] = { "lyrics", "lyric", "lrc", "text", "texts", "txt", "тексты", "слова", "текст" };

struct lyr_ctx *lyr_ctx_new(void)
{
	return calloc(1, sizeof(struct lyr_ctx));
}

static void dc_clear(struct dcache *d)
{
	for (int i = 0; i < d->n; i++)
		free(d->e[i].name);
	free(d->e);
	free(d->path);
	memset(d, 0, sizeof(*d));
}

void lyr_ctx_flush(struct lyr_ctx *cx)
{
	for (int i = 0; i < CACHE_DIRS; i++)
		dc_clear(&cx->d[i]);
	cx->last_dir[0] = 0;
}

void lyr_ctx_free(struct lyr_ctx *cx)
{
	if (!cx)
		return;
	lyr_ctx_flush(cx);
	free(cx);
}

static int by_name(const void *a, const void *b)
{
	return strcmp(((const struct ent *)a)->name, ((const struct ent *)b)->name);
}

static struct dcache *list_dir(struct lyr_ctx *cx, const char *path)
{
	struct stat st;
	struct dcache *v = NULL;
	DIR *d;
	struct dirent *de;

	if (stat(path, &st) || !S_ISDIR(st.st_mode))
		return NULL;
	for (int i = 0; i < CACHE_DIRS; i++) {
		struct dcache *c = &cx->d[i];
		if (c->path && !strcmp(c->path, path)) {
			if (c->mtime == st.st_mtime) {
				c->age = ++cx->age;
				return c;
			}
			v = c;
			break;
		}
		if (!v || c->age < v->age)
			v = c;
	}
	dc_clear(v);
	if (!(d = opendir(path)))
		return NULL;
	v->path = strdup(path);
	v->mtime = st.st_mtime;
	v->age = ++cx->age;
	while ((de = readdir(d)) && v->n < 4096) {
		bool dir;
		if (de->d_name[0] == '.')
			continue;
		if (de->d_type == DT_UNKNOWN || de->d_type == DT_LNK) {
			char p[1024];
			struct stat s2;
			snprintf(p, sizeof(p), "%s/%s", path, de->d_name);
			dir = !stat(p, &s2) && S_ISDIR(s2.st_mode);
		} else {
			dir = de->d_type == DT_DIR;
		}
		if (!(v->n & 63))
			v->e = realloc(v->e, (v->n + 64) * sizeof(*v->e));
		v->e[v->n++] = (struct ent){ strdup(de->d_name), dir };
	}
	closedir(d);
	qsort(v->e, v->n, sizeof(*v->e), by_name);
	return v;
}

static bool pjoin(char *out, size_t n, const char *a, const char *b, const char *c)
{
	int r = c ? snprintf(out, n, "%s/%s/%s", a, b, c) : snprintf(out, n, "%s/%s", a, b);
	return r > 0 && (size_t)r < n;
}

static const char *ext_of(const char *name)
{
	const char *d = strrchr(name, '.');
	return d && d != name ? d : "";
}

static int text_ext(const char *name)
{
	static const char *const ex[] = { ".lrc", ".txt", ".rtf", ".htm", ".html" };
	const char *e = ext_of(name);
	for (int i = 0; i < 5; i++)
		if (!strcasecmp(e, ex[i]))
			return i + 1;
	return 0;
}

static void stem_of(char *out, size_t len, const char *name)
{
	const char *e = ext_of(name);
	snprintf(out, len, "%.*s", (int)(*e ? (size_t)(e - name) : strlen(name)), name);
}

static void key(char *out, const char *s)
{
	fold_key(out, KEY, s);
}

static void key_noparen(char *out, const char *s)
{
	char t[KEY * 2];
	size_t n;

	snprintf(t, sizeof(t), "%s", s);
	n = strlen(t);
	while (n && t[n - 1] == ' ')
		t[--n] = 0;
	while (n && (t[n - 1] == ')' || t[n - 1] == ']')) {
		char *o = strrchr(t, t[n - 1] == ')' ? '(' : '[');
		if (!o || o == t)
			break;
		*o = 0;
		n = strlen(t);
		while (n && t[n - 1] == ' ')
			t[--n] = 0;
	}
	fold_key(out, KEY, t);
}

static void digits(char *out, size_t len, const char *s)
{
	size_t o = 0;
	for (; *s && o + 1 < len; s++)
		if (*s >= '0' && *s <= '9')
			out[o++] = *s;
	out[o] = 0;
}

struct want {
	char stem[KEY], title[KEY], title_np[KEY], artist[KEY], album[KEY], dig[32];
	bool image;
};

static bool part_eq(const char *s, size_t n, const char *k, const char *knp)
{
	char t[KEY * 2], a[KEY], b[KEY];

	if (!*k || n >= sizeof(t))
		return false;
	memcpy(t, s, n);
	t[n] = 0;
	key(a, t);
	key_noparen(b, t);
	return (*a && !strcmp(a, k)) || (*b && *knp && !strcmp(b, knp));
}

static bool has_part(const char *s, const char *k, const char *knp)
{
	const char *p = s, *dash;

	if (part_eq(s, strlen(s), k, knp))
		return true;
	while ((dash = strstr(p, " - "))) {
		if (part_eq(p, dash - p, k, knp) || part_eq(dash + 3, strlen(dash + 3), k, knp))
			return true;
		p = dash + 3;
	}
	return part_eq(p, strlen(p), k, knp);
}

static int match(const struct want *w, const char *name, int where)
{
	char stem[KEY * 2], k[KEY], dg[32];
	const char *t;

	stem_of(stem, sizeof(stem), name);
	key(k, stem);
	if (where == W_GLOBAL) {
		const char *dash = strstr(stem, " - ");
		return dash && part_eq(stem, dash - stem, w->artist, w->artist) && has_part(dash + 3, w->title, w->title_np)
			       ? M_TITLE
			       : M_NONE;
	}
	if (*w->stem && !strcmp(k, w->stem))
		return w->image ? M_IMAGE : M_STEM;
	t = skip_track_no(stem);
	if (has_part(t, w->title, w->title_np))
		return M_TITLE;
	if ((where == W_SUB || where == W_PAR) && strlen(w->dig) >= 4) {
		digits(dg, sizeof(dg), stem);
		if (!strcmp(dg, w->dig))
			return M_DIGITS;
	}
	return M_NONE;
}

static bool is_doc_name(const char *name)
{
	static const char *const words[] = { "lyric", "текст", "tekst", "songtext", "слова" };
	char stem[KEY * 2], k[KEY];

	stem_of(stem, sizeof(stem), name);
	key(k, stem);
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
		if (strstr(k, words[i]))
			return true;
	return false;
}

static bool album_name(const struct want *w, const char *name)
{
	char stem[KEY * 2], k[KEY];

	if (strlen(w->album) < 4)
		return false;
	stem_of(stem, sizeof(stem), name);
	key(k, stem);
	return !strcmp(k, w->album);
}

static bool is_lyric_dir(const char *name)
{
	char k[KEY];

	key(k, name);
	for (size_t i = 0; i < sizeof(lyric_dirs) / sizeof(lyric_dirs[0]); i++)
		if (!strcmp(k, lyric_dirs[i]))
			return true;
	return false;
}

static void scan_dir(struct lyr_ctx *cx, const struct want *w, const char *dir, int where, struct cands *c)
{
	struct dcache *d = list_dir(cx, dir);

	if (!d)
		return;
	for (int i = 0; i < d->n && c->n < 64; i++) {
		int ext, m;
		bool doc;
		if (d->e[i].dir || !(ext = text_ext(d->e[i].name)))
			continue;
		m = match(w, d->e[i].name, where);
		doc = !m && ext > 1 && where != W_GLOBAL && where != W_ARTIST && (is_doc_name(d->e[i].name) || album_name(w, d->e[i].name));
		if (!m && !doc)
			continue;
		size_t pl = strlen(dir) + strlen(d->e[i].name) + 2;
		char *p = malloc(pl);
		snprintf(p, pl, "%s/%s", dir, d->e[i].name);
		for (int j = 0; j < c->n && p; j++)
			if (!strcmp(c->v[j].path, p)) {
				free(p);
				p = NULL;
			}
		if (!p)
			continue;
		c->v = realloc(c->v, (c->n + 1) * sizeof(*c->v));
		c->v[c->n++] = (struct cand){ p, where, m, ext, doc };
	}
}

static int cand_cmp(const void *a, const void *b)
{
	const struct cand *x = a, *y = b;
	if (x->doc != y->doc)
		return x->doc - y->doc;
	if (x->match != y->match)
		return y->match - x->match;
	if (x->where != y->where)
		return x->where - y->where;
	return x->ext - y->ext;
}

static void gather(struct lyr_ctx *cx, const struct lyr_query *q, const struct want *w, const char *dir,
		   struct cands *c)
{
	char buf[1024], *rest, *p;
	struct dcache *d;
	size_t rootlen = q->root ? strlen(q->root) : 0;

	scan_dir(cx, w, dir, W_SAME, c);
	if ((d = list_dir(cx, dir)))
		for (int i = 0, nested = 0; i < d->n; i++) {
			struct dcache *sd;
			if (!d->e[i].dir || !pjoin(buf, sizeof(buf), dir, d->e[i].name, NULL))
				continue;
			if (is_lyric_dir(d->e[i].name)) {
				scan_dir(cx, w, buf, W_SUB, c);
				continue;
			}
			if (nested++ >= 8 || !(sd = list_dir(cx, buf)))
				continue;
			char base[1024];
			snprintf(base, sizeof(base), "%s", buf);
			for (int j = 0; j < sd->n; j++)
				if (sd->e[j].dir && is_lyric_dir(sd->e[j].name) && pjoin(buf, sizeof(buf), base, sd->e[j].name, NULL))
					scan_dir(cx, w, buf, W_SUB, c);
		}
	snprintf(buf, sizeof(buf), "%s", dir);
	rest = NULL;
	for (int up = 0; up < 4; up++) {
		char anc[1024], child[512], sub[1024];
		struct dcache *ad;
		if (!(p = strrchr(buf, '/')) || p == buf || (size_t)(p - buf) <= rootlen)
			break;
		snprintf(child, sizeof(child), "%s", p + 1);
		*p = 0;
		snprintf(anc, sizeof(anc), "%s", buf);
		if (!(ad = list_dir(cx, anc)))
			break;
		for (int i = 0; i < ad->n; i++) {
			if (!ad->e[i].dir || !strcmp(ad->e[i].name, child) || !is_lyric_dir(ad->e[i].name))
				continue;
			if (rest && pjoin(sub, sizeof(sub), anc, ad->e[i].name, rest))
				scan_dir(cx, w, sub, W_PAR, c);
			if (pjoin(sub, sizeof(sub), anc, ad->e[i].name, NULL))
				scan_dir(cx, w, sub, W_PAR, c);
		}
		char nr[1024];
		if (rest ? !pjoin(nr, sizeof(nr), child, rest, NULL) : snprintf(nr, sizeof(nr), "%s", child) >= (int)sizeof(nr))
			break;
		free(rest);
		rest = strdup(nr);
	}
	free(rest);
	if (q->root && *w->artist) {
		snprintf(buf, sizeof(buf), "%s/Lyrics", q->root);
		scan_dir(cx, w, buf, W_GLOBAL, c);
		const char *a = q->artist && *q->artist ? q->artist : q->albumartist;
		if (a && !strchr(a, '/') && pjoin(buf, sizeof(buf), q->root, "Lyrics", a))
			scan_dir(cx, w, buf, W_ARTIST, c);
	}
	if (c->n)
		qsort(c->v, c->n, sizeof(*c->v), cand_cmp);
}

static char *slurp(const char *path, size_t cap, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;

	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) || (sz = ftell(f)) < 0 || (size_t)sz > cap) {
		fclose(f);
		return NULL;
	}
	rewind(f);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static int prior_of(struct lyr_ctx *cx, const struct lyr_query *q, const char *dir)
{
	if (q->prior != FAM_NONE)
		return q->prior;
	return !strcmp(cx->last_dir, dir) ? cx->last_fam : FAM_NONE;
}

static void set_src(struct lyr_found *f, const char *src, int cs, const char *file, const char *root)
{
	snprintf(f->src, sizeof(f->src), "%s", src);
	snprintf(f->cs, sizeof(f->cs), "%s", cs_name(cs));
	if (file && root && !strncmp(file, root, strlen(root)) && file[strlen(root)] == '/')
		file += strlen(root) + 1;
	snprintf(f->file, sizeof(f->file), "%s", file ? file : "");
}

static const char *const ext_src[] = { "", "LRC file", "text file", "RTF file", "HTML file", "HTML file" };

static bool multi_song(const char *t, const struct section *sec)
{
	char own[KEY], line[512], k[KEY];
	int hits = 0;

	key_noparen(own, sec->title);
	for (const char *p = t; *p && hits < 2;) {
		size_t n = strcspn(p, "\n");
		if (n < sizeof(line)) {
			memcpy(line, p, n);
			line[n] = 0;
			key_noparen(k, skip_track_no(line));
			for (int i = 0; *k && i < sec->n; i++) {
				char o[KEY];
				key_noparen(o, skip_track_no(sec->others[i]));
				if (*o && strcmp(o, own) && !strcmp(o, k)) {
					hits++;
					break;
				}
			}
		}
		p += n + (p[n] ? 1 : 0);
	}
	return hits >= 2;
}

static bool read_sidecar(const struct cand *c, const struct section *sec, int force, int prior, struct lyrics *l,
			 int *cs)
{
	size_t n;
	char *b = slurp(c->path, c->doc || c->match == M_TITLE ? DOC_CAP : SIDECAR_CAP, &n), *t;
	bool ok;

	if (!b)
		return false;
	t = c->ext >= 3 ? doc_text(b, n, c->path, force, prior, cs) : cs_decode(b, n, force, prior, cs);
	free(b);
	if (t && c->match == M_TITLE && c->ext != 1 && sec && multi_song(t, sec)) {
		char *part = doc_section(t, sec->title, sec->track, (const char *const *)sec->others, sec->n);
		if (part) {
			free(t);
			t = part;
		}
	}
	ok = t && lrc_parse(t, l);
	free(t);
	return ok;
}

static bool embedded_text(const struct tag_lyr *t, int force, int prior, struct lyrics *l, int *cs)
{
	if (t->n_frags) {
		struct lyr_frag *fr = calloc(t->n_frags, sizeof(*fr));
		char *all = NULL;
		size_t an = 0;
		int enc = t->enc;
		bool ok;
		if (enc != CS_UTF16LE && enc != CS_UTF16BE) {
			for (int i = 0; i < t->n_frags; i++) {
				all = realloc(all, an + t->frags[i].len + 1);
				memcpy(all + an, t->frags[i].data, t->frags[i].len);
				an += t->frags[i].len;
				all[an++] = '\n';
			}
			enc = all ? cs_detect(all, an, prior) : CS_UTF8;
			if (force >= 0 && enc != CS_UTF8 && enc != CS_UTF16LE && enc != CS_UTF16BE)
				enc = force;
			free(all);
		}
		for (int i = 0; i < t->n_frags; i++)
			fr[i] = (struct lyr_frag){ t->frags[i].ms, cs_convert(t->frags[i].data, t->frags[i].len, enc) ?: strdup("") };
		ok = lrc_from_frags(fr, t->n_frags, l);
		for (int i = 0; i < t->n_frags; i++)
			free((char *)fr[i].text);
		free(fr);
		*cs = enc;
		return ok;
	}
	char *s = tag_text(t->data, t->len, t->enc, force, prior, cs);
	bool ok = s && lrc_parse(s, l);
	free(s);
	return ok;
}

static void others_of(struct lyr_ctx *cx, const char *dir, char ***out, int *n)
{
	struct dcache *d = list_dir(cx, dir);
	static const char *const audio[] = { ".mp3", ".flac", ".m4a", ".ogg", ".opus", ".wav", ".ape", ".wv", ".mp2",
					     ".aiff", ".aif", ".wma", ".mka", ".dsf", ".tta", ".mpc", ".aifc" };
	*out = NULL;
	*n = 0;
	if (!d)
		return;
	for (int i = 0; i < d->n && *n < 512; i++) {
		const char *e = ext_of(d->e[i].name);
		for (size_t j = 0; j < sizeof(audio) / sizeof(audio[0]); j++)
			if (!strcasecmp(e, audio[j])) {
				char stem[KEY * 2];
				stem_of(stem, sizeof(stem), d->e[i].name);
				*out = realloc(*out, (*n + 1) * sizeof(**out));
				(*out)[(*n)++] = strdup(stem);
				break;
			}
	}
}

bool lyrics_find(struct lyr_ctx *cx, const struct lyr_query *q, struct lyr_found *out)
{
	char dir[1024], name[512], stem[KEY * 2];
	const char *slash;
	struct want w = { 0 };
	struct cands c = { 0 };
	struct lyrics plain_side = { 0 }, plain_emb = { 0 };
	struct cand *ps = NULL;
	struct tag_result tr = { 0 };
	const struct tag_lyr *pe = NULL;
	int prior, cs, ps_cs = CS_NONE, pe_cs = CS_NONE, track = q->track ? atoi(q->track) : 0;
	bool found = false;

	memset(out, 0, sizeof(*out));
	if (!q->path || !(slash = strrchr(q->path, '/')))
		return false;
	snprintf(dir, sizeof(dir), "%.*s", (int)(slash - q->path), q->path);
	snprintf(name, sizeof(name), "%s", slash + 1);
	stem_of(stem, sizeof(stem), name);
	key(w.stem, stem);
	key(w.title, q->title && *q->title ? skip_track_no(q->title) : skip_track_no(stem));
	key_noparen(w.title_np, q->title && *q->title ? skip_track_no(q->title) : skip_track_no(stem));
	key(w.artist, q->artist && *q->artist ? q->artist : q->albumartist ? q->albumartist : "");
	key_noparen(w.album, q->album ? q->album : "");
	digits(w.dig, sizeof(w.dig), stem);
	w.image = q->image;
	if (!track)
		track = atoi(stem);
	prior = prior_of(cx, q, dir);

	gather(cx, q, &w, dir, &c);
	struct section sec = { q->title && *q->title ? q->title : skip_track_no(stem), track, NULL, 0 };
	others_of(cx, dir, &sec.others, &sec.n);
	for (int i = 0; i < c.n && !found; i++) {
		struct lyrics l;
		if (c.v[i].doc || c.v[i].match == M_IMAGE || !read_sidecar(&c.v[i], &sec, q->force, prior, &l, &cs))
			continue;
		if (l.synced) {
			out->l = l;
			set_src(out, ext_src[c.v[i].ext], cs, c.v[i].path, q->root);
			found = true;
		} else if (!ps) {
			plain_side = l;
			ps = &c.v[i];
			ps_cs = cs;
		} else {
			lrc_free(&l);
		}
	}
	if (q->image && !found)
		for (int i = 0; i < c.n && !found; i++) {
			struct lyrics l;
			if (c.v[i].match != M_IMAGE || !read_sidecar(&c.v[i], NULL, q->force, prior, &l, &cs))
				continue;
			if (l.synced && lrc_slice(&l, q->start_ms, q->end_ms)) {
				out->l = l;
				set_src(out, ext_src[c.v[i].ext], cs, c.v[i].path, q->root);
				found = true;
			} else {
				lrc_free(&l);
			}
		}
	if (!found && tagread_lyrics(q->path, &tr) > 0) {
		for (int pass = 0; pass < 2 && !found; pass++)
			for (int i = 0; i < tr.n && !found; i++) {
				const struct tag_lyr *t = &tr.v[i];
				struct lyrics l;
				bool per_track = q->cue_track ? t->cue == q->cue_track : t->cue == 0;
				bool image_level = q->cue_track && t->cue == 0;
				if ((!per_track && !image_level) || (pass == 0 && t->rank) || (pass == 1 && !t->rank))
					continue;
				if (!embedded_text(t, q->force, prior, &l, &cs))
					continue;
				if (l.synced && (!image_level || lrc_slice(&l, q->start_ms, q->end_ms))) {
					out->l = l;
					set_src(out, t->src, cs, NULL, NULL);
					found = true;
				} else if (l.synced || image_level || pe) {
					if (l.n)
						lrc_free(&l);
				} else {
					plain_emb = l;
					pe = t;
					pe_cs = cs;
				}
			}
	}
	if (!found && ps) {
		out->l = plain_side;
		plain_side.n = 0;
		plain_side.v = NULL;
		set_src(out, ext_src[ps->ext], ps_cs, ps->path, q->root);
		found = true;
	}
	if (!found && pe) {
		out->l = plain_emb;
		plain_emb.n = 0;
		plain_emb.v = NULL;
		set_src(out, pe->src, pe_cs, NULL, NULL);
		found = true;
	}
	if (!found) {
		for (int i = 0; i < c.n && !found; i++) {
			size_t n;
			char *b, *t;
			if (!c.v[i].doc || !(b = slurp(c.v[i].path, DOC_CAP, &n)))
				continue;
			t = doc_text(b, n, c.v[i].path, q->force, prior, &cs);
			free(b);
			char *part = t ? doc_section(t, sec.title, track, (const char *const *)sec.others, sec.n) : NULL;
			if (part && lrc_parse(part, &out->l)) {
				out->l.synced = false;
				set_src(out, "album doc", cs, c.v[i].path, q->root);
				found = true;
			}
			free(part);
			free(t);
		}
	}
	for (int i = 0; i < sec.n; i++)
		free(sec.others[i]);
	free(sec.others);
	if (plain_side.n)
		lrc_free(&plain_side);
	if (plain_emb.n)
		lrc_free(&plain_emb);
	tagread_free(&tr);
	for (int i = 0; i < c.n; i++)
		free(c.v[i].path);
	free(c.v);
	if (found) {
		int fam = cs_family(cs_by_name(out->cs));
		if (fam != FAM_NONE) {
			snprintf(cx->last_dir, sizeof(cx->last_dir), "%s", dir);
			cx->last_fam = fam;
		}
	}
	return found;
}

void lyrics_found_free(struct lyr_found *f)
{
	lrc_free(&f->l);
}

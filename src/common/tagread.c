#include <disc/charset.h>
#include <disc/tagread.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>

#define VALUE_CAP (512 << 10)
#define TAG_CAP (4 << 20)
#define READ_CAP (6 << 20)
#define MAX_ITER 4096
#define MAX_CAND 32

struct rd {
	FILE *f;
	off_t size, audio;
	size_t bytes;
	int iter;
	double frame_ms;
	struct tag_result *out;
};

static uint32_t be24(const unsigned char *b)
{
	return (uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | b[2];
}

static uint32_t be32(const unsigned char *b)
{
	return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static uint64_t be64(const unsigned char *b)
{
	return (uint64_t)be32(b) << 32 | be32(b + 4);
}

static uint32_t le16(const unsigned char *b)
{
	return (uint32_t)b[1] << 8 | b[0];
}

static uint32_t le32(const unsigned char *b)
{
	return (uint32_t)b[3] << 24 | (uint32_t)b[2] << 16 | (uint32_t)b[1] << 8 | b[0];
}

static uint64_t le64(const unsigned char *b)
{
	return (uint64_t)le32(b + 4) << 32 | le32(b);
}

static uint32_t ss32(const unsigned char *b)
{
	return (uint32_t)(b[0] & 0x7f) << 21 | (uint32_t)(b[1] & 0x7f) << 14 | (uint32_t)(b[2] & 0x7f) << 7 | (b[3] & 0x7f);
}

static bool rd_at(struct rd *r, off_t pos, void *buf, size_t n)
{
	if (pos < 0 || pos + (off_t)n > r->size || r->bytes + n > READ_CAP || ++r->iter > MAX_ITER)
		return false;
	if (fseeko(r->f, pos, SEEK_SET) || fread(buf, 1, n, r->f) != n)
		return false;
	r->bytes += n;
	return true;
}

static unsigned char *rd_dup(struct rd *r, off_t pos, size_t n)
{
	unsigned char *b;

	if (n > TAG_CAP || !(b = malloc(n + 2)))
		return NULL;
	if (!rd_at(r, pos, b, n)) {
		free(b);
		return NULL;
	}
	b[n] = b[n + 1] = 0;
	return b;
}

static int lyrics_key(const char *k, size_t n)
{
	char b[64];
	size_t m = 0;

	for (size_t i = 0; i < n && m < sizeof(b) - 1; i++) {
		char c = k[i];
		if (c == ' ' || c == '_' || c == '-' || !c)
			continue;
		b[m++] = c >= 'a' && c <= 'z' ? c - 32 : c;
	}
	b[m] = 0;
	if (!strcmp(b, "LYRICS") || !strcmp(b, "UNSYNCEDLYRICS") || !strcmp(b, "UNSYNCLYRICS") ||
	    !strcmp(b, "SYNCEDLYRICS") || !strcmp(b, "LYRICSSYNCED") || !strcmp(b, "WM/LYRICS"))
		return 0;
	if (!strncmp(b, "CUETRACK", 8)) {
		char *e;
		long v = strtol(b + 8, &e, 10);
		if (v > 0 && v < 1000 && e > b + 8 && !strcmp(e, "LYRICS"))
			return (int)v;
	}
	return -1;
}

static struct tag_lyr *add(struct rd *r, const char *src, int enc, int cue, const void *data, size_t len)
{
	struct tag_result *o = r->out;
	struct tag_lyr *t;

	if (o->n >= MAX_CAND)
		return NULL;
	o->v = realloc(o->v, (o->n + 1) * sizeof(*o->v));
	t = &o->v[o->n++];
	memset(t, 0, sizeof(*t));
	t->data = malloc(len + 1);
	memcpy(t->data, data, len);
	t->data[len] = 0;
	t->len = len;
	t->enc = enc;
	t->cue = cue;
	snprintf(t->src, sizeof(t->src), "%s", src);
	return t;
}

static size_t deunsync(unsigned char *b, size_t n)
{
	size_t o = 0;

	for (size_t i = 0; i < n; i++) {
		b[o++] = b[i];
		if (b[i] == 0xff && i + 1 < n && b[i + 1] == 0)
			i++;
	}
	return o;
}

static bool wide(int enc)
{
	return enc == 1 || enc == 2;
}

static size_t slen(const unsigned char *p, size_t n, int enc)
{
	size_t i = 0;

	if (wide(enc)) {
		while (i + 1 < n && (p[i] || p[i + 1]))
			i += 2;
		return i + 1 < n ? i : n;
	}
	while (i < n && p[i])
		i++;
	return i;
}

static size_t skip_str(const unsigned char *p, size_t n, int enc)
{
	size_t l = slen(p, n, enc), t = wide(enc) ? 2 : 1;
	return l + t <= n ? l + t : n;
}

static int bom(const unsigned char **p, size_t *n, int enc, int def)
{
	if (enc == 2)
		return CS_UTF16BE;
	if (enc != 1)
		return CS_NONE;
	if (*n >= 2 && (*p)[0] == 0xff && (*p)[1] == 0xfe) {
		*p += 2;
		*n -= 2;
		return CS_UTF16LE;
	}
	if (*n >= 2 && (*p)[0] == 0xfe && (*p)[1] == 0xff) {
		*p += 2;
		*n -= 2;
		return CS_UTF16BE;
	}
	return def;
}

static void ascii(char *out, size_t cap, const unsigned char *p, size_t n)
{
	size_t o = 0;

	for (size_t i = 0; i < n && o < cap - 1; i++)
		if (p[i] && p[i] < 0x80 && !(i == 0 && p[i] == 0xff))
			out[o++] = p[i];
	out[o] = 0;
}

static size_t trim_nul(const unsigned char *p, size_t n)
{
	while (n && !p[n - 1])
		n--;
	return n;
}

static size_t trim_wide(const unsigned char *p, size_t n, int cs)
{
	if (cs != CS_UTF16LE && cs != CS_UTF16BE)
		return trim_nul(p, n);
	n &= ~(size_t)1;
	while (n >= 2 && !p[n - 1] && !p[n - 2])
		n -= 2;
	return n;
}

static void mpeg_frame_ms(struct rd *r)
{
	static const int rates[3][3] = { { 44100, 48000, 32000 }, { 22050, 24000, 16000 }, { 11025, 12000, 8000 } };
	unsigned char h[4];
	int ver, layer, sr, v, samples;

	if (r->frame_ms || !rd_at(r, r->audio, h, 4) || h[0] != 0xff || (h[1] & 0xe0) != 0xe0)
		return;
	ver = h[1] >> 3 & 3;
	layer = h[1] >> 1 & 3;
	sr = h[2] >> 2 & 3;
	if (ver == 1 || !layer || sr == 3)
		return;
	v = ver == 3 ? 0 : ver == 2 ? 1 : 2;
	samples = layer == 3 ? 384 : layer == 2 || v == 0 ? 1152 : 576;
	r->frame_ms = samples * 1000.0 / rates[v][sr];
}

static void id3_frame(struct rd *r, const char *id, const unsigned char *d, size_t n)
{
	int enc, cs;
	const unsigned char *p;
	size_t m;

	if (n < 2)
		return;
	enc = d[0];
	if (!strcmp(id, "USLT") || !strcmp(id, "ULT")) {
		if (n < 5)
			return;
		p = d + 4;
		m = n - 4;
		const unsigned char *dp = p;
		size_t dm = m;
		cs = bom(&dp, &dm, enc, CS_UTF16LE);
		size_t dl = slen(dp, dm, enc), adv = (dp - p) + skip_str(dp, dm, enc);
		p += adv;
		m -= adv;
		cs = bom(&p, &m, enc, cs);
		m = trim_wide(p, m, cs);
		struct tag_lyr *t = add(r, "ID3 USLT", cs, 0, p, m);
		if (t)
			t->rank = dl ? 1 : 0;
	} else if (!strcmp(id, "SYLT") || !strcmp(id, "SLT")) {
		int fmt;
		struct tag_lyr *t;
		if (n < 7)
			return;
		fmt = d[4];
		p = d + 6;
		m = n - 6;
		cs = bom(&p, &m, enc, CS_UTF16LE);
		size_t adv = skip_str(p, m, enc);
		p += adv;
		m -= adv;
		if (fmt == 1)
			mpeg_frame_ms(r);
		if ((fmt != 1 && fmt != 2) || (fmt == 1 && !r->frame_ms))
			return;
		if (!(t = add(r, "ID3 SYLT", cs, 0, "", 0)))
			return;
		while (m > 4 && t->n_frags < 4000) {
			const unsigned char *tp = p;
			size_t tm = m;
			int fcs = bom(&tp, &tm, enc, cs);
			size_t l = slen(tp, tm, enc), step = (tp - p) + l + (wide(enc) ? 2 : 1);
			if (step + 4 > m)
				break;
			uint32_t ts = be32(p + step);
			t->frags = realloc(t->frags, (t->n_frags + 1) * sizeof(*t->frags));
			struct tag_frag *f = &t->frags[t->n_frags++];
			f->ms = fmt == 2 ? ts : (unsigned)(ts * r->frame_ms);
			f->data = malloc(l + 2);
			memcpy(f->data, tp, l);
			f->data[l] = f->data[l + 1] = 0;
			f->len = l;
			t->enc = fcs;
			p += step + 4;
			m -= step + 4;
		}
	} else if (!strcmp(id, "TXXX") || !strcmp(id, "TXX")) {
		char key[64];
		int k;
		p = d + 1;
		m = n - 1;
		const unsigned char *dp = p;
		size_t dm = m;
		cs = bom(&dp, &dm, enc, CS_UTF16LE);
		size_t dl = slen(dp, dm, enc);
		ascii(key, sizeof(key), dp, dl);
		if ((k = lyrics_key(key, strlen(key))) < 0)
			return;
		size_t adv = (dp - p) + skip_str(dp, dm, enc);
		p += adv;
		m -= adv;
		cs = bom(&p, &m, enc, cs);
		add(r, "ID3 TXXX", cs, k, p, trim_wide(p, m, cs));
	}
}

struct src {
	struct rd *r;
	const unsigned char *mem;
	off_t base;
	size_t len;
};

static bool src_get(struct src *s, size_t off, void *buf, size_t n)
{
	if (off + n > s->len)
		return false;
	if (s->mem) {
		memcpy(buf, s->mem + off, n);
		return true;
	}
	return rd_at(s->r, s->base + off, buf, n);
}

static bool valid_id(const unsigned char *h, int n)
{
	for (int i = 0; i < n; i++)
		if (!((h[i] >= 'A' && h[i] <= 'Z') || (h[i] >= '0' && h[i] <= '9')))
			return false;
	return true;
}

static bool wanted(const char *id)
{
	return !strcmp(id, "USLT") || !strcmp(id, "SYLT") || !strcmp(id, "TXXX") || !strcmp(id, "ULT") ||
	       !strcmp(id, "SLT") || !strcmp(id, "TXX");
}

static int id3_walk(struct src *s, size_t off, int ver, bool plain, bool process, bool tag_unsync)
{
	size_t hl = ver == 2 ? 6 : 10;
	int frames = 0;

	while (off + hl <= s->len && frames < 1024) {
		unsigned char h[10];
		size_t fs;
		char id[5] = { 0 };
		if (!src_get(s, off, h, hl))
			return process ? frames : -1;
		if (!h[0])
			break;
		if (!valid_id(h, ver == 2 ? 3 : 4))
			return process ? frames : -1;
		if (ver == 2)
			fs = be24(h + 3);
		else if (ver == 3 || plain)
			fs = be32(h + 4);
		else if ((h[4] | h[5] | h[6] | h[7]) & 0x80)
			return process ? frames : -1;
		else
			fs = ss32(h + 4);
		if (off + hl + fs > s->len)
			return process ? frames : -1;
		memcpy(id, h, ver == 2 ? 3 : 4);
		if (process && wanted(id) && fs > 0) {
			size_t rn = fs < VALUE_CAP ? fs : VALUE_CAP;
			unsigned char *d = malloc(rn + 2);
			size_t n = rn, skip = 0;
			int fl = ver == 2 ? 0 : h[9];
			bool bad = false;
			if (d && src_get(s, off + hl, d, rn)) {
				if (ver == 3) {
					bad = fl & 0xc0;
					skip = fl & 0x20 ? 1 : 0;
				} else if (ver == 4) {
					bad = fl & 0x0c;
					skip = (fl & 0x40 ? 1 : 0) + (fl & 0x01 ? 4 : 0);
					if (fl & 0x02 || tag_unsync)
						n = deunsync(d, n);
				}
				if (!bad && skip < n)
					id3_frame(s->r, id, d + skip, n - skip);
			}
			free(d);
		}
		off += hl + fs;
		frames++;
	}
	return frames;
}

static off_t id3_tag(struct rd *r, off_t pos, off_t limit)
{
	unsigned char h[10], e[6];
	int ver, flags;
	uint32_t size;
	off_t total;
	size_t off = 0;
	struct src s = { r, NULL, pos + 10, 0 };

	if (!rd_at(r, pos, h, 10) || memcmp(h, "ID3", 3))
		return 0;
	ver = h[3];
	flags = h[5];
	if (ver < 2 || ver > 4 || (h[6] | h[7] | h[8] | h[9]) & 0x80)
		return 0;
	size = ss32(h + 6);
	total = 10 + (off_t)size + (ver == 4 && flags & 0x10 ? 10 : 0);
	if (pos + 10 + (off_t)size > limit)
		size = limit - pos - 10;
	s.len = size;
	if (!r->audio)
		r->audio = pos + total;
	if (ver == 2 && flags & 0x40)
		return total;
	unsigned char *mem = NULL;
	if (flags & 0x80 && ver < 4) {
		if (!(mem = rd_dup(r, pos + 10, size)))
			return total;
		s.mem = mem;
		s.len = deunsync(mem, size);
	}
	if (ver >= 3 && flags & 0x40 && src_get(&s, 0, e, 4))
		off = ver == 3 ? 4 + be32(e) : ss32(e);
	bool plain = false;
	if (ver == 4 && id3_walk(&s, off, ver, false, false, false) < 0 && id3_walk(&s, off, ver, true, false, false) >= 0)
		plain = true;
	id3_walk(&s, off, ver, plain, true, ver == 4 && flags & 0x80);
	free(mem);
	return total;
}

struct strm {
	struct rd *r;
	off_t pos, end;
	struct ogg *og;
};

struct ogg {
	struct rd *r;
	off_t next, sbase;
	uint32_t serial;
	bool have_serial;
	unsigned char lace[256];
	int nseg, seg, pages;
	size_t soff;
};

static bool ogg_load(struct ogg *o)
{
	for (int tries = 0; tries < 64; tries++) {
		unsigned char h[27];
		off_t body, len = 0;
		uint32_t serial;
		if (++o->pages > 1024 || !rd_at(o->r, o->next, h, 27) || memcmp(h, "OggS", 4))
			return false;
		o->nseg = h[26];
		if (!rd_at(o->r, o->next + 27, o->lace, o->nseg))
			return false;
		serial = le32(h + 14);
		body = o->next + 27 + o->nseg;
		for (int i = 0; i < o->nseg; i++)
			len += o->lace[i];
		o->next = body + len;
		if (!o->have_serial)
			o->serial = serial, o->have_serial = true;
		if (serial != o->serial)
			continue;
		o->seg = 0;
		o->soff = 0;
		o->sbase = body;
		return true;
	}
	return false;
}

static bool ogg_read(struct ogg *o, void *buf, size_t n, bool skip)
{
	unsigned char *b = buf;

	while (n) {
		size_t avail, k;
		if (o->seg >= o->nseg) {
			if (!ogg_load(o))
				return false;
			continue;
		}
		avail = o->lace[o->seg] - o->soff;
		if (!avail) {
			if (o->lace[o->seg] < 255)
				return false;
			o->sbase += o->lace[o->seg++];
			o->soff = 0;
			continue;
		}
		k = n < avail ? n : avail;
		if (!skip && !rd_at(o->r, o->sbase + o->soff, b, k))
			return false;
		if (!skip)
			b += k;
		o->soff += k;
		n -= k;
	}
	return true;
}

static bool ogg_next_packet(struct ogg *o)
{
	for (int i = 0; i < 100000; i++) {
		if (o->seg >= o->nseg) {
			if (!ogg_load(o))
				return false;
			continue;
		}
		uint8_t l = o->lace[o->seg];
		o->sbase += l;
		o->seg++;
		o->soff = 0;
		if (l < 255)
			return true;
	}
	return false;
}

static bool s_read(struct strm *s, void *buf, size_t n, bool skip)
{
	if (s->og)
		return ogg_read(s->og, buf, n, skip);
	if (s->pos + (off_t)n > s->end)
		return false;
	if (!skip && !rd_at(s->r, s->pos, buf, n))
		return false;
	s->pos += n;
	return true;
}

static void vc_parse(struct strm *s, const char *src)
{
	unsigned char b4[4];
	uint32_t cnt;

	if (!s_read(s, b4, 4, false) || !s_read(s, NULL, le32(b4), true) || !s_read(s, b4, 4, false))
		return;
	cnt = le32(b4);
	for (uint32_t i = 0; i < cnt && i < 4096; i++) {
		char key[64], *eq, *v;
		uint32_t len;
		size_t kn, have, vlen;
		int k;
		if (!s_read(s, b4, 4, false))
			return;
		len = le32(b4);
		kn = len < sizeof(key) ? len : sizeof(key);
		if (!s_read(s, key, kn, false))
			return;
		eq = memchr(key, '=', kn);
		k = eq ? lyrics_key(key, eq - key) : -1;
		if (k < 0) {
			if (!s_read(s, NULL, len - kn, true))
				return;
			continue;
		}
		have = kn - (eq - key + 1);
		vlen = len - (eq - key + 1);
		size_t take = vlen < VALUE_CAP ? vlen : VALUE_CAP;
		v = malloc(take + 1);
		memcpy(v, eq + 1, have < take ? have : take);
		if ((take > have && !s_read(s, v + have, take - have, false)) || (vlen > take && !s_read(s, NULL, vlen - (take > have ? take : have), true))) {
			free(v);
			return;
		}
		add(s->r, src, CS_NONE, k, v, take);
		free(v);
	}
}

static void flac_blocks(struct rd *r, off_t pos)
{
	for (int i = 0; i < 128; i++) {
		unsigned char h[4];
		uint32_t len;
		if (!rd_at(r, pos, h, 4))
			return;
		len = be24(h + 1);
		if ((h[0] & 0x7f) == 4) {
			struct strm s = { r, pos + 4, pos + 4 + len, NULL };
			vc_parse(&s, "FLAC");
		}
		if (h[0] & 0x80)
			return;
		pos += 4 + len;
	}
}

static void ogg(struct rd *r, off_t pos)
{
	struct ogg o = { .r = r, .next = pos };
	struct strm s = { r, 0, 0, &o };
	unsigned char id[8], h[8];

	if (!ogg_load(&o) || !ogg_read(&o, id, 8, false))
		return;
	if (!memcmp(id, "\x01vorbis", 7)) {
		if (ogg_next_packet(&o) && ogg_read(&o, h, 7, false) && !memcmp(h, "\x03vorbis", 7))
			vc_parse(&s, "Ogg");
	} else if (!memcmp(id, "OpusHead", 8)) {
		if (ogg_next_packet(&o) && ogg_read(&o, h, 8, false) && !memcmp(h, "OpusTags", 8))
			vc_parse(&s, "Opus");
	} else if (!memcmp(id, "Speex   ", 8)) {
		if (ogg_next_packet(&o))
			vc_parse(&s, "Speex");
	} else if (!memcmp(id, "\x7f" "FLAC", 5)) {
		for (int i = 0; i < 64 && ogg_next_packet(&o); i++) {
			if (!ogg_read(&o, h, 4, false))
				return;
			if ((h[0] & 0x7f) == 4) {
				vc_parse(&s, "Ogg FLAC");
				return;
			}
			if (h[0] & 0x80)
				return;
		}
	}
}

static void mp4_item(struct rd *r, off_t pos, off_t end, bool freeform)
{
	int k = freeform ? -1 : 0;

	for (int i = 0; i < 16 && pos + 8 <= end; i++) {
		unsigned char h[16];
		uint32_t size;
		if (!rd_at(r, pos, h, 8))
			return;
		size = be32(h);
		if (size < 8 || pos + size > end)
			return;
		if (freeform && !memcmp(h + 4, "name", 4) && size > 12 && size < 76) {
			char name[64];
			if (!rd_at(r, pos + 12, name, size - 12))
				return;
			k = lyrics_key(name, size - 12);
		} else if (!memcmp(h + 4, "data", 4) && k >= 0 && size > 16) {
			unsigned char *v;
			uint32_t type, take = size - 16 < VALUE_CAP ? size - 16 : VALUE_CAP;
			if (!rd_at(r, pos + 8, h + 8, 8) || !(v = rd_dup(r, pos + 16, take)))
				return;
			type = be32(h + 8) & 0xffffff;
			add(r, "MP4", type == 2 ? CS_UTF16BE : CS_NONE, k, v, take);
			free(v);
			return;
		}
		pos += size;
	}
}

static void mp4_boxes(struct rd *r, off_t pos, off_t end, int depth)
{
	for (int i = 0; i < 512 && pos + 8 <= end; i++) {
		unsigned char h[16];
		uint64_t size;
		off_t hl = 8;
		if (!rd_at(r, pos, h, 8))
			return;
		size = be32(h);
		if (size == 1) {
			if (!rd_at(r, pos + 8, h + 8, 8))
				return;
			size = be64(h + 8);
			hl = 16;
		} else if (size == 0) {
			size = end - pos;
		}
		if (size < (uint64_t)hl || (off_t)size > end - pos)
			return;
		const char *t = (const char *)h + 4;
		if ((depth == 0 && !memcmp(t, "moov", 4)) || (depth == 1 && !memcmp(t, "udta", 4))) {
			mp4_boxes(r, pos + hl, pos + size, depth + 1);
		} else if ((depth == 1 || depth == 2) && !memcmp(t, "meta", 4)) {
			unsigned char q[8];
			off_t p = pos + hl;
			if (rd_at(r, p, q, 8) && memcmp(q + 4, "hdlr", 4))
				p += 4;
			mp4_boxes(r, p, pos + size, 3);
		} else if (depth == 3 && !memcmp(t, "ilst", 4)) {
			mp4_boxes(r, pos + hl, pos + size, 4);
		} else if (depth == 4 && (!memcmp(t, "\xa9lyr", 4) || !memcmp(t, "----", 4))) {
			mp4_item(r, pos + hl, pos + size, t[0] == '-');
		}
		if (depth == 0 && !memcmp(t, "moov", 4))
			return;
		pos += size;
	}
}

static void ape_items(struct rd *r, off_t pos, off_t end, uint32_t cnt)
{
	for (uint32_t i = 0; i < cnt && i < 256 && pos + 9 <= end; i++) {
		unsigned char h[8 + 256];
		uint32_t vlen, flags;
		size_t kl, want = end - pos < (off_t)sizeof(h) ? (size_t)(end - pos) : sizeof(h);
		char key[64];
		int k;
		if (!rd_at(r, pos, h, want))
			return;
		vlen = le32(h);
		flags = le32(h + 4);
		kl = strnlen((char *)h + 8, want - 8);
		if (kl >= want - 8)
			return;
		ascii(key, sizeof(key), h + 8, kl);
		k = lyrics_key(key, strlen(key));
		pos += 8 + kl + 1;
		if (pos + (off_t)vlen > end)
			return;
		if (k >= 0 && !(flags & 6) && vlen) {
			uint32_t take = vlen < VALUE_CAP ? vlen : VALUE_CAP;
			unsigned char *v = rd_dup(r, pos, take);
			if (v)
				add(r, "APE", CS_NONE, k, v, trim_nul(v, take));
			free(v);
		}
		pos += vlen;
	}
}

static off_t ape_tag(struct rd *r, off_t end)
{
	unsigned char f[32];
	uint32_t size, cnt, flags;
	off_t items;

	if (end < 32 || !rd_at(r, end - 32, f, 32) || memcmp(f, "APETAGEX", 8))
		return -1;
	size = le32(f + 12);
	cnt = le32(f + 16);
	flags = le32(f + 20);
	if (size < 32 || (off_t)size > end)
		return -1;
	items = end - size;
	ape_items(r, items, end - 32, cnt);
	return items - (flags & 0x80000000u ? 32 : 0);
}

static off_t lyrics3(struct rd *r, off_t end)
{
	unsigned char t[15];

	if (end < 15 || !rd_at(r, end - 15, t, 15))
		return -1;
	if (!memcmp(t + 6, "LYRICS200", 9)) {
		long size = 0;
		unsigned char *b;
		off_t start;
		for (int i = 0; i < 6; i++) {
			if (t[i] < '0' || t[i] > '9')
				return -1;
			size = size * 10 + t[i] - '0';
		}
		start = end - 15 - size;
		if (start < 0 || size < 11 || !(b = rd_dup(r, start, size)))
			return -1;
		if (!memcmp(b, "LYRICSBEGIN", 11))
			for (long i = 11; i + 8 <= size;) {
				long l = 0;
				for (int j = 3; j < 8; j++)
					l = l * 10 + (b[i + j] >= '0' && b[i + j] <= '9' ? b[i + j] - '0' : 0);
				if (i + 8 + l > size)
					break;
				if (!memcmp(b + i, "LYR", 3))
					add(r, "Lyrics3", CS_NONE, 0, b + i + 8, l);
				i += 8 + l;
			}
		free(b);
		return start;
	}
	if (!memcmp(t + 6, "LYRICSEND", 9)) {
		off_t from = end - 5100 - 20 < 0 ? 0 : end - 5100 - 20;
		unsigned char *b = rd_dup(r, from, end - from), *p = NULL;
		if (!b)
			return -1;
		for (unsigned char *q = b; (q = memmem(q, end - from - (q - b), "LYRICSBEGIN", 11)); q++)
			p = q;
		if (p) {
			add(r, "Lyrics3", CS_NONE, 0, p + 11, (b + (end - from) - 9) - (p + 11));
			from += p - b;
		}
		free(b);
		return p ? from : -1;
	}
	return -1;
}

static void tail(struct rd *r)
{
	off_t end = r->size, e;

	for (int round = 0; round < 6; round++) {
		unsigned char t[10];
		if (end >= 128 && rd_at(r, end - 128, t, 3) && !memcmp(t, "TAG", 3)) {
			end -= 128;
			if (end >= 227 && rd_at(r, end - 227, t, 4) && !memcmp(t, "TAG+", 4))
				end -= 227;
			continue;
		}
		if ((e = lyrics3(r, end)) >= 0 || (e = ape_tag(r, end)) >= 0) {
			end = e;
			continue;
		}
		if (end >= 20 && rd_at(r, end - 10, t, 10) && !memcmp(t, "3DI", 3)) {
			off_t start = end - 20 - (off_t)ss32(t + 6);
			if (start >= 0 && id3_tag(r, start, end - 10) > 0) {
				end = start;
				continue;
			}
		}
		break;
	}
}

static const unsigned char asf_hdr[16] = { 0x30, 0x26, 0xb2, 0x75, 0x8e, 0x66, 0xcf, 0x11,
					   0xa6, 0xd9, 0x00, 0xaa, 0x00, 0x62, 0xce, 0x6c };
static const unsigned char asf_ext[16] = { 0x40, 0xa4, 0xd0, 0xd2, 0x07, 0xe3, 0xd2, 0x11,
					   0x97, 0xf0, 0x00, 0xa0, 0xc9, 0x5e, 0xa8, 0x50 };

static void asf_sync(struct rd *r, const unsigned char *v, size_t n)
{
	struct tag_lyr *t;
	size_t p;
	uint32_t dl;

	if (n < 6 || v[0] != 2)
		return;
	dl = le32(v + 2);
	p = 6 + dl;
	if (p + 4 > n || !(t = add(r, "ASF sync", CS_UTF16LE, 0, "", 0)))
		return;
	p += 4;
	while (p < n && t->n_frags < 4000) {
		size_t l = slen(v + p, n - p, 1);
		if (p + l + 2 + 4 > n)
			break;
		t->frags = realloc(t->frags, (t->n_frags + 1) * sizeof(*t->frags));
		struct tag_frag *f = &t->frags[t->n_frags++];
		f->data = malloc(l + 2);
		memcpy(f->data, v + p, l);
		f->data[l] = f->data[l + 1] = 0;
		f->len = l;
		f->ms = le32(v + p + l + 2);
		p += l + 2 + 4;
	}
}

static void asf(struct rd *r)
{
	unsigned char h[30];
	off_t pos = 30, end;
	uint32_t cnt;

	if (!rd_at(r, 0, h, 30))
		return;
	end = le64(h + 16) < (uint64_t)r->size ? (off_t)le64(h + 16) : r->size;
	cnt = le32(h + 24);
	for (uint32_t i = 0; i < cnt && i < 256 && pos + 24 <= end; i++) {
		unsigned char o[24];
		uint64_t osz;
		if (!rd_at(r, pos, o, 24))
			return;
		osz = le64(o + 16);
		if (osz < 24 || (off_t)osz > end - pos)
			return;
		if (!memcmp(o, asf_ext, 16)) {
			off_t p = pos + 26, e = pos + osz;
			unsigned char c[2];
			if (!rd_at(r, pos + 24, c, 2))
				return;
			for (uint32_t j = 0, nd = le16(c); j < nd && p + 2 <= e; j++) {
				unsigned char nb[512], tl[4];
				uint32_t nl, type, vl;
				char key[64];
				if (!rd_at(r, p, c, 2))
					return;
				nl = le16(c);
				if (nl > sizeof(nb) || !rd_at(r, p + 2, nb, nl) || !rd_at(r, p + 2 + nl, tl, 4))
					return;
				type = le16(tl);
				vl = le16(tl + 2);
				ascii(key, sizeof(key), nb, nl);
				off_t vp = p + 2 + nl + 4;
				if (vp + vl > e)
					return;
				if (!strcasecmp(key, "WM/Lyrics") && type == 0 && vl) {
					unsigned char *v = rd_dup(r, vp, vl);
					if (v)
						add(r, "ASF", CS_UTF16LE, 0, v, vl >= 2 && !v[vl - 1] && !v[vl - 2] ? vl - 2 : vl);
					free(v);
				} else if (!strcasecmp(key, "WM/Lyrics_Synchronised") && type == 1 && vl) {
					unsigned char *v = rd_dup(r, vp, vl);
					if (v)
						asf_sync(r, v, vl);
					free(v);
				}
				p = vp + vl;
			}
		}
		pos += osz;
	}
}

static int ebml(struct rd *r, off_t pos, off_t end, uint32_t *id, uint64_t *size, bool *unknown)
{
	unsigned char b[12];
	size_t n = end - pos < 12 ? (size_t)(end - pos) : 12;
	int il, sl;
	uint64_t v;
	bool all;

	if (n < 2 || !rd_at(r, pos, b, n))
		return 0;
	il = b[0] & 0x80 ? 1 : b[0] & 0x40 ? 2 : b[0] & 0x20 ? 3 : b[0] & 0x10 ? 4 : 0;
	if (!il || (size_t)il >= n)
		return 0;
	*id = 0;
	for (int i = 0; i < il; i++)
		*id = *id << 8 | b[i];
	for (sl = 1; sl <= 8 && !(b[il] & (0x80 >> (sl - 1))); sl++)
		;
	if (sl > 8 || (size_t)(il + sl) > n)
		return 0;
	v = b[il] & (0xff >> sl);
	all = v == (uint64_t)(0xff >> sl);
	for (int i = 1; i < sl; i++) {
		v = v << 8 | b[il + i];
		all = all && b[il + i] == 0xff;
	}
	*size = v;
	*unknown = all;
	return il + sl;
}

static void mkv_simple(struct rd *r, off_t pos, off_t end, int depth)
{
	int k = -1;
	off_t val = -1;
	uint64_t vlen = 0;

	for (int i = 0; i < 64 && pos < end; i++) {
		uint32_t id;
		uint64_t size;
		bool unk;
		int hl = ebml(r, pos, end, &id, &size, &unk);
		if (!hl || unk || (off_t)size > end - pos - hl)
			break;
		if (id == 0x45a3 && size < 64) {
			char name[64];
			if (rd_at(r, pos + hl, name, size))
				k = lyrics_key(name, size);
		} else if (id == 0x4487) {
			val = pos + hl;
			vlen = size;
		} else if (id == 0x67c8 && depth < 4) {
			mkv_simple(r, pos + hl, pos + hl + size, depth + 1);
		}
		pos += hl + size;
	}
	if (k >= 0 && val >= 0 && vlen) {
		size_t take = vlen < VALUE_CAP ? vlen : VALUE_CAP;
		unsigned char *v = rd_dup(r, val, take);
		if (v)
			add(r, "MKA", CS_NONE, k, v, trim_nul(v, take));
		free(v);
	}
}

static void mkv_tags(struct rd *r, off_t pos, off_t end)
{
	for (int i = 0; i < 256 && pos < end; i++) {
		uint32_t id;
		uint64_t size;
		bool unk;
		int hl = ebml(r, pos, end, &id, &size, &unk);
		if (!hl || unk || (off_t)size > end - pos - hl)
			return;
		if (id == 0x7373) {
			off_t p = pos + hl, e = pos + hl + size;
			for (int j = 0; j < 256 && p < e; j++) {
				uint32_t cid;
				uint64_t cs;
				bool cu;
				int chl = ebml(r, p, e, &cid, &cs, &cu);
				if (!chl || cu || (off_t)cs > e - p - chl)
					break;
				if (cid == 0x67c8)
					mkv_simple(r, p + chl, p + chl + cs, 0);
				p += chl + cs;
			}
		}
		pos += hl + size;
	}
}

static void mkv(struct rd *r)
{
	uint32_t id;
	uint64_t size;
	bool unk;
	off_t pos = 0, seg, seg_end, tags = -1;
	int hl = ebml(r, 0, r->size, &id, &size, &unk);

	if (!hl || id != 0x1a45dfa3 || unk)
		return;
	pos = hl + size;
	if (!(hl = ebml(r, pos, r->size, &id, &size, &unk)) || id != 0x18538067)
		return;
	seg = pos + hl;
	seg_end = unk || (off_t)size > r->size - seg ? r->size : seg + (off_t)size;
	for (pos = seg; pos < seg_end;) {
		if (!(hl = ebml(r, pos, seg_end, &id, &size, &unk)))
			return;
		if (id == 0x1254c367) {
			if (!unk)
				mkv_tags(r, pos + hl, pos + hl + size);
			return;
		}
		if (id == 0x114d9b74 && !unk) {
			off_t p = pos + hl, e = pos + hl + size;
			while (p < e) {
				uint32_t sid;
				uint64_t ss;
				bool su;
				int shl = ebml(r, p, e, &sid, &ss, &su);
				if (!shl || su)
					break;
				if (sid == 0x4dbb) {
					off_t q = p + shl, qe = p + shl + ss;
					bool is_tags = false;
					uint64_t at = 0;
					while (q < qe) {
						uint32_t qid;
						uint64_t qs;
						bool qu;
						unsigned char v[8];
						int qhl = ebml(r, q, qe, &qid, &qs, &qu);
						if (!qhl || qu || qs > 8 || !rd_at(r, q + qhl, v, qs))
							break;
						if (qid == 0x53ab)
							is_tags = qs == 4 && be32(v) == 0x1254c367;
						if (qid == 0x53ac) {
							at = 0;
							for (uint64_t b = 0; b < qs; b++)
								at = at << 8 | v[b];
						}
						q += qhl + qs;
					}
					if (is_tags)
						tags = seg + (off_t)at;
				}
				p += shl + ss;
			}
		}
		if (tags > pos) {
			uint32_t tid;
			uint64_t ts;
			bool tu;
			int thl = ebml(r, tags, seg_end, &tid, &ts, &tu);
			if (thl && tid == 0x1254c367 && !tu) {
				mkv_tags(r, tags + thl, tags + thl + ts);
				return;
			}
			tags = -1;
		}
		if (unk)
			return;
		pos += hl + size;
	}
}

static void riff(struct rd *r, bool aiff)
{
	off_t pos = 12;

	for (int i = 0; i < 256 && pos + 8 <= r->size; i++) {
		unsigned char c[8];
		uint32_t sz;
		if (!rd_at(r, pos, c, 8))
			return;
		sz = aiff ? be32(c + 4) : le32(c + 4);
		if (!memcmp(c, "id3 ", 4) || !memcmp(c, "ID3 ", 4))
			id3_tag(r, pos + 8, pos + 8 + sz);
		if (sz == 0xffffffffu)
			return;
		pos += 8 + (off_t)sz + (sz & 1);
	}
}

int tagread_lyrics(const char *path, struct tag_result *out)
{
	struct rd r = { 0 };
	unsigned char m[16];
	off_t pos = 0, t;

	memset(out, 0, sizeof(*out));
	if (!(r.f = fopen(path, "rb")))
		return -1;
	r.out = out;
	if (fseeko(r.f, 0, SEEK_END) || (r.size = ftello(r.f)) < 16) {
		fclose(r.f);
		return 0;
	}
	for (int i = 0; i < 3 && (t = id3_tag(&r, pos, r.size)) > 0; i++)
		pos += t;
	if (rd_at(&r, pos, m, 16)) {
		if (!memcmp(m, "fLaC", 4))
			flac_blocks(&r, pos + 4);
		else if (!memcmp(m, "OggS", 4))
			ogg(&r, pos);
		else if (!pos && !memcmp(m + 4, "ftyp", 4))
			mp4_boxes(&r, 0, r.size, 0);
		else if (!pos && !memcmp(m, "RIFF", 4) && !memcmp(m + 8, "WAVE", 4))
			riff(&r, false);
		else if (!pos && !memcmp(m, "FORM", 4) && (!memcmp(m + 8, "AIFF", 4) || !memcmp(m + 8, "AIFC", 4)))
			riff(&r, true);
		else if (!pos && !memcmp(m, asf_hdr, 16))
			asf(&r);
		else if (!pos && be32(m) == 0x1a45dfa3)
			mkv(&r);
		else
			tail(&r);
	}
	out->bytes = r.bytes;
	fclose(r.f);
	return out->n;
}

char *tag_text(const char *data, size_t len, int enc, int force, int prior, int *used)
{
	if (enc == CS_UTF16LE || enc == CS_UTF16BE) {
		if (used)
			*used = enc;
		return cs_convert(data, len, enc);
	}
	return cs_decode(data, len, force, prior, used);
}

void tagread_free(struct tag_result *r)
{
	for (int i = 0; i < r->n; i++) {
		free(r->v[i].data);
		for (int j = 0; j < r->v[i].n_frags; j++)
			free(r->v[i].frags[j].data);
		free(r->v[i].frags);
	}
	free(r->v);
	memset(r, 0, sizeof(*r));
}

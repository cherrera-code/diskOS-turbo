#include "check.h"
#include <disc/charset.h>
#include <disc/tagread.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct bb {
	unsigned char *p;
	size_t n, cap;
};

static void put(struct bb *b, const void *d, size_t n)
{
	if (b->n + n > b->cap) {
		b->cap = (b->n + n) * 2 + 64;
		b->p = realloc(b->p, b->cap);
	}
	if (d)
		memcpy(b->p + b->n, d, n);
	else
		memset(b->p + b->n, 0x55, n);
	b->n += n;
}

static void puts_(struct bb *b, const char *s)
{
	put(b, s, strlen(s));
}

static void u8(struct bb *b, unsigned v)
{
	unsigned char c = v;
	put(b, &c, 1);
}

static void be32(struct bb *b, uint32_t v)
{
	unsigned char c[4] = { v >> 24, v >> 16, v >> 8, v };
	put(b, c, 4);
}

static void le32(struct bb *b, uint32_t v)
{
	unsigned char c[4] = { v, v >> 8, v >> 16, v >> 24 };
	put(b, c, 4);
}

static void le16(struct bb *b, uint32_t v)
{
	unsigned char c[2] = { v, v >> 8 };
	put(b, c, 2);
}

static void ss(struct bb *b, uint32_t v)
{
	unsigned char c[4] = { (v >> 21) & 0x7f, (v >> 14) & 0x7f, (v >> 7) & 0x7f, v & 0x7f };
	put(b, c, 4);
}

static void cat(struct bb *b, struct bb *o)
{
	put(b, o->p, o->n);
	free(o->p);
	memset(o, 0, sizeof(*o));
}

static void unsync(struct bb *b)
{
	struct bb o = { 0 };
	for (size_t i = 0; i < b->n; i++) {
		u8(&o, b->p[i]);
		if (b->p[i] == 0xff)
			u8(&o, 0);
	}
	free(b->p);
	*b = o;
}

static void frame(struct bb *tag, int ver, const char *id, struct bb *data, int flags, bool plain)
{
	put(tag, id, ver == 2 ? 3 : 4);
	if (ver == 2) {
		unsigned char c[3] = { data->n >> 16, data->n >> 8, data->n };
		put(tag, c, 3);
	} else {
		if (ver == 4 && !plain)
			ss(tag, data->n);
		else
			be32(tag, data->n);
		u8(tag, 0);
		u8(tag, flags);
	}
	cat(tag, data);
}

static void id3(struct bb *file, int ver, int flags, struct bb *frames)
{
	puts_(file, "ID3");
	u8(file, ver);
	u8(file, 0);
	u8(file, flags);
	ss(file, frames->n + 32);
	cat(file, frames);
	put(file, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 32);
}

static void uslt(struct bb *f, int enc, const char *desc, const void *text, size_t tn)
{
	u8(f, enc);
	puts_(f, "eng");
	put(f, desc, strlen(desc) + 1);
	if (enc == 1 || enc == 2)
		u8(f, 0);
	put(f, text, tn);
}

static const char *dir;

static const char *write_file(const char *name, struct bb *b)
{
	static char path[512];
	FILE *f;
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = fopen(path, "wb");
	fwrite(b->p, 1, b->n, f);
	fclose(f);
	free(b->p);
	memset(b, 0, sizeof(*b));
	return path;
}

static int run(const char *name, struct bb *b, struct tag_result *r)
{
	int n = tagread_lyrics(write_file(name, b), r);
	if (r->bytes >= 64 << 10)
		fprintf(stderr, "%s read %zu bytes\n", name, r->bytes);
	CHECK(r->bytes < 64 << 10);
	return n;
}

static char *text(struct tag_lyr *t)
{
	return tag_text(t->data, t->len, t->enc, CS_NONE, FAM_NONE, NULL);
}

static bool text_is(struct tag_lyr *t, const char *want)
{
	char *u = text(t);
	bool ok = u && !strcmp(u, want);
	if (!ok)
		fprintf(stderr, "  %s: got [%s] want [%s]\n", t->src, u ? u : "(null)", want);
	free(u);
	return ok;
}

static void ogg_page(struct bb *f, uint32_t serial, uint32_t seq, int type, const unsigned char *lace, int nseg,
		     const unsigned char *body, size_t blen)
{
	puts_(f, "OggS");
	u8(f, 0);
	u8(f, type);
	put(f, "\0\0\0\0\0\0\0\0", 8);
	le32(f, serial);
	le32(f, seq);
	le32(f, 0);
	u8(f, nseg);
	put(f, lace, nseg);
	put(f, body, blen);
}

static void ogg_stream(struct bb *f, uint32_t serial, struct bb *pkts, int np)
{
	unsigned char lace[255];
	struct bb body = { 0 };
	int nseg = 0, seq = 0, type = 2;

	for (int i = 0; i < np; i++) {
		size_t left = pkts[i].n, off = 0;
		bool cont = false;
		for (;;) {
			size_t l = left > 255 ? 255 : left;
			if (nseg == 255) {
				ogg_page(f, serial, seq++, type, lace, nseg, body.p, body.n);
				type = cont ? 1 : 0;
				nseg = 0;
				body.n = 0;
			}
			lace[nseg++] = l;
			put(&body, pkts[i].p + off, l);
			off += l;
			left -= l;
			cont = true;
			if (l < 255)
				break;
		}
		free(pkts[i].p);
		memset(&pkts[i], 0, sizeof(pkts[i]));
		if (i < 2) {
			ogg_page(f, serial, seq++, type, lace, nseg, body.p, body.n);
			type = 0;
			nseg = 0;
			body.n = 0;
		}
	}
	if (nseg)
		ogg_page(f, serial, seq++, 4, lace, nseg, body.p, body.n);
	free(body.p);
}

static void vc(struct bb *p, const char *const *kv, int n, size_t big)
{
	le32(p, 4);
	puts_(p, "test");
	le32(p, n + (big ? 1 : 0));
	if (big) {
		le32(p, big + 23);
		puts_(p, "METADATA_BLOCK_PICTURE=");
		put(p, NULL, big);
	}
	for (int i = 0; i < n; i++) {
		le32(p, strlen(kv[i]));
		puts_(p, kv[i]);
	}
}

static void box(struct bb *f, const char *type, struct bb *in)
{
	be32(f, in->n + 8);
	put(f, type, 4);
	cat(f, in);
}

static void ebml_el(struct bb *f, uint32_t id, struct bb *in, bool unknown)
{
	unsigned char b[4];
	int n = id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1;
	for (int i = 0; i < n; i++)
		b[i] = id >> (8 * (n - 1 - i));
	put(f, b, n);
	if (unknown) {
		put(f, "\x01\xff\xff\xff\xff\xff\xff\xff", 8);
	} else {
		unsigned char s[8] = { 0x01 };
		for (int i = 0; i < 7; i++)
			s[1 + i] = in->n >> (8 * (6 - i));
		put(f, s, 8);
	}
	cat(f, in);
}

static void ebml_str(struct bb *f, uint32_t id, const char *s)
{
	struct bb in = { 0 };
	puts_(&in, s);
	ebml_el(f, id, &in, false);
}

int main(void)
{
	char tmpl[] = "/tmp/tagtestXXXXXX";
	struct tag_result r;
	struct bb f = { 0 }, fr = { 0 }, d = { 0 };
	const char *cyr = "\xcf\xf0\xe8\xe2\xe5\xf2, \xec\xe8\xf0! \xdf \xef\xee\xfe \xef\xe5\xf1\xed\xfe \xe4\xeb\xff \xf2\xe5\xe1\xff";

	dir = mkdtemp(tmpl);

	uslt(&d, 0, "", cyr, strlen(cyr));
	frame(&fr, 3, "USLT", &d, 0, false);
	unsync(&fr);
	id3(&f, 3, 0x80, &fr);
	put(&f, "\xff\xfb\x90\x00", 4);
	put(&f, NULL, 1000);
	CHECK(run("v23unsync.mp3", &f, &r) == 1);
	CHECK(r.n == 1 && r.v[0].len == strlen(cyr) && !memcmp(r.v[0].data, cyr, r.v[0].len));
	CHECK(r.n == 1 && text_is(&r.v[0], "Привет, мир! Я пою песню для тебя"));
	tagread_free(&r);

	put(&d, NULL, 3 << 20);
	frame(&fr, 4, "APIC", &d, 0, false);
	{
		struct bb t = { 0 }, u = { 0 };
		uslt(&t, 3, "", "Line one\nLine two \xc3\xbf\xff", 21);
		unsync(&t);
		be32(&u, 0);
		u.n = 0;
		ss(&u, 21);
		cat(&u, &t);
		frame(&fr, 4, "USLT", &u, 0x03, false);
	}
	id3(&f, 4, 0, &fr);
	put(&f, NULL, 2000);
	CHECK(run("v24big.mp3", &f, &r) == 1);
	CHECK(r.n == 1 && r.v[0].len == 21 && !memcmp(r.v[0].data, "Line one\nLine two \xc3\xbf\xff", 21));
	tagread_free(&r);

	{
		char big[300];
		memset(big, 'a', sizeof(big));
		memcpy(big, "itunes plain size", 17);
		uslt(&d, 3, "", big, sizeof(big));
		frame(&fr, 4, "USLT", &d, 0, true);
		puts_(&d, "\x03Title");
		frame(&fr, 4, "TIT2", &d, 0, true);
		id3(&f, 4, 0, &fr);
		CHECK(run("itunes.mp3", &f, &r) == 1);
		CHECK(r.n == 1 && r.v[0].len == sizeof(big) && !memcmp(r.v[0].data, "itunes plain size", 17));
		tagread_free(&r);
	}

	uslt(&d, 0, "", "v22 lyrics\nsecond", 17);
	frame(&fr, 2, "ULT", &d, 0, false);
	id3(&f, 2, 0, &fr);
	CHECK(run("v22.mp3", &f, &r) == 1);
	CHECK(r.n == 1 && text_is(&r.v[0], "v22 lyrics\nsecond") && !strcmp(r.v[0].src, "ID3 USLT"));
	tagread_free(&r);

	{
		struct bb ext = { 0 };
		be32(&ext, 6);
		put(&ext, "\0\0\0\0\0\0", 6);
		uslt(&d, 0, "x", "described", 9);
		frame(&ext, 3, "USLT", &d, 0, false);
		uslt(&d, 1, "", "\xff\xfeh\0i\0\n\0t\0h\0e\0r\0e\0", 18);
		frame(&ext, 3, "USLT", &d, 0, false);
		put(&d, "\x00LYRICS\x00plain lyrics value", 27);
		frame(&ext, 3, "TXXX", &d, 0, false);
		put(&d, "\x00LYRICIST\x00Someone", 17);
		frame(&ext, 3, "TXXX", &d, 0, false);
		put(&d, "\x01\xff\xfe" "C\0U\0E\0_\0T\0R\0A\0C\0K\0" "0\0" "3\0_\0L\0Y\0R\0I\0C\0S\0\0\0\xff\xfet\0r\0e\0s\0", 51);
		frame(&ext, 3, "TXXX", &d, 0, false);
		put(&d, "\0\0\0\x10xxxxxxxxxx", 14);
		frame(&ext, 3, "USLT", &d, 0x80, false);
		id3(&f, 3, 0x40, &ext);
		CHECK(run("v23ext.mp3", &f, &r) == 4);
		CHECK(r.n == 4 && r.v[0].rank == 1 && text_is(&r.v[0], "described"));
		CHECK(r.n == 4 && r.v[1].rank == 0 && text_is(&r.v[1], "hi\nthere") && r.v[1].enc == CS_UTF16LE);
		CHECK(r.n == 4 && !strcmp(r.v[2].src, "ID3 TXXX") && text_is(&r.v[2], "plain lyrics value") && !r.v[2].cue);
		CHECK(r.n == 4 && r.v[3].cue == 3 && text_is(&r.v[3], "tres"));
		tagread_free(&r);
	}

	{
		u8(&d, 1);
		puts_(&d, "eng");
		u8(&d, 2);
		u8(&d, 1);
		put(&d, "\xff\xfe\0\0", 4);
		put(&d, "\xff\xfeO\0n\0e\0\0\0", 10);
		be32(&d, 1500);
		put(&d, "T\0w\0o\0\0\0", 8);
		be32(&d, 3200);
		frame(&fr, 3, "SYLT", &d, 0, false);
		id3(&f, 3, 0, &fr);
		uslt(&d, 0, "", "second tag", 10);
		frame(&fr, 3, "USLT", &d, 0, false);
		id3(&f, 3, 0, &fr);
		CHECK(run("sylt.mp3", &f, &r) == 2);
		CHECK(r.n == 2 && r.v[0].n_frags == 2 && r.v[0].frags[1].ms == 3200 && r.v[0].enc == CS_UTF16LE);
		if (r.n == 2 && r.v[0].n_frags == 2) {
			char *u = tag_text(r.v[0].frags[1].data, r.v[0].frags[1].len, r.v[0].enc, CS_NONE, 0, NULL);
			CHECK(!strcmp(u, "Two"));
			free(u);
		}
		CHECK(r.n == 2 && text_is(&r.v[1], "second tag"));
		tagread_free(&r);
	}

	{
		const char *kv[] = { "TITLE=x", "LYRICIST=nobody", "lyrics=flac lyrics\nline" };
		struct bb blk = { 0 };
		puts_(&f, "fLaC");
		u8(&f, 0);
		put(&f, "\0\0\x22", 3);
		put(&f, NULL, 34);
		u8(&f, 6);
		unsigned char s3[3] = { (3 << 20) >> 16, 0, 0 };
		put(&f, s3, 3);
		put(&f, NULL, 3 << 20);
		vc(&blk, kv, 3, 0);
		u8(&f, 0x84);
		unsigned char s[3] = { blk.n >> 16, blk.n >> 8, blk.n };
		put(&f, s, 3);
		cat(&f, &blk);
		put(&f, NULL, 5000);
		CHECK(run("a.flac", &f, &r) == 1);
		CHECK(r.n == 1 && !strcmp(r.v[0].src, "FLAC") && text_is(&r.v[0], "flac lyrics\nline"));
		tagread_free(&r);
	}

	{
		const char *kv[] = { "ARTIST=a", "UNSYNCEDLYRICS=ogg words" };
		struct bb p[3] = { { 0 }, { 0 }, { 0 } };
		puts_(&p[0], "\x01vorbis");
		put(&p[0], NULL, 23);
		puts_(&p[1], "\x03vorbis");
		vc(&p[1], kv, 2, 2 << 20);
		u8(&p[1], 1);
		puts_(&p[2], "\x05vorbis");
		put(&p[2], NULL, 100);
		ogg_stream(&f, 77, p, 3);
		put(&f, NULL, 4000);
		CHECK(run("a.ogg", &f, &r) == 1);
		CHECK(r.n == 1 && !strcmp(r.v[0].src, "Ogg") && text_is(&r.v[0], "ogg words"));
		tagread_free(&r);

		const char *kv2[] = { "LYRICS=opus text\nmore" };
		puts_(&p[0], "OpusHead");
		put(&p[0], NULL, 11);
		puts_(&p[1], "OpusTags");
		vc(&p[1], kv2, 1, 0);
		put(&p[2], NULL, 50);
		ogg_stream(&f, 5, p, 3);
		CHECK(run("a.opus", &f, &r) == 1);
		CHECK(r.n == 1 && !strcmp(r.v[0].src, "Opus") && text_is(&r.v[0], "opus text\nmore"));
		tagread_free(&r);
	}

	{
		struct bb ilst = { 0 }, item = { 0 }, data = { 0 }, meta = { 0 }, udta = { 0 }, moov = { 0 }, hdlr = { 0 };
		be32(&f, 20);
		puts_(&f, "ftypM4A ");
		be32(&f, 0);
		be32(&f, 0);
		be32(&f, 1);
		puts_(&f, "mdat");
		uint64_t ms = (2 << 20) + 16;
		be32(&f, ms >> 32);
		be32(&f, (uint32_t)ms);
		put(&f, NULL, 2 << 20);
		be32(&data, 1);
		be32(&data, 0);
		puts_(&data, "mp4 lyrics\r\nline");
		box(&item, "data", &data);
		box(&ilst, "\xa9lyr", &item);
		be32(&hdlr, 0);
		put(&hdlr, NULL, 20);
		be32(&meta, 0);
		box(&meta, "hdlr", &hdlr);
		box(&meta, "ilst", &ilst);
		box(&udta, "meta", &meta);
		box(&moov, "udta", &udta);
		box(&f, "moov", &moov);
		CHECK(run("a.m4a", &f, &r) == 1);
		CHECK(r.n == 1 && !strcmp(r.v[0].src, "MP4") && text_is(&r.v[0], "mp4 lyrics\r\nline"));
		tagread_free(&r);

		struct bb mean = { 0 }, name = { 0 };
		be32(&mean, 0);
		puts_(&mean, "com.apple.iTunes");
		box(&item, "mean", &mean);
		be32(&name, 0);
		puts_(&name, "UNSYNCEDLYRICS");
		box(&item, "name", &name);
		be32(&data, 1);
		be32(&data, 0);
		puts_(&data, "freeform");
		box(&item, "data", &data);
		box(&ilst, "----", &item);
		box(&hdlr, "hdlr", &(struct bb){ 0 });
		cat(&meta, &hdlr);
		box(&meta, "ilst", &ilst);
		box(&moov, "meta", &meta);
		be32(&f, 20);
		puts_(&f, "ftypM4A ");
		be32(&f, 0);
		be32(&f, 0);
		box(&f, "moov", &moov);
		CHECK(run("b.m4a", &f, &r) == 1);
		CHECK(r.n == 1 && text_is(&r.v[0], "freeform"));
		tagread_free(&r);
	}

	{
		struct bb ape = { 0 }, items = { 0 };
		put(&f, "\xff\xfb\x90\x00", 4);
		put(&f, NULL, 3000);
		le32(&items, 9);
		le32(&items, 0);
		put(&items, "Lyrics\0ape words", 16);
		le32(&items, 5);
		le32(&items, 2);
		put(&items, "Cover Art (Front)\0xxxxx", 23);
		puts_(&ape, "APETAGEX");
		le32(&ape, 2000);
		le32(&ape, items.n + 32);
		le32(&ape, 2);
		le32(&ape, 0xa0000000u);
		put(&ape, "\0\0\0\0\0\0\0\0", 8);
		put(&ape, items.p, items.n);
		puts_(&ape, "APETAGEX");
		le32(&ape, 2000);
		le32(&ape, items.n + 32);
		le32(&ape, 2);
		le32(&ape, 0x80000000u);
		put(&ape, "\0\0\0\0\0\0\0\0", 8);
		free(items.p);
		cat(&f, &ape);
		const char *l3 = "LYRICSBEGININD0000210LYR00022[00:01]old lyrics 3 v2";
		puts_(&f, l3);
		char sz[8];
		snprintf(sz, sizeof(sz), "%06zu", strlen(l3));
		puts_(&f, sz);
		puts_(&f, "LYRICS200");
		puts_(&f, "TAG");
		put(&f, NULL, 125);
		CHECK(run("tail.mp3", &f, &r) == 2);
		CHECK(r.n == 2 && !strcmp(r.v[0].src, "Lyrics3") && text_is(&r.v[0], "[00:01]old lyrics 3 v2"));
		CHECK(r.n == 2 && !strcmp(r.v[1].src, "APE") && text_is(&r.v[1], "ape words"));
		tagread_free(&r);

		put(&f, NULL, 3000);
		puts_(&f, "LYRICSBEGINold \xe4 lyrics v1\r\nline twoLYRICSEND");
		puts_(&f, "TAG");
		put(&f, NULL, 125);
		CHECK(run("l3v1.mp3", &f, &r) == 1);
		CHECK(r.n == 1 && text_is(&r.v[0], "old ä lyrics v1\r\nline two"));
		tagread_free(&r);
	}

	{
		static const unsigned char hdr[16] = { 0x30, 0x26, 0xb2, 0x75, 0x8e, 0x66, 0xcf, 0x11,
						       0xa6, 0xd9, 0x00, 0xaa, 0x00, 0x62, 0xce, 0x6c };
		static const unsigned char ext[16] = { 0x40, 0xa4, 0xd0, 0xd2, 0x07, 0xe3, 0xd2, 0x11,
						       0x97, 0xf0, 0x00, 0xa0, 0xc9, 0x5e, 0xa8, 0x50 };
		struct bb o = { 0 };
		le16(&o, 1);
		le16(&o, 20);
		put(&o, "W\0M\0/\0L\0y\0r\0i\0c\0s\0\0\0", 20);
		le16(&o, 0);
		le16(&o, 10);
		put(&o, "w\0m\0a\0!\0\0\0", 10);
		put(&f, hdr, 16);
		uint64_t total = 30 + 24 + o.n;
		le32(&f, (uint32_t)total);
		le32(&f, 0);
		le32(&f, 1);
		put(&f, "\x01\x02", 2);
		put(&f, ext, 16);
		le32(&f, 24 + o.n);
		le32(&f, 0);
		cat(&f, &o);
		put(&f, NULL, 1000);
		CHECK(run("a.wma", &f, &r) == 1);
		CHECK(r.n == 1 && !strcmp(r.v[0].src, "ASF") && text_is(&r.v[0], "wma!"));
		tagread_free(&r);
	}

	{
		struct bb hdr = { 0 }, seg = { 0 }, seekh = { 0 }, seek = { 0 }, cluster = { 0 }, tags = { 0 }, tag = { 0 },
			  st = { 0 }, inner = { 0 }, idb = { 0 }, pos = { 0 };
		puts_(&hdr, "\x42\x86\x81\x01");
		ebml_el(&f, 0x1a45dfa3, &hdr, false);
		put(&idb, "\x12\x54\xc3\x67", 4);
		ebml_el(&seek, 0x53ab, &idb, false);
		size_t seekhead_len = 4 + 8 + 2 + 8 + (2 + 8 + 4) + (2 + 8 + 8);
		size_t cluster_len = 4 + 8 + 100000;
		uint64_t tags_at = seekhead_len + cluster_len;
		for (int i = 0; i < 8; i++)
			u8(&pos, tags_at >> (8 * (7 - i)));
		ebml_el(&seek, 0x53ac, &pos, false);
		ebml_el(&seekh, 0x4dbb, &seek, false);
		ebml_el(&seg, 0x114d9b74, &seekh, false);
		put(&cluster, NULL, 100000);
		ebml_el(&seg, 0x1f43b675, &cluster, false);
		ebml_str(&inner, 0x45a3, "LYRICS");
		ebml_str(&inner, 0x4487, "mka lyrics");
		ebml_str(&st, 0x45a3, "TITLE");
		ebml_str(&st, 0x4487, "t");
		ebml_el(&st, 0x67c8, &inner, false);
		ebml_el(&tag, 0x67c8, &st, false);
		ebml_el(&tags, 0x7373, &tag, false);
		ebml_el(&seg, 0x1254c367, &tags, false);
		ebml_el(&f, 0x18538067, &seg, true);
		CHECK(run("a.mka", &f, &r) == 1);
		CHECK(r.n == 1 && !strcmp(r.v[0].src, "MKA") && text_is(&r.v[0], "mka lyrics"));
		tagread_free(&r);
	}

	{
		struct bb tag = { 0 };
		uslt(&d, 0, "", "wave lyrics", 11);
		frame(&fr, 3, "USLT", &d, 0, false);
		id3(&tag, 3, 0, &fr);
		puts_(&f, "RIFF");
		le32(&f, 0);
		puts_(&f, "WAVEfmt ");
		le32(&f, 3);
		put(&f, "\0\0\0\0", 4);
		puts_(&f, "id3 ");
		le32(&f, tag.n);
		cat(&f, &tag);
		CHECK(run("a.wav", &f, &r) == 1);
		CHECK(r.n == 1 && text_is(&r.v[0], "wave lyrics"));
		tagread_free(&r);

		uslt(&d, 0, "", "aiff lyrics", 11);
		frame(&fr, 3, "USLT", &d, 0, false);
		id3(&tag, 3, 0, &fr);
		puts_(&f, "FORM");
		be32(&f, 0);
		puts_(&f, "AIFFCOMM");
		be32(&f, 18);
		put(&f, NULL, 18);
		puts_(&f, "ID3 ");
		be32(&f, tag.n);
		cat(&f, &tag);
		CHECK(run("a.aiff", &f, &r) == 1);
		CHECK(r.n == 1 && text_is(&r.v[0], "aiff lyrics"));
		tagread_free(&r);
	}

	put(&f, NULL, 100);
	CHECK(run("junk.bin", &f, &r) == 0);
	CHECK(tagread_lyrics("/nonexistent/file.mp3", &r) < 0);

	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	CHECK(!system(cmd));
	CHECK_DONE();
}

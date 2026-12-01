#include "check.h"
#include <disc/charset.h>
#include <disc/lyrics.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char root[64];

static void mkdirs(const char *rel)
{
	char p[512], *s;
	snprintf(p, sizeof(p), "%s/%s", root, rel);
	for (s = p + strlen(root) + 1; (s = strchr(s, '/')); s++) {
		*s = 0;
		mkdir(p, 0755);
		*s = '/';
	}
}

static void writef(const char *rel, const void *data, size_t n)
{
	char p[512];
	FILE *f;
	mkdirs(rel);
	snprintf(p, sizeof(p), "%s/%s", root, rel);
	f = fopen(p, "wb");
	fwrite(data, 1, n, f);
	fclose(f);
}

static void text(const char *rel, const char *s)
{
	writef(rel, s, strlen(s));
}

static void mp3(const char *rel, const char *id, const void *frame, size_t fn)
{
	unsigned char b[4096];
	size_t n = 0, sz = fn ? fn + 10 : 0;
	memcpy(b, "ID3\x03\0\0", 6);
	b[6] = sz >> 21 & 0x7f;
	b[7] = sz >> 14 & 0x7f;
	b[8] = sz >> 7 & 0x7f;
	b[9] = sz & 0x7f;
	n = 10;
	if (fn) {
		memcpy(b + n, id, 4);
		b[n + 4] = fn >> 24;
		b[n + 5] = fn >> 16;
		b[n + 6] = fn >> 8;
		b[n + 7] = fn;
		b[n + 8] = b[n + 9] = 0;
		memcpy(b + n + 10, frame, fn);
		n += 10 + fn;
	}
	memcpy(b + n, "\xff\xfb\x90\x00", 4);
	memset(b + n + 4, 0, 400);
	writef(rel, b, n + 404);
}

static void uslt_mp3(const char *rel, const char *lyr)
{
	char f[2048];
	size_t n = strlen(lyr);
	memcpy(f, "\0eng\0", 5);
	memcpy(f + 5, lyr, n);
	mp3(rel, "USLT", f, n + 5);
}

static bool find(const char *rel, const char *title, const char *artist, struct lyr_found *r, struct lyr_ctx *cx)
{
	char p[512];
	snprintf(p, sizeof(p), "%s/%s", root, rel);
	struct lyr_query q = { .path = p, .title = title, .artist = artist, .root = root, .force = CS_NONE };
	lyr_ctx_flush(cx);
	return lyrics_find(cx, &q, r);
}

static bool is(struct lyr_found *r, const char *src, bool synced, const char *first)
{
	bool ok = !strcmp(r->src, src) && r->l.synced == synced && r->l.n && !strcmp(r->l.v[0].text, first);
	if (!ok)
		fprintf(stderr, "  got %s %s [%s] from %s\n", r->src, r->l.synced ? "synced" : "plain",
			r->l.n ? r->l.v[0].text : "", r->file);
	lyrics_found_free(r);
	return ok;
}

int main(void)
{
	struct lyr_ctx *cx = lyr_ctx_new();
	struct lyr_found r;
	const char *lrc = "[00:01.00]Timed one\n[00:05.00]Timed two\n";

	snprintf(root, sizeof(root), "/tmp/lyrtestXXXXXX");
	CHECK(mkdtemp(root) != NULL);

	uslt_mp3("A/01 - Song One.mp3", "embedded one\nembedded two");
	text("A/01 - Song One.lrc", lrc);
	CHECK(find("A/01 - Song One.mp3", "Song One", "Band", &r, cx) && is(&r, "LRC file", true, "Timed one"));

	{
		char f[256];
		size_t n = 0;
		memcpy(f, "\0eng\x02\x01\0", 7);
		n = 7;
		memcpy(f + n, "First\0\0\0\x03\xe8", 10);
		n += 10;
		memcpy(f + n, "Second\0\0\0\x07\xd0", 11);
		n += 11;
		mp3("A/02 - Second.mp3", "SYLT", f, n);
	}
	text("A/02 - Second.txt", "plain side one\nplain side two\n");
	CHECK(find("A/02 - Second.mp3", "Second", "Band", &r, cx) && is(&r, "ID3 SYLT", true, "First"));

	uslt_mp3("A/03 - Third.mp3", "embedded three\nmore");
	text("A/03 - Third.txt", "sidecar three\nmore");
	CHECK(find("A/03 - Third.mp3", "Third", "Band", &r, cx) && is(&r, "text file", false, "sidecar three"));

	uslt_mp3("A/05 - Fifth.mp3", "only embedded\nline");
	CHECK(find("A/05 - Fifth.mp3", "Fifth", "Band", &r, cx) && is(&r, "ID3 USLT", false, "only embedded"));

	mp3("A/04 - Fourth (Bonus Track).mp3", NULL, NULL, 0);
	text("A/Lyrics/04. Fourth.txt", "\xef\xbb\xbf" "lyrics folder\nline");
	CHECK(find("A/04 - Fourth (Bonus Track).mp3", "Fourth (Bonus Track)", "Band", &r, cx) &&
	      is(&r, "text file", false, "lyrics folder"));

	mp3("X/CD1/Sound/02-Album (1990)/05-Fifth Song.mp3", NULL, NULL, 0);
	text("X/CD1/Text/02-Album (1990)/05-Fifth Song.rtf",
	     "{\\rtf1\\ansi{\\fonttbl{\\f0\\fcharset204 Arial Cyr;}}\\f0 \\'cf\\'e5\\'f1\\'ed\\'ff\\par second\\par}");
	CHECK(find("X/CD1/Sound/02-Album (1990)/05-Fifth Song.mp3", "Fifth Song", "X", &r, cx) &&
	      is(&r, "RTF file", false, "Песня"));

	mp3("M/Songs/trck0107.mp3", NULL, NULL, 0);
	text("M/Text/Book0107.rtf", "{\\rtf1\\ansi\\f0 Book line\\par two\\par}");
	text("M/Text/Book0108.rtf", "{\\rtf1\\ansi\\f0 Wrong\\par two\\par}");
	CHECK(find("M/Songs/trck0107.mp3", "Some Title", "M", &r, cx) && is(&r, "RTF file", false, "Book line"));

	mp3("B/Albums/Alb/06 - Sixth.mp3", NULL, NULL, 0);
	text("B/TEXT/Sixth - Alb.txt", "text dir\nline");
	CHECK(find("B/Albums/Alb/06 - Sixth.mp3", "Sixth", "B", &r, cx) && is(&r, "text file", false, "text dir"));

	mp3("G/Seventh.mp3", NULL, NULL, 0);
	text("Lyrics/Artist - Seventh.lrc", lrc);
	text("Lyrics/Other - Eighth.lrc", lrc);
	CHECK(find("G/Seventh.mp3", "Seventh", "Artist", &r, cx) && is(&r, "LRC file", true, "Timed one"));
	mp3("G/Eighth.mp3", NULL, NULL, 0);
	CHECK(!find("G/Eighth.mp3", "Eighth", "Artist", &r, cx));

	mp3("C/01 - First.mp3", NULL, NULL, 0);
	mp3("C/02 - Next One.mp3", NULL, NULL, 0);
	text("C/BAND LYRICS - Album.txt", "1. First\n2. Next One\n\n1. First\n\nDoc line a\nDoc line b\n\n2. Next One\n\nother\nx\n");
	text("C/info.txt", "Ripped by someone\nbitrate 320\n");
	CHECK(find("C/01 - First.mp3", "First", "Band", &r, cx) && is(&r, "album doc", false, "Doc line a"));

	mp3("N/Cafe\xcc\x81 song.mp3", NULL, NULL, 0);
	text("N/Lyrics/Cafe\xcc\x81 Song.txt", "nfd name\nline");
	CHECK(find("N/Cafe\xcc\x81 song.mp3", "Café Song", "N", &r, cx) && is(&r, "text file", false, "nfd name"));

	mp3("D/album.flac", NULL, NULL, 0);
	text("D/album.lrc", "[00:10.00]a\n[01:00.00]b\n[01:30.00]c\n[02:00.00]d\n[03:00.00]e\n");
	{
		char p[512];
		snprintf(p, sizeof(p), "%s/D/album.flac", root);
		struct lyr_query q = { .path = p, .title = "Track Two", .artist = "D", .root = root, .force = CS_NONE,
				       .image = true, .cue_track = 2, .start_ms = 60000, .end_ms = 125000 };
		CHECK(lyrics_find(cx, &q, &r) && r.l.synced && r.l.n == 3 && r.l.v[0].ms == 0 && !strcmp(r.l.v[0].text, "b"));
		lyrics_found_free(&r);
		text("D/02 - Track Two.lrc", "[00:02.00]own\n[00:04.00]file\n");
		lyr_ctx_flush(cx);
		CHECK(lyrics_find(cx, &q, &r) && r.l.n == 2 && !strcmp(r.l.v[0].text, "own"));
		lyrics_found_free(&r);
	}

	mp3("E/09 - Nothing.mp3", NULL, NULL, 0);
	text("E/09 - Nothing.txt", "YRICS");
	CHECK(!find("E/09 - Nothing.mp3", "Nothing", "E", &r, cx));

	lyr_ctx_free(cx);
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	CHECK(!system(cmd));
	CHECK_DONE();
}

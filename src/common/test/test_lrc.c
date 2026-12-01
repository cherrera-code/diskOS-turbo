#include "check.h"
#include <disc/lrc.h>

#include <string.h>

static const char *at(struct lyrics *l, int i)
{
	return i < l->n ? l->v[i].text : "(none)";
}

int main(void)
{
	struct lyrics l;

	CHECK(lrc_parse("[ar:Someone]\n[ti:Song]\n[offset:+500]\n[00:01.00]First line\n[00:03.50][01:10.25]Hook\n"
			"[00:02.000]Second <00:02.50>word\n[00:05:20]Colon fraction\n[00:07.1-1]NetEase\n",
			&l));
	CHECK(l.synced && l.n == 6);
	CHECK(l.v[0].ms == 500 && !strcmp(at(&l, 0), "First line"));
	CHECK(l.v[1].ms == 1500 && !strcmp(at(&l, 1), "Second word"));
	CHECK(l.v[2].ms == 3000 && !strcmp(at(&l, 2), "Hook"));
	CHECK(l.v[3].ms == 4700 && !strcmp(at(&l, 3), "Colon fraction"));
	CHECK(l.v[4].ms == 6600 && !strcmp(at(&l, 4), "NetEase"));
	CHECK(l.v[5].ms == 69750 && !strcmp(at(&l, 5), "Hook"));
	lrc_free(&l);

	CHECK(lrc_parse("[00:10.00]Original line\r\n[00:10.00]Translated line\r\n[00:12.00]Next\r\nuntimed tail\r\n"
			"[00:20.00]\r\n[00:30.00]After gap\r\n[00:31.00]\r\n[00:32.00]Soon\r\n",
			&l));
	CHECK(l.n == 5);
	CHECK(!strcmp(at(&l, 0), "Original line\nTranslated line"));
	CHECK(!strcmp(at(&l, 1), "Next\nuntimed tail"));
	CHECK(l.v[2].ms == 20000 && !strcmp(at(&l, 2), ""));
	CHECK(!strcmp(at(&l, 3), "After gap") && !strcmp(at(&l, 4), "Soon"));
	lrc_free(&l);

	CHECK(lrc_parse("[00:00.00]作词 : Somebody\n[00:00.50]Lyrics by: Somebody Else\n[00:01.00]Written in the stars\n"
			"[00:02.00]Bass by the river\n",
			&l));
	CHECK(l.n == 2 && !strcmp(at(&l, 0), "Written in the stars"));
	lrc_free(&l);

	CHECK(!lrc_parse("[ar:Artist]\n[00:01.00]only one\n", &l));
	CHECK(!lrc_parse("此歌曲为没有填词的纯音乐，请您欣赏\n纯音乐，请欣赏", &l));
	CHECK(!lrc_parse("YRICS", &l));
	CHECK(!lrc_parse("   \n\n ", &l));
	CHECK(!lrc_parse("Lyricist: Someone", &l));

	CHECK(lrc_parse("\xef\xbb\xbf\n\nVerse one goes here\n  and continues\n\n\n\nVerse two\n[Chorus:]\n\n", &l));
	CHECK(!l.synced && l.n == 5);
	CHECK(!strcmp(at(&l, 0), "Verse one goes here") && !strcmp(at(&l, 1), "and continues"));
	CHECK(!strcmp(at(&l, 2), "") && !strcmp(at(&l, 3), "Verse two") && !strcmp(at(&l, 4), "[Chorus:]"));
	lrc_free(&l);

	CHECK(lrc_parse("[ti:x]\n[00:01.00]Only one timed line\nplain one\nplain two", &l));
	CHECK(!l.synced && l.n == 3 && !strcmp(at(&l, 0), "Only one timed line"));
	lrc_free(&l);

	CHECK(lrc_parse("[00:01]a short\r[00:02]old mac endings\r[00:03]third", &l));
	CHECK(l.synced && l.n == 3 && l.v[2].ms == 3000);
	lrc_free(&l);

	struct lyr_frag lines[] = { { 1000, "Line one" }, { 2500, "Line two" }, { 4000, "Line three" } };
	CHECK(lrc_from_frags(lines, 3, &l) && l.n == 3 && l.v[1].ms == 2500);
	lrc_free(&l);
	struct lyr_frag words[] = { { 1000, "\nOne " }, { 1300, "small " }, { 1600, "step" }, { 3000, "\nAnother " },
				    { 3400, "line" } };
	CHECK(lrc_from_frags(words, 5, &l) && l.n == 2);
	CHECK(!strcmp(at(&l, 0), "One small step") && l.v[1].ms == 3000 && !strcmp(at(&l, 1), "Another line"));
	lrc_free(&l);
	struct lyr_frag stub[] = { { 0, "" } };
	CHECK(!lrc_from_frags(stub, 0, &l) && !lrc_from_frags(stub, 1, &l));

	CHECK(lrc_parse("[00:10.00]a\n[01:00.00]b\n[01:30.00]c\n[02:00.00]d\n[03:00.00]e\n", &l));
	CHECK(lrc_slice(&l, 60000, 125000) && l.n == 3 && l.v[0].ms == 0 && !strcmp(at(&l, 0), "b") && l.v[2].ms == 60000);
	lrc_free(&l);
	CHECK(lrc_parse("[00:10.00]a\n[01:00.00]b\n", &l));
	CHECK(!lrc_slice(&l, 120000, 0) && l.n == 0);

	CHECK(lrc_has_stamps("x [01:02.03] y") && !lrc_has_stamps("[ar:x] [12]"));
	CHECK_DONE();
}

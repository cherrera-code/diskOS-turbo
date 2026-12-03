#include "check.h"
#include "mpdc.h"

#include <disc/settings.h>
#include <string.h>

static const struct item titles[] = {
	{ .uri = "0", .title = "Track 10" }, { .uri = "1", .title = "track 2" }, { .uri = "2", .title = "Track 1" }, { .uri = "3" },
	{ .uri = "4", .title = "бета" },     { .uri = "5", .title = "Альфа" },   { .uri = "6", .title = "Гамма" },
};

static const struct item tags[] = {
	{ .uri = "0", .artist = "B", .year = 2001, .album = "X", .disc = 1, .track = 2 },
	{ .uri = "1", .artist = "A", .year = 1999, .album = "Y", .disc = 2, .track = 1 },
	{ .uri = "2", .artist = "A", .year = 1999, .album = "Y", .disc = 1, .track = 10 },
	{ .uri = "3", .artist = "A", .year = 1999, .album = "Y", .disc = 1, .track = 9 },
	{ .uri = "4", .artist = "B", .album = "Z" },
	{ .uri = "5", .artist = "A", .year = 1999, .album = "Y", .disc = 1, .track = 9 },
};

static const struct item albums[] = {
	{ .uri = "0", .albumartist = "Various", .album = "b" },
	{ .uri = "1", .album = "c" },
	{ .uri = "2", .albumartist = "Abba", .album = "a" },
};

static const struct item paths[] = {
	{ .uri = "Rock-Pop/b.flac" }, { .uri = "Rock/Zeppelin/a.flac" },        { .uri = "Rock/b.flac" },
	{ .uri = "root.flac" },       { .uri = "Disc 10/a.flac" },              { .uri = "Disc 2/a.flac" },
	{ .uri = "Rock/Zeppelin/Track 10.flac" }, { .uri = "Rock/Zeppelin/Track 9.flac" },
};

static const char *sorted(const struct item *src, int n, const char *criteria)
{
	static struct item v[16];
	static char out[17];
	struct items it = { .v = v, .n = n, .cap = 16 };

	memcpy(v, src, n * sizeof(*v));
	for (int i = 0; i < n; i++)
		v[i].id = i;
	items_sort(&it, criteria);
	for (int i = 0; i < n; i++)
		out[i] = '0' + v[i].id;
	out[n] = 0;
	return out;
}

#define SORTED(v, criteria) sorted(v, sizeof(v) / sizeof(v[0]), criteria)

int main(void)
{
	char **labels, **crit;
	int n;

	CHECK(!strcmp(SORTED(titles, "TITLE"), "3210546"));
	CHECK(!strcmp(SORTED(titles, "title"), "3210546"));
	CHECK(!strcmp(SORTED(titles, "-TITLE"), "6450123"));
	CHECK(!strcmp(SORTED(titles, NULL), "0123456"));
	CHECK(!strcmp(SORTED(titles, "Bogus=GENRE / NOPE"), "0123456"));

	CHECK(!strcmp(SORTED(tags, "Artist= artist / -year / album / DISCNUMBER / tracknumber"), "352104"));
	CHECK(!strcmp(SORTED(tags, "YEAR"), "412350"));
	CHECK(!strcmp(SORTED(tags, "-YEAR"), "012354"));
	CHECK(!strcmp(SORTED(tags, "GENRE / -YEAR"), "012354"));
	CHECK(!strcmp(SORTED(tags, "DISCNUMBER / TRACKNUMBER"), "403521"));

	CHECK(!strcmp(SORTED(albums, "ALBUMARTIST"), "120"));
	CHECK(!strcmp(SORTED(albums, "ALBUM"), "201"));

	CHECK(!strcmp(SORTED(paths, "DIRECTORY / FILENAME"), "35421760"));
	CHECK(!strcmp(SORTED(paths, "DIRECTORY"), "35421670"));
	CHECK(!strcmp(SORTED(paths, "FILENAME"), "14502376"));
	CHECK(!strcmp(SORTED(paths, "-FILENAME"), "67302145"));

	n = sort_presets(&labels, &crit);
	CHECK(n > 0);
	for (int i = 0; i < n; i++) {
		size_t len = strlen(labels[i]);
		CHECK(len && !strncmp(crit[i], labels[i], len) && crit[i][len] == '=');
	}
	sort_presets_free(labels, crit, n);

	CHECK(set_put("pl.sort_presets", "  Years=-YEAR; ;Raw") == 0);
	n = sort_presets(&labels, &crit);
	CHECK(n == 2);
	if (n == 2) {
		CHECK(!strcmp(labels[0], "Years") && !strcmp(crit[0], "Years=-YEAR"));
		CHECK(!strcmp(labels[1], "Raw") && !strcmp(crit[1], "Raw"));
		CHECK(!strcmp(SORTED(tags, crit[0]), "012354"));
		CHECK(!strcmp(SORTED(tags, crit[1]), "012345"));
	}
	sort_presets_free(labels, crit, n);

	CHECK(set_put("pl.sort_presets", "") == 0);
	CHECK(sort_presets(&labels, &crit) == 0 && !labels && !crit);
	CHECK_DONE();
}

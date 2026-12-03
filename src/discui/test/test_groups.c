#include "check.h"
#include "fake_mpd.h"
#include "groups.h"

#include <disc/settings.h>
#include <stdlib.h>
#include <string.h>

#define FLOYD .album = "Animals", .artist = "Pink Floyd", .albumartist = "", .year = 1977

static const struct item songs[] = {
	{ .uri = "Pink Floyd/Animals/01.flac", FLOYD },
	{ .uri = "Pink Floyd/Animals/02.flac", FLOYD },
	{ .uri = "Comp/01.flac", .album = "Hits", .artist = "A", .albumartist = "Various" },
	{ .uri = "Comp/02.flac", .album = "Hits", .artist = "B", .albumartist = "Various" },
	{ .uri = "Loose/x.flac", .album = "", .artist = "C", .albumartist = "" },
	{ .uri = "Loose/y.flac", .album = "", .artist = "D", .albumartist = "" },
	{ .uri = "demo.flac", .album = "Demo", .artist = "", .albumartist = "", .year = 2001 },
	{ .uri = "Pink Floyd/Animals/03.flac", FLOYD },
	{ .uri = "Other/Animals/01.flac", FLOYD },
};

#define NS ((int)(sizeof(songs) / sizeof(songs[0])))

static bool map_is(const struct groups *g, const int *want, int n)
{
	if (g->n != n)
		return false;
	for (int i = 0; i < n; i++)
		if (g->map[i] != want[i])
			return false;
	return true;
}

static bool heads_are(const struct groups *g, const char *const *want, int n)
{
	if (g->n_heads != n)
		return false;
	for (int i = 0; i < n; i++)
		if (strcmp(g->head[i], want[2 * i]) || strcmp(g->head_sub[i], want[2 * i + 1]))
			return false;
	return true;
}

static bool round_trips(const struct groups *g, int n)
{
	for (int t = 0; t < n; t++) {
		int row = groups_row_of(g, t);
		if (row < 0 || groups_track_at(g, row) != t)
			return false;
	}
	return true;
}

static void build(struct groups *g, struct pager *p, const char *mode)
{
	CHECK(set_put("pl.group", mode) == 0);
	pager_open(p, NULL);
	fake_range_calls = 0;
	groups_build(g, p);
}

int main(void)
{
	static const int album_map[] = { -1, 0, 1, -2, 2, 3, -3, 4, 5, -4, 6, -5, 7, 8 };
	static const int folder_map[] = { -1, 0, 1, -2, 2, 3, -3, 4, 5, -4, 6, -5, 7, -6, 8 };
	static const char *const album_heads[] = { "Animals", "Pink Floyd · 1977", "Hits", "Various", "Loose", "", "Demo", "2001", "Animals", "Pink Floyd · 1977" };
	static const char *const folder_heads[] = { "Animals", "Animals", "Comp", "Hits", "Loose", "", "/", "Demo", "Animals", "Animals", "Animals", "Animals" };
	static const char *const both_heads[] = { "Animals", "Animals", "Hits", "Comp", "Loose", "", "Demo", "", "Animals", "Animals", "Animals", "Animals" };
	static const int plain_map[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
	struct groups g = { 0 };
	struct pager p = { 0 };
	struct item *many;

	fake_v = songs;
	fake_avail = fake_len = NS;

	build(&g, &p, "album");
	CHECK(map_is(&g, album_map, 14) && heads_are(&g, album_heads, 5) && round_trips(&g, NS));
	CHECK(groups_row_of(&g, 0) == 1 && groups_row_of(&g, 2) == 4 && groups_row_of(&g, 8) == 13 && groups_row_of(&g, NS) == -1);
	CHECK(groups_track_at(&g, 0) == 0 && groups_track_at(&g, 3) == 2 && groups_track_at(&g, 11) == 7);
	CHECK(groups_track_at(&g, -1) == -1 && groups_track_at(&g, 14) == -1);

	build(&g, &p, "folder");
	CHECK(map_is(&g, folder_map, 15) && heads_are(&g, folder_heads, 6) && round_trips(&g, NS));

	build(&g, &p, "both");
	CHECK(map_is(&g, folder_map, 15) && heads_are(&g, both_heads, 6) && round_trips(&g, NS));

	build(&g, &p, "none");
	CHECK(map_is(&g, plain_map, NS) && g.n_heads == 0 && fake_range_calls == 0 && groups_track_at(&g, 4) == 4);

	fake_fail = 1;
	build(&g, &p, "album");
	CHECK(map_is(&g, plain_map, NS) && g.n_heads == 0 && fake_range_calls == 1);
	fake_fail = 0;

	many = calloc(2001, sizeof(*many));
	for (int i = 0; i < 2001; i++)
		many[i] = (struct item){ .uri = i < 1000 ? "A/x.flac" : "B/x.flac", .album = "Big", .artist = "", .albumartist = "" };
	fake_v = many;
	fake_avail = fake_len = 2000;
	build(&g, &p, "folder");
	CHECK(g.n == 2002 && g.n_heads == 2 && fake_range_calls == 20 && groups_row_of(&g, 1000) == 1002);
	fake_avail = fake_len = 2001;
	build(&g, &p, "folder");
	CHECK(g.n == 2001 && g.n_heads == 0 && fake_range_calls == 0 && groups_row_of(&g, 2000) == 2000);

	groups_free(&g);
	CHECK(!g.n && !g.n_heads && !g.map && !g.head && !g.head_sub);
	pager_free(&p);
	free(many);
	CHECK_DONE();
}

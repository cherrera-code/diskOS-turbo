#include "check.h"
#include "fake_mpd.h"
#include "pager.h"

#include <stdio.h>
#include <string.h>

#define N 250

static bool uri_is(const struct item *it, const char *uri)
{
	return it && !strcmp(it->uri, uri);
}

int main(void)
{
	static struct item songs[N];
	static char uris[N][8];
	struct pager p = { 0 };
	char name[8] = "mix";
	const struct item *mid;

	for (int i = 0; i < N; i++) {
		snprintf(uris[i], sizeof(uris[i]), "s%d", i);
		songs[i] = (struct item){ .uri = uris[i], .artist = "", .album = "", .albumartist = "" };
	}
	fake_v = songs;
	fake_avail = fake_len = N;

	pager_open(&p, NULL);
	CHECK(p.n == N && p.n_pages == 3 && fake_len_calls == 1 && !strcmp(fake_name, "(queue)"));
	CHECK(!pager_at(&p, -1) && !pager_at(&p, N) && fake_range_calls == 0);
	mid = pager_at(&p, 150);
	CHECK(uri_is(mid, "s150") && fake_range_calls == 1 && fake_start == 100 && fake_end == 200);
	CHECK(uri_is(pager_at(&p, 100), "s100") && uri_is(pager_at(&p, 199), "s199") && fake_range_calls == 1);
	CHECK(uri_is(pager_at(&p, N - 1), "s249") && fake_range_calls == 2 && fake_start == 200 && fake_end == N);
	CHECK(uri_is(pager_at(&p, 0), "s0") && fake_range_calls == 3 && fake_start == 0 && fake_end == 100);
	CHECK(pager_at(&p, 150) == mid && fake_range_calls == 3);

	fake_len_calls = fake_range_calls = 0;
	fake_len = 120;
	fake_avail = 110;
	pager_open(&p, name);
	name[0] = 'X';
	CHECK(p.n == 120 && p.n_pages == 2 && fake_len_calls == 1 && !strcmp(fake_name, "mix"));
	CHECK(uri_is(pager_at(&p, 105), "s105") && fake_range_calls == 1 && fake_start == 100 && fake_end == 120);
	CHECK(!strcmp(fake_name, "mix"));
	CHECK(pager_at(&p, 109) && !pager_at(&p, 110) && !pager_at(&p, 119) && fake_range_calls == 1);
	fake_fail = 1;
	CHECK(!pager_at(&p, 5) && fake_range_calls == 2);
	fake_fail = 0;
	CHECK(!pager_at(&p, 6) && fake_range_calls == 2);

	fake_len = 100;
	pager_open(&p, NULL);
	CHECK(p.n == 100 && p.n_pages == 1);
	fake_len = 101;
	pager_open(&p, NULL);
	CHECK(p.n == 101 && p.n_pages == 2 && uri_is(pager_at(&p, 100), "s100") && fake_start == 100 && fake_end == 101);

	fake_len = -1;
	fake_range_calls = 0;
	pager_open(&p, NULL);
	CHECK(p.n == 0 && p.n_pages == 0 && !pager_at(&p, 0) && fake_range_calls == 0);

	pager_free(&p);
	CHECK(!p.n && !p.n_pages && !p.pages && !p.state && !p.playlist);
	pager_free(&p);
	CHECK_DONE();
}

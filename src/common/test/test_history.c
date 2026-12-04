#include "check.h"
#include <disc/history.h>
#include <disc/paths.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void cleanup_dir(const char *dir)
{
	char p[320];

	snprintf(p, sizeof(p), "%s/history.tsv", dir);
	unlink(p);
	snprintf(p, sizeof(p), "%s/favorites.txt", dir);
	unlink(p);
	rmdir(dir);
}

int main(void)
{
	char tmpl[] = "/tmp/disc-hist-test-XXXXXX";
	char *dir = mkdtemp(tmpl);
	struct hist_list hl;
	struct hist_rank_list rl;
	struct fav_list fl;

	CHECK(dir != NULL);
	setenv("DISC_DATA_DIR", dir, 1);

	/* Empty / missing files behave cleanly */
	CHECK(hist_recent(&hl, 10) == 0 && hl.n == 0);
	hist_list_free(&hl);
	CHECK(hist_heavy_rotation(&rl, 10) == 0 && rl.n == 0);
	hist_rank_list_free(&rl);
	CHECK(!fav_has("A/1.flac"));
	CHECK(fav_list(&fl) == 0 && fl.n == 0);
	fav_list_free(&fl);

	/* Invalid inputs rejected */
	struct hist_entry bad = { .uri = "" };
	CHECK(hist_record(&bad) == -1);
	CHECK(hist_record(NULL) == -1);
	CHECK(fav_toggle("") == -1);
	CHECK(fav_toggle("a\nb") == -1);

	/* Record plays including tab/newline sanitization and duplicate URIs */
	struct hist_entry e1 = { 1000, "Artist/Alb/01.flac", "Alpha\tBand", "First\nLight", "Dawn", "Rock", "2001", 120000 };
	struct hist_entry e2 = { 2000, "Artist/Alb/02.flac", "Beta", "Second", "Noon", "Jazz", "2010", 90000 };
	struct hist_entry e3 = { 3000, "Artist/Alb/01.flac", "Alpha Band", "First Light", "Dawn", "Rock", "2001", 180000 };
	struct hist_entry e4 = { 4000, "Artist/Alb/03.flac", "Gamma", "Third", "Dusk", "Pop", "2020", 60000 };
	struct hist_entry e5 = { 5000, "Artist/Alb/01.flac", "Alpha Band", "First Light", "Dawn", "Rock", "2001", 200000 };
	struct hist_entry e6 = { 6000, "Artist/Alb/02.flac", "Beta", "Second", "Noon", "Jazz", "2010", 95000 };

	CHECK(hist_record(&e1) == 0);
	CHECK(hist_record(&e2) == 0);
	CHECK(hist_record(&e3) == 0);
	CHECK(hist_record(&e4) == 0);
	CHECK(hist_record(&e5) == 0);
	CHECK(hist_record(&e6) == 0);

	/* Recently played: deduped newest-first */
	CHECK(hist_recent(&hl, 10) == 3);
	CHECK(!strcmp(hl.v[0].uri, "Artist/Alb/02.flac") && hl.v[0].ts == 6000 && hl.v[0].ms_played == 95000);
	CHECK(!strcmp(hl.v[1].uri, "Artist/Alb/01.flac") && hl.v[1].ts == 5000 && !strcmp(hl.v[1].genre, "Rock"));
	CHECK(!strcmp(hl.v[2].uri, "Artist/Alb/03.flac") && hl.v[2].ts == 4000);
	hist_list_free(&hl);

	/* Limit respected */
	CHECK(hist_recent(&hl, 2) == 2);
	CHECK(!strcmp(hl.v[0].uri, "Artist/Alb/02.flac"));
	CHECK(!strcmp(hl.v[1].uri, "Artist/Alb/01.flac"));
	hist_list_free(&hl);

	/* Heavy rotation: sorted by play count desc, then last_ts desc */
	CHECK(hist_heavy_rotation(&rl, 10) == 3);
	CHECK(!strcmp(rl.v[0].uri, "Artist/Alb/01.flac") && rl.v[0].plays == 3 && rl.v[0].last_ts == 5000);
	CHECK(!strcmp(rl.v[1].uri, "Artist/Alb/02.flac") && rl.v[1].plays == 2 && rl.v[1].last_ts == 6000);
	CHECK(!strcmp(rl.v[2].uri, "Artist/Alb/03.flac") && rl.v[2].plays == 1 && rl.v[2].last_ts == 4000);
	hist_rank_list_free(&rl);

	/* Corrupt line resilience */
	FILE *f = fopen(disc_data_path("history.tsv"), "a");
	CHECK(f != NULL);
	fprintf(f, "corrupt_line_no_tabs\n\n7000\t\tbad\tbad\tbad\tbad\t2020\t10\n");
	fclose(f);
	CHECK(hist_recent(&hl, 10) == 3);
	hist_list_free(&hl);

	/* Favorites toggle + dedupe + persistence */
	CHECK(fav_toggle("Artist/Alb/01.flac") == 1);
	CHECK(fav_has("Artist/Alb/01.flac"));
	CHECK(fav_toggle("Artist/Alb/02.flac") == 1);
	CHECK(fav_list(&fl) == 2);
	CHECK(!strcmp(fl.v[0], "Artist/Alb/01.flac") && !strcmp(fl.v[1], "Artist/Alb/02.flac"));
	fav_list_free(&fl);

	/* Duplicate lines in favorites.txt get deduped cleanly */
	f = fopen(disc_data_path("favorites.txt"), "a");
	CHECK(f != NULL);
	fprintf(f, "Artist/Alb/01.flac\n");
	fclose(f);
	CHECK(fav_list(&fl) == 2);
	fav_list_free(&fl);

	/* Remove favorite */
	CHECK(fav_toggle("Artist/Alb/01.flac") == 0);
	CHECK(!fav_has("Artist/Alb/01.flac"));
	CHECK(fav_has("Artist/Alb/02.flac"));
	CHECK(fav_list(&fl) == 1 && !strcmp(fl.v[0], "Artist/Alb/02.flac"));
	fav_list_free(&fl);

	cleanup_dir(dir);
	CHECK_DONE();
}

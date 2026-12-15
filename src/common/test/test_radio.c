#include "check.h"
#include <disc/history.h>
#include <disc/radio.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char sample_db[] =
	"info_begin\nformat: 2\ninfo_end\n"
	"directory: Lib\nbegin: Lib\n"
	"song_begin: seed.flac\nTitle: Seed\nArtist: Alpha\nAlbumArtist: Alpha\nGenre: Rock\nDate: 2003\nsong_end\n"
	"song_begin: genre1.flac\nTitle: G1\nArtist: Other1\nGenre: rock\nDate: 1980\nsong_end\n"
	"song_begin: genre2.flac\nTitle: G2\nArtist: Other2\nGenre: Rock\nDate: 1975\nsong_end\n"
	"song_begin: artist1.flac\nTitle: A1\nArtist: Alpha\nGenre: Pop\nDate: 1990\nsong_end\n"
	"song_begin: year1.flac\nTitle: Y1\nArtist: Gamma\nGenre: Jazz\nDate: 2005\nsong_end\n"
	"song_begin: fallback1.flac\nTitle: F1\nArtist: Delta\nGenre: Classical\nDate: 1960\nsong_end\n"
	"directory: live.cue\ntype: playlist\nbegin: Lib/live.cue\n"
	"song_begin: track0001\nTarget: ../live.flac\nRange: 0-1000\nTitle: CueTrack\nsong_end\n"
	"end: Lib/live.cue\n"
	"song_begin: live.flac\nArtist: Alpha\nGenre: Ambient\nDate: 2001\nInPlaylist: yes\nsong_end\n"
	"end: Lib\n";

static bool has_uri(const struct radio_list *l, const char *u)
{
	for (int i = 0; i < l->n; i++)
		if (!strcmp(l->v[i], u))
			return true;
	return false;
}

int main(void)
{
	char tmpl[] = "/tmp/disc-radio-test-XXXXXX";
	char *dir = mkdtemp(tmpl);
	char db_path[320], hist_path[320];
	struct radio_list out;

	CHECK(dir != NULL);
	setenv("DISC_DATA_DIR", dir, 1);
	snprintf(db_path, sizeof(db_path), "%s/database", dir);
	snprintf(hist_path, sizeof(hist_path), "%s/history.tsv", dir);

	FILE *f = fopen(db_path, "w");
	CHECK(f != NULL);
	fputs(sample_db, f);
	fclose(f);

	struct radio_seed seed = {
		.uri = "Lib/seed.flac",
		.artist = "Alpha",
		.albumartist = "Alpha",
		.genre = "Rock",
		.date = "2003",
	};

	/* Priority ordering: Tier 0 (Genre) -> Tier 1 (Artist, incl. CUE) -> Tier 2 (Year/Decade) -> Tier 3 (Fallback) */
	struct radio_opts opts = { .limit = 10, .anti_repeat_recent = 0, .rng_seed = 42 };
	CHECK(radio_pick(db_path, &seed, &opts, &out) == 6);
	CHECK(!has_uri(&out, "Lib/seed.flac"));
	/* First 2 must be the two Rock tracks */
	CHECK((!strcmp(out.v[0], "Lib/genre1.flac") && !strcmp(out.v[1], "Lib/genre2.flac")) ||
	      (!strcmp(out.v[0], "Lib/genre2.flac") && !strcmp(out.v[1], "Lib/genre1.flac")));
	/* Next 2 must be the two Alpha tracks (artist1 + inherited CUE track) */
	CHECK((!strcmp(out.v[2], "Lib/artist1.flac") && !strcmp(out.v[3], "Lib/live.cue/track0001")) ||
	      (!strcmp(out.v[2], "Lib/live.cue/track0001") && !strcmp(out.v[3], "Lib/artist1.flac")));
	/* Next must be 2005 track (within +-5y / same decade) */
	CHECK(!strcmp(out.v[4], "Lib/year1.flac"));
	/* Last must be fallback */
	CHECK(!strcmp(out.v[5], "Lib/fallback1.flac"));
	radio_list_free(&out);

	/* Deterministic shuffle with same seed */
	struct radio_list a, b;
	CHECK(radio_pick(db_path, &seed, &opts, &a) == 6);
	CHECK(radio_pick(db_path, &seed, &opts, &b) == 6);
	for (int i = 0; i < a.n; i++)
		CHECK(!strcmp(a.v[i], b.v[i]));
	radio_list_free(&a);
	radio_list_free(&b);

	/* Anti-repeat via history.tsv + exclude_uris (current queue) */
	struct hist_entry h1 = { 10000, "Lib/genre1.flac", "Other1", "", "G1", "rock", "1980", 90000 };
	CHECK(hist_record(&h1) == 0);
	const char *q_excl[] = { "Lib/artist1.flac" };
	struct radio_opts opts2 = {
		.limit = 10,
		.anti_repeat_recent = 10,
		.anti_repeat_hours = 24,
		.now_ts = 10500,
		.rng_seed = 7,
		.exclude_uris = q_excl,
		.n_exclude = 1,
	};
	CHECK(radio_pick(db_path, &seed, &opts2, &out) == 4);
	CHECK(!has_uri(&out, "Lib/genre1.flac"));
	CHECK(!has_uri(&out, "Lib/artist1.flac"));
	CHECK(!strcmp(out.v[0], "Lib/genre2.flac"));
	radio_list_free(&out);

	/* Limit respected */
	opts2.limit = 2;
	CHECK(radio_pick(db_path, &seed, &opts2, &out) == 2);
	radio_list_free(&out);

	/* NULL seed falls back to full shuffled library minus anti-repeat */
	struct radio_opts opts3 = { .limit = 10, .anti_repeat_recent = 0, .rng_seed = 9 };
	CHECK(radio_pick(db_path, NULL, &opts3, &out) == 7);
	radio_list_free(&out);

	/* Missing DB returns -1 cleanly */
	CHECK(radio_pick("/tmp/does-not-exist-mpd-db", &seed, &opts3, &out) == -1);

	/* features.tsv prioritizes acoustic BPM/energy matches within tier */
	char feat_path[320];
	snprintf(feat_path, sizeof(feat_path), "%s/features.tsv", dir);
	f = fopen(feat_path, "w");
	CHECK(f != NULL);
	fputs("Lib/seed.flac\t120.0\t0.700\n"
	      "Lib/genre1.flac\t175.0\t0.150\n"
	      "Lib/genre2.flac\t122.0\t0.710\n",
	      f);
	fclose(f);
	struct radio_opts opts_feat = { .limit = 2, .anti_repeat_recent = 0, .rng_seed = 42 };
	CHECK(radio_pick(db_path, &seed, &opts_feat, &out) == 2);
	CHECK(!strcmp(out.v[0], "Lib/genre2.flac"));
	CHECK(!strcmp(out.v[1], "Lib/genre1.flac"));
	radio_list_free(&out);

	unlink(feat_path);
	unlink(db_path);
	unlink(hist_path);
	rmdir(dir);
	CHECK_DONE();
}

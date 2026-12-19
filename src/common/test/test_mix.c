#include "check.h"
#include <disc/history.h>
#include <disc/mix.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int64_t make_local_ts(int year, int mon, int day, int hour, int min)
{
	struct tm tm;

	memset(&tm, 0, sizeof(tm));
	tm.tm_year = year - 1900;
	tm.tm_mon = mon - 1;
	tm.tm_mday = day;
	tm.tm_hour = hour;
	tm.tm_min = min;
	tm.tm_isdst = -1;
	return (int64_t)mktime(&tm);
}

struct meta {
	char uri[64];
	char artist[32];
	char genre[32];
	double bpm;
	double energy;
	double mood;
};

static double calc_mood(double bpm, double energy)
{
	double b = (bpm - 60.0) / 130.0;
	if (b < 0.0)
		b = 0.0;
	if (b > 1.0)
		b = 1.0;
	return energy * 0.65 + b * 0.35;
}

static const struct meta *find_meta(const struct meta *m, int n, const char *uri)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(m[i].uri, uri))
			return &m[i];
	return NULL;
}

static bool has_uri(const struct mix_list *l, const char *uri)
{
	for (int i = 0; i < l->n; i++)
		if (!strcmp(l->v[i], uri))
			return true;
	return false;
}

static bool lists_equal(const struct mix_list *a, const struct mix_list *b)
{
	if (a->n != b->n)
		return false;
	for (int i = 0; i < a->n; i++)
		if (strcmp(a->v[i], b->v[i]) != 0)
			return false;
	return true;
}

static int count_consecutive_same_artist(const struct mix_list *l, const struct meta *m, int nm)
{
	int bad = 0;

	for (int i = 1; i < l->n; i++) {
		const struct meta *prev = find_meta(m, nm, l->v[i - 1]);
		const struct meta *cur = find_meta(m, nm, l->v[i]);
		if (prev && cur && prev->artist[0] && !strcmp(prev->artist, cur->artist))
			bad++;
	}
	return bad;
}

static void write_synthetic_db(const char *db_path, struct meta *m, int n)
{
	static const char *const artists[] = {
		"Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta", "Eta", "Theta", "Iota", "Kappa"
	};
	static const char *const genres[] = { "Rock", "Electronic", "Ambient", "Jazz", "Indie" };
	FILE *f = fopen(db_path, "w");

	CHECK(f != NULL);
	fputs("info_begin\nformat: 2\ninfo_end\ndirectory: Lib\nbegin: Lib\n", f);
	for (int i = 0; i < n; i++) {
		const char *art = artists[i % 10];
		const char *gen = genres[i % 5];
		/* Spread BPM smoothly from 68 to 176 and energy from 0.12 to 0.96 across tracks. */
		double frac = (double)i / (double)(n - 1);
		double bpm = 68.0 + frac * 108.0;
		double energy = 0.12 + frac * 0.84;

		snprintf(m[i].uri, sizeof(m[i].uri), "Lib/track_%02d.flac", i);
		snprintf(m[i].artist, sizeof(m[i].artist), "%s", art);
		snprintf(m[i].genre, sizeof(m[i].genre), "%s", gen);
		m[i].bpm = bpm;
		m[i].energy = energy;
		m[i].mood = calc_mood(bpm, energy);

		fprintf(f,
			"song_begin: track_%02d.flac\nTitle: Track %02d\nArtist: %s\nGenre: %s\nDate: 2020\nsong_end\n",
			i, i, art, gen);
	}
	fputs("end: Lib\n", f);
	fclose(f);
}

static void write_features(const char *feat_path, const struct meta *m, int n)
{
	FILE *f = fopen(feat_path, "w");

	CHECK(f != NULL);
	for (int i = 0; i < n; i++)
		fprintf(f, "%s\t%.2f\t%.4f\n", m[i].uri, m[i].bpm, m[i].energy);
	fclose(f);
}

int main(void)
{
	char tmpl[] = "/tmp/disc-mix-test-XXXXXX";
	char *dir = mkdtemp(tmpl);
	char db_path[320], hist_path[320], fav_path[320], feat_path[320], empty_db[320];
	enum { NTRACKS = 60 };
	struct meta meta[NTRACKS];
	struct mix_list out, out2;

	CHECK(dir != NULL);
	setenv("DISC_DATA_DIR", dir, 1);
	snprintf(db_path, sizeof(db_path), "%s/database", dir);
	snprintf(empty_db, sizeof(empty_db), "%s/empty_db", dir);
	snprintf(hist_path, sizeof(hist_path), "%s/history.tsv", dir);
	snprintf(fav_path, sizeof(fav_path), "%s/favorites.txt", dir);
	snprintf(feat_path, sizeof(feat_path), "%s/features.tsv", dir);

	write_synthetic_db(db_path, meta, NTRACKS);

	int64_t ts_morning = make_local_ts(2026, 6, 15, 8, 30);
	int64_t ts_afternoon = make_local_ts(2026, 6, 15, 14, 15);
	int64_t ts_evening = make_local_ts(2026, 6, 15, 19, 45);
	int64_t ts_latenight1 = make_local_ts(2026, 6, 15, 23, 10);
	int64_t ts_latenight2 = make_local_ts(2026, 6, 16, 2, 15);
	int64_t ts_nextday = make_local_ts(2026, 6, 16, 8, 30);

	/* 1. Time-of-day title & subtitle labels */
	CHECK(!strcmp(mix_kind_title(MIX_DAILY, ts_morning), "Daily Mix"));
	CHECK(!strcmp(mix_kind_title(MIX_DISCOVERY, ts_morning), "Discovery Mix"));
	CHECK(!strcmp(mix_kind_title(MIX_HIGH_ENERGY, ts_morning), "High Energy"));
	CHECK(!strcmp(mix_kind_title(MIX_CHILL, ts_morning), "Chill & Mellow"));
	CHECK(!strcmp(mix_kind_title(MIX_TIME_OF_DAY, ts_morning), "Morning Mix"));
	CHECK(!strcmp(mix_kind_title(MIX_TIME_OF_DAY, ts_afternoon), "Afternoon Mix"));
	CHECK(!strcmp(mix_kind_title(MIX_TIME_OF_DAY, ts_evening), "Evening Mix"));
	CHECK(!strcmp(mix_kind_title(MIX_TIME_OF_DAY, ts_latenight1), "Late Night Mix"));
	CHECK(!strcmp(mix_kind_title(MIX_TIME_OF_DAY, ts_latenight2), "Late Night Mix"));
	CHECK(strstr(mix_kind_subtitle(MIX_DAILY, ts_morning, true), "Remixed") != NULL);
	CHECK(strstr(mix_kind_subtitle(MIX_DAILY, ts_morning, false), "Remixed") == NULL);

	/* 2. Missing features.tsv & history.tsv & favorites.txt handling */
	CHECK(!mix_has_features());
	struct mix_opts opts = { .limit = 20, .now_ts = ts_morning, .salt = 0 };
	CHECK(mix_generate(db_path, MIX_HIGH_ENERGY, &opts, &out) == 0);
	CHECK(out.n == 0 && out.v == NULL);
	CHECK(!strcmp(out.title, "High Energy"));
	mix_list_free(&out);

	CHECK(mix_generate(db_path, MIX_CHILL, &opts, &out) == 0);
	CHECK(out.n == 0 && out.v == NULL);
	mix_list_free(&out);

	/* Daily, Discovery, Time-of-Day all work cleanly with no history/favs/features */
	CHECK(mix_generate(db_path, MIX_DAILY, &opts, &out) == 20);
	CHECK(count_consecutive_same_artist(&out, meta, NTRACKS) == 0);
	mix_list_free(&out);

	CHECK(mix_generate(db_path, MIX_DISCOVERY, &opts, &out) == 20);
	CHECK(count_consecutive_same_artist(&out, meta, NTRACKS) == 0);
	mix_list_free(&out);

	CHECK(mix_generate(db_path, MIX_TIME_OF_DAY, &opts, &out) == 20);
	CHECK(!strcmp(out.title, "Morning Mix"));
	CHECK(count_consecutive_same_artist(&out, meta, NTRACKS) == 0);
	mix_list_free(&out);

	/* 1 valid line in features.tsv is still insufficient (<2 required) */
	FILE *f = fopen(feat_path, "w");
	CHECK(f != NULL);
	fputs("Lib/track_00.flac\t120.0\t0.5\n"
	      "bad_line_no_tabs\n"
	      "Lib/track_01.flac\t-10.0\t0.5\n",
	      f);
	fclose(f);
	CHECK(!mix_has_features());
	CHECK(mix_generate(db_path, MIX_HIGH_ENERGY, &opts, &out) == 0);
	mix_list_free(&out);

	/* 3. Write full features.tsv, history.tsv, and favorites.txt */
	write_features(feat_path, meta, NTRACKS);
	CHECK(mix_has_features());

	/* History: tracks 0..34 played (tracks 20..34 are the recent-15), tracks 35..59 unplayed. */
	for (int i = 0; i < 35; i++) {
		int plays = (i < 10) ? 4 : (i < 20) ? 2 : 1;
		for (int p = 0; p < plays; p++) {
			struct hist_entry he = {
				.ts = ts_morning - 100000 + i * 100 + p,
				.uri = meta[i].uri,
				.artist = meta[i].artist,
				.album = "Album",
				.title = "Song",
				.genre = meta[i].genre,
				.date = "2020",
				.ms_played = 180000,
			};
			CHECK(hist_record(&he) == 0);
		}
	}
	/* Favorites: tracks 0, 2, 4, 6, 8 */
	for (int i = 0; i <= 8; i += 2)
		CHECK(fav_toggle(meta[i].uri) == 1);

	/* 4. MIX_DAILY: 70/30 taste + unplayed discovery, favorites boosted, recent-15 excluded */
	struct mix_opts d_opts = { .limit = 30, .now_ts = ts_morning, .salt = 0 };
	CHECK(mix_generate(db_path, MIX_DAILY, &d_opts, &out) == 30);
	CHECK(!strcmp(out.title, "Daily Mix"));
	CHECK(count_consecutive_same_artist(&out, meta, NTRACKS) == 0);

	int unplayed_cnt = 0, fav_cnt = 0, recent_cnt = 0;
	for (int i = 0; i < out.n; i++) {
		int idx = -1;
		for (int k = 0; k < NTRACKS; k++)
			if (!strcmp(out.v[i], meta[k].uri)) {
				idx = k;
				break;
			}
		CHECK(idx >= 0);
		if (idx >= 35)
			unplayed_cnt++;
		if (idx <= 8 && (idx % 2 == 0))
			fav_cnt++;
		if (idx >= 20 && idx <= 34)
			recent_cnt++;
	}
	/* Recent-15 strictly excluded since 45 non-recent tracks >= limit 30 */
	CHECK(recent_cnt == 0);
	/* Favorites boosted strongly */
	CHECK(fav_cnt >= 4);
	/* ~30% discovery inclusion (9 of 30 unplayed tracks, allow some taste spillover to unplayed affinity tracks) */
	CHECK(unplayed_cnt >= 8 && unplayed_cnt <= 18);

	/* 5. Date determinism & different-day freshness & salt remix freshness */
	CHECK(mix_generate(db_path, MIX_DAILY, &d_opts, &out2) == 30);
	CHECK(lists_equal(&out, &out2));
	mix_list_free(&out2);

	struct mix_opts d_next = { .limit = 30, .now_ts = ts_nextday, .salt = 0 };
	CHECK(mix_generate(db_path, MIX_DAILY, &d_next, &out2) == 30);
	CHECK(!lists_equal(&out, &out2));
	mix_list_free(&out2);

	struct mix_opts d_salt = { .limit = 30, .now_ts = ts_morning, .salt = 1 };
	CHECK(mix_generate(db_path, MIX_DAILY, &d_salt, &out2) == 30);
	CHECK(!lists_equal(&out, &out2));
	CHECK(strstr(out2.subtitle, "Remixed") != NULL);
	mix_list_free(&out2);
	mix_list_free(&out);

	/* 6. MIX_DISCOVERY: prioritizes unplayed (plays == 0) */
	struct mix_opts disc_opts = { .limit = 20, .now_ts = ts_morning, .salt = 0 };
	CHECK(mix_generate(db_path, MIX_DISCOVERY, &disc_opts, &out) == 20);
	CHECK(!strcmp(out.title, "Discovery Mix"));
	CHECK(count_consecutive_same_artist(&out, meta, NTRACKS) == 0);
	for (int i = 0; i < out.n; i++) {
		/* All 20 must come from unplayed tracks 35..59 (25 exist >= 20) */
		int idx = -1;
		for (int k = 0; k < NTRACKS; k++)
			if (!strcmp(out.v[i], meta[k].uri))
				idx = k;
		CHECK(idx >= 35);
	}
	/* Salt changes discovery mix */
	disc_opts.salt = 2;
	CHECK(mix_generate(db_path, MIX_DISCOVERY, &disc_opts, &out2) == 20);
	CHECK(!lists_equal(&out, &out2));
	mix_list_free(&out);
	mix_list_free(&out2);

	/* 7. MIX_HIGH_ENERGY vs MIX_CHILL: quantile separation, artist spacing, BPM smoothing */
	struct mix_opts m_opts = { .limit = 20, .now_ts = ts_morning, .salt = 0 };
	CHECK(mix_generate(db_path, MIX_HIGH_ENERGY, &m_opts, &out) == 20);
	CHECK(mix_generate(db_path, MIX_CHILL, &m_opts, &out2) == 20);
	CHECK(!strcmp(out.title, "High Energy"));
	CHECK(!strcmp(out2.title, "Chill & Mellow"));
	CHECK(count_consecutive_same_artist(&out, meta, NTRACKS) == 0);
	CHECK(count_consecutive_same_artist(&out2, meta, NTRACKS) == 0);

	double hi_sum = 0.0, lo_sum = 0.0, hi_min = 10.0, lo_max = -1.0;
	for (int i = 0; i < out.n; i++) {
		const struct meta *m = find_meta(meta, NTRACKS, out.v[i]);
		CHECK(m != NULL);
		hi_sum += m->mood;
		if (m->mood < hi_min)
			hi_min = m->mood;
		/* Disjoint from Chill */
		CHECK(!has_uri(&out2, out.v[i]));
	}
	for (int i = 0; i < out2.n; i++) {
		const struct meta *m = find_meta(meta, NTRACKS, out2.v[i]);
		CHECK(m != NULL);
		lo_sum += m->mood;
		if (m->mood > lo_max)
			lo_max = m->mood;
	}
	CHECK(hi_min > lo_max);
	CHECK((hi_sum / out.n) - (lo_sum / out2.n) > 0.45);

	/* Verify greedy smoothing keeps adjacent BPM jumps tight on High Energy */
	double total_step = 0.0;
	for (int i = 1; i < out.n; i++) {
		const struct meta *a = find_meta(meta, NTRACKS, out.v[i - 1]);
		const struct meta *b = find_meta(meta, NTRACKS, out.v[i]);
		total_step += fabs(a->bpm - b->bpm) / 40.0 + fabs(a->energy - b->energy) * 2.0;
	}
	CHECK((total_step / (out.n - 1)) < 0.35);
	mix_list_free(&out);
	mix_list_free(&out2);

	/* 8. MIX_TIME_OF_DAY curves: Morning builds up, Evening/Late Night wind down, Late Night calmer than Afternoon */
	struct mix_opts tod_morn = { .limit = 16, .now_ts = ts_morning, .salt = 0 };
	struct mix_opts tod_aft = { .limit = 16, .now_ts = ts_afternoon, .salt = 0 };
	struct mix_opts tod_eve = { .limit = 16, .now_ts = ts_evening, .salt = 0 };
	struct mix_opts tod_late = { .limit = 16, .now_ts = ts_latenight1, .salt = 0 };

	CHECK(mix_generate(db_path, MIX_TIME_OF_DAY, &tod_morn, &out) == 16);
	CHECK(!strcmp(out.title, "Morning Mix"));
	CHECK(count_consecutive_same_artist(&out, meta, NTRACKS) == 0);
	double m_first = 0.0, m_second = 0.0;
	for (int i = 0; i < 8; i++)
		m_first += find_meta(meta, NTRACKS, out.v[i])->energy;
	for (int i = 8; i < 16; i++)
		m_second += find_meta(meta, NTRACKS, out.v[i])->energy;
	CHECK(m_second > m_first);
	mix_list_free(&out);

	CHECK(mix_generate(db_path, MIX_TIME_OF_DAY, &tod_eve, &out) == 16);
	CHECK(!strcmp(out.title, "Evening Mix"));
	double e_first = 0.0, e_second = 0.0;
	for (int i = 0; i < 8; i++)
		e_first += find_meta(meta, NTRACKS, out.v[i])->energy;
	for (int i = 8; i < 16; i++)
		e_second += find_meta(meta, NTRACKS, out.v[i])->energy;
	CHECK(e_first > e_second);
	mix_list_free(&out);

	CHECK(mix_generate(db_path, MIX_TIME_OF_DAY, &tod_aft, &out) == 16);
	CHECK(mix_generate(db_path, MIX_TIME_OF_DAY, &tod_late, &out2) == 16);
	CHECK(!strcmp(out.title, "Afternoon Mix"));
	CHECK(!strcmp(out2.title, "Late Night Mix"));
	double aft_e = 0.0, late_e = 0.0;
	for (int i = 0; i < 16; i++) {
		aft_e += find_meta(meta, NTRACKS, out.v[i])->energy;
		late_e += find_meta(meta, NTRACKS, out2.v[i])->energy;
	}
	CHECK(aft_e / 16.0 > late_e / 16.0 + 0.20);
	mix_list_free(&out);
	mix_list_free(&out2);

	/* 9. Discovery fallback when ALL tracks have plays: picks least-played tracks first */
	for (int i = 35; i < NTRACKS; i++) {
		int plays = (i < 50) ? 5 : 1; /* tracks 50..59 have 1 play, 35..49 have 5 plays */
		for (int p = 0; p < plays; p++) {
			struct hist_entry he = {
				.ts = ts_morning - 200000 + i * 10 + p,
				.uri = meta[i].uri,
				.artist = meta[i].artist,
				.album = "Album",
				.title = "Song",
				.genre = meta[i].genre,
				.date = "2020",
				.ms_played = 180000,
			};
			CHECK(hist_record(&he) == 0);
		}
	}
	struct mix_opts disc_fb = { .limit = 10, .now_ts = ts_morning, .salt = 0 };
	CHECK(mix_generate(db_path, MIX_DISCOVERY, &disc_fb, &out) == 10);
	for (int i = 0; i < out.n; i++) {
		int idx = -1;
		for (int k = 0; k < NTRACKS; k++)
			if (!strcmp(out.v[i], meta[k].uri))
				idx = k;
		/* Every picked track must be a 1-play track (indices 20..34 or 50..59), never 4- or 5-play! */
		CHECK((idx >= 20 && idx <= 34) || idx >= 50);
	}
	mix_list_free(&out);

	/* 10. Artist spacing stress test: dominant artist holds 50% of library (all favorites) */
	char stress_db[320];
	snprintf(stress_db, sizeof(stress_db), "%s/stress_db", dir);
	struct meta smeta[20];
	f = fopen(stress_db, "w");
	CHECK(f != NULL);
	fputs("info_begin\nformat: 2\ninfo_end\ndirectory: S\nbegin: S\n", f);
	for (int i = 0; i < 20; i++) {
		const char *art = (i < 10) ? "Dominant" : (i % 2 == 0) ? "OtherA" : "OtherB";
		snprintf(smeta[i].uri, sizeof(smeta[i].uri), "S/s_%02d.flac", i);
		snprintf(smeta[i].artist, sizeof(smeta[i].artist), "%s", art);
		snprintf(smeta[i].genre, sizeof(smeta[i].genre), "Rock");
		/* Deliberately give Dominant tracks identical BPM/energy to tempt greedy smoother */
		smeta[i].bpm = (i < 10) ? 120.0 : 121.0 + (i - 10);
		smeta[i].energy = (i < 10) ? 0.70 : 0.65;
		smeta[i].mood = calc_mood(smeta[i].bpm, smeta[i].energy);
		fprintf(f, "song_begin: s_%02d.flac\nTitle: S%02d\nArtist: %s\nGenre: Rock\nsong_end\n", i, i, art);
	}
	fputs("end: S\n", f);
	fclose(f);
	for (int i = 0; i < 10; i++)
		CHECK(fav_toggle(smeta[i].uri) == 1);

	/* Without features */
	unlink(feat_path);
	struct mix_opts s_opts = { .limit = 20, .now_ts = ts_morning, .salt = 0 };
	CHECK(mix_generate(stress_db, MIX_DAILY, &s_opts, &out) == 20);
	CHECK(count_consecutive_same_artist(&out, smeta, 20) == 0);
	mix_list_free(&out);

	/* With features (same BPM cluster for Dominant) */
	write_features(feat_path, smeta, 20);
	CHECK(mix_generate(stress_db, MIX_DAILY, &s_opts, &out) == 20);
	CHECK(count_consecutive_same_artist(&out, smeta, 20) == 0);
	mix_list_free(&out);

	/* 11. Edge cases: NULL opts, empty DB, missing DB, invalid kind, NULL free */
	CHECK(mix_generate(db_path, MIX_DAILY, NULL, &out) == MIX_DEFAULT_LIMIT);
	mix_list_free(&out);

	f = fopen(empty_db, "w");
	CHECK(f != NULL);
	fputs("info_begin\nformat: 2\ninfo_end\n", f);
	fclose(f);
	CHECK(mix_generate(empty_db, MIX_DAILY, &opts, &out) == 0);
	CHECK(out.n == 0 && out.v == NULL);
	mix_list_free(&out);

	CHECK(mix_generate("/tmp/does-not-exist-mix-db", MIX_DAILY, &opts, &out) == -1);
	CHECK(mix_generate(db_path, (enum mix_kind)99, &opts, &out) == -1);
	mix_list_free(NULL);

	unlink(stress_db);
	unlink(feat_path);
	unlink(fav_path);
	unlink(hist_path);
	unlink(empty_db);
	unlink(db_path);
	rmdir(dir);
	CHECK_DONE();
}

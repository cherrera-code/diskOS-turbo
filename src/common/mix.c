#include <disc/history.h>
#include <disc/mix.h>
#include <disc/mpddb.h>
#include <disc/paths.h>

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MIX_PI 3.14159265358979323846
#define RECENT_EXCLUDE_N 15
#define SAME_ARTIST_PENALTY 4.0

struct track {
	char *uri;
	char *artist; /* lowercased effective artist (artist or albumartist) */
	char *genre;  /* lowercased genre */
	int plays;
	int64_t last_ts;
	bool is_fav;
	bool is_recent;
	bool has_feat;
	double bpm;
	double energy;
	double mood_score;
	double score;
};

struct catalog {
	struct track *v;
	int n, cap;
};

struct aff_entry {
	char *key;
	double weight;
};

struct aff_tab {
	struct aff_entry *v;
	int n, cap;
};

struct feat {
	char *uri;
	double bpm, energy;
};

struct feat_tab {
	struct feat *v;
	int n, cap;
};

struct scored_idx {
	int idx;
	double score;
};

struct tod_params {
	int bucket;
	double e_start, e_end;
	double b_start, b_end;
	double e_lo, e_hi;
	double b_lo, b_hi;
	bool arch; /* true for Afternoon gentle arch */
};

static double clamp01(double v)
{
	return v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v;
}

static double calc_mood_score(double bpm, double energy)
{
	double e = clamp01(energy);
	double b = clamp01((bpm - 60.0) / 130.0);
	return e * 0.65 + b * 0.35;
}

static char *norm_dup(const char *s)
{
	const char *start, *end;
	size_t len;
	char *out;

	if (!s)
		return strdup("");
	start = s;
	while (*start && isspace((unsigned char)*start))
		start++;
	end = start + strlen(start);
	while (end > start && isspace((unsigned char)end[-1]))
		end--;
	len = (size_t)(end - start);
	out = malloc(len + 1);
	if (!out)
		return NULL;
	for (size_t i = 0; i < len; i++)
		out[i] = (char)tolower((unsigned char)start[i]);
	out[len] = 0;
	return out;
}

static int local_hour_of(int64_t now_ts)
{
	time_t t = (time_t)(now_ts > 0 ? now_ts : (int64_t)time(NULL));
	struct tm tm;

	if (!localtime_r(&t, &tm))
		return 12;
	return tm.tm_hour;
}

static int tod_bucket_for_hour(int hour)
{
	if (hour >= 5 && hour <= 11)
		return 0; /* Morning */
	if (hour >= 12 && hour <= 17)
		return 1; /* Afternoon */
	if (hour >= 18 && hour <= 21)
		return 2; /* Evening */
	return 3;         /* Late Night (22..04) */
}

static struct tod_params tod_params_for_hour(int hour)
{
	int b = tod_bucket_for_hour(hour);

	switch (b) {
	case 0: /* Morning: progressive uplifting build mid -> energetic */
		return (struct tod_params){
			.bucket = 0,
			.e_start = 0.45,
			.e_end = 0.80,
			.b_start = 98.0,
			.b_end = 132.0,
			.e_lo = 0.40,
			.e_hi = 0.85,
			.b_lo = 92.0,
			.b_hi = 138.0,
			.arch = false,
		};
	case 1: /* Afternoon: balanced energetic flow */
		return (struct tod_params){
			.bucket = 1,
			.e_start = 0.64,
			.e_end = 0.72,
			.b_start = 114.0,
			.b_end = 124.0,
			.e_lo = 0.52,
			.e_hi = 0.80,
			.b_lo = 104.0,
			.b_hi = 134.0,
			.arch = true,
		};
	case 2: /* Evening: smooth mid-tempo wind-down */
		return (struct tod_params){
			.bucket = 2,
			.e_start = 0.62,
			.e_end = 0.35,
			.b_start = 112.0,
			.b_end = 88.0,
			.e_lo = 0.32,
			.e_hi = 0.66,
			.b_lo = 84.0,
			.b_hi = 118.0,
			.arch = false,
		};
	default: /* Late Night: calm low-energy wind-down */
		return (struct tod_params){
			.bucket = 3,
			.e_start = 0.40,
			.e_end = 0.18,
			.b_start = 94.0,
			.b_end = 72.0,
			.e_lo = 0.10,
			.e_hi = 0.45,
			.b_lo = 60.0,
			.b_hi = 98.0,
			.arch = false,
		};
	}
}

static void tod_target_at(const struct tod_params *tp, double p, double *out_bpm, double *out_energy)
{
	if (tp->arch) {
		double s = sin(MIX_PI * p);
		*out_energy = tp->e_start + (tp->e_end - tp->e_start) * s;
		*out_bpm = tp->b_start + (tp->b_end - tp->b_start) * s;
	} else {
		*out_energy = tp->e_start + (tp->e_end - tp->e_start) * p;
		*out_bpm = tp->b_start + (tp->b_end - tp->b_start) * p;
	}
}

const char *mix_kind_title(enum mix_kind kind, int64_t now_ts)
{
	switch (kind) {
	case MIX_DAILY:
		return "Daily Mix";
	case MIX_DISCOVERY:
		return "Discovery Mix";
	case MIX_HIGH_ENERGY:
		return "High Energy";
	case MIX_CHILL:
		return "Chill & Mellow";
	case MIX_TIME_OF_DAY:
		switch (tod_bucket_for_hour(local_hour_of(now_ts))) {
		case 0:
			return "Morning Mix";
		case 1:
			return "Afternoon Mix";
		case 2:
			return "Evening Mix";
		default:
			return "Late Night Mix";
		}
	default:
		return "Auto Mix";
	}
}

const char *mix_kind_subtitle(enum mix_kind kind, int64_t now_ts, bool remixed)
{
	switch (kind) {
	case MIX_DAILY:
		return remixed ? "Remixed \xc2\xb7 taste + fresh picks" : "Your taste + fresh picks";
	case MIX_DISCOVERY:
		return remixed ? "Remixed \xc2\xb7 unplayed & rare gems" : "Unplayed & rare gems";
	case MIX_HIGH_ENERGY:
		return remixed ? "Remixed \xc2\xb7 fast & high energy" : "Fast tempo & high energy";
	case MIX_CHILL:
		return remixed ? "Remixed \xc2\xb7 calm & mellow" : "Calm tempo & mellow vibe";
	case MIX_TIME_OF_DAY:
		switch (tod_bucket_for_hour(local_hour_of(now_ts))) {
		case 0:
			return remixed ? "Remixed \xc2\xb7 uplifting morning build" : "Uplifting start to your day";
		case 1:
			return remixed ? "Remixed \xc2\xb7 balanced midday flow" : "Balanced midday flow";
		case 2:
			return remixed ? "Remixed \xc2\xb7 smooth evening wind-down" : "Smooth evening wind-down";
		default:
			return remixed ? "Remixed \xc2\xb7 calm late-night session" : "Calm late-night session";
		}
	default:
		return remixed ? "Remixed" : "Auto mix";
	}
}

static uint32_t xorshift32(uint32_t *st)
{
	uint32_t x = *st;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*st = x;
	return x;
}

static double rng_unit(uint32_t *st)
{
	return (double)(xorshift32(st) >> 8) * (1.0 / 16777216.0);
}

static uint32_t make_seed(int64_t now_ts, enum mix_kind kind, uint32_t salt, int tod_bucket)
{
	time_t t = (time_t)now_ts;
	struct tm tm;
	uint32_t ymd = 20260101u;

	if (localtime_r(&t, &tm))
		ymd = (uint32_t)((tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday);

	uint32_t h = ymd ^ (salt * 0x9e3779b9u) ^ ((uint32_t)kind * 0x85ebca6bu);
	if (kind == MIX_TIME_OF_DAY)
		h ^= (uint32_t)(tod_bucket + 1) * 0x27d4eb2du;
	h ^= h >> 16;
	h *= 0x85ebca6bu;
	h ^= h >> 13;
	h *= 0xc2b2ae35u;
	h ^= h >> 16;
	return h ? h : 0x9e3779b9u;
}

static int parse_feat_line(char *line, char **out_uri, double *out_bpm, double *out_energy)
{
	size_t len = strlen(line);

	while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		line[--len] = 0;
	char *t1 = strchr(line, '\t');
	if (!t1 || t1 == line)
		return 0;
	*t1 = 0;
	char *t2 = strchr(t1 + 1, '\t');
	if (!t2 || t2 == t1 + 1)
		return 0;
	*t2 = 0;
	char *e1 = NULL, *e2 = NULL;
	double bpm = strtod(t1 + 1, &e1);
	double energy = strtod(t2 + 1, &e2);
	if (e1 == t1 + 1 || e2 == t2 + 1 || !isfinite(bpm) || !isfinite(energy) || bpm <= 0.0)
		return 0;
	if (out_uri)
		*out_uri = line;
	if (out_bpm)
		*out_bpm = bpm;
	if (out_energy)
		*out_energy = energy;
	return 1;
}

bool mix_has_features(void)
{
	FILE *f = fopen(disc_data_path("features.tsv"), "r");
	char line[768];
	int valid = 0;

	if (!f)
		return false;
	while (fgets(line, sizeof(line), f)) {
		if (parse_feat_line(line, NULL, NULL, NULL)) {
			if (++valid >= 2) {
				fclose(f);
				return true;
			}
		}
	}
	fclose(f);
	return false;
}

static int cmp_feat(const void *a, const void *b)
{
	return strcmp(((const struct feat *)a)->uri, ((const struct feat *)b)->uri);
}

static void feat_load(struct feat_tab *ft)
{
	FILE *f = fopen(disc_data_path("features.tsv"), "r");
	char line[768];

	memset(ft, 0, sizeof(*ft));
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *uri = NULL;
		double bpm = 0.0, energy = 0.0;
		if (!parse_feat_line(line, &uri, &bpm, &energy))
			continue;
		if (ft->n == ft->cap) {
			int ncap = ft->cap ? ft->cap * 2 : 64;
			struct feat *nv = realloc(ft->v, (size_t)ncap * sizeof(*nv));
			if (!nv)
				break;
			ft->v = nv;
			ft->cap = ncap;
		}
		ft->v[ft->n].uri = strdup(uri);
		if (!ft->v[ft->n].uri)
			break;
		ft->v[ft->n].bpm = bpm;
		ft->v[ft->n].energy = energy;
		ft->n++;
	}
	fclose(f);
	if (ft->n > 1)
		qsort(ft->v, (size_t)ft->n, sizeof(ft->v[0]), cmp_feat);
}

static void feat_free(struct feat_tab *ft)
{
	for (int i = 0; i < ft->n; i++)
		free(ft->v[i].uri);
	free(ft->v);
	memset(ft, 0, sizeof(*ft));
}

static const struct feat *feat_find(const struct feat_tab *ft, const char *uri)
{
	struct feat key;

	if (!ft->n || !uri || !uri[0])
		return NULL;
	key.uri = (char *)uri;
	return bsearch(&key, ft->v, (size_t)ft->n, sizeof(ft->v[0]), cmp_feat);
}

static int cmp_track_uri(const void *a, const void *b)
{
	return strcmp(((const struct track *)a)->uri, ((const struct track *)b)->uri);
}

static struct track *cat_find(struct catalog *cat, const char *uri)
{
	struct track key;

	if (!cat->n || !uri || !uri[0])
		return NULL;
	key.uri = (char *)uri;
	return bsearch(&key, cat->v, (size_t)cat->n, sizeof(cat->v[0]), cmp_track_uri);
}

static void on_song(void *ctx, const struct mpddb_song *s)
{
	struct catalog *cat = ctx;
	const char *eff_artist;

	if (!s->uri || !s->uri[0])
		return;
	if (cat->n == cat->cap) {
		int ncap = cat->cap ? cat->cap * 2 : 64;
		struct track *nv = realloc(cat->v, (size_t)ncap * sizeof(*nv));
		if (!nv)
			return;
		cat->v = nv;
		cat->cap = ncap;
	}
	eff_artist = (s->artist && s->artist[0]) ? s->artist : (s->albumartist && s->albumartist[0]) ? s->albumartist : "";
	struct track *t = &cat->v[cat->n];
	memset(t, 0, sizeof(*t));
	t->uri = strdup(s->uri);
	t->artist = norm_dup(eff_artist);
	t->genre = norm_dup(s->genre);
	if (!t->uri || !t->artist || !t->genre) {
		free(t->uri);
		free(t->artist);
		free(t->genre);
		return;
	}
	cat->n++;
}

static void cat_free(struct catalog *cat)
{
	for (int i = 0; i < cat->n; i++) {
		free(cat->v[i].uri);
		free(cat->v[i].artist);
		free(cat->v[i].genre);
	}
	free(cat->v);
	memset(cat, 0, sizeof(*cat));
}

static void cat_sort_dedup(struct catalog *cat)
{
	if (cat->n <= 1)
		return;
	qsort(cat->v, (size_t)cat->n, sizeof(cat->v[0]), cmp_track_uri);
	int w = 1;
	for (int i = 1; i < cat->n; i++) {
		if (!strcmp(cat->v[i].uri, cat->v[w - 1].uri)) {
			free(cat->v[i].uri);
			free(cat->v[i].artist);
			free(cat->v[i].genre);
			continue;
		}
		if (w != i)
			cat->v[w] = cat->v[i];
		w++;
	}
	cat->n = w;
}

static void aff_add(struct aff_tab *tab, const char *norm_key, double weight)
{
	if (!norm_key || !norm_key[0] || weight <= 0.0)
		return;
	if (tab->n == tab->cap) {
		int ncap = tab->cap ? tab->cap * 2 : 32;
		struct aff_entry *nv = realloc(tab->v, (size_t)ncap * sizeof(*nv));
		if (!nv)
			return;
		tab->v = nv;
		tab->cap = ncap;
	}
	tab->v[tab->n].key = strdup(norm_key);
	if (!tab->v[tab->n].key)
		return;
	tab->v[tab->n].weight = weight;
	tab->n++;
}

static int cmp_aff(const void *a, const void *b)
{
	return strcmp(((const struct aff_entry *)a)->key, ((const struct aff_entry *)b)->key);
}

static void aff_finalize(struct aff_tab *tab)
{
	if (tab->n <= 1)
		return;
	qsort(tab->v, (size_t)tab->n, sizeof(tab->v[0]), cmp_aff);
	int w = 1;
	for (int i = 1; i < tab->n; i++) {
		if (!strcmp(tab->v[i].key, tab->v[w - 1].key)) {
			tab->v[w - 1].weight += tab->v[i].weight;
			free(tab->v[i].key);
			continue;
		}
		if (w != i)
			tab->v[w] = tab->v[i];
		w++;
	}
	tab->n = w;
}

static double aff_get(const struct aff_tab *tab, const char *norm_key)
{
	struct aff_entry key;
	const struct aff_entry *found;

	if (!tab->n || !norm_key || !norm_key[0])
		return 0.0;
	key.key = (char *)norm_key;
	found = bsearch(&key, tab->v, (size_t)tab->n, sizeof(tab->v[0]), cmp_aff);
	return found ? found->weight : 0.0;
}

static void aff_free(struct aff_tab *tab)
{
	for (int i = 0; i < tab->n; i++)
		free(tab->v[i].key);
	free(tab->v);
	memset(tab, 0, sizeof(*tab));
}

static const struct catalog *g_sort_cat;

static int cmp_scored_desc(const void *a, const void *b)
{
	const struct scored_idx *x = a, *y = b;

	if (x->score != y->score)
		return x->score > y->score ? -1 : 1;
	return strcmp(g_sort_cat->v[x->idx].uri, g_sort_cat->v[y->idx].uri);
}

static int cmp_mood_desc(const void *a, const void *b)
{
	int ia = *(const int *)a;
	int ib = *(const int *)b;
	double ma = g_sort_cat->v[ia].mood_score;
	double mb = g_sort_cat->v[ib].mood_score;

	if (ma != mb)
		return ma > mb ? -1 : 1;
	return strcmp(g_sort_cat->v[ia].uri, g_sort_cat->v[ib].uri);
}

static int cmp_mood_asc(const void *a, const void *b)
{
	int ia = *(const int *)a;
	int ib = *(const int *)b;
	double ma = g_sort_cat->v[ia].mood_score;
	double mb = g_sort_cat->v[ib].mood_score;

	if (ma != mb)
		return ma < mb ? -1 : 1;
	return strcmp(g_sort_cat->v[ia].uri, g_sort_cat->v[ib].uri);
}

static bool same_artist(const struct track *a, const struct track *b)
{
	return a->artist[0] && b->artist[0] && !strcmp(a->artist, b->artist);
}

/* Pick up to `want` tracks from score-sorted `cands[0..ncands-1]` avoiding consecutive same-artist tracks. */
static int interleave_pick(const struct catalog *cat, const struct scored_idx *cands, int ncands, int want, int *out_idx)
{
	bool *used;
	int picked = 0;
	const char *last_artist = NULL;

	if (ncands <= 0 || want <= 0)
		return 0;
	if (want > ncands)
		want = ncands;
	used = calloc((size_t)ncands, sizeof(*used));
	if (!used)
		return 0;

	while (picked < want) {
		int best = -1;
		for (int i = 0; i < ncands; i++) {
			if (used[i])
				continue;
			const char *a = cat->v[cands[i].idx].artist;
			if (!last_artist || !a[0] || strcmp(a, last_artist) != 0) {
				best = i;
				break;
			}
		}
		if (best < 0) {
			for (int i = 0; i < ncands; i++) {
				if (!used[i]) {
					best = i;
					break;
				}
			}
		}
		if (best < 0)
			break;
		used[best] = true;
		out_idx[picked++] = cands[best].idx;
		last_artist = cat->v[cands[best].idx].artist[0] ? cat->v[cands[best].idx].artist : NULL;
	}
	free(used);
	return picked;
}

/* Reorder an already-selected set `sel[0..n-1]` using a majority-aware artist interleaver so
 * consecutive same-artist tracks are eliminated whenever any valid arrangement exists. */
static void interleave_selected(const struct catalog *cat, int *sel, int n)
{
	if (n < 3)
		return;
	bool *used = calloc((size_t)n, sizeof(*used));
	int *out = malloc((size_t)n * sizeof(*out));
	if (!used || !out) {
		free(used);
		free(out);
		return;
	}

	const char *last_artist = NULL;
	for (int pos = 0; pos < n; pos++) {
		int rem = n - pos;
		int urgent = -1;
		int best_urgent_cnt = 0;

		/* If any non-last artist accounts for > rem/2 of remaining tracks, place it now. */
		for (int i = 0; i < n; i++) {
			if (used[i])
				continue;
			const char *a = cat->v[sel[i]].artist;
			if (!a[0] || (last_artist && !strcmp(a, last_artist)))
				continue;
			int cnt = 0;
			for (int j = i; j < n; j++) {
				if (!used[j] && !strcmp(cat->v[sel[j]].artist, a))
					cnt++;
			}
			if (cnt * 2 > rem && cnt > best_urgent_cnt) {
				best_urgent_cnt = cnt;
				urgent = i;
			}
		}

		int pick = urgent;
		if (pick < 0) {
			for (int i = 0; i < n; i++) {
				if (used[i])
					continue;
				const char *a = cat->v[sel[i]].artist;
				if (!last_artist || !a[0] || strcmp(a, last_artist) != 0) {
					pick = i;
					break;
				}
			}
		}
		if (pick < 0) {
			for (int i = 0; i < n; i++) {
				if (!used[i]) {
					pick = i;
					break;
				}
			}
		}
		used[pick] = true;
		out[pos] = sel[pick];
		last_artist = cat->v[sel[pick]].artist[0] ? cat->v[sel[pick]].artist : NULL;
	}

	memcpy(sel, out, (size_t)n * sizeof(*sel));
	free(used);
	free(out);
}

/* Greedy BPM/energy transition smoothing with artist spacing (and optional Time-of-Day curve). */
static void smooth_order(const struct catalog *cat, int *sel, int n, const struct tod_params *tod)
{
	int covered = 0;

	if (n < 3)
		return;
	for (int i = 0; i < n; i++)
		if (cat->v[sel[i]].has_feat)
			covered++;
	if (covered < 2)
		return;

	bool *used = calloc((size_t)n, sizeof(*used));
	int *out = malloc((size_t)n * sizeof(*out));
	if (!used || !out) {
		free(used);
		free(out);
		return;
	}

	/* Choose initial track: index 0 by default, or closest to curve start for Time-of-Day. */
	int first = 0;
	if (tod) {
		double tbpm, tenergy;
		double best_cost = 1e18;
		tod_target_at(tod, 0.0, &tbpm, &tenergy);
		for (int i = 0; i < n; i++) {
			const struct track *t = &cat->v[sel[i]];
			double c = t->has_feat ? (fabs(t->bpm - tbpm) / 40.0 + fabs(t->energy - tenergy) * 2.0) : 2.5;
			c += (double)i * 1e-4;
			if (c < best_cost) {
				best_cost = c;
				first = i;
			}
		}
	}

	used[first] = true;
	out[0] = sel[first];

	for (int pos = 1; pos < n; pos++) {
		const struct track *cur = &cat->v[out[pos - 1]];
		int rem = n - pos;
		double p = (double)pos / (double)(n - 1);
		double tbpm = 0.0, tenergy = 0.0;
		if (tod)
			tod_target_at(tod, p, &tbpm, &tenergy);

		/* Check if any non-cur artist must be scheduled now to prevent tail collision. */
		const char *urgent_artist = NULL;
		int best_ucnt = 0;
		for (int i = 0; i < n; i++) {
			if (used[i])
				continue;
			const struct track *cand = &cat->v[sel[i]];
			if (!cand->artist[0] || same_artist(cur, cand))
				continue;
			int cnt = 0;
			for (int j = i; j < n; j++) {
				if (!used[j] && !strcmp(cat->v[sel[j]].artist, cand->artist))
					cnt++;
			}
			if (cnt * 2 > rem && cnt > best_ucnt) {
				best_ucnt = cnt;
				urgent_artist = cand->artist;
			}
		}

		int best_i = -1;
		double best_cost = 1e18;
		for (int i = 0; i < n; i++) {
			if (used[i])
				continue;
			const struct track *cand = &cat->v[sel[i]];
			double sa = same_artist(cur, cand) ? SAME_ARTIST_PENALTY : 0.0;
			double cost;
			if (cur->has_feat && cand->has_feat)
				cost = fabs(cur->bpm - cand->bpm) / 40.0 + fabs(cur->energy - cand->energy) * 2.0 + sa;
			else
				cost = 1.5 + sa;
			if (tod) {
				double cdist = cand->has_feat
						       ? (fabs(cand->bpm - tbpm) / 40.0 + fabs(cand->energy - tenergy) * 2.0)
						       : 1.5;
				cost += 1.5 * cdist;
			}
			if (urgent_artist && (!cand->artist[0] || strcmp(cand->artist, urgent_artist) != 0))
				cost += 6.0;
			cost += (double)i * 1e-4;
			if (cost < best_cost) {
				best_cost = cost;
				best_i = i;
			}
		}
		used[best_i] = true;
		out[pos] = sel[best_i];
	}

	memcpy(sel, out, (size_t)n * sizeof(*sel));
	free(used);
	free(out);
}

static int gen_daily(const struct catalog *cat, const struct aff_tab *art_aff, const struct aff_tab *gen_aff, int limit,
		     uint32_t *rng, int *sel)
{
	int non_recent = 0;
	for (int i = 0; i < cat->n; i++)
		if (!cat->v[i].is_recent)
			non_recent++;

	bool strict_no_recent = (non_recent >= limit);
	int elig_n = strict_no_recent ? non_recent : cat->n;
	int target = limit < elig_n ? limit : elig_n;
	if (target <= 0)
		return 0;

	int disc_want = (int)llround((double)target * 0.30);
	if (target >= 3 && disc_want < 1)
		disc_want = 1;
	if (disc_want > target)
		disc_want = target;

	struct scored_idx *disc_cands = malloc((size_t)elig_n * sizeof(*disc_cands));
	struct scored_idx *taste_cands = malloc((size_t)elig_n * sizeof(*taste_cands));
	bool *chosen = calloc((size_t)cat->n, sizeof(*chosen));
	int *disc_sel = malloc((size_t)target * sizeof(*disc_sel));
	int *taste_sel = malloc((size_t)target * sizeof(*taste_sel));
	if (!disc_cands || !taste_cands || !chosen || !disc_sel || !taste_sel) {
		free(disc_cands);
		free(taste_cands);
		free(chosen);
		free(disc_sel);
		free(taste_sel);
		return 0;
	}

	int dn = 0;
	for (int i = 0; i < cat->n; i++) {
		const struct track *t = &cat->v[i];
		if (strict_no_recent && t->is_recent)
			continue;
		double aa = aff_get(art_aff, t->artist);
		double ga = aff_get(gen_aff, t->genre);
		double s;
		if (t->plays == 0 && !t->is_fav)
			s = 1000.0 + fmin(aa, 5.0) * 0.25 + fmin(ga, 5.0) * 0.15 + rng_unit(rng) * 3.0;
		else if (t->plays == 0)
			s = 500.0 + rng_unit(rng) * 3.0;
		else
			s = -10.0 * (double)t->plays + (t->is_recent ? -6.0 : 0.0) + rng_unit(rng) * 2.5;
		disc_cands[dn++] = (struct scored_idx){ .idx = i, .score = s };
	}

	g_sort_cat = cat;
	qsort(disc_cands, (size_t)dn, sizeof(*disc_cands), cmp_scored_desc);
	int disc_n = interleave_pick(cat, disc_cands, dn, disc_want, disc_sel);
	for (int i = 0; i < disc_n; i++)
		chosen[disc_sel[i]] = true;

	int taste_want = target - disc_n;
	int tn = 0;
	for (int i = 0; i < cat->n; i++) {
		const struct track *t = &cat->v[i];
		if (chosen[i] || (strict_no_recent && t->is_recent))
			continue;
		double aa = aff_get(art_aff, t->artist);
		double ga = aff_get(gen_aff, t->genre);
		double s = (t->is_fav ? 4.0 : 0.0) + fmin((double)t->plays, 5.0) * 0.8 + fmin(aa, 8.0) * 0.6 +
			   fmin(ga, 8.0) * 0.35 + (t->is_recent ? -6.0 : 0.0) + rng_unit(rng) * 1.5;
		taste_cands[tn++] = (struct scored_idx){ .idx = i, .score = s };
	}
	qsort(taste_cands, (size_t)tn, sizeof(*taste_cands), cmp_scored_desc);
	int taste_n = interleave_pick(cat, taste_cands, tn, taste_want, taste_sel);

	/* Weave taste and discovery tracks evenly before artist spacing & BPM smoothing. */
	int total = 0, ti = 0, di = 0;
	while (ti < taste_n || di < disc_n) {
		double tp = ti < taste_n ? ((double)ti + 0.25) / (double)taste_n : 2.0;
		double dp = di < disc_n ? ((double)di + 0.75) / (double)disc_n : 2.0;
		if (tp <= dp)
			sel[total++] = taste_sel[ti++];
		else
			sel[total++] = disc_sel[di++];
	}

	free(disc_cands);
	free(taste_cands);
	free(chosen);
	free(disc_sel);
	free(taste_sel);

	interleave_selected(cat, sel, total);
	smooth_order(cat, sel, total, NULL);
	return total;
}

static int gen_discovery(const struct catalog *cat, const struct aff_tab *art_aff, const struct aff_tab *gen_aff, int limit,
			 uint32_t *rng, int *sel)
{
	int target = limit < cat->n ? limit : cat->n;
	if (target <= 0)
		return 0;

	struct scored_idx *tier0 = malloc((size_t)cat->n * sizeof(*tier0));
	struct scored_idx *tier1 = malloc((size_t)cat->n * sizeof(*tier1));
	if (!tier0 || !tier1) {
		free(tier0);
		free(tier1);
		return 0;
	}

	int n0 = 0, n1 = 0;
	for (int i = 0; i < cat->n; i++) {
		const struct track *t = &cat->v[i];
		double aa = aff_get(art_aff, t->artist);
		double ga = aff_get(gen_aff, t->genre);
		if (t->plays == 0) {
			double s = fmin(aa, 5.0) * 0.15 + fmin(ga, 5.0) * 0.10 + rng_unit(rng) * 3.0;
			tier0[n0++] = (struct scored_idx){ .idx = i, .score = s };
		} else {
			double s = -10.0 * (double)t->plays + (t->is_recent ? -4.0 : 0.0) + rng_unit(rng) * 2.5;
			tier1[n1++] = (struct scored_idx){ .idx = i, .score = s };
		}
	}

	g_sort_cat = cat;
	if (n0 > 1)
		qsort(tier0, (size_t)n0, sizeof(*tier0), cmp_scored_desc);
	if (n1 > 1)
		qsort(tier1, (size_t)n1, sizeof(*tier1), cmp_scored_desc);

	int total = 0;
	if (n0 >= target) {
		total = interleave_pick(cat, tier0, n0, target, sel);
	} else {
		for (int i = 0; i < n0; i++)
			sel[total++] = tier0[i].idx;
		int need = target - total;
		int extra = interleave_pick(cat, tier1, n1, need, sel + total);
		total += extra;
	}

	free(tier0);
	free(tier1);

	interleave_selected(cat, sel, total);
	smooth_order(cat, sel, total, NULL);
	return total;
}

static int gen_mood(const struct catalog *cat, bool high_energy, int limit, uint32_t *rng, int *sel)
{
	int *fidx = malloc((size_t)cat->n * sizeof(*fidx));
	int fn = 0;

	if (!fidx)
		return 0;
	for (int i = 0; i < cat->n; i++)
		if (cat->v[i].has_feat)
			fidx[fn++] = i;

	if (fn < 2) {
		free(fidx);
		return 0;
	}

	g_sort_cat = cat;
	qsort(fidx, (size_t)fn, sizeof(*fidx), high_energy ? cmp_mood_desc : cmp_mood_asc);

	int q = (int)ceil((double)fn * (high_energy ? 0.40 : 0.35));
	int floor_n = fn >= 30 ? 15 : (high_energy ? (fn + 1) / 2 : fn / 2);
	int pool_n = q > floor_n ? q : floor_n;
	if (pool_n < 1)
		pool_n = 1;
	if (pool_n > fn)
		pool_n = fn;

	struct scored_idx *cands = malloc((size_t)pool_n * sizeof(*cands));
	if (!cands) {
		free(fidx);
		return 0;
	}
	for (int i = 0; i < pool_n; i++) {
		const struct track *t = &cat->v[fidx[i]];
		double base = high_energy ? t->mood_score : (1.0 - t->mood_score);
		double s = base * 3.0 + (t->is_fav ? 0.8 : 0.0) + (t->is_recent ? -2.0 : 0.0) + rng_unit(rng) * 1.5;
		cands[i] = (struct scored_idx){ .idx = fidx[i], .score = s };
	}
	free(fidx);

	qsort(cands, (size_t)pool_n, sizeof(*cands), cmp_scored_desc);
	int target = limit < pool_n ? limit : pool_n;
	int total = interleave_pick(cat, cands, pool_n, target, sel);
	free(cands);

	interleave_selected(cat, sel, total);
	smooth_order(cat, sel, total, NULL);
	return total;
}

static int gen_time_of_day(const struct catalog *cat, const struct aff_tab *art_aff, const struct aff_tab *gen_aff,
			   const struct tod_params *tod, int limit, uint32_t *rng, int *sel)
{
	int non_recent = 0, feat_n = 0;
	for (int i = 0; i < cat->n; i++) {
		if (!cat->v[i].is_recent)
			non_recent++;
		if (cat->v[i].has_feat)
			feat_n++;
	}

	bool strict_no_recent = (non_recent >= limit);
	int elig_n = strict_no_recent ? non_recent : cat->n;
	int target = limit < elig_n ? limit : elig_n;
	if (target <= 0)
		return 0;

	struct scored_idx *cands = malloc((size_t)elig_n * sizeof(*cands));
	if (!cands)
		return 0;

	int cn = 0;
	for (int i = 0; i < cat->n; i++) {
		const struct track *t = &cat->v[i];
		if (strict_no_recent && t->is_recent)
			continue;
		double aa = aff_get(art_aff, t->artist);
		double ga = aff_get(gen_aff, t->genre);
		double taste = (t->is_fav ? 0.8 : 0.0) + fmin(aa, 6.0) * 0.10 + fmin(ga, 6.0) * 0.06 +
			       (t->is_recent ? -2.5 : 0.0);
		double fit = 0.0;
		if (feat_n >= 2) {
			if (t->has_feat) {
				double e = clamp01(t->energy);
				double b = t->bpm;
				double de = e < tod->e_lo ? (tod->e_lo - e) : e > tod->e_hi ? (e - tod->e_hi) : 0.0;
				double db = b < tod->b_lo ? (tod->b_lo - b) : b > tod->b_hi ? (b - tod->b_hi) : 0.0;
				fit = -(de * 4.0 + db / 30.0);
			} else {
				fit = -1.5;
			}
		}
		double jitter = rng_unit(rng) * (feat_n >= 2 ? 1.0 : 2.0);
		cands[cn++] = (struct scored_idx){ .idx = i, .score = fit + taste + jitter };
	}

	g_sort_cat = cat;
	qsort(cands, (size_t)cn, sizeof(*cands), cmp_scored_desc);
	int total = interleave_pick(cat, cands, cn, target, sel);
	free(cands);

	interleave_selected(cat, sel, total);
	smooth_order(cat, sel, total, tod);
	return total;
}

int mix_generate(const char *db_path, enum mix_kind kind, const struct mix_opts *opts, struct mix_list *out)
{
	struct catalog cat = { 0 };
	struct hist_list hl = { 0 };
	struct hist_rank_list hr = { 0 };
	struct fav_list fl = { 0 };
	struct feat_tab ft = { 0 };
	struct aff_tab art_aff = { 0 };
	struct aff_tab gen_aff = { 0 };
	int limit = (opts && opts->limit > 0) ? opts->limit : MIX_DEFAULT_LIMIT;
	int64_t now_ts = (opts && opts->now_ts > 0) ? opts->now_ts : (int64_t)time(NULL);
	uint32_t salt = opts ? opts->salt : 0;
	int hour = local_hour_of(now_ts);
	struct tod_params tod = tod_params_for_hour(hour);
	uint32_t rng;
	FILE *f;

	if (!out)
		return -1;
	memset(out, 0, sizeof(*out));
	if (kind < MIX_DAILY || kind > MIX_CHILL)
		return -1;

	snprintf(out->title, sizeof(out->title), "%s", mix_kind_title(kind, now_ts));
	snprintf(out->subtitle, sizeof(out->subtitle), "%s", mix_kind_subtitle(kind, now_ts, salt != 0));

	f = fopen(db_path ? db_path : disc_data_path("mpd/database"), "r");
	if (!f)
		return -1;
	int parsed = mpddb_read(f, on_song, &cat);
	fclose(f);
	if (parsed < 0) {
		cat_free(&cat);
		return -1;
	}
	if (cat.n == 0) {
		cat_free(&cat);
		return 0;
	}
	cat_sort_dedup(&cat);

	/* Load history: recent (for recent-15 exclusion & genre fallback) and heavy rotation (for play counts). */
	hist_recent(&hl, 0);
	hist_heavy_rotation(&hr, 0);

	for (int i = 0; i < hl.n && i < RECENT_EXCLUDE_N; i++) {
		struct track *t = cat_find(&cat, hl.v[i].uri);
		if (t)
			t->is_recent = true;
	}

	for (int i = 0; i < hr.n; i++) {
		struct track *t = cat_find(&cat, hr.v[i].uri);
		const char *art_key = NULL;
		const char *gen_key = NULL;
		char *tmp_art = NULL, *tmp_gen = NULL;

		if (t) {
			t->plays = hr.v[i].plays;
			t->last_ts = hr.v[i].last_ts;
			if (t->artist[0])
				art_key = t->artist;
			if (t->genre[0])
				gen_key = t->genre;
		}
		if (!art_key && hr.v[i].artist && hr.v[i].artist[0]) {
			tmp_art = norm_dup(hr.v[i].artist);
			art_key = tmp_art;
		}
		if (!gen_key) {
			for (int j = 0; j < hl.n; j++) {
				if (!strcmp(hl.v[j].uri, hr.v[i].uri) && hl.v[j].genre && hl.v[j].genre[0]) {
					tmp_gen = norm_dup(hl.v[j].genre);
					gen_key = tmp_gen;
					break;
				}
			}
		}
		aff_add(&art_aff, art_key, (double)hr.v[i].plays);
		aff_add(&gen_aff, gen_key, (double)hr.v[i].plays);
		free(tmp_art);
		free(tmp_gen);
	}
	hist_list_free(&hl);
	hist_rank_list_free(&hr);

	/* Load favorites. */
	if (fav_list(&fl) > 0) {
		for (int i = 0; i < fl.n; i++) {
			struct track *t = cat_find(&cat, fl.v[i]);
			if (t) {
				t->is_fav = true;
				aff_add(&art_aff, t->artist, 3.0);
				aff_add(&gen_aff, t->genre, 1.5);
			}
		}
	}
	fav_list_free(&fl);

	aff_finalize(&art_aff);
	aff_finalize(&gen_aff);

	/* Load audio features. */
	feat_load(&ft);
	for (int i = 0; i < cat.n; i++) {
		const struct feat *fe = feat_find(&ft, cat.v[i].uri);
		if (fe) {
			cat.v[i].has_feat = true;
			cat.v[i].bpm = fe->bpm;
			cat.v[i].energy = fe->energy;
			cat.v[i].mood_score = calc_mood_score(fe->bpm, fe->energy);
		}
	}
	feat_free(&ft);

	rng = make_seed(now_ts, kind, salt, tod.bucket);

	int *sel = malloc((size_t)limit * sizeof(*sel));
	if (!sel) {
		aff_free(&art_aff);
		aff_free(&gen_aff);
		cat_free(&cat);
		return -1;
	}

	int n_sel = 0;
	switch (kind) {
	case MIX_DAILY:
		n_sel = gen_daily(&cat, &art_aff, &gen_aff, limit, &rng, sel);
		break;
	case MIX_DISCOVERY:
		n_sel = gen_discovery(&cat, &art_aff, &gen_aff, limit, &rng, sel);
		break;
	case MIX_HIGH_ENERGY:
		n_sel = gen_mood(&cat, true, limit, &rng, sel);
		break;
	case MIX_CHILL:
		n_sel = gen_mood(&cat, false, limit, &rng, sel);
		break;
	case MIX_TIME_OF_DAY:
		n_sel = gen_time_of_day(&cat, &art_aff, &gen_aff, &tod, limit, &rng, sel);
		break;
	}

	if (n_sel > 0) {
		out->v = calloc((size_t)n_sel, sizeof(char *));
		if (!out->v) {
			free(sel);
			aff_free(&art_aff);
			aff_free(&gen_aff);
			cat_free(&cat);
			return -1;
		}
		for (int i = 0; i < n_sel; i++) {
			out->v[i] = strdup(cat.v[sel[i]].uri);
			if (!out->v[i]) {
				out->n = i;
				mix_list_free(out);
				free(sel);
				aff_free(&art_aff);
				aff_free(&gen_aff);
				cat_free(&cat);
				return -1;
			}
		}
		out->n = n_sel;
	}

	free(sel);
	aff_free(&art_aff);
	aff_free(&gen_aff);
	cat_free(&cat);
	return out->n;
}

void mix_list_free(struct mix_list *l)
{
	if (!l)
		return;
	for (int i = 0; i < l->n; i++)
		free(l->v[i]);
	free(l->v);
	memset(l, 0, sizeof(*l));
}

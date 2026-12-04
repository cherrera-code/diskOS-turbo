#include <disc/history.h>
#include <disc/mpddb.h>
#include <disc/paths.h>
#include <disc/radio.h>
#include <disc/text.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

struct pool {
	char **v;
	int n, cap;
};

struct collector {
	const struct radio_seed *seed;
	int seed_year;
	char **blocked;
	int n_blocked;
	struct pool tiers[4];
};

static int cmp_cstr(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static bool is_blocked(const struct collector *c, const char *uri)
{
	if (!c->n_blocked)
		return false;
	return bsearch(&uri, c->blocked, (size_t)c->n_blocked, sizeof(char *), cmp_cstr) != NULL;
}

static bool pool_push(struct pool *p, const char *uri)
{
	if (p->n == p->cap) {
		int ncap = p->cap ? p->cap * 2 : 32;
		char **nv = realloc(p->v, (size_t)ncap * sizeof(*nv));
		if (!nv)
			return false;
		p->v = nv;
		p->cap = ncap;
	}
	p->v[p->n] = strdup(uri);
	if (!p->v[p->n])
		return false;
	p->n++;
	return true;
}

static void pool_free(struct pool *p)
{
	for (int i = 0; i < p->n; i++)
		free(p->v[i]);
	free(p->v);
	memset(p, 0, sizeof(*p));
}

static bool eq_ci(const char *a, const char *b)
{
	return a && a[0] && b && b[0] && !strcasecmp(a, b);
}

static bool artist_match(const struct radio_seed *seed, const struct mpddb_song *s)
{
	if (!seed)
		return false;
	return eq_ci(seed->artist, s->artist) || eq_ci(seed->artist, s->albumartist) ||
	       eq_ci(seed->albumartist, s->artist) || eq_ci(seed->albumartist, s->albumartist);
}

static bool year_match(int seed_year, const char *date)
{
	int y;

	if (seed_year <= 0 || !date || !date[0])
		return false;
	y = year_of(date);
	if (y <= 0)
		return false;
	return abs(y - seed_year) <= 5 || (y / 10) == (seed_year / 10);
}

static void on_song(void *ctx, const struct mpddb_song *s)
{
	struct collector *c = ctx;
	int tier = 3;

	if (!s->uri || !s->uri[0] || is_blocked(c, s->uri))
		return;
	if (c->seed && eq_ci(c->seed->genre, s->genre))
		tier = 0;
	else if (artist_match(c->seed, s))
		tier = 1;
	else if (year_match(c->seed_year, s->date))
		tier = 2;
	pool_push(&c->tiers[tier], s->uri);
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

static void shuffle_pool(struct pool *p, uint32_t *rng)
{
	for (int i = p->n - 1; i > 0; i--) {
		int j = (int)(xorshift32(rng) % (uint32_t)(i + 1));
		char *t = p->v[i];
		p->v[i] = p->v[j];
		p->v[j] = t;
	}
}

static bool add_blocked(char ***v, int *n, int *cap, const char *uri)
{
	if (!uri || !uri[0])
		return true;
	if (*n == *cap) {
		int ncap = *cap ? *cap * 2 : 64;
		char **nv = realloc(*v, (size_t)ncap * sizeof(*nv));
		if (!nv)
			return false;
		*v = nv;
		*cap = ncap;
	}
	(*v)[*n] = strdup(uri);
	if (!(*v)[*n])
		return false;
	(*n)++;
	return true;
}

int radio_pick(const char *db_path, const struct radio_seed *seed, const struct radio_opts *opts, struct radio_list *out)
{
	struct collector c;
	struct hist_list hl = { 0 };
	int limit = (opts && opts->limit > 0) ? opts->limit : RADIO_DEFAULT_LIMIT;
	int recent_n = opts ? opts->anti_repeat_recent : RADIO_DEFAULT_RECENT;
	int recent_h = opts ? opts->anti_repeat_hours : 0;
	int64_t now_ts = (opts && opts->now_ts > 0) ? opts->now_ts : (int64_t)time(NULL);
	uint32_t rng = (opts && opts->rng_seed) ? opts->rng_seed : (uint32_t)now_ts ^ ((uint32_t)getpid() << 16);
	int bcap = 0;
	FILE *f;

	if (!out)
		return -1;
	memset(out, 0, sizeof(*out));
	memset(&c, 0, sizeof(c));
	c.seed = seed;
	c.seed_year = (seed && seed->date && seed->date[0]) ? year_of(seed->date) : 0;
	if (!rng)
		rng = 0x9e3779b9u;
	if (recent_n < 0)
		recent_n = RADIO_DEFAULT_RECENT;

	if (seed && seed->uri && seed->uri[0])
		add_blocked(&c.blocked, &c.n_blocked, &bcap, seed->uri);
	if (opts && opts->exclude_uris) {
		for (int i = 0; i < opts->n_exclude; i++)
			add_blocked(&c.blocked, &c.n_blocked, &bcap, opts->exclude_uris[i]);
	}
	if (recent_n > 0 || recent_h > 0) {
		int fetch_lim = recent_h > 0 ? 0 : recent_n;
		if (hist_recent(&hl, fetch_lim) > 0) {
			int64_t cutoff = recent_h > 0 ? now_ts - (int64_t)recent_h * 3600 : 0;
			for (int i = 0; i < hl.n; i++) {
				bool by_cnt = recent_n > 0 && i < recent_n;
				bool by_age = recent_h > 0 && hl.v[i].ts > 0 && hl.v[i].ts >= cutoff;
				if (by_cnt || by_age)
					add_blocked(&c.blocked, &c.n_blocked, &bcap, hl.v[i].uri);
			}
		}
		hist_list_free(&hl);
	}
	if (c.n_blocked > 1)
		qsort(c.blocked, (size_t)c.n_blocked, sizeof(char *), cmp_cstr);

	f = fopen(db_path ? db_path : disc_data_path("mpd/database"), "r");
	if (!f) {
		for (int i = 0; i < c.n_blocked; i++)
			free(c.blocked[i]);
		free(c.blocked);
		return -1;
	}
	int parsed = mpddb_read(f, on_song, &c);
	fclose(f);

	for (int i = 0; i < c.n_blocked; i++)
		free(c.blocked[i]);
	free(c.blocked);

	if (parsed < 0) {
		for (int t = 0; t < 4; t++)
			pool_free(&c.tiers[t]);
		return -1;
	}

	out->v = calloc((size_t)limit, sizeof(char *));
	if (!out->v) {
		for (int t = 0; t < 4; t++)
			pool_free(&c.tiers[t]);
		return -1;
	}

	for (int t = 0; t < 4 && out->n < limit; t++) {
		shuffle_pool(&c.tiers[t], &rng);
		for (int i = 0; i < c.tiers[t].n && out->n < limit; i++) {
			bool dup = false;
			for (int j = 0; j < out->n; j++)
				if (!strcmp(out->v[j], c.tiers[t].v[i])) {
					dup = true;
					break;
				}
			if (dup)
				continue;
			out->v[out->n++] = c.tiers[t].v[i];
			c.tiers[t].v[i] = NULL;
		}
	}

	for (int t = 0; t < 4; t++)
		pool_free(&c.tiers[t]);
	return out->n;
}

void radio_list_free(struct radio_list *l)
{
	if (!l)
		return;
	for (int i = 0; i < l->n; i++)
		free(l->v[i]);
	free(l->v);
	memset(l, 0, sizeof(*l));
}

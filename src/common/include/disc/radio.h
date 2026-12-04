#pragma once
#include <stdint.h>

#define RADIO_DEFAULT_LIMIT 10
#define RADIO_DEFAULT_RECENT 30

struct radio_seed {
	const char *uri;
	const char *artist;
	const char *albumartist;
	const char *genre;
	const char *date;
};

struct radio_opts {
	int limit;
	int anti_repeat_recent;
	int anti_repeat_hours;
	int64_t now_ts;
	uint32_t rng_seed;
	const char *const *exclude_uris;
	int n_exclude;
};

struct radio_list {
	char **v;
	int n;
};

int radio_pick(const char *db_path, const struct radio_seed *seed, const struct radio_opts *opts, struct radio_list *out);
void radio_list_free(struct radio_list *l);

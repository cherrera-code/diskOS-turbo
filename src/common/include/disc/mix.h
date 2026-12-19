#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MIX_DEFAULT_LIMIT 30

enum mix_kind {
	MIX_DAILY = 0,
	MIX_TIME_OF_DAY = 1,
	MIX_DISCOVERY = 2,
	MIX_HIGH_ENERGY = 3,
	MIX_CHILL = 4,
};

struct mix_opts {
	int limit;        /* 0 -> MIX_DEFAULT_LIMIT (30) */
	int64_t now_ts;   /* 0 -> time(NULL) */
	uint32_t salt;    /* 0 default; incremented on Remix/Refresh */
};

struct mix_list {
	char **v;
	int n;
	char title[64];
	char subtitle[64];
};

int mix_generate(const char *db_path, enum mix_kind kind, const struct mix_opts *opts, struct mix_list *out);
void mix_list_free(struct mix_list *l);
const char *mix_kind_title(enum mix_kind kind, int64_t now_ts);
const char *mix_kind_subtitle(enum mix_kind kind, int64_t now_ts, bool remixed);
bool mix_has_features(void);

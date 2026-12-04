#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HIST_MAX_ROWS 5000

struct hist_entry {
	int64_t ts;
	char *uri;
	char *artist;
	char *album;
	char *title;
	char *genre;
	char *date;
	unsigned ms_played;
};

struct hist_list {
	struct hist_entry *v;
	int n;
};

struct hist_rank {
	char *uri;
	char *artist;
	char *album;
	char *title;
	int plays;
	int64_t last_ts;
};

struct hist_rank_list {
	struct hist_rank *v;
	int n;
};

struct fav_list {
	char **v;
	int n;
};

int hist_record(const struct hist_entry *e);
int hist_recent(struct hist_list *out, int limit);
void hist_list_free(struct hist_list *l);

int hist_heavy_rotation(struct hist_rank_list *out, int limit);
void hist_rank_list_free(struct hist_rank_list *l);

bool fav_has(const char *uri);
int fav_toggle(const char *uri);
int fav_list(struct fav_list *out);
void fav_list_free(struct fav_list *l);

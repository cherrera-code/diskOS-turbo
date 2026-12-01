#pragma once
#include <disc/lrc.h>

struct lyr_query {
	const char *path, *title, *artist, *albumartist, *album, *track, *root;
	int force, prior, cue_track;
	unsigned start_ms, end_ms;
	bool image;
};

struct lyr_found {
	struct lyrics l;
	char src[24], cs[16], file[256];
};

struct lyr_ctx;

struct lyr_ctx *lyr_ctx_new(void);
void lyr_ctx_flush(struct lyr_ctx *cx);
void lyr_ctx_free(struct lyr_ctx *cx);
bool lyrics_find(struct lyr_ctx *cx, const struct lyr_query *q, struct lyr_found *out);
void lyrics_found_free(struct lyr_found *f);

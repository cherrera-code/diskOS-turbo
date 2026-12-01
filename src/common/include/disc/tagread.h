#pragma once
#include <stdbool.h>
#include <stddef.h>

struct tag_frag {
	unsigned ms;
	char *data;
	size_t len;
};

struct tag_lyr {
	char *data;
	size_t len;
	int enc;
	int cue;
	int rank;
	struct tag_frag *frags;
	int n_frags;
	char src[16];
};

struct tag_result {
	struct tag_lyr *v;
	int n;
	size_t bytes;
};

int tagread_lyrics(const char *path, struct tag_result *out);
char *tag_text(const char *data, size_t len, int enc, int force, int prior, int *used);
void tagread_free(struct tag_result *r);

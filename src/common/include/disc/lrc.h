#pragma once
#include <stdbool.h>

struct lyr_line {
	unsigned ms;
	char *text;
};

struct lyrics {
	struct lyr_line *v;
	int n;
	bool synced;
};

struct lyr_frag {
	unsigned ms;
	const char *text;
};

bool lrc_parse(const char *utf8, struct lyrics *out);
bool lrc_from_frags(const struct lyr_frag *f, int n, struct lyrics *out);
bool lrc_slice(struct lyrics *l, unsigned start, unsigned end);
bool lrc_has_stamps(const char *utf8);
void lrc_free(struct lyrics *l);

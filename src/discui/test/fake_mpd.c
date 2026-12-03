#include "fake_mpd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const struct item *fake_v;
int fake_avail, fake_len, fake_fail, fake_len_calls, fake_range_calls;
unsigned fake_start, fake_end;
char fake_name[64];

static char *dup(const char *s)
{
	return s ? strdup(s) : NULL;
}

static void note(const char *playlist)
{
	snprintf(fake_name, sizeof(fake_name), "%s", playlist ? playlist : "(queue)");
}

int mpdc_list_len(const char *playlist)
{
	fake_len_calls++;
	note(playlist);
	return fake_len;
}

int mpdc_list_range(const char *playlist, unsigned start, unsigned end, struct items *out)
{
	memset(out, 0, sizeof(*out));
	fake_range_calls++;
	fake_start = start;
	fake_end = end;
	note(playlist);
	if (fake_fail)
		return -1;
	for (unsigned i = start; i < end && (int)i < fake_avail; i++) {
		const struct item *s = &fake_v[i];
		if (out->n == out->cap) {
			out->cap = out->cap ? out->cap * 2 : 16;
			out->v = realloc(out->v, out->cap * sizeof(*out->v));
		}
		out->v[out->n] = *s;
		out->v[out->n].uri = dup(s->uri);
		out->v[out->n].title = dup(s->title);
		out->v[out->n].artist = dup(s->artist);
		out->v[out->n].album = dup(s->album);
		out->v[out->n++].albumartist = dup(s->albumartist);
	}
	return out->n;
}

void items_free(struct items *it)
{
	for (int i = 0; i < it->n; i++) {
		free(it->v[i].uri);
		free(it->v[i].title);
		free(it->v[i].artist);
		free(it->v[i].album);
		free(it->v[i].albumartist);
	}
	free(it->v);
	memset(it, 0, sizeof(*it));
}

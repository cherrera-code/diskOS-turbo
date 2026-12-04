#include "discsys.h"

#include <disc/paths.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BOOKMARKS_MAX 256

struct bm_entry {
	char *uri;
	unsigned pos_ms;
	unsigned dur_ms;
	int64_t ts;
};

static void sanitize(const char *in, char *out, size_t len)
{
	size_t o = 0;

	if (!in) {
		out[0] = 0;
		return;
	}
	for (; *in && o + 1 < len; in++) {
		char c = *in;
		out[o++] = (c == '\t' || c == '\r' || c == '\n') ? ' ' : c;
	}
	out[o] = 0;
}

static void free_entries(struct bm_entry *v, int n)
{
	for (int i = 0; i < n; i++)
		free(v[i].uri);
	free(v);
}

static int load_all(struct bm_entry **out)
{
	const char *path = disc_data_path("bookmarks.tsv");
	FILE *f = fopen(path, "r");
	struct bm_entry *v = NULL;
	int n = 0, cap = 0;
	char *line = NULL;
	size_t lcap = 0;
	ssize_t len;

	*out = NULL;
	if (!f)
		return errno == ENOENT ? 0 : -1;
	while ((len = getline(&line, &lcap, f)) >= 0) {
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = 0;
		if (!len)
			continue;
		char *t1 = strchr(line, '\t');
		if (!t1)
			continue;
		*t1 = 0;
		char *t2 = strchr(t1 + 1, '\t');
		if (!t2)
			continue;
		*t2 = 0;
		char *t3 = strchr(t2 + 1, '\t');
		if (!t3)
			continue;
		*t3 = 0;
		if (!line[0])
			continue;
		if (n == cap) {
			int ncap = cap ? cap * 2 : 32;
			struct bm_entry *nv = realloc(v, (size_t)ncap * sizeof(*nv));
			if (!nv) {
				free_entries(v, n);
				free(line);
				fclose(f);
				return -1;
			}
			v = nv;
			cap = ncap;
		}
		v[n].uri = strdup(line);
		if (!v[n].uri) {
			free_entries(v, n);
			free(line);
			fclose(f);
			return -1;
		}
		v[n].pos_ms = (unsigned)strtoul(t1 + 1, NULL, 10);
		v[n].dur_ms = (unsigned)strtoul(t2 + 1, NULL, 10);
		v[n].ts = (int64_t)strtoll(t3 + 1, NULL, 10);
		n++;
	}
	free(line);
	fclose(f);
	*out = v;
	return n;
}

static int save_all(const struct bm_entry *v, int n)
{
	const char *path = disc_data_path("bookmarks.tsv");
	char tmp[320];
	FILE *f;
	bool ok = true;

	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid()) >= (int)sizeof(tmp))
		return -1;
	f = fopen(tmp, "w");
	if (!f)
		return -1;
	int start = n > BOOKMARKS_MAX ? n - BOOKMARKS_MAX : 0;
	for (int i = start; i < n && ok; i++)
		if (fprintf(f, "%s\t%u\t%u\t%lld\n", v[i].uri, v[i].pos_ms, v[i].dur_ms, (long long)v[i].ts) < 0)
			ok = false;
	if (ok && (fflush(f) != 0 || fsync(fileno(f)) != 0))
		ok = false;
	if (fclose(f) != 0)
		ok = false;
	if (!ok || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int bookmark_get(const char *uri, unsigned *pos_ms)
{
	char clean[512];
	struct bm_entry *v = NULL;
	int n, rc = -1;

	if (!uri || !uri[0])
		return -1;
	sanitize(uri, clean, sizeof(clean));
	n = load_all(&v);
	if (n < 0)
		return -1;
	for (int i = n - 1; i >= 0; i--) {
		if (!strcmp(v[i].uri, clean)) {
			if (pos_ms)
				*pos_ms = v[i].pos_ms;
			rc = 0;
			break;
		}
	}
	free_entries(v, n);
	return rc;
}

int bookmark_set(const char *uri, unsigned pos_ms, unsigned dur_ms)
{
	char clean[512];
	struct bm_entry *v = NULL;
	int n, k = 0;

	if (!uri || !uri[0])
		return -1;
	sanitize(uri, clean, sizeof(clean));
	n = load_all(&v);
	if (n < 0)
		return -1;
	for (int i = 0; i < n; i++) {
		if (!strcmp(v[i].uri, clean)) {
			free(v[i].uri);
		} else {
			v[k++] = v[i];
		}
	}
	struct bm_entry *nv = realloc(v, (size_t)(k + 1) * sizeof(*nv));
	if (!nv) {
		free_entries(v, k);
		return -1;
	}
	v = nv;
	v[k].uri = strdup(clean);
	if (!v[k].uri) {
		free_entries(v, k);
		return -1;
	}
	v[k].pos_ms = pos_ms;
	v[k].dur_ms = dur_ms;
	v[k].ts = (int64_t)time(NULL);
	k++;
	int rc = save_all(v, k);
	free_entries(v, k);
	return rc;
}

int bookmark_clear(const char *uri)
{
	char clean[512];
	struct bm_entry *v = NULL;
	int n, k = 0;
	bool found = false;

	if (!uri || !uri[0])
		return -1;
	sanitize(uri, clean, sizeof(clean));
	n = load_all(&v);
	if (n < 0)
		return -1;
	for (int i = 0; i < n; i++) {
		if (!strcmp(v[i].uri, clean)) {
			free(v[i].uri);
			found = true;
		} else {
			v[k++] = v[i];
		}
	}
	int rc = found ? save_all(v, k) : 0;
	free_entries(v, k);
	return rc;
}

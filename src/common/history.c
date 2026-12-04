#include <disc/history.h>
#include <disc/paths.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static char *xstrdup(const char *s)
{
	return strdup(s ? s : "");
}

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

static int atomic_write_lines(const char *path, char *const *lines, int n)
{
	char tmp[320];
	FILE *f;
	bool ok = true;

	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid()) >= (int)sizeof(tmp))
		return -1;
	f = fopen(tmp, "w");
	if (!f)
		return -1;
	for (int i = 0; i < n && ok; i++)
		if (fprintf(f, "%s\n", lines[i]) < 0)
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

static int read_lines(const char *path, char ***out)
{
	FILE *f = fopen(path, "r");
	char **v = NULL, *line = NULL;
	size_t cap_line = 0;
	ssize_t len;
	int n = 0, cap = 0;

	*out = NULL;
	if (!f)
		return errno == ENOENT ? 0 : -1;
	while ((len = getline(&line, &cap_line, f)) >= 0) {
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = 0;
		if (!len)
			continue;
		if (n == cap) {
			int ncap = cap ? cap * 2 : 64;
			char **nv = realloc(v, (size_t)ncap * sizeof(*nv));
			if (!nv) {
				for (int i = 0; i < n; i++)
					free(v[i]);
				free(v);
				free(line);
				fclose(f);
				return -1;
			}
			v = nv;
			cap = ncap;
		}
		v[n] = strdup(line);
		if (!v[n]) {
			for (int i = 0; i < n; i++)
				free(v[i]);
			free(v);
			free(line);
			fclose(f);
			return -1;
		}
		n++;
	}
	free(line);
	fclose(f);
	*out = v;
	return n;
}

static void free_lines(char **lines, int n)
{
	for (int i = 0; i < n; i++)
		free(lines[i]);
	free(lines);
}

static bool parse_hist_line(const char *line, struct hist_entry *out)
{
	char *copy = strdup(line), *p, *fields[8];
	int nf = 0;

	if (!copy)
		return false;
	p = copy;
	while (nf < 8) {
		fields[nf++] = p;
		char *tab = strchr(p, '\t');
		if (!tab)
			break;
		*tab = 0;
		p = tab + 1;
	}
	if (nf < 8 || !fields[1][0]) {
		free(copy);
		return false;
	}
	memset(out, 0, sizeof(*out));
	out->ts = strtoll(fields[0], NULL, 10);
	out->uri = xstrdup(fields[1]);
	out->artist = xstrdup(fields[2]);
	out->album = xstrdup(fields[3]);
	out->title = xstrdup(fields[4]);
	out->genre = xstrdup(fields[5]);
	out->date = xstrdup(fields[6]);
	out->ms_played = (unsigned)strtoul(fields[7], NULL, 10);
	free(copy);
	return true;
}

static void entry_free(struct hist_entry *e)
{
	free(e->uri);
	free(e->artist);
	free(e->album);
	free(e->title);
	free(e->genre);
	free(e->date);
	memset(e, 0, sizeof(*e));
}

int hist_record(const struct hist_entry *e)
{
	char uri[1024], artist[256], album[256], title[256], genre[128], date[64];
	char rec[2200];
	char **lines = NULL;
	int n, start, count, rc;
	int64_t ts;
	const char *path;

	if (!e || !e->uri || !e->uri[0])
		return -1;
	sanitize(e->uri, uri, sizeof(uri));
	if (!uri[0])
		return -1;
	sanitize(e->artist, artist, sizeof(artist));
	sanitize(e->album, album, sizeof(album));
	sanitize(e->title, title, sizeof(title));
	sanitize(e->genre, genre, sizeof(genre));
	sanitize(e->date, date, sizeof(date));
	ts = e->ts > 0 ? e->ts : (int64_t)time(NULL);
	snprintf(rec, sizeof(rec), "%lld\t%s\t%s\t%s\t%s\t%s\t%s\t%u", (long long)ts, uri, artist, album, title, genre, date,
		 e->ms_played);

	path = disc_data_path("history.tsv");
	n = read_lines(path, &lines);
	if (n < 0)
		return -1;
	start = n >= HIST_MAX_ROWS ? n - (HIST_MAX_ROWS - 1) : 0;
	count = n - start;
	char **out = malloc((size_t)(count + 1) * sizeof(*out));
	if (!out) {
		free_lines(lines, n);
		return -1;
	}
	for (int i = 0; i < count; i++)
		out[i] = lines[start + i];
	out[count] = rec;
	rc = atomic_write_lines(path, out, count + 1);
	free(out);
	free_lines(lines, n);
	return rc;
}

int hist_recent(struct hist_list *out, int limit)
{
	char **lines = NULL;
	int n, cap = 0;

	memset(out, 0, sizeof(*out));
	n = read_lines(disc_data_path("history.tsv"), &lines);
	if (n <= 0)
		return n;
	for (int i = n - 1; i >= 0; i--) {
		struct hist_entry e;
		bool dup = false;

		if (limit > 0 && out->n >= limit)
			break;
		if (!parse_hist_line(lines[i], &e))
			continue;
		for (int j = 0; j < out->n; j++) {
			if (!strcmp(out->v[j].uri, e.uri)) {
				dup = true;
				break;
			}
		}
		if (dup) {
			entry_free(&e);
			continue;
		}
		if (out->n == cap) {
			int ncap = cap ? cap * 2 : 32;
			struct hist_entry *nv = realloc(out->v, (size_t)ncap * sizeof(*nv));
			if (!nv) {
				entry_free(&e);
				hist_list_free(out);
				free_lines(lines, n);
				return -1;
			}
			out->v = nv;
			cap = ncap;
		}
		out->v[out->n++] = e;
	}
	free_lines(lines, n);
	return out->n;
}

void hist_list_free(struct hist_list *l)
{
	if (!l)
		return;
	for (int i = 0; i < l->n; i++)
		entry_free(&l->v[i]);
	free(l->v);
	memset(l, 0, sizeof(*l));
}

static int cmp_rank(const void *a, const void *b)
{
	const struct hist_rank *x = a, *y = b;

	if (x->plays != y->plays)
		return x->plays > y->plays ? -1 : 1;
	if (x->last_ts != y->last_ts)
		return x->last_ts > y->last_ts ? -1 : 1;
	return strcmp(x->uri, y->uri);
}

int hist_heavy_rotation(struct hist_rank_list *out, int limit)
{
	char **lines = NULL;
	int n, cap = 0;

	memset(out, 0, sizeof(*out));
	n = read_lines(disc_data_path("history.tsv"), &lines);
	if (n <= 0)
		return n;
	for (int i = 0; i < n; i++) {
		struct hist_entry e;
		int found = -1;

		if (!parse_hist_line(lines[i], &e))
			continue;
		for (int j = 0; j < out->n; j++) {
			if (!strcmp(out->v[j].uri, e.uri)) {
				found = j;
				break;
			}
		}
		if (found >= 0) {
			struct hist_rank *r = &out->v[found];
			r->plays++;
			if (e.ts >= r->last_ts) {
				r->last_ts = e.ts;
				if (e.artist[0]) {
					free(r->artist);
					r->artist = xstrdup(e.artist);
				}
				if (e.album[0]) {
					free(r->album);
					r->album = xstrdup(e.album);
				}
				if (e.title[0]) {
					free(r->title);
					r->title = xstrdup(e.title);
				}
			}
			entry_free(&e);
			continue;
		}
		if (out->n == cap) {
			int ncap = cap ? cap * 2 : 32;
			struct hist_rank *nv = realloc(out->v, (size_t)ncap * sizeof(*nv));
			if (!nv) {
				entry_free(&e);
				hist_rank_list_free(out);
				free_lines(lines, n);
				return -1;
			}
			out->v = nv;
			cap = ncap;
		}
		out->v[out->n++] = (struct hist_rank){
			.uri = e.uri,
			.artist = e.artist,
			.album = e.album,
			.title = e.title,
			.plays = 1,
			.last_ts = e.ts,
		};
		free(e.genre);
		free(e.date);
	}
	free_lines(lines, n);
	if (out->n > 1)
		qsort(out->v, (size_t)out->n, sizeof(*out->v), cmp_rank);
	if (limit > 0 && out->n > limit) {
		for (int i = limit; i < out->n; i++) {
			free(out->v[i].uri);
			free(out->v[i].artist);
			free(out->v[i].album);
			free(out->v[i].title);
		}
		out->n = limit;
	}
	return out->n;
}

void hist_rank_list_free(struct hist_rank_list *l)
{
	if (!l)
		return;
	for (int i = 0; i < l->n; i++) {
		free(l->v[i].uri);
		free(l->v[i].artist);
		free(l->v[i].album);
		free(l->v[i].title);
	}
	free(l->v);
	memset(l, 0, sizeof(*l));
}

int fav_list(struct fav_list *out)
{
	char **lines = NULL;
	int n, k = 0;

	memset(out, 0, sizeof(*out));
	n = read_lines(disc_data_path("favorites.txt"), &lines);
	if (n <= 0)
		return n;
	for (int i = 0; i < n; i++) {
		bool dup = false;
		for (int j = 0; j < k; j++)
			if (!strcmp(lines[j], lines[i])) {
				dup = true;
				break;
			}
		if (dup) {
			free(lines[i]);
			continue;
		}
		lines[k++] = lines[i];
	}
	out->v = lines;
	out->n = k;
	return k;
}

void fav_list_free(struct fav_list *l)
{
	if (!l)
		return;
	free_lines(l->v, l->n);
	memset(l, 0, sizeof(*l));
}

bool fav_has(const char *uri)
{
	struct fav_list l;
	bool found = false;

	if (!uri || !uri[0])
		return false;
	if (fav_list(&l) <= 0)
		return false;
	for (int i = 0; i < l.n; i++)
		if (!strcmp(l.v[i], uri)) {
			found = true;
			break;
		}
	fav_list_free(&l);
	return found;
}

int fav_toggle(const char *uri)
{
	struct fav_list l;
	const char *path;
	int found = -1, rc;

	if (!uri || !uri[0] || strpbrk(uri, "\r\n"))
		return -1;
	if (fav_list(&l) < 0)
		return -1;
	for (int i = 0; i < l.n; i++)
		if (!strcmp(l.v[i], uri)) {
			found = i;
			break;
		}
	path = disc_data_path("favorites.txt");
	if (found >= 0) {
		free(l.v[found]);
		memmove(l.v + found, l.v + found + 1, (size_t)(l.n - found - 1) * sizeof(*l.v));
		l.n--;
		rc = atomic_write_lines(path, l.v, l.n) == 0 ? 0 : -1;
	} else {
		char **nv = realloc(l.v, (size_t)(l.n + 1) * sizeof(*nv));
		if (!nv) {
			fav_list_free(&l);
			return -1;
		}
		l.v = nv;
		l.v[l.n] = strdup(uri);
		if (!l.v[l.n]) {
			fav_list_free(&l);
			return -1;
		}
		l.n++;
		rc = atomic_write_lines(path, l.v, l.n) == 0 ? 1 : -1;
	}
	fav_list_free(&l);
	return rc;
}

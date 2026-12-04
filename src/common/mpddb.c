#include <disc/mpddb.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 64

enum { F_TITLE, F_ARTIST, F_ALBUM, F_ALBUMARTIST, F_DATE, F_GENRE, F_TRACK, F_DISC, F_FORMAT, N_FIELDS };

static const char *const names[N_FIELDS] = { "Title", "Artist", "Album", "AlbumArtist", "Date", "Genre", "Track", "Disc", "Format" };

struct song {
	char *uri, *target, *f[N_FIELDS];
	unsigned dur_ms, start_ms, end_ms;
	long added;
	bool hidden, timed;
};

/* A CUE track waits for the song file it plays, which MPD saves after the track's virtual folder. */
struct pending {
	struct song s;
	char *target;
	int level;
};

struct reader {
	mpddb_cb cb;
	void *ctx;
	int n;
	struct pending *v;
	int np, cap;
};

static const char *after(const char *line, const char *prefix)
{
	size_t n = strlen(prefix);
	return strncmp(line, prefix, n) ? NULL : line + n;
}

static void song_clear(struct song *s)
{
	free(s->uri);
	free(s->target);
	for (int i = 0; i < N_FIELDS; i++)
		free(s->f[i]);
	memset(s, 0, sizeof(*s));
}

static void song_line(struct song *s, char *line)
{
	char *colon = strchr(line, ':'), *v, *end;

	if (!colon)
		return;
	*colon = 0;
	for (v = colon + 1; *v == ' '; v++)
		;
	if (!strcmp(line, "Time")) {
		s->dur_ms = (unsigned)(strtod(v, NULL) * 1000 + 0.5);
		s->timed = true;
	} else if (!strcmp(line, "Range")) {
		s->start_ms = strtoul(v, &end, 10);
		s->end_ms = *end == '-' ? strtoul(end + 1, NULL, 10) : 0;
	} else if (!strcmp(line, "Target")) {
		free(s->target);
		s->target = strdup(v);
	} else if (!strcmp(line, "added")) {
		s->added = strtol(v, NULL, 10);
	} else if (!strcmp(line, "InPlaylist")) {
		s->hidden = !strcmp(v, "yes");
	} else {
		for (int i = 0; i < N_FIELDS; i++)
			if (!s->f[i] && !strcmp(line, names[i]))
				s->f[i] = strdup(v);
	}
}

static void complement(struct song *track, const struct song *file)
{
	for (int i = 0; i < N_FIELDS; i++)
		if (!track->f[i] && file->f[i])
			track->f[i] = strdup(file->f[i]);
	if (!track->added)
		track->added = file->added;
	if (!track->timed && !track->end_ms && file->timed && file->dur_ms > track->start_ms) {
		track->dur_ms = file->dur_ms - track->start_ms;
		track->timed = true;
	}
}

static void song_emit(struct reader *r, struct song *s)
{
	if (!s->timed && s->end_ms > s->start_ms)
		s->dur_ms = s->end_ms - s->start_ms;

	struct mpddb_song o = {
		.uri = s->uri,
		.title = s->f[F_TITLE],
		.artist = s->f[F_ARTIST],
		.album = s->f[F_ALBUM],
		.albumartist = s->f[F_ALBUMARTIST],
		.date = s->f[F_DATE],
		.genre = s->f[F_GENRE],
		.track = s->f[F_TRACK],
		.disc = s->f[F_DISC],
		.format = s->f[F_FORMAT],
		.dur_ms = s->dur_ms,
		.added = s->added,
	};

	r->cb(r->ctx, &o);
	r->n++;
}

static char *join(const char *dir, const char *name)
{
	size_t a = dir ? strlen(dir) : 0, b = strlen(name);
	char *p = malloc(a + b + 2);

	if (a) {
		memcpy(p, dir, a);
		p[a++] = '/';
	}
	memcpy(p + a, name, b + 1);
	return p;
}

static void defer(struct reader *r, struct song *s, char *target, int level)
{
	if (r->np == r->cap) {
		r->cap = r->cap ? r->cap * 2 : 32;
		r->v = realloc(r->v, r->cap * sizeof(*r->v));
	}
	r->v[r->np++] = (struct pending){ *s, target, level };
	memset(s, 0, sizeof(*s));
}

static void match(struct reader *r, const struct song *file, int level)
{
	for (int i = 0; i < r->np; i++)
		if (r->v[i].level == level && !strcmp(r->v[i].target, file->uri))
			complement(&r->v[i].s, file);
}

static void flush(struct reader *r, int level, bool emit)
{
	int k = 0;

	for (int i = 0; i < r->np; i++) {
		if (r->v[i].level != level) {
			r->v[k++] = r->v[i];
			continue;
		}
		if (emit)
			song_emit(r, &r->v[i].s);
		song_clear(&r->v[i].s);
		free(r->v[i].target);
	}
	r->np = k;
}

int mpddb_read(FILE *f, mpddb_cb cb, void *ctx)
{
	char *line = NULL, *dirs[MAX_DEPTH];
	bool playlist[MAX_DEPTH], next_playlist = false;
	const char *p;
	size_t cap = 0;
	ssize_t len;
	int depth = 0, lineno = 0;
	bool format = false, body = false, in_song = false, in_playlist = false;
	struct song s = { 0 };
	struct reader r = { cb, ctx, 0, NULL, 0, 0 };

	while ((len = getline(&line, &cap, f)) >= 0) {
		if (len && line[len - 1] == '\n')
			line[--len] = 0;
		if (!body) {
			if (!lineno++ && strcmp(line, "info_begin"))
				break;
			if (!strcmp(line, "format: 2"))
				format = true;
			else if (!strcmp(line, "info_end"))
				body = format;
			if (!body && !strcmp(line, "info_end"))
				break;
			continue;
		}
		if (in_song) {
			if (strcmp(line, "song_end")) {
				song_line(&s, line);
				continue;
			}
			if (depth >= 1 && playlist[depth - 1] && s.target && !strncmp(s.target, "../", 3)) {
				defer(&r, &s, join(depth >= 2 ? dirs[depth - 2] : NULL, s.target + 3), depth - 1);
			} else {
				match(&r, &s, depth);
				if (!s.hidden)
					song_emit(&r, &s);
			}
			song_clear(&s);
			in_song = false;
		} else if (in_playlist) {
			in_playlist = strcmp(line, "playlist_end");
		} else if ((p = after(line, "song_begin: "))) {
			s.uri = join(depth ? dirs[depth - 1] : NULL, p);
			in_song = true;
		} else if (after(line, "directory: ")) {
			next_playlist = false;
		} else if (!strcmp(line, "type: playlist")) {
			next_playlist = true;
		} else if ((p = after(line, "begin: "))) {
			if (depth == MAX_DEPTH)
				break;
			playlist[depth] = next_playlist;
			next_playlist = false;
			dirs[depth++] = strdup(p);
		} else if (after(line, "end: ")) {
			if (!depth)
				break;
			flush(&r, depth, true);
			free(dirs[--depth]);
		} else if (after(line, "playlist_begin: ")) {
			in_playlist = true;
		}
	}
	bool ok = body && !in_song && !in_playlist && !depth && feof(f);
	flush(&r, 0, ok);
	for (int i = 0; i < r.np; i++) {
		song_clear(&r.v[i].s);
		free(r.v[i].target);
	}
	free(r.v);
	song_clear(&s);
	while (depth)
		free(dirs[--depth]);
	free(line);
	return ok ? r.n : -1;
}

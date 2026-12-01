#include "mpdc.h"
#include "ui.h"

#include <disc/charset.h>
#include <disc/conn.h>
#include <disc/lyrics.h>
#include <disc/paths.h>
#include <disc/settings.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define CACHE 4

struct job {
	char *uri, *path, *title, *artist, *albumartist, *album, *track, *root;
	int id, force, prior;
	bool flush;
};

struct res {
	char *uri;
	unsigned ms;
	bool ok;
	struct lyr_found f;
	unsigned age;
};

static pthread_t thread;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static struct job *job, *done_job;
static struct res *done_res;
static char *mpd_sock;
static bool flush_pending;

static struct res cache[CACHE];
static unsigned age;
static const struct res *current;
static char current_uri[1024];
static bool pending;

static void job_free(struct job *j)
{
	if (!j)
		return;
	free(j->uri);
	free(j->path);
	free(j->title);
	free(j->artist);
	free(j->albumartist);
	free(j->album);
	free(j->track);
	free(j->root);
	free(j);
}

static bool cue_track_of(const char *uri, char **parent, int *n)
{
	const char *slash = strrchr(uri, '/');
	char *end;

	if (!slash || strncmp(slash + 1, "track", 5) || strlen(slash + 6) != 4)
		return false;
	*n = (int)strtol(slash + 6, &end, 10);
	if (*end || *n <= 0)
		return false;
	*parent = strndup(uri, slash - uri);
	return true;
}

static bool parse_range(const char *v, unsigned *start, unsigned *end)
{
	char *e;
	double a = strtod(v, &e), b = 0;

	if (*e != '-')
		return false;
	if (e[1])
		b = strtod(e + 1, NULL);
	*start = (unsigned)(a * 1000 + 0.5);
	*end = b > 0 ? (unsigned)(b * 1000 + 0.5) : 0;
	return true;
}

static struct mpd_connection *conn(struct mpd_connection **c)
{
	if (*c && mpd_connection_get_error(*c) != MPD_ERROR_SUCCESS && !mpd_connection_clear_error(*c)) {
		mpd_connection_free(*c);
		*c = NULL;
	}
	if (!*c) {
		*c = mpd_connection_new(mpd_sock, 0, 5000);
		if (*c && mpd_connection_get_error(*c) != MPD_ERROR_SUCCESS) {
			mpd_connection_free(*c);
			*c = NULL;
		}
	}
	return *c;
}

static void song_range(struct mpd_connection **cp, int id, unsigned *start, unsigned *end)
{
	struct mpd_connection *c = conn(cp);
	struct mpd_pair *p;
	char ids[16];

	if (!c || id < 0)
		return;
	snprintf(ids, sizeof(ids), "%d", id);
	if (!mpd_send_command(c, "playlistid", ids, NULL))
		return;
	while ((p = mpd_recv_pair(c))) {
		if (!strcmp(p->name, "Range"))
			parse_range(p->value, start, end);
		mpd_return_pair(c, p);
	}
	mpd_response_finish(c);
}

static char *sheet_entry(struct mpd_connection **cp, const char *sheet, int n, unsigned *start, unsigned *end)
{
	struct mpd_connection *c = conn(cp);
	struct mpd_pair *p;
	char *file = NULL;
	int idx = 0;

	if (!c || !mpd_send_command(c, "listplaylistinfo", sheet, NULL))
		return NULL;
	while ((p = mpd_recv_pair(c))) {
		if (!strcmp(p->name, "file"))
			idx++;
		else if (idx == n && !strcmp(p->name, "Range"))
			parse_range(p->value, start, end);
		if (idx == n && !strcmp(p->name, "file") && !file)
			file = strdup(p->value);
		mpd_return_pair(c, p);
	}
	mpd_response_finish(c);
	return file;
}

static void run(struct job *j, struct lyr_ctx *cx, struct mpd_connection **c, struct res *r)
{
	struct lyr_query q = { .title = j->title, .artist = j->artist, .albumartist = j->albumartist, .album = j->album,
			       .track = j->track, .root = j->root, .force = j->force, .prior = j->prior };
	char *parent = NULL, *real = NULL, buf[2048];
	struct stat st;
	int n;
	int64_t t0 = mono_ms();

	q.path = j->path;
	if (j->path && cue_track_of(j->uri, &parent, &n)) {
		snprintf(buf, sizeof(buf), "%s/%s", j->root, parent);
		q.image = true;
		q.cue_track = n;
		if (!stat(buf, &st) && S_ISREG(st.st_mode)) {
			char *f = sheet_entry(c, parent, n, &q.start_ms, &q.end_ms);
			if (f) {
				snprintf(buf, sizeof(buf), "%s/%s", j->root, f);
				free(f);
			}
		} else {
			song_range(c, j->id, &q.start_ms, &q.end_ms);
			if (strlen(buf) > 4 && !strcmp(buf + strlen(buf) - 4, ".cue"))
				buf[strlen(buf) - 4] = 0;
		}
		real = strdup(buf);
		q.path = real;
	}
	memset(r, 0, sizeof(*r));
	r->uri = strdup(j->uri);
	r->ok = q.path && lyrics_find(cx, &q, &r->f);
	r->ms = (unsigned)(mono_ms() - t0);
	fprintf(stderr, "discui: lyrics %s%s%s %s %d lines %lld ms: %s\n", r->ok ? r->f.src : "none",
		r->ok ? " " : "", r->ok ? r->f.cs : "", r->ok && r->f.l.synced ? "synced" : "", r->ok ? r->f.l.n : 0,
		(long long)(mono_ms() - t0), j->uri);
	free(parent);
	free(real);
}

static void *worker(void *arg)
{
	struct lyr_ctx *cx = lyr_ctx_new();
	struct mpd_connection *c = NULL;

	(void)arg;
	for (;;) {
		struct job *j;
		struct res *r = calloc(1, sizeof(*r));

		pthread_mutex_lock(&mu);
		while (!job)
			pthread_cond_wait(&cv, &mu);
		j = job;
		job = NULL;
		pthread_mutex_unlock(&mu);
		if (j->flush)
			lyr_ctx_flush(cx);
		run(j, cx, &c, r);
		pthread_mutex_lock(&mu);
		if (done_res) {
			lyrics_found_free(&done_res->f);
			free(done_res->uri);
			free(done_res);
		}
		job_free(done_job);
		done_res = r;
		done_job = j;
		pthread_mutex_unlock(&mu);
		loop_wake();
	}
	return NULL;
}

static void res_clear(struct res *r)
{
	if (r->ok)
		lyrics_found_free(&r->f);
	free(r->uri);
	memset(r, 0, sizeof(*r));
}

static void set_current(const struct res *r)
{
	current = r && r->ok ? r : NULL;
	pending = false;
	app_notify(EV_LYRICS);
}

void lyrics_poll(void)
{
	struct res *r;
	struct res *victim = NULL;

	pthread_mutex_lock(&mu);
	r = done_res;
	done_res = NULL;
	job_free(done_job);
	done_job = NULL;
	pthread_mutex_unlock(&mu);
	if (!r)
		return;
	for (int i = 0; i < CACHE; i++) {
		if (&cache[i] == current)
			continue;
		if (!victim || cache[i].age < victim->age)
			victim = &cache[i];
	}
	res_clear(victim);
	*victim = *r;
	victim->age = ++age;
	free(r);
	if (!strcmp(victim->uri, current_uri))
		set_current(victim);
}

static void post(const struct song *s, bool flush)
{
	struct job *j = calloc(1, sizeof(*j));
	char hint[800], *path = mpdc_path_for_uri(s->uri);
	const char *cs = set_get("lyrics.charset");

	snprintf(hint, sizeof(hint), "%s %s %s", s->title, s->artist, s->album);
	j->uri = strdup(s->uri);
	j->path = path;
	j->title = strdup(s->title);
	j->artist = strdup(s->artist);
	j->albumartist = strdup(s->albumartist);
	j->album = strdup(s->album);
	j->track = strdup(s->track);
	j->root = strdup(disc_music_root());
	j->id = s->id;
	j->force = cs && strcmp(cs, "auto") ? cs_by_name(cs) : CS_NONE;
	j->prior = cs_prior(hint);
	j->flush = flush;
	pthread_mutex_lock(&mu);
	if (job)
		j->flush |= job->flush;
	job_free(job);
	job = j;
	pthread_cond_signal(&cv);
	pthread_mutex_unlock(&mu);
}

void lyrics_request(const struct song *s)
{
	bool flush = flush_pending;

	if (!s->uri[0] || app.safe_mode || (strstr(s->uri, "://") && strncmp(s->uri, "file://", 7))) {
		current_uri[0] = 0;
		if (current || pending)
			set_current(NULL);
		return;
	}
	if (!flush && !strcmp(s->uri, current_uri) && (current || pending))
		return;
	snprintf(current_uri, sizeof(current_uri), "%s", s->uri);
	flush_pending = false;
	for (int i = 0; i < CACHE && !flush; i++)
		if (cache[i].uri && !strcmp(cache[i].uri, s->uri)) {
			cache[i].age = ++age;
			set_current(&cache[i]);
			return;
		}
	current = NULL;
	pending = true;
	app_notify(EV_LYRICS);
	post(s, flush);
}

void lyrics_invalidate(void)
{
	current = NULL;
	for (int i = 0; i < CACHE; i++)
		res_clear(&cache[i]);
	flush_pending = true;
	current_uri[0] = 0;
	pending = false;
	app_notify(EV_LYRICS);
	lyrics_request(&app.mpd.cur);
}

const struct lyr_found *lyrics_current(void)
{
	return current ? &current->f : NULL;
}

bool lyrics_pending(void)
{
	return pending;
}

int lyrics_lookup_ms(void)
{
	return current ? (int)current->ms : -1;
}

void lyrics_init(void)
{
	mpd_sock = strdup(MPD_SOCK);
	pthread_create(&thread, NULL, worker, NULL);
}

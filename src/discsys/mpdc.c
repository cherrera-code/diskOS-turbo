#include "discsys.h"

#include <disc/conn.h>
#include <disc/history.h>
#include <disc/paths.h>
#include <disc/radio.h>
#include <disc/settings.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <glib-unix.h>
#include <mpd/client.h>
#include <string.h>
#include <syslog.h>

#define TIMEOUT_MS 2000
#define CONNECT_MS 200
#define IDLE_MASK (MPD_IDLE_PLAYER | MPD_IDLE_MIXER | MPD_IDLE_OUTPUT | MPD_IDLE_OPTIONS | MPD_IDLE_QUEUE)
#define HIST_MIN_PLAY_MS 30000U
#define BOOKMARK_SAVE_S 15U

struct tracked_song {
	bool active;
	int id;
	char uri[512];
	char artist[256];
	char albumartist[256];
	char album[256];
	char title[256];
	char genre[128];
	char date[64];
	unsigned dur_ms;
	unsigned played_ms;
	unsigned last_elapsed_ms;
	gint64 play_since;
	gint64 sync_ts;
	bool had_next;
	bool recorded;
};

static struct mpd_connection *cmd, *idle;
static guint idle_src, retry_src, track_src, bm_src;
static struct tracked_song cur_song = { .id = -1 };

static int radio_append(struct mpd_connection *c, const struct radio_seed *seed, bool start_play, bool toast, char *err, size_t errlen);

static struct mpd_connection *connect_mpd(unsigned timeout_ms)
{
	struct mpd_connection *c = mpd_connection_new(MPD_SOCK, 0, timeout_ms);

	if (c && mpd_connection_get_error(c) == MPD_ERROR_SUCCESS) {
		mpd_connection_set_timeout(c, TIMEOUT_MS);
		return c;
	}
	if (c)
		mpd_connection_free(c);
	return NULL;
}

#define IDLE_PING_MS 20000

static gint64 cmd_used;

struct mpd_connection *mpdc(void)
{
	gint64 now = now_ms();

	if (!idle)
		return NULL;
	if (cmd && mpd_connection_get_error(cmd) == MPD_ERROR_SUCCESS && now - cmd_used > IDLE_PING_MS && !(mpd_send_command(cmd, "ping", NULL) && mpd_response_finish(cmd))) {
		mpd_connection_free(cmd);
		cmd = NULL;
	}
	cmd_used = now;
	if (cmd && mpd_connection_get_error(cmd) == MPD_ERROR_SUCCESS)
		return cmd;
	if (cmd && mpd_connection_clear_error(cmd))
		return cmd;
	if (cmd)
		mpd_connection_free(cmd);
	cmd = connect_mpd(TIMEOUT_MS);
	return cmd;
}

bool mpdc_connected(void)
{
	return idle != NULL;
}

bool mpdc_ok(void)
{
	return cmd && mpd_connection_get_error(cmd) == MPD_ERROR_SUCCESS;
}

void mpdc_report(const char *what)
{
	if (cmd && mpd_connection_get_error(cmd) != MPD_ERROR_SUCCESS)
		logmsg(LOG_WARNING, "mpd %s: %s", what, mpd_connection_get_error_message(cmd));
}

static void copy_tag(char *dst, size_t len, const struct mpd_song *s, enum mpd_tag_type tag)
{
	const char *v = mpd_song_get_tag(s, tag, 0);

	snprintf(dst, len, "%s", v ? v : "");
}

static unsigned track_threshold_ms(const struct tracked_song *t)
{
	if (t->dur_ms > 0) {
		unsigned half = (t->dur_ms + 1) / 2;
		return half < HIST_MIN_PLAY_MS ? half : HIST_MIN_PLAY_MS;
	}
	return HIST_MIN_PLAY_MS;
}

static void track_stop_timer(void)
{
	if (track_src) {
		g_source_remove(track_src);
		track_src = 0;
	}
}

static void bm_stop_timer(void)
{
	if (bm_src) {
		g_source_remove(bm_src);
		bm_src = 0;
	}
}

static unsigned bookmark_min_ms(void)
{
	int mins = set_get_int("play.bookmark_min");
	unsigned unit = 60000U;

	if (mins <= 0)
		return 0;
	if (sys.fake_hw) {
		const char *e = getenv("DISC_BOOKMARK_MIN_MS");
		if (e && atoi(e) > 0)
			unit = (unsigned)atoi(e);
	}
	return (unsigned)mins * unit;
}

static unsigned track_est_elapsed_ms(gint64 now)
{
	if (!cur_song.active)
		return 0;
	unsigned pos = cur_song.last_elapsed_ms;
	if (cur_song.play_since > 0 && cur_song.sync_ts > 0 && now > cur_song.sync_ts) {
		gint64 d = now - cur_song.sync_ts;
		if (d > 0)
			pos += (unsigned)d;
	}
	if (cur_song.dur_ms > 0 && pos > cur_song.dur_ms)
		pos = cur_song.dur_ms;
	return pos;
}

static void bookmark_save_cur(gint64 now, bool finished)
{
	unsigned min_ms = bookmark_min_ms();

	if (!cur_song.active || !cur_song.uri[0] || !min_ms || cur_song.dur_ms < min_ms)
		return;
	unsigned pos = finished ? cur_song.dur_ms : track_est_elapsed_ms(now);
	if (finished || (cur_song.dur_ms > 15000U && pos >= cur_song.dur_ms - 15000U)) {
		bookmark_clear(cur_song.uri);
	} else if (pos >= 10000U) {
		bookmark_set(cur_song.uri, pos, cur_song.dur_ms);
	}
}

static gboolean bm_tick(gpointer data)
{
	(void)data;
	if (!cur_song.active || sys.play != PS_PLAY) {
		bm_src = 0;
		return G_SOURCE_REMOVE;
	}
	struct mpd_connection *c = mpdc();
	struct mpd_status *s = c ? mpd_run_status(c) : NULL;
	gint64 now = now_ms();
	if (s) {
		if (mpd_status_get_song_id(s) == cur_song.id) {
			cur_song.last_elapsed_ms = mpd_status_get_elapsed_ms(s);
			cur_song.sync_ts = now;
		}
		mpd_status_free(s);
	}
	bookmark_save_cur(now, false);
	return G_SOURCE_CONTINUE;
}

static void bm_schedule(void)
{
	unsigned min_ms = bookmark_min_ms();

	if (!cur_song.active || sys.play != PS_PLAY || !min_ms || cur_song.dur_ms < min_ms || bm_src)
		return;
	bm_src = g_timeout_add_seconds(BOOKMARK_SAVE_S, bm_tick, NULL);
}

void mpdc_bookmark_flush(void)
{
	if (!cur_song.active)
		return;
	struct mpd_connection *c = mpdc();
	struct mpd_status *s = c ? mpd_run_status(c) : NULL;
	gint64 now = now_ms();
	if (s) {
		if (mpd_status_get_song_id(s) == cur_song.id) {
			cur_song.last_elapsed_ms = mpd_status_get_elapsed_ms(s);
			cur_song.sync_ts = now;
		}
		mpd_status_free(s);
	}
	bookmark_save_cur(now, false);
}

static void track_accrue(gint64 now)
{
	if (cur_song.active && cur_song.play_since > 0) {
		gint64 delta = now - cur_song.play_since;
		if (delta > 0)
			cur_song.played_ms += (unsigned)delta;
		cur_song.play_since = now;
	}
}

static void track_maybe_record(void)
{
	if (!cur_song.active || cur_song.recorded || !cur_song.uri[0])
		return;
	if (cur_song.played_ms < track_threshold_ms(&cur_song))
		return;
	struct hist_entry e = {
		.ts = 0,
		.uri = cur_song.uri,
		.artist = cur_song.artist,
		.album = cur_song.album,
		.title = cur_song.title,
		.genre = cur_song.genre,
		.date = cur_song.date,
		.ms_played = cur_song.played_ms,
	};
	cur_song.recorded = true;
	if (hist_record(&e) != 0)
		logmsg(LOG_WARNING, "history: failed to record %s", cur_song.uri);
}

static gboolean track_due(gpointer data)
{
	(void)data;
	track_src = 0;
	if (!cur_song.active || sys.play != PS_PLAY)
		return G_SOURCE_REMOVE;
	track_accrue(now_ms());
	track_maybe_record();
	if (!cur_song.recorded) {
		unsigned thr = track_threshold_ms(&cur_song);
		unsigned rem = thr > cur_song.played_ms ? thr - cur_song.played_ms : 1;
		track_src = g_timeout_add(rem, track_due, NULL);
	}
	return G_SOURCE_REMOVE;
}

static void track_schedule(void)
{
	if (!cur_song.active || cur_song.recorded || sys.play != PS_PLAY || track_src)
		return;
	unsigned thr = track_threshold_ms(&cur_song);
	unsigned rem = thr > cur_song.played_ms ? thr - cur_song.played_ms : 1;
	track_src = g_timeout_add(rem, track_due, NULL);
}

static void track_reset(void)
{
	track_stop_timer();
	bm_stop_timer();
	memset(&cur_song, 0, sizeof(cur_song));
	cur_song.id = -1;
}

static void track_load(struct mpd_connection *c, int song_id, unsigned elapsed_ms, unsigned total_ms, gint64 now)
{
	struct mpd_song *s = mpd_run_current_song(c);

	track_reset();
	if (!s) {
		mpdc_report("currentsong");
		return;
	}
	const char *uri = mpd_song_get_uri(s);
	if (!uri || !uri[0]) {
		mpd_song_free(s);
		return;
	}
	cur_song.active = true;
	cur_song.id = song_id;
	snprintf(cur_song.uri, sizeof(cur_song.uri), "%s", uri);
	copy_tag(cur_song.artist, sizeof(cur_song.artist), s, MPD_TAG_ARTIST);
	copy_tag(cur_song.albumartist, sizeof(cur_song.albumartist), s, MPD_TAG_ALBUM_ARTIST);
	if (!cur_song.artist[0])
		snprintf(cur_song.artist, sizeof(cur_song.artist), "%s", cur_song.albumartist);
	copy_tag(cur_song.album, sizeof(cur_song.album), s, MPD_TAG_ALBUM);
	copy_tag(cur_song.title, sizeof(cur_song.title), s, MPD_TAG_TITLE);
	copy_tag(cur_song.genre, sizeof(cur_song.genre), s, MPD_TAG_GENRE);
	copy_tag(cur_song.date, sizeof(cur_song.date), s, MPD_TAG_DATE);
	cur_song.dur_ms = mpd_song_get_duration_ms(s);
	if (!cur_song.dur_ms)
		cur_song.dur_ms = mpd_song_get_duration(s) * 1000U;
	if (!cur_song.dur_ms)
		cur_song.dur_ms = total_ms;
	cur_song.last_elapsed_ms = elapsed_ms;
	cur_song.sync_ts = now;
	mpd_song_free(s);

	unsigned min_ms = bookmark_min_ms(), saved_ms = 0;
	if (sys.play == PS_PLAY && min_ms && cur_song.dur_ms >= min_ms && elapsed_ms < 5000U &&
	    bookmark_get(cur_song.uri, &saved_ms) == 0 && saved_ms >= 10000U &&
	    cur_song.dur_ms > 15000U && saved_ms < cur_song.dur_ms - 15000U) {
		if (mpd_run_seek_current(c, (float)saved_ms / 1000.0f, false)) {
			char msg[48];
			unsigned sec = saved_ms / 1000U;
			if (sec >= 3600U)
				snprintf(msg, sizeof(msg), "Resumed at %u:%02u:%02u", sec / 3600U, (sec % 3600U) / 60U, sec % 60U);
			else
				snprintf(msg, sizeof(msg), "Resumed at %u:%02u", sec / 60U, sec % 60U);
			ev_toast(msg);
			cur_song.last_elapsed_ms = saved_ms;
			cur_song.sync_ts = now;
		} else {
			mpdc_report("bookmark seek");
		}
	}
}

static unsigned end_tol_ms(unsigned dur_ms)
{
	unsigned tol = dur_ms / 10U;

	if (tol < 500U)
		tol = 500U;
	if (tol > 2500U)
		tol = 2500U;
	return tol;
}

static void track_update(struct mpd_connection *c, enum play_state prev, int song_id, int next_song_id, unsigned qlen,
			 unsigned elapsed_ms, unsigned total_ms, bool repeat, bool single, bool err)
{
	gint64 now = now_ms();

	track_accrue(now);
	bool restarted = cur_song.active && cur_song.recorded && song_id == cur_song.id &&
			 cur_song.last_elapsed_ms > 5000 && elapsed_ms < 2000;
	if (sys.play == PS_STOP || song_id < 0) {
		unsigned est = track_est_elapsed_ms(now);
		unsigned tol = end_tol_ms(cur_song.dur_ms);
		bool natural_end = prev == PS_PLAY && sys.play == PS_STOP && !err && song_id < 0 &&
				   cur_song.active && !cur_song.had_next &&
				   (cur_song.dur_ms == 0 || est + tol >= cur_song.dur_ms);
		bool trigger_radio = natural_end && !repeat && !single && qlen > 0 && set_get_bool("play.autoplay_radio");
		struct tracked_song seed_copy = cur_song;

		track_maybe_record();
		bookmark_save_cur(now, natural_end);
		track_reset();
		if (trigger_radio) {
			struct radio_seed seed = {
				.uri = seed_copy.uri,
				.artist = seed_copy.artist,
				.albumartist = seed_copy.albumartist,
				.genre = seed_copy.genre,
				.date = seed_copy.date,
			};
			radio_append(c, &seed, true, false, NULL, 0);
		}
		return;
	}
	if (!cur_song.active || cur_song.id != song_id || restarted) {
		if (cur_song.active) {
			unsigned est = track_est_elapsed_ms(now);
			unsigned tol = end_tol_ms(cur_song.dur_ms);
			bool finished = !restarted && cur_song.dur_ms > 0 && est + tol >= cur_song.dur_ms;
			track_maybe_record();
			bookmark_save_cur(now, finished);
		}
		track_load(c, song_id, elapsed_ms, total_ms, now);
	} else {
		cur_song.last_elapsed_ms = elapsed_ms;
		cur_song.sync_ts = now;
		if (prev == PS_PLAY && sys.play == PS_PAUSE)
			bookmark_save_cur(now, false);
	}
	if (!cur_song.active)
		return;
	cur_song.had_next = next_song_id >= 0;
	if (sys.play == PS_PLAY) {
		if (!cur_song.play_since)
			cur_song.play_since = now;
		track_maybe_record();
		track_schedule();
		bm_schedule();
	} else {
		cur_song.play_since = 0;
		track_stop_timer();
		bm_stop_timer();
		track_maybe_record();
	}
}

static bool bt_track_of_mpd(struct mpd_connection *c)
{
	struct bt_track t = { 0 };
	struct mpd_song *s = mpd_run_current_song(c);
	const char *tag;

	if (s) {
		const char *uri, *slash;

		t.valid = true;
		if ((tag = mpd_song_get_tag(s, MPD_TAG_TITLE, 0)))
			snprintf(t.title, sizeof(t.title), "%s", tag);
		else if ((uri = mpd_song_get_uri(s), slash = strrchr(uri, '/')))
			snprintf(t.title, sizeof(t.title), "%s", slash + 1);
		else
			snprintf(t.title, sizeof(t.title), "%s", uri);
		if (!(tag = mpd_song_get_tag(s, MPD_TAG_ARTIST, 0)))
			tag = mpd_song_get_tag(s, MPD_TAG_ALBUM_ARTIST, 0);
		if (tag)
			snprintf(t.artist, sizeof(t.artist), "%s", tag);
		if ((tag = mpd_song_get_tag(s, MPD_TAG_ALBUM, 0)))
			snprintf(t.album, sizeof(t.album), "%s", tag);
		if ((tag = mpd_song_get_tag(s, MPD_TAG_TRACK, 0)))
			sscanf(tag, "%u/%u", &t.no, &t.total);
		t.dur_ms = mpd_song_get_duration_ms(s);
		mpd_song_free(s);
	} else if (mpd_connection_get_error(c) != MPD_ERROR_SUCCESS) {
		mpdc_report("current_song");
		return false;
	}
	bt_track(&t);
	return true;
}

void mpdc_refresh(bool player, bool mixer)
{
	struct mpd_connection *c = mpdc();
	struct mpd_status *s;
	enum play_state prev = sys.play;
	static int last_song = -2;

	if (!c || !(s = mpd_run_status(c))) {
		mpdc_report("status");
		return;
	}
	switch (mpd_status_get_state(s)) {
	case MPD_STATE_PLAY:
		sys.play = PS_PLAY;
		break;
	case MPD_STATE_PAUSE:
		sys.play = PS_PAUSE;
		break;
	case MPD_STATE_STOP:
		sys.play = PS_STOP;
		break;
	default:
		sys.play = PS_UNKNOWN;
	}
	int vol = mpd_status_get_volume(s);
	int song_id = mpd_status_get_song_id(s);
	int next_song_id = mpd_status_get_next_song_id(s);
	unsigned qlen = mpd_status_get_queue_length(s);
	unsigned elapsed_ms = mpd_status_get_elapsed_ms(s);
	unsigned total_ms = mpd_status_get_total_time(s) * 1000U;
	bool repeat = mpd_status_get_repeat(s);
	bool single = mpd_status_get_single(s);
	bool err = mpd_status_get_error(s) != NULL;
	mpd_status_free(s);
	track_update(c, prev, song_id, next_song_id, qlen, elapsed_ms, total_ms, repeat, single, err);
	/* React to the mixer only when a mixer event (or the connect sync)
	 * asked for it: a poll between an output loss and its event would
	 * otherwise announce the volume with the stale output. */
	if (mixer && vol >= 0 && vol != sys.volume && sys.outputs_enabled == 1)
		volume_on_mixer(vol);
	if (song_id != last_song && bt_track_of_mpd(c))
		last_song = song_id;
	if (prev != sys.play) {
		output_on_play(prev, err);
		power_on_play_state();
		bt_play_state();
	}
	if (player)
		bt_position((int)elapsed_ms);
}

void mpdc_apply_order(void)
{
	const char *o = set_get("play.order");
	struct mpd_connection *c = mpdc();
	bool autoplay = set_get_bool("play.autoplay_radio");
	bool repeat = (!strcmp(o, "seq") && !autoplay) || !strcmp(o, "random") || !strcmp(o, "single");
	bool random = !strcmp(o, "random");
	bool single = !strcmp(o, "single") || !strcmp(o, "once");

	if (!c)
		return;
	mpd_command_list_begin(c, false);
	mpd_send_repeat(c, repeat);
	mpd_send_random(c, random);
	mpd_send_single(c, single);
	mpd_send_consume(c, false);
	mpd_command_list_end(c);
	mpd_response_finish(c);
	mpdc_report("order");
}

void mpdc_apply_replaygain(void)
{
	struct mpd_connection *c = mpdc();
	enum mpd_replay_gain_mode m = set_get_bool("audio.direct") ? MPD_REPLAY_OFF
								  : mpd_parse_replay_gain_name(set_get("play.replaygain"));

	if (c && m != MPD_REPLAY_UNKNOWN && !mpd_run_replay_gain_mode(c, m))
		mpdc_report("replay_gain_mode");
}

void mpdc_apply_crossfade(void)
{
	struct mpd_connection *c = mpdc();
	int secs = set_get_bool("audio.direct") ? 0 : set_get_int("play.crossfade_s");

	if (secs < 0)
		secs = 0;
	if (c && !mpd_run_crossfade(c, (unsigned)secs))
		mpdc_report("crossfade");
}

int mpdc_toggle_favorite(const char *uri, char *resolved, size_t rlen, bool toast)
{
	char buf[512];
	const char *target = uri;
	struct kvbuf b;

	if (!target || !target[0]) {
		struct mpd_connection *c = mpdc();
		struct mpd_song *s = c ? mpd_run_current_song(c) : NULL;
		if (!s) {
			if (c)
				mpdc_report("currentsong");
			if (toast)
				ev_toast("No track playing");
			return -1;
		}
		const char *u = mpd_song_get_uri(s);
		snprintf(buf, sizeof(buf), "%s", u ? u : "");
		mpd_song_free(s);
		if (!buf[0]) {
			if (toast)
				ev_toast("No track playing");
			return -1;
		}
		target = buf;
	}
	int r = fav_toggle(target);
	if (r < 0) {
		logmsg(LOG_WARNING, "favorites: failed to toggle %s", target);
		if (toast)
			ev_toast("Couldn't update favorites");
		return -1;
	}
	if (resolved && rlen)
		snprintf(resolved, rlen, "%s", target);
	kv_init(&b);
	kv_raw(&b, "!fav");
	kv_int(&b, "fav", r);
	kv_str(&b, "uri", target);
	ev_kv(&b);
	if (toast)
		ev_toast(r ? "Added to favorites" : "Removed from favorites");
	return r;
}

static int collect_queue_uris(struct mpd_connection *c, char ***out)
{
	char **v = NULL;
	int n = 0, cap = 0;
	struct mpd_song *s;

	*out = NULL;
	if (!mpd_send_list_queue_meta(c)) {
		mpdc_report("playlistinfo");
		return -1;
	}
	while ((s = mpd_recv_song(c))) {
		const char *u = mpd_song_get_uri(s);
		if (u && u[0]) {
			if (n == cap) {
				int ncap = cap ? cap * 2 : 32;
				char **nv = realloc(v, (size_t)ncap * sizeof(*nv));
				if (!nv) {
					mpd_song_free(s);
					break;
				}
				v = nv;
				cap = ncap;
			}
			v[n] = strdup(u);
			if (v[n])
				n++;
		}
		mpd_song_free(s);
	}
	if (!mpd_response_finish(c))
		mpdc_report("playlistinfo");
	*out = v;
	return n;
}

static int radio_append(struct mpd_connection *c, const struct radio_seed *seed, bool start_play, bool toast, char *err, size_t errlen)
{
	char **excl = NULL;
	int n_excl = collect_queue_uris(c, &excl);
	if (n_excl < 0)
		n_excl = 0;

	struct radio_opts opts = {
		.limit = RADIO_DEFAULT_LIMIT,
		.anti_repeat_recent = RADIO_DEFAULT_RECENT,
		.exclude_uris = (const char *const *)excl,
		.n_exclude = n_excl,
	};
	struct radio_list picks = { 0 };
	int r = radio_pick(NULL, seed, &opts, &picks);
	if (r == 0) {
		opts.anti_repeat_recent = 0;
		r = radio_pick(NULL, seed, &opts, &picks);
	}
	for (int i = 0; i < n_excl; i++)
		free(excl[i]);
	free(excl);

	if (r < 0) {
		if (err && errlen)
			snprintf(err, errlen, "music database not ready");
		if (toast)
			ev_toast("Music database not ready");
		return -1;
	}
	if (picks.n <= 0) {
		radio_list_free(&picks);
		if (err && errlen)
			snprintf(err, errlen, "no radio tracks available");
		if (toast)
			ev_toast("No radio tracks available");
		return 0;
	}

	mpd_command_list_begin(c, false);
	for (int i = 0; i < picks.n; i++)
		mpd_send_add(c, picks.v[i]);
	mpd_command_list_end(c);
	if (!mpd_response_finish(c)) {
		mpdc_report("radio add");
		radio_list_free(&picks);
		if (err && errlen)
			snprintf(err, errlen, "failed to queue radio tracks");
		if (toast)
			ev_toast("Radio failed");
		return -1;
	}
	int added = picks.n;
	radio_list_free(&picks);
	if (start_play || sys.play == PS_STOP) {
		if (!mpd_run_play_pos(c, (unsigned)n_excl))
			mpdc_report("radio play");
	}
	if (toast) {
		char msg[48];
		snprintf(msg, sizeof(msg), "Radio: added %d track%s", added, added == 1 ? "" : "s");
		ev_toast(msg);
	}
	return added;
}

int mpdc_start_radio(const char *seed_uri, bool toast, char *err, size_t errlen)
{
	struct mpd_connection *c = mpdc();
	char uri[512] = "", artist[256] = "", albumartist[256] = "", genre[128] = "", date[64] = "";

	if (!c) {
		if (err && errlen)
			snprintf(err, errlen, "music service not connected");
		if (toast)
			ev_toast("Music service not connected");
		return -1;
	}
	struct mpd_song *s = NULL;
	if (seed_uri && seed_uri[0]) {
		snprintf(uri, sizeof(uri), "%s", seed_uri);
		if (mpd_send_list_meta(c, seed_uri)) {
			s = mpd_recv_song(c);
			mpd_response_finish(c);
		} else {
			mpd_connection_clear_error(c);
		}
	} else {
		s = mpd_run_current_song(c);
		if (!s)
			mpd_connection_clear_error(c);
	}
	if (s) {
		const char *u = mpd_song_get_uri(s);
		if (u && u[0])
			snprintf(uri, sizeof(uri), "%s", u);
		copy_tag(artist, sizeof(artist), s, MPD_TAG_ARTIST);
		copy_tag(albumartist, sizeof(albumartist), s, MPD_TAG_ALBUM_ARTIST);
		copy_tag(genre, sizeof(genre), s, MPD_TAG_GENRE);
		copy_tag(date, sizeof(date), s, MPD_TAG_DATE);
		mpd_song_free(s);
	} else if (!uri[0] && cur_song.active && cur_song.uri[0]) {
		snprintf(uri, sizeof(uri), "%s", cur_song.uri);
		snprintf(artist, sizeof(artist), "%s", cur_song.artist);
		snprintf(albumartist, sizeof(albumartist), "%s", cur_song.albumartist);
		snprintf(genre, sizeof(genre), "%s", cur_song.genre);
		snprintf(date, sizeof(date), "%s", cur_song.date);
	}
	struct radio_seed seed = {
		.uri = uri[0] ? uri : NULL,
		.artist = artist[0] ? artist : NULL,
		.albumartist = albumartist[0] ? albumartist : NULL,
		.genre = genre[0] ? genre : NULL,
		.date = date[0] ? date : NULL,
	};
	return radio_append(c, &seed, sys.play == PS_STOP, toast, err, errlen);
}

static void schedule_retry(void);

static void resume_policy(void)
{
	const char *flag = disc_run_path("discsys.resumed"), *mode = set_get("play.resume");
	struct mpd_connection *c = mpdc();
	FILE *f;

	if (!c || !access(flag, F_OK))
		return;
	if ((f = fopen(flag, "w")))
		fclose(f);
	if (!strcmp(mode, "off"))
		mpd_run_stop(c);
	else if (!strcmp(mode, "song"))
		mpd_run_seek_current(c, 0, false);
	mpdc_report("resume");
}

static void idle_close(void)
{
	if (idle_src)
		g_source_remove(idle_src);
	idle_src = 0;
	if (idle)
		mpd_connection_free(idle);
	idle = NULL;
}

static gboolean on_idle(gint fd, GIOCondition cond, gpointer data)
{
	enum mpd_idle ev;

	(void)fd;
	(void)data;
	if (cond & (G_IO_HUP | G_IO_ERR))
		goto lost;
	ev = mpd_recv_idle(idle, false);
	if (!ev && mpd_connection_get_error(idle) != MPD_ERROR_SUCCESS)
		goto lost;
	if (ev & MPD_IDLE_OUTPUT) {
		volume_output_changed();
		output_update();
	}
	if (ev & (MPD_IDLE_PLAYER | MPD_IDLE_MIXER | MPD_IDLE_OPTIONS | MPD_IDLE_QUEUE))
		mpdc_refresh((ev & MPD_IDLE_PLAYER) != 0, (ev & MPD_IDLE_MIXER) != 0);
	if (!mpd_send_idle_mask(idle, IDLE_MASK))
		goto lost;
	return G_SOURCE_CONTINUE;
lost:
	logmsg(LOG_WARNING, "mpd idle connection lost");
	track_accrue(now_ms());
	track_maybe_record();
	bookmark_save_cur(now_ms(), false);
	track_reset();
	idle_src = 0;
	idle_close();
	if (cmd)
		mpd_connection_free(cmd);
	cmd = NULL;
	schedule_retry();
	return G_SOURCE_REMOVE;
}

static gboolean try_connect(gpointer data)
{
	(void)data;
	retry_src = 0;
	idle = connect_mpd(CONNECT_MS);
	if (!idle || !mpdc() || !mpd_send_idle_mask(idle, IDLE_MASK)) {
		idle_close();
		schedule_retry();
		return G_SOURCE_REMOVE;
	}
	idle_src = g_unix_fd_add(mpd_connection_get_fd(idle), G_IO_IN | G_IO_HUP | G_IO_ERR, on_idle, NULL);
	logmsg(LOG_INFO, "mpd connected");
	resume_policy();
	mpdc_apply_crossfade();
	if (set_get_bool("play.autoplay_radio"))
		mpdc_apply_order();
	library_on_mpd();
	volume_output_changed();
	volume_on_mpd_connect();
	mpdc_refresh(true, true);
	output_update();
	return G_SOURCE_REMOVE;
}

static void schedule_retry(void)
{
	if (!retry_src)
		retry_src = g_timeout_add(1000, try_connect, NULL);
}


void mpdc_init(void)
{
	try_connect(NULL);
}

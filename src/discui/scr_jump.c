#include "mpdc.h"
#include "ui.h"

#include <disc/history.h>
#include <disc/kv.h>
#include <disc/settings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FEED_MAX 15
#define RECENT_ADDED_POOL 200

enum jkind { JK_HEADER, JK_MIX_FAV, JK_MIX_HEAVY, JK_MIX_ADDED, JK_MIX_PL, JK_RECENT, JK_HEAVY, JK_FAV, JK_ADDED };

struct jrow {
	enum jkind k;
	int i;
};

struct jump {
	lv_obj_t *scr, *list;
	struct hist_list recent;
	struct hist_rank_list heavy;
	struct fav_list favs;
	struct items added;
	char **mix_pls;
	int n_mix_pls;
	struct jrow *rows;
	int n_rows, cap_rows;
	int hold_fav;
};

static const char *const headers[] = { "Quick Mixes", "Recently Played", "Heavy Rotation", "Favorites", "Recently Added" };
static const char *const known_mixes[] = { "Daily Mix", "Heavy Rotation", "Forgotten Gems", "Favorites" };

static const char *uri_basename(const char *uri)
{
	const char *slash = uri ? strrchr(uri, '/') : NULL;
	return slash ? slash + 1 : uri ? uri : "";
}

static void add_row(struct jump *j, enum jkind k, int i)
{
	if (j->n_rows == j->cap_rows) {
		int ncap = j->cap_rows ? j->cap_rows * 2 : 64;
		struct jrow *nr = realloc(j->rows, (size_t)ncap * sizeof(*nr));
		if (!nr)
			return;
		j->rows = nr;
		j->cap_rows = ncap;
	}
	j->rows[j->n_rows++] = (struct jrow){ k, i };
}

static void clear_data(struct jump *j)
{
	hist_list_free(&j->recent);
	hist_rank_list_free(&j->heavy);
	fav_list_free(&j->favs);
	items_free(&j->added);
	for (int i = 0; i < j->n_mix_pls; i++)
		free(j->mix_pls[i]);
	free(j->mix_pls);
	j->mix_pls = NULL;
	j->n_mix_pls = 0;
	j->n_rows = 0;
}

static void load_mix_playlists(struct jump *j)
{
	char **all = NULL;
	int n = mpdc_playlists(&all);

	if (n <= 0)
		return;
	for (int i = 0; i < n; i++) {
		bool match = false;
		for (size_t m = 0; m < sizeof(known_mixes) / sizeof(known_mixes[0]); m++)
			if (!strcmp(all[i], known_mixes[m])) {
				match = true;
				break;
			}
		if (match) {
			char **nv = realloc(j->mix_pls, (size_t)(j->n_mix_pls + 1) * sizeof(*nv));
			if (nv) {
				j->mix_pls = nv;
				j->mix_pls[j->n_mix_pls++] = strdup(all[i]);
			}
		}
		free(all[i]);
	}
	free(all);
}

static void reload(struct jump *j)
{
	bool has_mix;

	clear_data(j);
	hist_recent(&j->recent, FEED_MAX);
	hist_heavy_rotation(&j->heavy, FEED_MAX);
	fav_list(&j->favs);
	if (app.mpd.connected) {
		mpdc_recent_songs(RECENT_ADDED_POOL, &j->added);
		load_mix_playlists(j);
	}

	has_mix = j->favs.n > 0 || j->heavy.n > 0 || j->added.n > 0 || j->n_mix_pls > 0;
	if (has_mix) {
		add_row(j, JK_HEADER, 0);
		if (j->favs.n > 0)
			add_row(j, JK_MIX_FAV, 0);
		if (j->heavy.n > 0)
			add_row(j, JK_MIX_HEAVY, 0);
		if (j->added.n > 0)
			add_row(j, JK_MIX_ADDED, 0);
		for (int i = 0; i < j->n_mix_pls; i++)
			add_row(j, JK_MIX_PL, i);
	}
	if (j->recent.n > 0) {
		add_row(j, JK_HEADER, 1);
		for (int i = 0; i < j->recent.n; i++)
			add_row(j, JK_RECENT, i);
	}
	if (j->heavy.n > 0) {
		add_row(j, JK_HEADER, 2);
		for (int i = 0; i < j->heavy.n; i++)
			add_row(j, JK_HEAVY, i);
	}
	if (j->favs.n > 0) {
		add_row(j, JK_HEADER, 3);
		for (int i = j->favs.n - 1; i >= 0; i--)
			add_row(j, JK_FAV, i);
	}
	if (j->added.n > 0) {
		int lim = j->added.n < FEED_MAX ? j->added.n : FEED_MAX;
		add_row(j, JK_HEADER, 4);
		for (int i = 0; i < lim; i++)
			add_row(j, JK_ADDED, i);
	}
	vlist_reload(j->list);
}

static int count(void *ctx)
{
	return ((struct jump *)ctx)->n_rows;
}

static void meta_for_uri(const struct jump *j, const char *uri, const char **title, const char **sub)
{
	for (int i = 0; i < j->recent.n; i++)
		if (!strcmp(j->recent.v[i].uri, uri)) {
			*title = j->recent.v[i].title[0] ? j->recent.v[i].title : uri_basename(uri);
			*sub = j->recent.v[i].artist;
			return;
		}
	for (int i = 0; i < j->added.n; i++)
		if (!strcmp(j->added.v[i].uri, uri)) {
			*title = j->added.v[i].title && j->added.v[i].title[0] ? j->added.v[i].title : uri_basename(uri);
			*sub = j->added.v[i].artist;
			return;
		}
	*title = uri_basename(uri);
	*sub = "";
}

static void row(void *ctx, int idx, struct vrow *r)
{
	struct jump *j = ctx;
	struct jrow *w = &j->rows[idx];
	char buf[256];

	switch (w->k) {
	case JK_HEADER:
		r->header = true;
		snprintf(r->text, sizeof(r->text), "%s", headers[w->i]);
		break;
	case JK_MIX_FAV:
		r->icon = LV_SYMBOL_SHUFFLE;
		snprintf(r->text, sizeof(r->text), "Favorites Mix");
		snprintf(r->right, sizeof(r->right), "%d song%s", j->favs.n, j->favs.n == 1 ? "" : "s");
		break;
	case JK_MIX_HEAVY:
		r->icon = LV_SYMBOL_SHUFFLE;
		snprintf(r->text, sizeof(r->text), "Heavy Rotation Mix");
		snprintf(r->right, sizeof(r->right), "%d song%s", j->heavy.n, j->heavy.n == 1 ? "" : "s");
		break;
	case JK_MIX_ADDED:
		r->icon = LV_SYMBOL_SHUFFLE;
		snprintf(r->text, sizeof(r->text), "Recently Added Mix");
		snprintf(r->right, sizeof(r->right), "%d song%s", j->added.n, j->added.n == 1 ? "" : "s");
		break;
	case JK_MIX_PL:
		r->icon = LV_SYMBOL_LIST;
		snprintf(r->text, sizeof(r->text), "%s", j->mix_pls[w->i]);
		snprintf(r->sub, sizeof(r->sub), "Saved mix");
		break;
	case JK_RECENT: {
		const struct hist_entry *e = &j->recent.v[w->i];
		snprintf(r->text, sizeof(r->text), "%s", e->title[0] ? e->title : uri_basename(e->uri));
		if (e->artist[0] && e->album[0])
			snprintf(r->sub, sizeof(r->sub), "%s · %s", e->artist, e->album);
		else
			snprintf(r->sub, sizeof(r->sub), "%s", e->artist[0] ? e->artist : e->album);
		r->active = !strcmp(e->uri, app.mpd.cur.uri);
		break;
	}
	case JK_HEAVY: {
		const struct hist_rank *rk = &j->heavy.v[w->i];
		snprintf(r->text, sizeof(r->text), "%s", rk->title[0] ? rk->title : uri_basename(rk->uri));
		snprintf(r->sub, sizeof(r->sub), "%s", rk->artist);
		snprintf(r->right, sizeof(r->right), "%d×", rk->plays);
		r->active = !strcmp(rk->uri, app.mpd.cur.uri);
		break;
	}
	case JK_FAV: {
		const char *uri = j->favs.v[w->i], *title, *sub;
		meta_for_uri(j, uri, &title, &sub);
		r->icon = LV_SYMBOL_AUDIO;
		snprintf(r->text, sizeof(r->text), "%s", title);
		snprintf(r->sub, sizeof(r->sub), "%s", sub);
		r->active = !strcmp(uri, app.mpd.cur.uri);
		break;
	}
	case JK_ADDED: {
		const struct item *it = &j->added.v[w->i];
		snprintf(r->text, sizeof(r->text), "%s", song_label(it, buf, sizeof(buf)));
		if (it->artist[0] && it->album[0])
			snprintf(r->sub, sizeof(r->sub), "%s · %s", it->artist, it->album);
		else
			snprintf(r->sub, sizeof(r->sub), "%s", it->artist[0] ? it->artist : it->album);
		if (it->dur_ms)
			fmt_time(r->right, sizeof(r->right), it->dur_ms);
		r->active = !strcmp(it->uri, app.mpd.cur.uri);
		break;
	}
	}
}

static void play_list(char *const *uris, int n, int start, bool shuffle, const char *origin)
{
	if (!n) {
		ui_toast("No music here");
		return;
	}
	mpdc_set_order(shuffle ? "random" : set_get("play.order"));
	if (mpdc_play_uris(uris, n, shuffle ? -1 : start, origin) == 0)
		nav_push(&scr_np, NULL);
	else
		ui_toast("Could not start playback");
}

static void play_favs(const struct jump *j, int start_rev, bool shuffle)
{
	char **uris = calloc((size_t)(j->favs.n ? j->favs.n : 1), sizeof(char *));

	for (int i = 0; i < j->favs.n; i++)
		uris[i] = j->favs.v[j->favs.n - 1 - i];
	play_list(uris, j->favs.n, start_rev, shuffle, "jump:Favorites");
	free(uris);
}

static void click(void *ctx, int idx)
{
	struct jump *j = ctx;
	struct jrow *w = &j->rows[idx];
	char **uris;

	switch (w->k) {
	case JK_HEADER:
		break;
	case JK_MIX_FAV:
		play_favs(j, 0, true);
		break;
	case JK_MIX_HEAVY:
		uris = calloc((size_t)(j->heavy.n ? j->heavy.n : 1), sizeof(char *));
		for (int i = 0; i < j->heavy.n; i++)
			uris[i] = j->heavy.v[i].uri;
		play_list(uris, j->heavy.n, 0, true, "jump:Heavy Rotation");
		free(uris);
		break;
	case JK_MIX_ADDED:
		uris = calloc((size_t)(j->added.n ? j->added.n : 1), sizeof(char *));
		for (int i = 0; i < j->added.n; i++)
			uris[i] = j->added.v[i].uri;
		play_list(uris, j->added.n, 0, true, "jump:Recently Added");
		free(uris);
		break;
	case JK_MIX_PL:
		if (mpdc_playlist_play(j->mix_pls[w->i], 0))
			nav_push(&scr_np, NULL);
		else
			ui_toast("Could not start playlist");
		break;
	case JK_RECENT:
		if (np_continue(!strcmp(j->recent.v[w->i].uri, app.mpd.cur.uri)))
			break;
		uris = calloc((size_t)(j->recent.n ? j->recent.n : 1), sizeof(char *));
		for (int i = 0; i < j->recent.n; i++)
			uris[i] = j->recent.v[i].uri;
		play_list(uris, j->recent.n, w->i, false, "jump:Recently Played");
		free(uris);
		break;
	case JK_HEAVY:
		if (np_continue(!strcmp(j->heavy.v[w->i].uri, app.mpd.cur.uri)))
			break;
		uris = calloc((size_t)(j->heavy.n ? j->heavy.n : 1), sizeof(char *));
		for (int i = 0; i < j->heavy.n; i++)
			uris[i] = j->heavy.v[i].uri;
		play_list(uris, j->heavy.n, w->i, false, "jump:Heavy Rotation");
		free(uris);
		break;
	case JK_FAV:
		if (np_continue(!strcmp(j->favs.v[w->i], app.mpd.cur.uri)))
			break;
		play_favs(j, j->favs.n - 1 - w->i, false);
		break;
	case JK_ADDED: {
		int lim = j->added.n < FEED_MAX ? j->added.n : FEED_MAX;
		if (np_continue(!strcmp(j->added.v[w->i].uri, app.mpd.cur.uri)))
			break;
		uris = calloc((size_t)(lim ? lim : 1), sizeof(char *));
		for (int i = 0; i < lim; i++)
			uris[i] = j->added.v[i].uri;
		play_list(uris, lim, w->i, false, "jump:Recently Added");
		free(uris);
		break;
	}
	}
}

static void fav_menu_picked(int choice, void *ctx)
{
	struct jump *j = ctx;

	if (j->hold_fav < 0 || j->hold_fav >= j->favs.n)
		return;
	if (choice == 0) {
		play_favs(j, j->favs.n - 1 - j->hold_fav, false);
	} else if (choice == 1) {
		play_favs(j, 0, true);
	} else if (choice == 2) {
		struct kvbuf b;
		kv_init(&b);
		kv_raw(&b, "favorite");
		kv_str(&b, "uri", j->favs.v[j->hold_fav]);
		sysc_send_line(b.s);
		kv_free(&b);
	}
}

static void hold(void *ctx, int idx)
{
	static const char *const items[] = { "Play", "Shuffle favorites", "Remove favorite" };
	struct jump *j = ctx;
	struct jrow *w = &j->rows[idx];
	const char *title, *sub;

	if (w->k != JK_FAV)
		return;
	j->hold_fav = w->i;
	meta_for_uri(j, j->favs.v[w->i], &title, &sub);
	ui_menu(title, items, 3, fav_menu_picked, j);
}

static const struct vlist_ops ops = { .count = count, .row = row, .click = click, .hold = hold };

static void on_event(uint32_t evs, void *ctx)
{
	struct jump *j = ctx;

	if (evs & (EV_FAV | EV_DB | EV_PLAYLISTS))
		reload(j);
	else
		vlist_refresh(j->list);
}

static void on_delete(lv_event_t *e)
{
	struct jump *j = lv_event_get_user_data(e);

	clear_data(j);
	free(j->rows);
	free(j);
}

static lv_obj_t *create(void *arg)
{
	struct jump *j = calloc(1, sizeof(*j));

	(void)arg;
	j->scr = ui_screen("Jump Back In", NULL);
	lv_obj_set_user_data(j->scr, j);
	j->list = vlist_create(j->scr, &ops, j);
	lv_obj_set_size(j->list, SCR_W, SCR_H - CONTENT_Y);
	lv_obj_set_pos(j->list, 0, CONTENT_Y);
	vlist_set_empty(j->list, "Play some music to build your feed");
	reload(j);
	app_listen(j->scr, EV_FAV | EV_SONG | EV_DB | EV_PLAYLISTS | EV_COVER, on_event, j);
	lv_obj_add_event_cb(j->scr, on_delete, LV_EVENT_DELETE, j);
	return j->scr;
}

static void shown(lv_obj_t *scr)
{
	reload(lv_obj_get_user_data(scr));
}

const struct screen_ops scr_jump = { .name = "jump", .create = create, .shown = shown };

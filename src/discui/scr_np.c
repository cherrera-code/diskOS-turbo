#include "mpdc.h"
#include "ui.h"

#include <disc/history.h>
#include <disc/lyrics.h>
#include <disc/settings.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING 350
#define COVER 196
#define VINYL 196
#define LABEL 94
#define HUD_HIDE_MS 4000
#define SRC 360
#define SCRUB_MS_PER_TURN 60000
#define NP_SWIPE_PX 55
#define GLINT_FPS 12

struct np {
	lv_obj_t *scr, *ring, *time, *fmt, *box, *img, *disc, *spindle, *sheen, *tonearm, *glint;
	lv_obj_t *title, *artist, *play_lbl, *seek_lbl, *ctl[3];
	lv_obj_t *fav_btn, *fav_lbl, *hud;
	lv_timer_t *anim, *hud_timer;
	int angle, glint_angle, mode, theme, spin_mode;
	bool scrub, pressed, press_active, swiped;
	int press_x, press_y;
	unsigned scrub_start, scrub_target;
	float scrub_last, scrub_acc;
};

enum { CM_NONE, CM_STATIC, CM_ROTATING, CM_VINYL, CM_CD };
enum { TH_HOLO, TH_VINYL, TH_BRAUN };
enum { SM_SMOOTH, SM_GLINT, SM_STATIC };

static int effective_mode(const struct np *n)
{
	return (n->theme == TH_VINYL && n->mode != CM_NONE) ? CM_VINYL : n->mode;
}

static unsigned total_ms(void)
{
	return app.mpd.total_ms ? app.mpd.total_ms : app.mpd.cur.duration_ms;
}

static void update_time(struct np *n)
{
	char a[16], b[16];
	unsigned e = mpd_elapsed_now(), t = total_ms();

	if (n->scrub)
		return;
	if (app.mpd.state == PS_STOP || app.mpd.state == PS_UNKNOWN) {
		lv_label_set_text(n->time, "");
		lv_arc_set_value(n->ring, 0);
		return;
	}
	lv_label_set_text_fmt(n->time, "%s / %s", fmt_time(a, sizeof(a), e), t ? fmt_time(b, sizeof(b), t) : "--:--");
	lv_arc_set_value(n->ring, t ? (int)((uint64_t)e * 1000 / t) : 0);
}

static void update_format(struct np *n)
{
	const char *uri = app.mpd.cur.uri, *dot = strrchr(uri, '.');
	char ext[8] = "";

	if (dot && strlen(dot) < sizeof(ext))
		for (int i = 0; dot[i + 1]; i++)
			ext[i] = (char)(dot[i + 1] >= 'a' && dot[i + 1] <= 'z' ? dot[i + 1] - 32 : dot[i + 1]), ext[i + 1] = 0;
	if (!app.mpd.rate) {
		lv_label_set_text(n->fmt, ext);
		return;
	}
	lv_label_set_text_fmt(n->fmt, "%s  %u.%u kHz / %u bit  %s", ext, app.mpd.rate / 1000, app.mpd.rate % 1000 / 100,
			      app.mpd.bits, ui_out_symbol());
}

static bool animate(struct np *n)
{
	char key[48];
	int eff = effective_mode(n);

	snprintf(key, sizeof(key), "power.%s.anim", app.sys.profile[0] ? app.sys.profile : "balanced");
	if (n->spin_mode == SM_STATIC || n->scrub || n->pressed || app.sys.locked)
		return false;
	if (eff != CM_ROTATING && eff != CM_VINYL && eff != CM_CD)
		return false;
	return app.mpd.state == PS_PLAY && app.sys.screen_on && lv_screen_active() == n->scr && !ui_modal_active() && set_get_bool(key);
}

static void anim_cb(lv_timer_t *t)
{
	struct np *n = lv_timer_get_user_data(t);
	int eff = effective_mode(n);

	if (!animate(n))
		return;
	if (n->spin_mode == SM_GLINT) {
		n->glint_angle = (n->glint_angle + 8) % 360;
		lv_arc_set_rotation(n->glint, n->glint_angle);
		return;
	}
	int fps = set_get_int("ui.anim_fps");
	int hz = fps > 0 ? fps : 10;
	int per_s = eff == CM_VINYL ? 2000 : eff == CM_CD ? 600 : 300;
	int step = per_s / hz;

	if (step < 1)
		step = 1;
	n->angle = (n->angle + step) % 3600;
	lv_image_set_rotation(n->img, n->angle);
}

static void update_glint_vis(struct np *n)
{
	int eff = effective_mode(n);
	bool show = n->spin_mode == SM_GLINT && eff != CM_NONE;

	if (n->glint)
		lv_obj_set_hidden(n->glint, !show);
}

static void update_anim(struct np *n)
{
	int fps = set_get_int("ui.anim_fps");
	int hz = n->spin_mode == SM_GLINT ? GLINT_FPS : (fps > 0 ? fps : 10);
	uint32_t period = (uint32_t)(1000 / hz);
	bool spin = animate(n);

	if (period < 1)
		period = 1;
	if (n->img)
		lv_image_set_antialias(n->img, !(spin && n->spin_mode == SM_SMOOTH));
	if (n->spin_mode != SM_SMOOTH && n->img && !n->scrub) {
		n->angle = 0;
		lv_image_set_rotation(n->img, 0);
	}
	update_glint_vis(n);
	if (spin) {
		if (!n->anim)
			n->anim = lv_timer_create(anim_cb, period, n);
		else
			lv_timer_set_period(n->anim, period);
	} else if (n->anim) {
		lv_timer_delete(n->anim);
		n->anim = NULL;
	}
}

static void update_cover(struct np *n)
{
	const lv_image_dsc_t *c;
	int eff = effective_mode(n);
	int size = eff == CM_VINYL ? LABEL : COVER;

	if (eff == CM_NONE)
		return;
	if (eff == CM_STATIC) {
		c = cover_current();
		if (!c)
			c = cover_placeholder();
	} else if (eff == CM_VINYL) {
		c = cover_thumb();
		if (!c)
			c = vinyl_label();
	} else {
		c = cover_thumb();
		if (!c)
			c = cover_placeholder_thumb();
	}
	lv_image_set_src(n->img, c);
	lv_image_set_pivot(n->img, c->header.w / 2, c->header.h / 2);
	lv_image_set_scale(n->img, 256 * size / (c->header.w ? c->header.w : SRC));
	lv_obj_center(n->img);
}

static void update_fav(struct np *n)
{
	bool has = app.mpd.cur.uri[0] != 0;
	bool fav = has && fav_has(app.mpd.cur.uri);
	lv_color_t accent = n->theme == TH_BRAUN ? lv_color_hex(0xE85D04)
			    : n->theme == TH_VINYL ? lv_color_hex(0xE09F3E)
						   : app.accent;

	lv_label_set_text(n->fav_lbl, fav ? "♥" : "♡");
	lv_obj_set_style_text_color(n->fav_lbl, fav ? accent : has ? lv_color_hex(0x9a9a9a) : lv_color_hex(0x404040), 0);
}

static void update_accent(struct np *n)
{
	lv_color_t ind = n->theme == TH_BRAUN ? lv_color_hex(0xE85D04)
			 : n->theme == TH_VINYL ? lv_color_hex(0xE09F3E)
						: app.accent;

	lv_obj_set_style_arc_color(n->ring, ind, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(n->ring, ind, LV_PART_KNOB);
	for (int i = 0; i < 3; i++)
		lv_obj_set_style_bg_color(n->ctl[i], ind, 0);
	update_fav(n);
}

static void update_tonearm(struct np *n)
{
	bool show = n->theme == TH_VINYL && n->mode != CM_NONE && set_get_bool("ui.vinyl_tonearm");

	lv_obj_set_hidden(n->tonearm, !show);
	if (show)
		lv_image_set_rotation(n->tonearm, app.mpd.state == PS_PLAY ? 0 : -180);
}

static void apply_theme(struct np *n)
{
	lv_color_t bg = n->theme == TH_BRAUN ? lv_color_hex(0xEAE6DC)
			: n->theme == TH_VINYL ? lv_color_hex(0x12100E)
					       : lv_color_hex(0x111216);
	lv_color_t title_c = n->theme == TH_BRAUN ? lv_color_hex(0x16171A)
			     : n->theme == TH_VINYL ? lv_color_hex(0xF4EDE1)
						    : lv_color_white();
	lv_color_t sub_c = n->theme == TH_BRAUN ? lv_color_hex(0x42454A)
			   : n->theme == TH_VINYL ? lv_color_hex(0xB8AA96)
						  : lv_color_hex(0xB0B0B0);
	lv_color_t time_c = n->theme == TH_BRAUN ? lv_color_hex(0x16171A)
			    : n->theme == TH_VINYL ? lv_color_hex(0xD8CCB8)
						   : lv_color_white();
	lv_color_t track_c = n->theme == TH_BRAUN ? lv_color_hex(0xC6C0B4)
			     : n->theme == TH_VINYL ? lv_color_hex(0x2C2620)
						    : lv_color_hex(0x2A2A2A);

	lv_obj_set_style_bg_color(n->scr, bg, 0);
	lv_obj_set_style_text_color(n->title, title_c, 0);
	lv_obj_set_style_text_color(n->artist, sub_c, 0);
	lv_obj_set_style_text_color(n->time, time_c, 0);
	lv_obj_set_style_arc_color(n->ring, track_c, LV_PART_MAIN);
	lv_obj_set_style_bg_color(n->hud, n->theme == TH_BRAUN ? lv_color_hex(0x16171A) : lv_color_hex(0x0c0d11), 0);
	lv_obj_set_style_bg_opa(n->hud, n->theme == TH_BRAUN ? LV_OPA_90 : LV_OPA_80, 0);
	lv_obj_set_style_border_width(n->box, n->theme == TH_BRAUN && n->mode != CM_NONE ? 1 : 0, 0);
	lv_obj_set_style_border_color(n->box, lv_color_hex(0xB5AFA2), 0);
}

static void layout_mode(struct np *n)
{
	int eff;

	n->mode = set_get_enum("ui.cover_mode");
	n->theme = set_get_enum("ui.theme");
	n->spin_mode = set_get_enum("ui.spin_mode");
	if (n->theme < TH_HOLO || n->theme > TH_BRAUN)
		n->theme = TH_HOLO;
	if (n->spin_mode < SM_SMOOTH || n->spin_mode > SM_STATIC)
		n->spin_mode = SM_SMOOTH;
	eff = effective_mode(n);

	apply_theme(n);
	lv_obj_set_hidden(n->box, eff == CM_NONE);
	lv_obj_set_hidden(n->disc, eff != CM_VINYL);
	lv_obj_set_hidden(n->spindle, eff != CM_CD);
	lv_obj_set_hidden(n->sheen, !(n->theme == TH_HOLO && (eff == CM_CD || eff == CM_ROTATING)));
	if (eff == CM_VINYL) {
		lv_obj_set_size(n->box, LABEL, LABEL);
		lv_obj_set_style_radius(n->box, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_clip_corner(n->box, true, 0);
		lv_obj_set_style_bg_opa(n->box, LV_OPA_COVER, 0);
		lv_image_set_src(n->disc, vinyl_disc());
		lv_image_set_scale(n->disc, 256 * VINYL / vinyl_disc()->header.w);
	} else if (eff == CM_ROTATING || eff == CM_CD) {
		lv_obj_set_size(n->box, COVER, COVER);
		lv_obj_set_style_radius(n->box, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_clip_corner(n->box, false, 0);
		lv_obj_set_style_bg_opa(n->box, LV_OPA_TRANSP, 0);
		if (eff == CM_CD)
			lv_image_set_src(n->spindle, cd_spindle());
	} else {
		lv_obj_set_size(n->box, COVER, COVER);
		lv_obj_set_style_radius(n->box, 14, 0);
		lv_obj_set_style_clip_corner(n->box, true, 0);
		lv_obj_set_style_bg_opa(n->box, LV_OPA_COVER, 0);
	}
	lv_obj_center(n->box);
	lv_obj_center(n->disc);
	lv_obj_center(n->spindle);
	lv_obj_set_width(n->title, eff == CM_NONE ? 280 : 220);
	lv_obj_align(n->title, LV_ALIGN_TOP_MID, 0, eff == CM_NONE ? 140 : 284);
	lv_obj_align(n->artist, LV_ALIGN_TOP_MID, 0, eff == CM_NONE ? 174 : 314);
	n->angle = 0;
	lv_image_set_rotation(n->img, 0);
	update_cover(n);
	update_tonearm(n);
	update_glint_vis(n);
	update_accent(n);
}

static void update_song(struct np *n)
{
	char line[600];
	const struct song *s = &app.mpd.cur;

	if (!s->uri[0]) {
		lv_label_set_text(n->title, app.mpd.connected ? "Nothing playing" : "Music service starting…");
		lv_label_set_text(n->artist, "");
		return;
	}
	if (strcmp(lv_label_get_text(n->title), s->title))
		lv_label_set_text(n->title, s->title);
	snprintf(line, sizeof(line), "%s%s%s", s->artist, s->artist[0] && s->album[0] ? " — " : "", s->album);
	lv_label_set_text(n->artist, line);
}

static void update_state(struct np *n)
{
	lv_label_set_text(n->play_lbl, app.mpd.state == PS_PLAY ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
	update_time(n);
	update_format(n);
	update_tonearm(n);
	update_anim(n);
}

static void on_event(uint32_t evs, void *ctx)
{
	struct np *n = ctx;

	if (evs & EV_SETTINGS)
		layout_mode(n);
	if (evs & EV_SONG)
		update_song(n);
	if (evs & (EV_SONG | EV_FAV))
		update_fav(n);
	if (evs & EV_COVER)
		update_cover(n);
	if (evs & (EV_COVER | EV_SETTINGS))
		update_accent(n);
	if (evs & (EV_STATUS | EV_SYS | EV_SETTINGS | EV_VOLUME))
		update_state(n);
	if (evs & EV_SECOND)
		update_time(n);
}

static void hud_hide_cb(lv_timer_t *t)
{
	struct np *n = lv_timer_get_user_data(t);
	if (n->hud)
		lv_obj_set_hidden(n->hud, true);
	lv_timer_delete(t);
	n->hud_timer = NULL;
}

static void hud_set(struct np *n, bool show)
{
	if (!n->hud)
		return;
	lv_obj_set_hidden(n->hud, !show);
	if (n->hud_timer) {
		lv_timer_delete(n->hud_timer);
		n->hud_timer = NULL;
	}
	if (show)
		n->hud_timer = lv_timer_create(hud_hide_cb, HUD_HIDE_MS, n);
}

static void open_coverview(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	hud_set(n, false);
	if (cover_current() || lyrics_current() || lyrics_pending())
		coverview_open(-1);
}

static void on_box_press(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	n->pressed = (code == LV_EVENT_PRESSED);
	update_anim(n);
}

static void on_ctl(lv_event_t *e)
{
	switch ((int)(intptr_t)lv_event_get_user_data(e)) {
	case 0:
		mpdc_prev();
		break;
	case 1:
		mpdc_toggle();
		break;
	case 2:
		mpdc_next();
		break;
	}
}

static float touch_angle(struct np *n)
{
	lv_point_t p;
	lv_area_t a;

	lv_indev_get_point(lv_indev_active(), &p);
	lv_obj_get_coords(n->box, &a);
	return atan2f(p.y - (a.y1 + a.y2) / 2.0f, p.x - (a.x1 + a.x2) / 2.0f);
}

static void scrub_end(struct np *n, bool commit)
{
	if (!n->scrub)
		return;
	n->scrub = false;
	if (commit)
		mpdc_seek_ms(n->scrub_target);
	lv_image_set_rotation(n->img, n->angle);
	lv_obj_set_hidden(n->seek_lbl, true);
	update_state(n);
}

static void scrub(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	char a[16], b[24];

	if (code == LV_EVENT_LONG_PRESSED) {
		if (!total_ms() || app.mpd.state == PS_STOP || app.mpd.state == PS_UNKNOWN)
			return;
		n->press_active = false;
		n->scrub = true;
		n->scrub_last = touch_angle(n);
		n->scrub_acc = 0;
		n->scrub_start = n->scrub_target = mpd_elapsed_now();
		lv_label_set_text(n->seek_lbl, fmt_time(a, sizeof(a), n->scrub_target));
		lv_obj_set_hidden(n->seek_lbl, false);
		update_anim(n);
		return;
	}
	if (!n->scrub)
		return;
	if (code == LV_EVENT_PRESSING) {
		float ang = touch_angle(n), d = ang - n->scrub_last;
		int64_t t;
		if (d > (float)M_PI)
			d -= 2 * (float)M_PI;
		else if (d < -(float)M_PI)
			d += 2 * (float)M_PI;
		n->scrub_last = ang;
		n->scrub_acc += d;
		t = (int64_t)n->scrub_start + (int64_t)(n->scrub_acc / (2 * (float)M_PI) * SCRUB_MS_PER_TURN);
		if (t < 0)
			t = 0;
		if (t > (int64_t)total_ms() - 1000)
			t = total_ms() > 1000 ? total_ms() - 1000 : 0;
		n->scrub_target = (unsigned)t;
		lv_image_set_rotation(n->img, n->angle + (int)(n->scrub_acc * 1800 / (float)M_PI));
		lv_label_set_text(n->seek_lbl, fmt_time(a, sizeof(a), n->scrub_target));
		unsigned delta = n->scrub_target > n->scrub_start ? n->scrub_target - n->scrub_start : n->scrub_start - n->scrub_target;
		snprintf(b, sizeof(b), "%s%s", n->scrub_target >= n->scrub_start ? ">> +" : "<< -", fmt_time(a, sizeof(a), delta));
		lv_label_set_text(n->time, b);
		lv_arc_set_value(n->ring, (int)((uint64_t)n->scrub_target * 1000 / total_ms()));
	} else if (code == LV_EVENT_RELEASED) {
		scrub_end(n, true);
	} else if (code == LV_EVENT_PRESS_LOST) {
		scrub_end(n, false);
	}
}

static void on_swipe(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	lv_point_t p;

	lv_indev_get_point(lv_indev_active(), &p);
	if (code == LV_EVENT_PRESSED) {
		n->press_x = p.x;
		n->press_y = p.y;
		n->press_active = true;
		n->swiped = false;
		return;
	}
	if (code == LV_EVENT_PRESS_LOST) {
		n->press_active = false;
		return;
	}
	if (code != LV_EVENT_RELEASED || !n->press_active)
		return;
	n->press_active = false;
	if (n->scrub || !lv_obj_is_hidden(n->hud) || app.sys.locked || ui_modal_active() || shade_is_open())
		return;
	int dx = p.x - n->press_x, dy = p.y - n->press_y;
	if (abs(dx) < NP_SWIPE_PX && abs(dy) < NP_SWIPE_PX)
		return;
	if (abs(dx) >= abs(dy)) {
		n->swiped = true;
		if (dx < 0)
			mpdc_next();
		else
			mpdc_prev();
	} else {
		n->swiped = true;
		if (dy < 0)
			nav_push(&scr_queue, NULL);
		else {
			shade_drag(100, false);
			shade_drag(100, true);
		}
	}
}

static void cover_click(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	if (n->swiped) {
		n->swiped = false;
		return;
	}
	hud_set(n, lv_obj_is_hidden(n->hud));
}

static const char *const orders[] = { "seq", "random", "noloop", "single", "once" };
static const char *const order_labels[] = { "Sequential", "Shuffle", "Sequential, no loop", "Repeat one", "Single track" };

static void order_picked(int idx, void *ctx)
{
	(void)ctx;
	mpdc_set_order(orders[idx]);
}

static const char *const cover_modes[] = { "none", "static", "rotating", "vinyl", "cd" };
static const char *const cover_labels[] = { "None", "Static", "Rotating", "Vinyl", "CD" };

static void cover_picked(int idx, void *ctx)
{
	(void)ctx;
	sysc_set("ui.cover_mode", cover_modes[idx]);
}

static const int sleep_mins[] = { 0, 15, 30, 45, 60, 90, 120 };

static void sleep_picked(int idx, void *ctx)
{
	(void)ctx;
	sysc_send("sleep %d", sleep_mins[idx]);
}

static void song_info(void)
{
	const struct song *s = &app.mpd.cur;
	const struct lyr_found *l = lyrics_current();
	char buf[3200], d[16], lyr[400], out[96];

	if (app.sys.out == OUT_USB)
		snprintf(out, sizeof(out), "USB DAC (%s)", app.sys.usb_name);
	else
		snprintf(out, sizeof(out), "%s", app.sys.out == OUT_BT ? "Bluetooth" : "DAC");
	if (l)
		snprintf(lyr, sizeof(lyr), "%s, %s, %s, %d lines%s%s", l->l.synced ? "synced" : "plain", l->src, l->cs,
			 l->l.n, l->file[0] ? "\n" : "", l->file);
	else
		snprintf(lyr, sizeof(lyr), "%s", lyrics_pending() ? "looking…" : "none");
	snprintf(buf, sizeof(buf),
		 "Title: %s\nArtist: %s\nAlbum: %s\nAlbum artist: %s\nDate: %s\nGenre: %s\nTrack: %s  Disc: %s\n"
		 "Length: %s\nFormat: %u Hz, %u bit, %u ch\nBitrate: %u kbps\nOutput: %s\nLyrics: %s\n\n%s",
		 s->title, s->artist, s->album, s->albumartist, s->date, s->genre, s->track, s->disc,
		 fmt_time(d, sizeof(d), total_ms()), app.mpd.rate, app.mpd.bits, app.mpd.channels, app.mpd.kbps,
		 out, lyr, s->uri);
	ui_info("Song info", buf);
}

static void add_to_playlist(void)
{
	char *u = app.mpd.cur.uri;

	if (!u[0] || !strncmp(u, "file://", 7) || u[0] == '/') {
		ui_toast("Song not in library yet");
		return;
	}
	playlist_add_uris(&u, 1, "");
}

static void menu_picked(int idx, void *ctx)
{
	const char *const sleep_labels[] = { "Off", "15 min", "30 min", "45 min", "1 hour", "1.5 hours", "2 hours" };
	int cur = 0;

	(void)ctx;
	switch (idx) {
	case 0:
		for (int i = 0; i < 5; i++)
			if (!strcmp(orders[i], mpdc_order()))
				cur = i;
		ui_pick("Play order", order_labels, 5, cur, order_picked, NULL);
		break;
	case 1:
		nav_push(&scr_queue, NULL);
		break;
	case 2:
		sysc_send("radio");
		break;
	case 3:
		add_to_playlist();
		break;
	case 4:
		folders_open_uri(app.mpd.cur.uri);
		break;
	case 5:
		if (lyrics_current() || lyrics_pending())
			coverview_open(1);
		else
			ui_toast("No lyrics for this song");
		break;
	case 6:
		song_info();
		break;
	case 7:
		ui_pick("Cover", cover_labels, 5, set_get_enum("ui.cover_mode"), cover_picked, NULL);
		break;
	case 8:
		ui_pick("Sleep timer", sleep_labels, 7, -1, sleep_picked, NULL);
		break;
	case 9: {
		bool next = !set_get_bool("eq.bypass");
		sysc_set("eq.bypass", next ? "1" : "0");
		ui_toast(next ? "EQ bypassed" : "EQ active");
		break;
	}
	case 10: {
		bool next = !set_get_bool("audio.direct");
		sysc_set("audio.direct", next ? "1" : "0");
		ui_toast(next ? "Bit-perfect direct ON" : "Bit-perfect direct OFF");
		break;
	}
	case 11:
		nav_push(&scr_eq, NULL);
		break;
	}
}

static void open_menu(lv_event_t *e)
{
	static const char *const items[] = { "Play order", "Queue", "Start radio", "Add to playlist…", "Go to folder", "Lyrics",
					     "Song info", "Cover style", "Sleep timer", "EQ bypass", "Bit-perfect direct", "Equalizer" };
	(void)e;
	ui_menu("Now playing", items, 12, menu_picked, NULL);
}

static void open_queue(lv_event_t *e)
{
	(void)e;
	nav_push(&scr_queue, NULL);
}

static void toggle_fav(lv_event_t *e)
{
	(void)e;
	if (!app.mpd.cur.uri[0]) {
		ui_toast("Nothing playing");
		return;
	}
	sysc_send("favorite");
}

static void on_delete(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);

	if (n->anim)
		lv_timer_delete(n->anim);
	if (n->hud_timer)
		lv_timer_delete(n->hud_timer);
	free(n);
}

static lv_obj_t *create(void *arg)
{
	struct np *n = calloc(1, sizeof(*n));
	lv_obj_t *row, *b;

	(void)arg;
	n->scr = ui_screen("", NULL);
	lv_obj_set_style_bg_color(n->scr, lv_color_hex(0x111216), 0);
	lv_obj_set_scrollable(n->scr, false);
	lv_obj_set_user_data(n->scr, n);
	lv_obj_add_event_cb(n->scr, on_swipe, LV_EVENT_PRESSED, n);
	lv_obj_add_event_cb(n->scr, on_swipe, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->scr, on_swipe, LV_EVENT_PRESS_LOST, n);

	n->ring = lv_arc_create(n->scr);
	lv_obj_set_size(n->ring, RING, RING);
	lv_obj_center(n->ring);
	lv_arc_set_rotation(n->ring, 270);
	lv_arc_set_bg_angles(n->ring, 0, 360);
	lv_arc_set_range(n->ring, 0, 1000);
	lv_obj_set_style_arc_width(n->ring, 6, LV_PART_MAIN);
	lv_obj_set_style_arc_width(n->ring, 6, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(n->ring, lv_color_hex(0x2a2a2a), LV_PART_MAIN);
	lv_obj_set_style_pad_all(n->ring, 3, LV_PART_KNOB);
	lv_obj_set_clickable(n->ring, false);

	n->time = ui_label(n->scr, app.font.s, "");
	lv_obj_align(n->time, LV_ALIGN_TOP_MID, 0, 54);
	n->fmt = ui_label(n->scr, &lv_font_montserrat_14, "");
	lv_obj_set_size(n->fmt, 184, lv_font_get_line_height(&lv_font_montserrat_14));
	lv_obj_set_style_text_align(n->fmt, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(n->fmt, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
	lv_obj_set_style_text_color(n->fmt, lv_color_hex(0x8a8a8a), 0);
	lv_obj_set_hidden(n->fmt, true);

	n->disc = lv_image_create(n->scr);
	lv_obj_set_clickable(n->disc, false);
	n->box = lv_obj_create(n->scr);
	lv_obj_remove_style_all(n->box);
	lv_obj_set_style_clip_corner(n->box, true, 0);
	lv_obj_set_style_bg_color(n->box, lv_color_hex(0x202020), 0);
	lv_obj_set_style_bg_opa(n->box, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(n->box, false);
	lv_obj_add_event_cb(n->box, on_box_press, LV_EVENT_PRESSED, n);
	lv_obj_add_event_cb(n->box, on_box_press, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->box, on_box_press, LV_EVENT_PRESS_LOST, n);
	lv_obj_add_event_cb(n->box, on_swipe, LV_EVENT_PRESSED, n);
	lv_obj_add_event_cb(n->box, on_swipe, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->box, on_swipe, LV_EVENT_PRESS_LOST, n);
	lv_obj_add_event_cb(n->box, cover_click, LV_EVENT_SHORT_CLICKED, n);
	lv_obj_set_press_lock(n->box, true);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_LONG_PRESSED, n);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_PRESSING, n);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_PRESS_LOST, n);
	n->img = lv_image_create(n->box);
	lv_obj_set_clickable(n->img, false);
	n->spindle = lv_image_create(n->box);
	lv_obj_set_clickable(n->spindle, false);
	lv_obj_center(n->spindle);

	n->sheen = lv_image_create(n->scr);
	lv_image_set_src(n->sheen, cd_sheen());
	lv_obj_center(n->sheen);
	lv_obj_set_clickable(n->sheen, false);

	n->glint = lv_arc_create(n->scr);
	lv_obj_set_size(n->glint, COVER, COVER);
	lv_obj_center(n->glint);
	lv_arc_set_bg_angles(n->glint, 0, 360);
	lv_arc_set_range(n->glint, 0, 360);
	lv_arc_set_value(n->glint, 36);
	lv_obj_set_style_bg_opa(n->glint, LV_OPA_TRANSP, 0);
	lv_obj_set_style_arc_opa(n->glint, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_set_style_arc_width(n->glint, 4, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(n->glint, lv_color_white(), LV_PART_INDICATOR);
	lv_obj_set_style_arc_opa(n->glint, LV_OPA_60, LV_PART_INDICATOR);
	lv_obj_set_style_opa(n->glint, LV_OPA_TRANSP, LV_PART_KNOB);
	lv_obj_set_clickable(n->glint, false);
	lv_obj_set_hidden(n->glint, true);

	n->tonearm = lv_image_create(n->scr);
	lv_image_set_src(n->tonearm, vinyl_tonearm());
	lv_image_set_pivot(n->tonearm, 66, 20);
	lv_obj_align(n->tonearm, LV_ALIGN_CENTER, 62, -16);
	lv_obj_set_clickable(n->tonearm, false);
	lv_obj_set_hidden(n->tonearm, true);

	n->title = ui_label(n->scr, app.font.l, "");
	lv_obj_set_style_text_align(n->title, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(n->title, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
	n->artist = ui_label(n->scr, app.font.s, "");
	lv_obj_set_size(n->artist, 172, lv_font_get_line_height(app.font.s));
	lv_obj_set_style_text_align(n->artist, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(n->artist, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
	lv_obj_set_style_text_color(n->artist, lv_color_hex(0xb0b0b0), 0);

	n->hud = lv_obj_create(n->scr);
	lv_obj_remove_style_all(n->hud);
	lv_obj_set_size(n->hud, 220, 220);
	lv_obj_set_style_radius(n->hud, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(n->hud, lv_color_hex(0x0c0d11), 0);
	lv_obj_set_style_bg_opa(n->hud, LV_OPA_80, 0);
	lv_obj_set_scrollable(n->hud, false);
	lv_obj_center(n->hud);
	lv_obj_add_event_cb(n->hud, cover_click, LV_EVENT_SHORT_CLICKED, n);

	row = lv_obj_create(n->hud);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, 210, 64);
	lv_obj_center(row);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(row, false);
	n->ctl[0] = ui_round_button(row, LV_SYMBOL_PREV, 52, on_ctl, (void *)0);
	n->ctl[1] = ui_round_button(row, LV_SYMBOL_PLAY, 64, on_ctl, (void *)1);
	n->play_lbl = lv_obj_get_child(n->ctl[1], 0);
	n->ctl[2] = ui_round_button(row, LV_SYMBOL_NEXT, 52, on_ctl, (void *)2);

	b = ui_round_button(n->hud, LV_SYMBOL_LIST, 44, open_queue, n);
	lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
	lv_obj_align(b, LV_ALIGN_TOP_MID, -52, 24);
	n->fav_btn = ui_round_button(n->hud, "♡", 44, toggle_fav, n);
	lv_obj_set_style_bg_opa(n->fav_btn, LV_OPA_TRANSP, 0);
	n->fav_lbl = lv_obj_get_child(n->fav_btn, 0);
	lv_obj_set_style_text_font(n->fav_lbl, app.font.l, 0);
	lv_obj_align(n->fav_btn, LV_ALIGN_TOP_MID, 0, 18);
	b = ui_round_button(n->hud, LV_SYMBOL_BARS, 44, open_menu, n);
	lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
	lv_obj_align(b, LV_ALIGN_TOP_MID, 52, 24);
	b = ui_round_button(n->hud, LV_SYMBOL_IMAGE, 44, open_coverview, n);
	lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
	lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -18);
	lv_obj_set_hidden(n->hud, true);

	n->seek_lbl = ui_label(n->scr, app.font.clock, "");
	lv_obj_set_style_bg_color(n->seek_lbl, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(n->seek_lbl, LV_OPA_80, 0);
	lv_obj_set_style_radius(n->seek_lbl, 16, 0);
	lv_obj_set_style_pad_hor(n->seek_lbl, 12, 0);
	lv_obj_center(n->seek_lbl);
	lv_obj_set_hidden(n->seek_lbl, true);

	layout_mode(n);
	update_accent(n);
	update_song(n);
	update_state(n);
	app_listen(n->scr, EV_STATUS | EV_SONG | EV_COVER | EV_SECOND | EV_SETTINGS | EV_SYS | EV_VOLUME | EV_FAV, on_event, n);
	lv_obj_add_event_cb(n->scr, on_delete, LV_EVENT_DELETE, n);
	return n->scr;
}

static void shown(lv_obj_t *scr)
{
	struct np *n = lv_obj_get_user_data(scr);
	update_accent(n);
	update_state(n);
}

const struct screen_ops scr_np = { .name = "nowplaying", .create = create, .shown = shown };

bool np_continue(bool current)
{
	if (!current || (app.mpd.state != PS_PLAY && app.mpd.state != PS_PAUSE))
		return false;
	if (app.mpd.state == PS_PAUSE)
		mpdc_toggle();
	nav_back_or_push(&scr_np);
	return true;
}

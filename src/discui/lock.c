#include "mpdc.h"
#include "ui.h"

#include <disc/paths.h>
#include <disc/settings.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define UNLOCK_PX 60
#define RING 350
#define GLINT_FPS 12

enum { CM_NONE, CM_STATIC, CM_ROTATING, CM_VINYL, CM_CD };
enum { TH_HOLO, TH_VINYL, TH_BRAUN };
enum { SM_SMOOTH, SM_GLINT, SM_STATIC };

static lv_obj_t *lock, *ring, *lock_glint, *clock_lbl, *date_lbl, *bat_lbl, *song_lbl, *artist_lbl, *cover_box, *cover_img, *spindle_img, *hint;
static lv_timer_t *lock_anim;
static int press_y, lock_angle, lock_glint_angle;
static bool lock_pressed;

static bool lock_should_spin(void)
{
	int mode = set_get_enum("ui.cover_mode");
	int theme = set_get_enum("ui.theme");
	int spin_mode = set_get_enum("ui.spin_mode");
	char key[48];

	snprintf(key, sizeof(key), "power.%s.anim", app.sys.profile[0] ? app.sys.profile : "balanced");
	return lock && !lv_obj_is_hidden(lock) && !lv_obj_is_hidden(cover_box) && !lock_pressed &&
	       spin_mode != SM_STATIC &&
	       (mode == CM_ROTATING || mode == CM_VINYL || mode == CM_CD || (theme == TH_VINYL && mode != CM_NONE)) &&
	       app.mpd.state == PS_PLAY && app.sys.screen_on && set_get_bool(key);
}

static void lock_anim_cb(lv_timer_t *t)
{
	int spin_mode = set_get_enum("ui.spin_mode");
	(void)t;

	if (!lock_should_spin())
		return;
	if (spin_mode == SM_GLINT) {
		lock_glint_angle = (lock_glint_angle + 8) % 360;
		if (lock_glint)
			lv_arc_set_rotation(lock_glint, lock_glint_angle);
		return;
	}
	int fps = set_get_int("ui.anim_fps");
	int hz = fps > 0 ? fps : 30;
	int step = 360 / hz;

	if (step < 1)
		step = 1;
	/* Smooth slow Discman spin (~36 deg/sec) */
	lock_angle = (lock_angle + step) % 3600;
	lv_image_set_rotation(cover_img, lock_angle);
}

static void lock_update_anim(void)
{
	int spin_mode = set_get_enum("ui.spin_mode");
	int fps = set_get_int("ui.anim_fps");
	int hz = spin_mode == SM_GLINT ? GLINT_FPS : (fps > 0 ? fps : 30);
	uint32_t period = (uint32_t)(1000 / hz);
	bool spin = lock_should_spin();
	bool show_glint = lock && !lv_obj_is_hidden(cover_box) && spin_mode == SM_GLINT;

	if (period < 1)
		period = 1;
	if (cover_img) {
		lv_image_set_antialias(cover_img, !(spin && spin_mode == SM_SMOOTH));
		if (spin_mode != SM_SMOOTH) {
			lock_angle = 0;
			lv_image_set_rotation(cover_img, 0);
		}
	}
	if (lock_glint)
		lv_obj_set_hidden(lock_glint, !show_glint);
	if (spin) {
		if (!lock_anim)
			lock_anim = lv_timer_create(lock_anim_cb, period, NULL);
		else
			lv_timer_set_period(lock_anim, period);
	} else if (lock_anim) {
		lv_timer_delete(lock_anim);
		lock_anim = NULL;
	}
}

static void refresh(void)
{
	char buf[64];
	time_t now = time(NULL);
	struct tm tm;
	bool synced = access(disc_run_path("time.synced"), F_OK) == 0, valid;
	const char *unsynced = set_get("lock.unsynced");
	const lv_image_dsc_t *c;
	int mode = set_get_enum("ui.cover_mode");
	int theme = set_get_enum("ui.theme");
	unsigned e = mpd_elapsed_now();
	unsigned t = app.mpd.total_ms ? app.mpd.total_ms : app.mpd.cur.duration_ms;
	bool has_song = app.mpd.cur.uri[0] != 0;
	bool show_cd = set_get_bool("lock.cover") && has_song && mode != CM_NONE;
	lv_color_t ind = theme == TH_BRAUN ? lv_color_hex(0xE85D04)
			 : theme == TH_VINYL ? lv_color_hex(0xE09F3E)
					     : app.accent;
	lv_color_t bg = theme == TH_BRAUN ? lv_color_hex(0xEAE6DC)
			: theme == TH_VINYL ? lv_color_hex(0x12100E)
					    : lv_color_hex(0x111216);

	if (!lock || lv_obj_is_hidden(lock))
		return;
	localtime_r(&now, &tm);
	valid = tm.tm_year >= 125 && (synced || strcmp(unsynced, "hide"));

	lv_obj_set_style_bg_color(lock, bg, 0);
	lv_obj_set_style_arc_color(ring, theme == TH_BRAUN ? lv_color_hex(0xC6C0B4) : lv_color_hex(0x2a2a2a), LV_PART_MAIN);
	lv_obj_set_style_arc_color(ring, ind, LV_PART_INDICATOR);
	lv_obj_set_hidden(ring, !has_song);
	lv_arc_set_value(ring, has_song && t ? (int)((uint64_t)e * 1000 / t) : 0);

	lv_obj_set_style_text_color(clock_lbl, (!show_cd && theme == TH_BRAUN) ? lv_color_hex(0x16171A) : lv_color_white(), 0);
	lv_obj_set_style_bg_opa(clock_lbl, show_cd ? LV_OPA_40 : LV_OPA_TRANSP, 0);
	lv_obj_set_style_text_color(bat_lbl, (!show_cd && theme == TH_BRAUN) ? lv_color_hex(0x42454A) : lv_color_hex(0xd8d8d8), 0);
	lv_obj_set_style_text_color(date_lbl, theme == TH_BRAUN ? lv_color_hex(0x42454A) : lv_color_hex(0xd0d0d0), 0);
	lv_obj_set_style_text_color(song_lbl, (!show_cd && theme == TH_BRAUN) ? lv_color_hex(0x16171A) : lv_color_white(), 0);
	lv_obj_set_style_bg_opa(song_lbl, show_cd ? LV_OPA_40 : LV_OPA_TRANSP, 0);
	lv_obj_set_style_text_color(artist_lbl, theme == TH_BRAUN ? lv_color_hex(0x42454A) : lv_color_hex(0xd8d8d8), 0);

	lv_obj_set_hidden(clock_lbl, !valid);
	if (valid) {
		strftime(buf, sizeof(buf), set_get_bool("time.24h") ? "%H:%M" : "%I:%M", &tm);
		if (!synced && !strcmp(unsynced, "mark"))
			strcat(buf, "?");
		lv_label_set_text(clock_lbl, buf);
	}

	lv_obj_set_hidden(bat_lbl, !set_get_bool("lock.battery") || (!app.bat.valid && app.sys.bt_bat < 0));
	buf[0] = 0;
	if (app.bat.valid)
		snprintf(buf, sizeof(buf), "%s%d%%", !strcmp(app.bat.state, "charging") ? LV_SYMBOL_CHARGE " " : "", app.bat.cap);
	if (app.sys.bt_bat >= 0)
		snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "%s" LV_SYMBOL_BLUETOOTH " %d%%", buf[0] ? "   " : "", app.sys.bt_bat);
	lv_label_set_text(bat_lbl, buf);

	lv_obj_set_hidden(cover_box, !show_cd);
	lv_obj_set_hidden(spindle_img, !show_cd);

	if (show_cd) {
		c = cover_current();
		if (!c)
			c = cover_placeholder();
		if (lv_image_get_src(cover_img) != c) {
			lv_image_set_src(cover_img, c);
			lv_image_set_pivot(cover_img, c->header.w / 2, c->header.h / 2);
			lv_image_set_scale(cover_img, 256 * SCR_W / (c->header.w ? c->header.w : 360));
			lv_obj_center(cover_img);
		}

		const lv_image_dsc_t *sp = cd_spindle();
		if (lv_image_get_src(spindle_img) != sp) {
			lv_image_set_src(spindle_img, sp);
			lv_image_set_scale(spindle_img, 330);
			lv_obj_center(spindle_img);
		}

		lv_obj_set_style_text_font(clock_lbl, app.font.m, 0);
		lv_obj_align(clock_lbl, LV_ALIGN_TOP_MID, 0, 24);
		lv_obj_align(bat_lbl, LV_ALIGN_TOP_MID, 0, 48);
		lv_obj_set_hidden(date_lbl, true);
		lv_obj_set_hidden(artist_lbl, true);

		bool song = set_get_bool("lock.song");
		lv_obj_set_hidden(song_lbl, !song);
		if (strcmp(lv_label_get_text(song_lbl), app.mpd.cur.title))
			lv_label_set_text(song_lbl, app.mpd.cur.title);
		lv_obj_align(song_lbl, LV_ALIGN_TOP_MID, 0, 282);
	} else {
		lv_obj_align(bat_lbl, LV_ALIGN_TOP_MID, 0, 28);
		lv_obj_set_style_text_font(clock_lbl, app.font.clock, 0);
		lv_obj_align(clock_lbl, LV_ALIGN_TOP_MID, 0, 86);
		lv_obj_set_hidden(date_lbl, !valid || !set_get_bool("lock.date"));
		strftime(buf, sizeof(buf), "%A, %d %B", &tm);
		lv_label_set_text(date_lbl, buf);
		lv_obj_align(date_lbl, LV_ALIGN_TOP_MID, 0, 174);

		bool song = set_get_bool("lock.song") && has_song;
		lv_obj_set_hidden(song_lbl, !song);
		lv_obj_set_hidden(artist_lbl, !song);
		lv_label_set_text(song_lbl, app.mpd.cur.title);
		lv_label_set_text(artist_lbl, app.mpd.cur.artist);
		lv_obj_align(song_lbl, LV_ALIGN_TOP_MID, 0, 230);
		lv_obj_align(artist_lbl, LV_ALIGN_TOP_MID, 0, 258);
	}
	lock_update_anim();
}

static void on_event(uint32_t evs, void *ctx)
{
	(void)evs;
	(void)ctx;
	refresh();
}

void lock_update(void)
{
	bool show = app.sys.locked && app.sys.screen_on && app.sys.connected;

	if (!lock)
		return;
	lv_obj_set_hidden(lock, !show);
	status_set_visible(!show);
	if (show) {
		lock_pressed = false;
		ui_modal_close_all();
		shade_close();
		lv_obj_move_foreground(lock);
		refresh();
	} else {
		lock_update_anim();
	}
}

static void touch(lv_event_t *e)
{
	lv_point_t p;
	lv_event_code_t c = lv_event_get_code(e);

	lv_indev_get_point(lv_indev_active(), &p);
	if (c == LV_EVENT_PRESSED) {
		press_y = p.y;
		lock_pressed = true;
		lock_update_anim();
		sysc_send("screen activity");
	} else if (c == LV_EVENT_RELEASED) {
		lock_pressed = false;
		if (press_y - p.y >= UNLOCK_PX) {
			app.sys.locked = false;
			lock_update();
			sysc_send("screen unlock");
		} else {
			lock_update_anim();
		}
	} else if (c == LV_EVENT_PRESS_LOST) {
		lock_pressed = false;
		lock_update_anim();
	}
}

void lock_init(void)
{
	lock = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(lock);
	lv_obj_set_size(lock, SCR_W, SCR_H);
	lv_obj_set_style_bg_color(lock, lv_color_hex(0x111216), 0);
	lv_obj_set_style_bg_opa(lock, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(lock, false);
	lv_obj_add_event_cb(lock, touch, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(lock, touch, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(lock, touch, LV_EVENT_PRESS_LOST, NULL);

	/* Full-screen 360x360 spinning CD cover (clipped by physical round bezel) */
	cover_box = lv_obj_create(lock);
	lv_obj_remove_style_all(cover_box);
	lv_obj_set_size(cover_box, SCR_W, SCR_H);
	lv_obj_set_style_clip_corner(cover_box, false, 0);
	lv_obj_center(cover_box);
	lv_obj_set_clickable(cover_box, false);
	cover_img = lv_image_create(cover_box);
	lv_obj_set_clickable(cover_img, false);
	spindle_img = lv_image_create(lock);
	lv_obj_set_clickable(spindle_img, false);

	lock_glint = lv_arc_create(lock);
	lv_obj_set_size(lock_glint, 300, 300);
	lv_obj_center(lock_glint);
	lv_arc_set_bg_angles(lock_glint, 0, 360);
	lv_arc_set_range(lock_glint, 0, 360);
	lv_arc_set_value(lock_glint, 36);
	lv_obj_set_style_bg_opa(lock_glint, LV_OPA_TRANSP, 0);
	lv_obj_set_style_arc_opa(lock_glint, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_set_style_arc_width(lock_glint, 4, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(lock_glint, lv_color_white(), LV_PART_INDICATOR);
	lv_obj_set_style_arc_opa(lock_glint, LV_OPA_60, LV_PART_INDICATOR);
	lv_obj_set_style_opa(lock_glint, LV_OPA_TRANSP, LV_PART_KNOB);
	lv_obj_set_clickable(lock_glint, false);
	lv_obj_set_hidden(lock_glint, true);

	/* Outer 360 rim progress arc */
	ring = lv_arc_create(lock);
	lv_obj_set_size(ring, RING, RING);
	lv_obj_center(ring);
	lv_arc_set_rotation(ring, 270);
	lv_arc_set_bg_angles(ring, 0, 360);
	lv_arc_set_range(ring, 0, 1000);
	lv_obj_set_style_arc_width(ring, 5, LV_PART_MAIN);
	lv_obj_set_style_arc_width(ring, 5, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(ring, lv_color_hex(0x2a2a2a), LV_PART_MAIN);
	lv_obj_set_style_opa(ring, LV_OPA_TRANSP, LV_PART_KNOB);
	lv_obj_set_clickable(ring, false);

	bat_lbl = ui_label(lock, &lv_font_montserrat_14, "");
	lv_obj_set_style_text_color(bat_lbl, lv_color_hex(0xd8d8d8), 0);
	clock_lbl = ui_label(lock, app.font.clock, "");
	lv_obj_set_style_bg_color(clock_lbl, lv_color_hex(0x0a0b0e), 0);
	lv_obj_set_style_bg_opa(clock_lbl, LV_OPA_40, 0);
	lv_obj_set_style_radius(clock_lbl, 8, 0);
	lv_obj_set_style_pad_hor(clock_lbl, 8, 0);
	date_lbl = ui_label(lock, app.font.m, "");
	lv_obj_set_style_text_color(date_lbl, lv_color_hex(0xd0d0d0), 0);

	song_lbl = ui_label(lock, app.font.s, "");
	lv_obj_set_size(song_lbl, 190, lv_font_get_line_height(app.font.s));
	lv_obj_set_style_bg_color(song_lbl, lv_color_hex(0x0a0b0e), 0);
	lv_obj_set_style_bg_opa(song_lbl, LV_OPA_40, 0);
	lv_obj_set_style_radius(song_lbl, 8, 0);
	lv_obj_set_style_pad_hor(song_lbl, 8, 0);
	lv_obj_set_style_text_align(song_lbl, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(song_lbl, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
	artist_lbl = ui_label(lock, app.font.s, "");
	lv_obj_set_size(artist_lbl, 190, lv_font_get_line_height(app.font.s));
	lv_obj_set_style_text_align(artist_lbl, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(artist_lbl, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
	lv_obj_set_style_text_color(artist_lbl, lv_color_hex(0xd8d8d8), 0);

	hint = ui_label(lock, &lv_font_montserrat_14, LV_SYMBOL_UP " swipe up");
	lv_obj_set_style_text_color(hint, lv_color_hex(0x909090), 0);
	lv_obj_set_style_text_opa(hint, LV_OPA_70, 0);
	lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 314);

	app_listen(lock, EV_SECOND | EV_STATUS | EV_SONG | EV_BAT | EV_SYS | EV_COVER | EV_SETTINGS, on_event, NULL);
	lv_obj_set_hidden(lock, true);
}

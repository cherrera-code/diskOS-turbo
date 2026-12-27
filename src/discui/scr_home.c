#include "ui.h"

#include <disc/settings.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum home_layout { HL_GRID, HL_RING, HL_DIAL, HL_PILLS, HL_WHEEL, HL_COUNT };

#define WHEEL_CX SCR_R
#define WHEEL_CY 190
#define WHEEL_OUT_R 148
#define WHEEL_IN_R 46

struct tile {
	const char *sym, *label;
	const struct screen_ops *ops;
};

static const struct tile tiles[] = {
	{ LV_SYMBOL_PLAY, "Playing", &scr_np },
	{ LV_SYMBOL_DIRECTORY, "Folders", &scr_folders },
	{ LV_SYMBOL_LIST, "Playlists", &scr_playlists },
	{ LV_SYMBOL_AUDIO, "Library", &scr_library },
	{ LV_SYMBOL_SHUFFLE, "Queue", &scr_queue },
	{ LV_SYMBOL_SETTINGS, "Settings", &scr_settings },
};

#define N_TILES (sizeof(tiles) / sizeof(tiles[0]))

/* Center hub (Playing) + 5 outer circles below the Jump Back In pill. */
static const struct {
	int tile;
	int dx, dy;
	int size;
	bool accent;
} ring_slots[] = {
	{ 0, 0, 20, 96, true },       /* Playing: center hub */
	{ 1, -101, -46, 86, false },  /* Folders: upper-left */
	{ 3, 101, -46, 86, false },   /* Library: upper-right */
	{ 2, -99, 66, 86, false },    /* Playlists: mid-left */
	{ 4, 99, 66, 86, false },     /* Queue: mid-right */
	{ 5, 0, 125, 86, false },     /* Settings: bottom */
};

/* 6 equal circles spaced 60 degrees apart around the Jump Back In hub. */
static const struct {
	int tile;
	int dx, dy;
	bool accent;
} dial_slots[] = {
	{ 0, -56, -88, true },   /* Playing: 11 o'clock */
	{ 1, 56, -88, false },   /* Folders: 1 o'clock */
	{ 3, 114, 12, false },   /* Library: 3 o'clock */
	{ 4, 56, 112, false },   /* Queue: 5 o'clock */
	{ 5, -56, 112, false },  /* Settings: 7 o'clock */
	{ 2, -114, 12, false },  /* Playlists: 9 o'clock */
};

/* Jump Back In top pill + Playing + 2x2 + Settings matched to display chords. */
static const struct {
	int tile;
	int dx, dy;
	int w, h;
	bool row, accent;
} pill_slots[] = {
	{ 0, 0, -74, 176, 46, true, true },     /* Playing: upper wide */
	{ 1, -74, -10, 134, 58, false, false }, /* Folders: upper-left */
	{ 3, 74, -10, 134, 58, false, false },  /* Library: upper-right */
	{ 2, -74, 58, 134, 58, false, false },  /* Playlists: lower-left */
	{ 4, 74, 58, 134, 58, false, false },   /* Queue: lower-right */
	{ 5, 0, 120, 160, 48, true, false },    /* Settings: bottom wide */
};

/* 6 radial 56-degree wedges around (WHEEL_CX, WHEEL_CY). LVGL angles: 0=right, 90=bottom, 180=left, 270=top.
 * Mid-radius = (46 + 148) / 2 = 97 px; button centers sit at (97 cos a, WHEEL_CY - SCR_R + 97 sin a). */
static const struct {
	int tile;
	int a0, a1;
	int dx, dy;
	bool accent;
} wheel_slots[] = {
	{ 0, 212, 268, -49, -74, true },  /* Playing: 240 deg (11 o'clock) */
	{ 1, 272, 328, 49, -74, false },  /* Folders: 300 deg (1 o'clock) */
	{ 3, 332, 28, 97, 10, false },    /* Library: 0 deg (3 o'clock) */
	{ 4, 32, 88, 49, 94, false },     /* Queue: 60 deg (5 o'clock) */
	{ 5, 92, 148, -49, 94, false },   /* Settings: 120 deg (7 o'clock) */
	{ 2, 152, 208, -97, 10, false },  /* Playlists: 180 deg (9 o'clock) */
};

struct home {
	lv_obj_t *scr, *body;
	lv_obj_t *icons[N_TILES + 1];
	lv_obj_t *accent_border;
	lv_obj_t *accent_arc;
	lv_obj_t *arcs[N_TILES];
	int pressed_wedge, lit_wedge;
	enum home_layout layout;
};

static enum home_layout current_layout(void)
{
	int v = set_get_enum("ui.home_layout");
	return v >= 0 && v < HL_COUNT ? (enum home_layout)v : HL_GRID;
}

static void on_tile(lv_event_t *e)
{
	const struct tile *t = lv_event_get_user_data(e);
	nav_push(t->ops, NULL);
}

static void on_jump(lv_event_t *e)
{
	(void)e;
	nav_push(&scr_jump, NULL);
}

static void update_accent(struct home *h)
{
	for (size_t i = 0; i < N_TILES + 1; i++)
		if (h->icons[i])
			lv_obj_set_style_text_color(h->icons[i], app.accent, 0);
	if (h->accent_border)
		lv_obj_set_style_border_color(h->accent_border, app.accent, 0);
	if (h->accent_arc)
		lv_obj_set_style_arc_color(h->accent_arc, app.accent, LV_PART_MAIN);
}

static lv_obj_t *make_wrap(lv_obj_t *parent)
{
	lv_obj_t *wrap = lv_obj_create(parent);

	lv_obj_remove_style_all(wrap);
	lv_obj_set_size(wrap, SCR_W, SCR_H);
	lv_obj_center(wrap);
	lv_obj_set_scrollable(wrap, false);
	lv_obj_set_clickable(wrap, false);
	return wrap;
}

static void make_jump_pill(struct home *h, lv_obj_t *parent, int w, int ht, lv_align_t align, int x, int y)
{
	lv_obj_t *pill = lv_button_create(parent), *icon, *label;

	lv_obj_set_size(pill, w, ht);
	lv_obj_set_style_radius(pill, ht / 2, 0);
	lv_obj_set_style_shadow_width(pill, 0, 0);
	lv_obj_set_style_bg_color(pill, lv_color_hex(0x262626), 0);
	lv_obj_set_style_pad_hor(pill, 10, 0);
	lv_obj_set_style_pad_ver(pill, 0, 0);
	lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(pill, 6, 0);
	lv_obj_align(pill, align, x, y);
	lv_obj_add_event_cb(pill, on_jump, LV_EVENT_CLICKED, NULL);
	icon = ui_label(pill, &lv_font_montserrat_16, LV_SYMBOL_REFRESH);
	h->icons[N_TILES] = icon;
	label = ui_label(pill, app.font.s, "Jump Back In");
	lv_obj_set_style_text_color(label, lv_color_white(), 0);
}

static void make_jump_circle(struct home *h, lv_obj_t *parent, int dx, int dy, int size)
{
	lv_obj_t *b = lv_button_create(parent), *icon, *label;

	lv_obj_set_size(b, size, size);
	lv_obj_align(b, LV_ALIGN_CENTER, dx, dy);
	lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_pad_all(b, 0, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(0x1e1e1e), 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_set_style_border_color(b, lv_color_hex(0x3a3a3a), 0);
	lv_obj_add_event_cb(b, on_jump, LV_EVENT_CLICKED, NULL);
	icon = ui_label(b, &lv_font_montserrat_16, LV_SYMBOL_REFRESH);
	lv_obj_align(icon, LV_ALIGN_CENTER, 0, -size / 4);
	h->icons[N_TILES] = icon;
	label = ui_label(b, app.font.s, "Jump Back In");
	lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(label, size - 14);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_color(label, lv_color_white(), 0);
	lv_obj_align(label, LV_ALIGN_CENTER, 0, 9);
}

static void make_circle_btn(struct home *h, lv_obj_t *parent, int tile_idx, int dx, int dy, int size, bool accent, bool big_icon)
{
	const struct tile *t = &tiles[tile_idx];
	lv_obj_t *b = lv_button_create(parent), *icon, *label;

	lv_obj_set_size(b, size, size);
	lv_obj_align(b, LV_ALIGN_CENTER, dx, dy);
	lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_pad_all(b, 0, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(0x262626), 0);
	if (accent) {
		lv_obj_set_style_border_width(b, 2, 0);
		lv_obj_set_style_border_color(b, app.accent, 0);
		h->accent_border = b;
	}
	lv_obj_add_event_cb(b, on_tile, LV_EVENT_CLICKED, (void *)t);
	icon = ui_label(b, big_icon ? app.font.icon_big : app.font.icon, t->sym);
	lv_obj_align(icon, LV_ALIGN_CENTER, accent ? 2 : 0, big_icon ? -13 : -15);
	h->icons[tile_idx] = icon;
	label = ui_label(b, app.font.s, t->label);
	lv_obj_align(label, LV_ALIGN_CENTER, 0, big_icon ? 15 : 8);
}

static void build_grid(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);
	lv_obj_t *grid, *icon, *label;

	make_jump_pill(h, wrap, 186, 34, LV_ALIGN_TOP_MID, 0, 44);

	grid = lv_obj_create(wrap);
	lv_obj_remove_style_all(grid);
	lv_obj_set_size(grid, 260, 220);
	lv_obj_align(grid, LV_ALIGN_CENTER, 0, 24);
	lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
	lv_obj_set_scrollable(grid, false);
	lv_obj_set_clickable(grid, false);
	for (size_t i = 0; i < N_TILES; i++) {
		lv_obj_t *b = lv_button_create(grid);
		lv_obj_set_size(b, 118, 64);
		lv_obj_set_style_radius(b, 16, 0);
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_set_style_pad_ver(b, 4, 0);
		lv_obj_set_style_pad_hor(b, 6, 0);
		lv_obj_set_style_bg_color(b, lv_color_hex(0x262626), 0);
		lv_obj_add_event_cb(b, on_tile, LV_EVENT_CLICKED, (void *)&tiles[i]);
		icon = ui_label(b, app.font.icon, tiles[i].sym);
		lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 2);
		h->icons[i] = icon;
		label = ui_label(b, app.font.s, tiles[i].label);
		lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -2);
	}
	h->body = wrap;
}

static void build_ring(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);

	make_jump_pill(h, wrap, 156, 32, LV_ALIGN_TOP_MID, 0, 42);
	for (size_t i = 0; i < sizeof(ring_slots) / sizeof(ring_slots[0]); i++)
		make_circle_btn(h, wrap, ring_slots[i].tile, ring_slots[i].dx, ring_slots[i].dy,
				ring_slots[i].size, ring_slots[i].accent, ring_slots[i].accent);
	h->body = wrap;
}

static void build_dial(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);
	lv_obj_t *guide = lv_obj_create(wrap);

	lv_obj_remove_style_all(guide);
	lv_obj_set_size(guide, 228, 228);
	lv_obj_align(guide, LV_ALIGN_CENTER, 0, 12);
	lv_obj_set_style_radius(guide, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_border_width(guide, 2, 0);
	lv_obj_set_style_border_color(guide, lv_color_hex(0x222222), 0);
	lv_obj_set_style_border_opa(guide, LV_OPA_COVER, 0);
	lv_obj_set_clickable(guide, false);
	make_jump_circle(h, wrap, 0, 12, 88);
	for (size_t i = 0; i < sizeof(dial_slots) / sizeof(dial_slots[0]); i++)
		make_circle_btn(h, wrap, dial_slots[i].tile, dial_slots[i].dx, dial_slots[i].dy,
				90, dial_slots[i].accent, false);
	h->body = wrap;
}

static void build_pills(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);

	make_jump_pill(h, wrap, 152, 32, LV_ALIGN_TOP_MID, 0, 44);
	for (size_t i = 0; i < sizeof(pill_slots) / sizeof(pill_slots[0]); i++) {
		int idx = pill_slots[i].tile;
		const struct tile *t = &tiles[idx];
		lv_obj_t *b = lv_button_create(wrap), *icon, *label;

		lv_obj_set_size(b, pill_slots[i].w, pill_slots[i].h);
		lv_obj_align(b, LV_ALIGN_CENTER, pill_slots[i].dx, pill_slots[i].dy);
		lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_pad_all(b, 0, 0);
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_set_style_bg_color(b, lv_color_hex(0x262626), 0);
		if (pill_slots[i].accent) {
			lv_obj_set_style_border_width(b, 2, 0);
			lv_obj_set_style_border_color(b, app.accent, 0);
			h->accent_border = b;
		}
		lv_obj_add_event_cb(b, on_tile, LV_EVENT_CLICKED, (void *)t);
		if (pill_slots[i].row) {
			lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
			lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
			lv_obj_set_style_pad_column(b, 10, 0);
			icon = ui_label(b, app.font.icon, t->sym);
			h->icons[idx] = icon;
			ui_label(b, app.font.s, t->label);
		} else {
			icon = ui_label(b, app.font.icon, t->sym);
			lv_obj_align(icon, LV_ALIGN_CENTER, 0, -11);
			h->icons[idx] = icon;
			label = ui_label(b, app.font.s, t->label);
			lv_obj_align(label, LV_ALIGN_CENTER, 0, 13);
		}
	}
	h->body = wrap;
}

static int wheel_wedge_at(int x, int y)
{
	int dx = x - WHEEL_CX, dy = y - WHEEL_CY;
	int r2 = dx * dx + dy * dy;
	float deg;

	if (r2 < WHEEL_IN_R * WHEEL_IN_R || r2 > WHEEL_OUT_R * WHEEL_OUT_R)
		return -1;
	deg = atan2f((float)dy, (float)dx) * (180.0f / 3.14159265f);
	if (deg < 0.0f)
		deg += 360.0f;
	for (int i = 0; i < (int)(sizeof(wheel_slots) / sizeof(wheel_slots[0])); i++) {
		float a0 = (float)wheel_slots[i].a0;
		float a1 = (float)wheel_slots[i].a1;
		bool in = a0 < a1 ? (deg >= a0 && deg <= a1) : (deg >= a0 || deg <= a1);
		if (in)
			return i;
	}
	return -1;
}

static void wheel_set_lit(struct home *h, int w)
{
	if (w < 0 || w >= (int)(sizeof(h->arcs) / sizeof(h->arcs[0])) || !h->arcs[w])
		w = -1;
	if (h->lit_wedge == w)
		return;
	if (h->lit_wedge >= 0 && h->arcs[h->lit_wedge])
		lv_obj_set_style_arc_color(h->arcs[h->lit_wedge], lv_color_hex(0x262626), LV_PART_MAIN);
	h->lit_wedge = w;
	if (w >= 0)
		lv_obj_set_style_arc_color(h->arcs[w], lv_color_hex(0x3a3a3a), LV_PART_MAIN);
}

static void on_wheel_event(lv_event_t *e)
{
	struct home *h = lv_event_get_user_data(e);
	lv_obj_t *target = lv_event_get_target_obj(e);
	lv_event_code_t code = lv_event_get_code(e);
	lv_indev_t *in = lv_indev_active();
	lv_point_t p;

	if (h->layout != HL_WHEEL)
		return;
	if (code == LV_EVENT_PRESSED) {
		int w = -1;
		if (in) {
			lv_indev_get_point(in, &p);
			w = wheel_wedge_at(p.x, p.y);
		} else if (target != h->scr) {
			w = (int)(uintptr_t)lv_obj_get_user_data(target);
		}
		h->pressed_wedge = w;
		wheel_set_lit(h, w);
	} else if (code == LV_EVENT_PRESSING) {
		if (h->pressed_wedge < 0 || !in)
			return;
		lv_indev_get_point(in, &p);
		wheel_set_lit(h, wheel_wedge_at(p.x, p.y) == h->pressed_wedge ? h->pressed_wedge : -1);
	} else if (code == LV_EVENT_RELEASED) {
		wheel_set_lit(h, -1);
	} else if (code == LV_EVENT_PRESS_LOST) {
		wheel_set_lit(h, -1);
		h->pressed_wedge = -1;
	} else if (code == LV_EVENT_CLICKED) {
		int w = h->pressed_wedge;
		wheel_set_lit(h, -1);
		h->pressed_wedge = -1;
		if (w < 0 || w >= (int)(sizeof(wheel_slots) / sizeof(wheel_slots[0])))
			return;
		if (in) {
			lv_indev_get_point(in, &p);
			if (wheel_wedge_at(p.x, p.y) != w)
				return;
		} else if (target == h->scr) {
			return;
		}
		nav_push(tiles[wheel_slots[w].tile].ops, NULL);
	}
}

static void add_wheel_events(lv_obj_t *o, struct home *h)
{
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_PRESSED, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_PRESSING, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_RELEASED, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_PRESS_LOST, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_CLICKED, h);
}

static lv_obj_t *make_wedge_arc(lv_obj_t *parent, int a0, int a1, int width, lv_color_t color)
{
	lv_obj_t *arc = lv_arc_create(parent);

	lv_obj_set_size(arc, WHEEL_OUT_R * 2, WHEEL_OUT_R * 2);
	lv_obj_align(arc, LV_ALIGN_CENTER, 0, WHEEL_CY - SCR_R);
	lv_arc_set_bg_angles(arc, a0, a1);
	lv_arc_set_angles(arc, 0, 0);
	lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
	lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
	lv_obj_set_style_arc_color(arc, color, LV_PART_MAIN);
	lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
	lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_INDICATOR);
	lv_obj_set_clickable(arc, false);
	return arc;
}

static void build_wheel(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);

	for (size_t i = 0; i < sizeof(wheel_slots) / sizeof(wheel_slots[0]); i++) {
		h->arcs[i] = make_wedge_arc(wrap, wheel_slots[i].a0, wheel_slots[i].a1,
					    WHEEL_OUT_R - WHEEL_IN_R, lv_color_hex(0x262626));
		if (wheel_slots[i].accent)
			h->accent_arc = make_wedge_arc(wrap, wheel_slots[i].a0, wheel_slots[i].a1, 3, app.accent);
	}

	/* Clickable center hub for Jump Back In. */
	make_jump_circle(h, wrap, 0, WHEEL_CY - SCR_R, (WHEEL_IN_R - 4) * 2);

	/* Transparent interior buttons carry icon/label & focus; h->scr polar fallback covers the rest of each wedge. */
	for (size_t i = 0; i < sizeof(wheel_slots) / sizeof(wheel_slots[0]); i++) {
		int idx = wheel_slots[i].tile;
		const struct tile *t = &tiles[idx];
		lv_obj_t *b = lv_button_create(wrap), *icon, *label;

		lv_obj_remove_style_all(b);
		lv_obj_set_size(b, 76, 56);
		lv_obj_align(b, LV_ALIGN_CENTER, wheel_slots[i].dx, wheel_slots[i].dy);
		lv_obj_set_user_data(b, (void *)(uintptr_t)i);
		add_wheel_events(b, h);
		icon = ui_label(b, app.font.icon, t->sym);
		lv_obj_align(icon, LV_ALIGN_CENTER, wheel_slots[i].accent ? 2 : 0, -12);
		h->icons[idx] = icon;
		label = ui_label(b, app.font.s, t->label);
		lv_obj_align(label, LV_ALIGN_CENTER, 0, 12);
		lv_obj_set_style_text_color(label, lv_color_white(), 0);
	}
	h->body = wrap;
}

static void rebuild(struct home *h, enum home_layout layout)
{
	h->pressed_wedge = -1;
	h->lit_wedge = -1;
	h->accent_border = NULL;
	h->accent_arc = NULL;
	memset(h->icons, 0, sizeof(h->icons));
	memset(h->arcs, 0, sizeof(h->arcs));
	if (h->body)
		lv_obj_delete(h->body);
	h->layout = layout;
	switch (layout) {
	case HL_RING:
		build_ring(h);
		break;
	case HL_DIAL:
		build_dial(h);
		break;
	case HL_PILLS:
		build_pills(h);
		break;
	case HL_WHEEL:
		build_wheel(h);
		break;
	default:
		build_grid(h);
		break;
	}
	update_accent(h);
}

static void on_event(uint32_t evs, void *ctx)
{
	struct home *h = ctx;
	enum home_layout layout = current_layout();

	(void)evs;
	if (layout != h->layout)
		rebuild(h, layout);
	else
		update_accent(h);
}

static void on_delete(lv_event_t *e)
{
	free(lv_event_get_user_data(e));
}

static lv_obj_t *create(void *arg)
{
	struct home *h = calloc(1, sizeof(*h));

	(void)arg;
	if (!h)
		return NULL;
	h->scr = ui_screen("", NULL);
	lv_obj_set_user_data(h->scr, h);
	h->pressed_wedge = -1;
	h->lit_wedge = -1;
	add_wheel_events(h->scr, h);
	rebuild(h, current_layout());
	app_listen(h->scr, EV_COVER | EV_SETTINGS, on_event, h);
	lv_obj_add_event_cb(h->scr, on_delete, LV_EVENT_DELETE, h);
	return h->scr;
}

static void shown(lv_obj_t *scr)
{
	update_accent(lv_obj_get_user_data(scr));
}

const struct screen_ops scr_home = { .name = "home", .create = create, .shown = shown };

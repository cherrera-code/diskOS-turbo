#include "ui.h"

#include <stdlib.h>
#include <string.h>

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

struct home {
	lv_obj_t *icons[N_TILES + 1];
};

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
}

static void on_event(uint32_t evs, void *ctx)
{
	(void)evs;
	update_accent(ctx);
}

static void on_delete(lv_event_t *e)
{
	free(lv_event_get_user_data(e));
}

static lv_obj_t *create(void *arg)
{
	struct home *h = calloc(1, sizeof(*h));
	lv_obj_t *scr = ui_screen("", NULL), *pill, *grid, *icon, *label;

	(void)arg;
	lv_obj_set_user_data(scr, h);

	pill = lv_button_create(scr);
	lv_obj_set_size(pill, 186, 34);
	lv_obj_set_style_radius(pill, 17, 0);
	lv_obj_set_style_shadow_width(pill, 0, 0);
	lv_obj_set_style_bg_color(pill, lv_color_hex(0x262626), 0);
	lv_obj_set_style_pad_hor(pill, 12, 0);
	lv_obj_set_style_pad_ver(pill, 0, 0);
	lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(pill, 8, 0);
	lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 38);
	lv_obj_add_event_cb(pill, on_jump, LV_EVENT_CLICKED, NULL);
	icon = ui_label(pill, &lv_font_montserrat_16, LV_SYMBOL_REFRESH);
	h->icons[N_TILES] = icon;
	label = ui_label(pill, app.font.s, "Jump Back In");
	lv_obj_set_style_text_color(label, lv_color_white(), 0);

	grid = lv_obj_create(scr);
	lv_obj_remove_style_all(grid);
	lv_obj_set_size(grid, 260, 220);
	lv_obj_align(grid, LV_ALIGN_CENTER, 0, 20);
	lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
	lv_obj_set_scrollable(grid, false);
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
	update_accent(h);
	app_listen(scr, EV_COVER | EV_SETTINGS, on_event, h);
	lv_obj_add_event_cb(scr, on_delete, LV_EVENT_DELETE, h);
	return scr;
}

static void shown(lv_obj_t *scr)
{
	update_accent(lv_obj_get_user_data(scr));
}

const struct screen_ops scr_home = { .name = "home", .create = create, .shown = shown };

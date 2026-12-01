#include "ui.h"

#include <disc/paths.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct credit {
	char *title, *sub, *details;
};

struct credits {
	lv_obj_t *scr, *list;
	struct credit *v;
	int n;
};

static const char *file_of(const char *which)
{
	return disc_share_path(!strcmp(which, "blobs") ? "blobs.tsv" : "packages.tsv");
}

static char *field(char **s)
{
	char *f = *s, *tab;

	if (!f)
		return strdup("");
	tab = strchr(f, '\t');
	*s = tab ? tab + 1 : NULL;
	if (tab)
		*tab = 0;
	return strdup(f);
}

static void unescape(char *s)
{
	char *w = s;

	for (; *s; s++)
		if (s[0] == '\\' && s[1] == 'n') {
			*w++ = '\n';
			s++;
		} else {
			*w++ = *s;
		}
	*w = 0;
}

static void load(struct credits *c, const char *path)
{
	FILE *f = fopen(path, "r");
	char *line = NULL;
	size_t cap = 0;
	ssize_t len;

	while (f && (len = getline(&line, &cap, f)) > 0) {
		char *s = line;
		struct credit *e;

		line[strcspn(line, "\r\n")] = 0;
		if (!line[0] || line[0] == '#')
			continue;
		c->v = realloc(c->v, (c->n + 1) * sizeof(*c->v));
		e = &c->v[c->n++];
		e->title = field(&s);
		e->sub = field(&s);
		e->details = field(&s);
		unescape(e->details);
	}
	free(line);
	if (f)
		fclose(f);
}

static void unload(struct credits *c)
{
	for (int i = 0; i < c->n; i++) {
		free(c->v[i].title);
		free(c->v[i].sub);
		free(c->v[i].details);
	}
	free(c->v);
}

int about_entries(const char *which)
{
	struct credits c = { 0 };

	load(&c, file_of(which));
	unload(&c);
	return c.n;
}

static int count(void *ctx)
{
	return ((struct credits *)ctx)->n;
}

static void row(void *ctx, int idx, struct vrow *r)
{
	struct credit *e = &((struct credits *)ctx)->v[idx];

	snprintf(r->text, sizeof(r->text), "%s", e->title);
	snprintf(r->sub, sizeof(r->sub), "%s", e->sub);
	if (e->details[0])
		r->icon = LV_SYMBOL_RIGHT;
}

static void click(void *ctx, int idx)
{
	struct credit *e = &((struct credits *)ctx)->v[idx];

	if (e->details[0])
		ui_info(e->title, e->details);
}

static const struct vlist_ops ops = { .count = count, .row = row, .click = click };

static void on_delete(lv_event_t *e)
{
	struct credits *c = lv_event_get_user_data(e);

	unload(c);
	free(c);
}

static lv_obj_t *create(void *arg)
{
	struct credits *c = calloc(1, sizeof(*c));
	const char *which = arg;

	load(c, file_of(which));
	c->scr = ui_screen(!strcmp(which, "blobs") ? "Stock firmware" : "Open source", NULL);
	c->list = vlist_create(c->scr, &ops, c);
	lv_obj_set_size(c->list, SCR_W, SCR_H - CONTENT_Y);
	lv_obj_set_pos(c->list, 0, CONTENT_Y);
	vlist_set_empty(c->list, "List not found");
	vlist_reload(c->list);
	lv_obj_add_event_cb(c->scr, on_delete, LV_EVENT_DELETE, c);
	return c->scr;
}

const struct screen_ops scr_credits = { .name = "credits", .create = create };

void about_qr(void)
{
	lv_obj_t *root = ui_modal(NULL, NULL), *qr, *l;

	qr = lv_qrcode_create(root);
	lv_qrcode_set_size(qr, 180);
	lv_qrcode_set_dark_color(qr, lv_color_black());
	lv_qrcode_set_light_color(qr, lv_color_white());
	lv_qrcode_set_quiet_zone(qr, true);
	lv_qrcode_update(qr, "https://" DISCFW_REPO, strlen("https://" DISCFW_REPO));
	lv_obj_align(qr, LV_ALIGN_CENTER, 0, -18);
	l = ui_label(root, app.font.s, DISCFW_REPO);
	lv_obj_align(l, LV_ALIGN_CENTER, 0, 96);
}

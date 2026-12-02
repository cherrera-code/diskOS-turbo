#include "discsys.h"

#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>

#define SPS_NAME "org.gnome.ShairportSync"
#define SPS_PATH "/org/gnome/ShairportSync"
#define RC_IFACE SPS_NAME ".RemoteControl"
#define CALL_MS 5000
#define LINK_POLL_S 2

static GDBusProxy *core, *rc;
static bool fake;

static void prop_str(GDBusProxy *p, const char *name, char *out, size_t len)
{
	GVariant *v = p ? g_dbus_proxy_get_cached_property(p, name) : NULL;

	snprintf(out, len, "%s", v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) ? g_variant_get_string(v, NULL) : "");
	if (v)
		g_variant_unref(v);
}

static bool prop_bool(GDBusProxy *p, const char *name)
{
	GVariant *v = p ? g_dbus_proxy_get_cached_property(p, name) : NULL;
	bool on = v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(v);

	if (v)
		g_variant_unref(v);
	return on;
}

static void meta_str(GVariant *m, const char *key, char *out, size_t len)
{
	GVariant *v = m ? g_variant_lookup_value(m, key, NULL) : NULL;

	out[0] = 0;
	if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING)) {
		snprintf(out, len, "%s", g_variant_get_string(v, NULL));
	} else if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING_ARRAY)) {
		const gchar **s = g_variant_get_strv(v, NULL);
		snprintf(out, len, "%s", s && s[0] ? s[0] : "");
		g_free(s);
	}
	if (v)
		g_variant_unref(v);
}

void airplay_fields(struct kvbuf *b)
{
	kv_str(b, "apstate", sys.ap.state);
	kv_str(b, "apclient", sys.ap.client);
	kv_str(b, "aptitle", sys.ap.title);
	kv_str(b, "apartist", sys.ap.artist);
	kv_str(b, "apalbum", sys.ap.album);
	kv_int(b, "apremote", sys.ap.remote);
	kv_str(b, "apname", sys.ap.name);
	kv_str(b, "apssid", sys.ap.ssid);
	kv_str(b, "apip", sys.ap.ip);
}

static void announce(void)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, "!airplay");
	airplay_fields(&b);
	ev_kv(&b);
}

static void update(struct airplay *a)
{
	bool was_active = sys.ap.active;

	if (!memcmp(a, &sys.ap, sizeof(*a)))
		return;
	if (strcmp(a->state, sys.ap.state) || strcmp(a->client, sys.ap.client))
		logmsg(LOG_INFO, "airplay: %s%s%s", a->state, a->client[0] ? " from " : "", a->client);
	sys.ap = *a;
	announce();
	if (was_active != a->active)
		power_on_play_state();
}

static void scan(void)
{
	struct airplay a;
	char ps[24];
	GVariant *m;

	memset(&a, 0, sizeof(a));
	if (fake) {
		a = sys.ap;
	} else {
		a.active = prop_bool(core, "Active");
		prop_str(core, "ServiceName", a.name, sizeof(a.name));
		prop_str(rc, "PlayerState", ps, sizeof(ps));
		prop_str(rc, "ClientName", a.client, sizeof(a.client));
		a.remote = prop_bool(rc, "Available");
		m = rc ? g_dbus_proxy_get_cached_property(rc, "Metadata") : NULL;
		meta_str(m, "xesam:title", a.title, sizeof(a.title));
		meta_str(m, "xesam:artist", a.artist, sizeof(a.artist));
		meta_str(m, "xesam:album", a.album, sizeof(a.album));
		if (m)
			g_variant_unref(m);
		snprintf(a.state, sizeof(a.state), "%s", !strcmp(ps, "Playing") ? "playing" : !strcmp(ps, "Paused") ? "paused" : "idle");
	}
	wifi_link(a.ssid, sizeof(a.ssid), a.ip, sizeof(a.ip));
	update(&a);
}

static void on_props(GDBusProxy *p, GVariant *changed, GStrv invalidated, gpointer data)
{
	(void)p;
	(void)changed;
	(void)invalidated;
	(void)data;
	scan();
}

static void on_owner(GObject *o, GParamSpec *ps, gpointer data)
{
	char *owner = g_dbus_proxy_get_name_owner(G_DBUS_PROXY(o));

	(void)ps;
	(void)data;
	if (G_DBUS_PROXY(o) == core)
		logmsg(LOG_INFO, "airplay: shairport-sync %s", owner ? "up" : "gone");
	g_free(owner);
	scan();
}

static void proxy_ready(GObject *src, GAsyncResult *res, gpointer data)
{
	GDBusProxy **slot = data;
	GError *e = NULL;

	(void)src;
	if (!(*slot = g_dbus_proxy_new_for_bus_finish(res, &e))) {
		logmsg(LOG_ERR, "airplay: %s", e->message);
		g_error_free(e);
		return;
	}
	g_signal_connect(*slot, "g-properties-changed", G_CALLBACK(on_props), NULL);
	g_signal_connect(*slot, "notify::g-name-owner", G_CALLBACK(on_owner), NULL);
	scan();
}

static gboolean link_poll(gpointer data)
{
	(void)data;
	scan();
	return G_SOURCE_CONTINUE;
}

static void call_done(GObject *src, GAsyncResult *res, gpointer data)
{
	GError *e = NULL;
	GVariant *r = g_dbus_proxy_call_finish(G_DBUS_PROXY(src), res, &e);

	if (r)
		g_variant_unref(r);
	if (e) {
		logmsg(LOG_WARNING, "airplay: %s: %s", (const char *)data, e->message);
		g_error_free(e);
	}
}

static void fake_call(const char *m)
{
	logmsg(LOG_INFO, "airplay: fake %s", m);
	if (!strcmp(m, "DropSession")) {
		snprintf(sys.ap.state, sizeof(sys.ap.state), "idle");
		sys.ap.client[0] = sys.ap.title[0] = sys.ap.artist[0] = sys.ap.album[0] = 0;
		sys.ap.remote = false;
	} else if (!strcmp(m, "Pause") || (!strcmp(m, "PlayPause") && !strcmp(sys.ap.state, "playing"))) {
		snprintf(sys.ap.state, sizeof(sys.ap.state), "paused");
	} else if (!strcmp(m, "Play") || !strcmp(m, "PlayPause")) {
		snprintf(sys.ap.state, sizeof(sys.ap.state), "playing");
	}
	sys.ap.active = strcmp(sys.ap.state, "idle") != 0;
	announce();
	power_on_play_state();
}

void airplay_action(const char *a)
{
	const char *m = !strcmp(a, "next") ? "Next" : !strcmp(a, "prev") ? "Previous" : !strcmp(a, "pause") ? "Pause" : "PlayPause";

	if (!strcmp(a, "stop")) {
		logmsg(LOG_INFO, "airplay: dropping the session");
		if (fake)
			fake_call("DropSession");
		else if (core)
			g_dbus_proxy_call(core, "DropSession", NULL, G_DBUS_CALL_FLAGS_NONE, CALL_MS, NULL, call_done, "DropSession");
		return;
	}
	if (!sys.ap.remote) {
		if (strcmp(a, "pause"))
			ev_toast("Control playback on the Mac or iPhone");
		return;
	}
	if (fake)
		fake_call(m);
	else if (rc)
		g_dbus_proxy_call(rc, m, NULL, G_DBUS_CALL_FLAGS_NONE, CALL_MS, NULL, call_done, (gpointer)m);
}

bool airplay_playing(void)
{
	return !strcmp(sys.ap.state, "playing");
}

static void fake_start(const char *line)
{
	char client[64] = "";

	kv_word(line, 3, client, sizeof(client));
	snprintf(sys.ap.client, sizeof(sys.ap.client), "%s", client[0] ? client : "Fake Mac");
	snprintf(sys.ap.state, sizeof(sys.ap.state), "playing");
	sys.ap.active = true;
	announce();
	power_on_play_state();
}

static void fake_meta(const char *line)
{
	kv_get(line, "title", sys.ap.title, sizeof(sys.ap.title));
	kv_get(line, "artist", sys.ap.artist, sizeof(sys.ap.artist));
	kv_get(line, "album", sys.ap.album, sizeof(sys.ap.album));
	announce();
}

int airplay_command(const char *verb, const char *line, struct kvbuf *out, char *err, size_t errlen)
{
	char what[16] = "", arg[32] = "";
	struct kvbuf b;

	if (sys.mode != MODE_AIRPLAY) {
		snprintf(err, errlen, "not in AirPlay mode");
		return -1;
	}
	if (!verb[0] || !strcmp(verb, "status")) {
		kv_init(&b);
		kv_raw(&b, "=");
		airplay_fields(&b);
		kv_end(&b);
		kv_append(out, b.s);
		kv_free(&b);
		return 0;
	}
	if (!fake || strcmp(verb, "fake")) {
		snprintf(err, errlen, "usage: airplay [status]%s", fake ? " | fake start [NAME]|stop|remote 0|1|meta title= artist= album=" : "");
		return -1;
	}
	kv_word(line, 2, what, sizeof(what));
	kv_word(line, 3, arg, sizeof(arg));
	if (!strcmp(what, "start"))
		fake_start(line);
	else if (!strcmp(what, "stop"))
		fake_call("DropSession");
	else if (!strcmp(what, "remote")) {
		sys.ap.remote = atoi(arg) != 0;
		announce();
	} else if (!strcmp(what, "meta"))
		fake_meta(line);
	else {
		snprintf(err, errlen, "usage: airplay fake start [NAME]|stop|remote 0|1|meta title= artist= album=");
		return -1;
	}
	return 0;
}

void airplay_init(void)
{
	if (sys.mode != MODE_AIRPLAY)
		return;
	snprintf(sys.ap.state, sizeof(sys.ap.state), "idle");
	fake = sys.fake_hw && !getenv("DISC_AIRPLAY_DBUS");
	if (fake) {
		snprintf(sys.ap.name, sizeof(sys.ap.name), "Snowsky Disc FAKE");
	} else {
		g_dbus_proxy_new_for_bus(G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, SPS_NAME, SPS_PATH, SPS_NAME,
					 NULL, proxy_ready, &core);
		g_dbus_proxy_new_for_bus(G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, SPS_NAME, SPS_PATH, RC_IFACE,
					 NULL, proxy_ready, &rc);
	}
	scan();
	g_timeout_add_seconds(LINK_POLL_S, link_poll, NULL);
}

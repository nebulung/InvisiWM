// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "media.h"

#include <stdio.h>
#include <string.h>

#define PREFIX "org.mpris.MediaPlayer2"
#define PATH "/org/mpris/MediaPlayer2"
#define PLAYER PREFIX ".Player"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define BUS "org.freedesktop.DBus"
/* How long a player may take to answer, in ms. One that hangs is left out,
 * and holds nothing up. */
#define PATIENCE 1500

static struct {
	bool on;
	void (*changed)(void);
	GDBusConnection *bus;
	GCancellable *cancel;    /* what is being waited for, while on */
	guint names, properties; /* signal subscriptions */
	struct media_player players[MEDIA_PLAYERS];
	int nplayers;
	unsigned turn;
} m;

/* ---- What a player says --------------------------------------------------- */

/* One line, whole characters only. GVariant's strings are valid UTF-8. */
static void copy_line(char *out, size_t size, const char *text) {
	while (*text == ' ') {
		text++;
	}
	g_strlcpy(out, text, size);
	const char *end;
	if (!g_utf8_validate(out, -1, &end)) {
		out[end - out] = '\0';
	}
	for (char *c = out; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			*c = ' ';
		}
	}
	g_strchomp(out);
}

static bool flag(GVariant *props, const char *name, bool otherwise) {
	gboolean b;
	return g_variant_lookup(props, name, "b", &b) ? b : otherwise;
}

bool media_parse(GVariant *props, struct media_player *out) {
	out->title[0] = out->artist[0] = '\0';
	const char *status = "";
	g_variant_lookup(props, "PlaybackStatus", "&s", &status);
	out->playing = strcmp(status, "Playing") == 0;
	out->stopped = !out->playing && strcmp(status, "Paused") != 0;
	GVariant *meta = g_variant_lookup_value(props, "Metadata",
		G_VARIANT_TYPE_VARDICT);
	if (meta) {
		const char *text;
		if (g_variant_lookup(meta, "xesam:title", "&s", &text)) {
			copy_line(out->title, sizeof(out->title), text);
		}
		GVariant *artists = g_variant_lookup_value(meta, "xesam:artist",
			G_VARIANT_TYPE_STRING_ARRAY);
		if (artists && g_variant_n_children(artists) > 0) {
			g_variant_get_child(artists, 0, "&s", &text);
			copy_line(out->artist, sizeof(out->artist), text);
		}
		if (artists) {
			g_variant_unref(artists);
		}
		if (!out->title[0] &&
				g_variant_lookup(meta, "xesam:url", "&s", &text)) {
			/* A file with no title: its name. */
			char *plain = g_uri_unescape_string(text, NULL);
			const char *slash = plain ? strrchr(plain, '/') : NULL;
			if (slash && g_utf8_validate(slash, -1, NULL)) {
				copy_line(out->title, sizeof(out->title), slash + 1);
			}
			g_free(plain);
		}
		g_variant_unref(meta);
	}
	bool control = flag(props, "CanControl", true);
	out->can[MEDIA_PREVIOUS] = control && flag(props, "CanGoPrevious", false);
	out->can[MEDIA_NEXT] = control && flag(props, "CanGoNext", false);
	out->can[MEDIA_PLAY] = control && (out->playing ?
		flag(props, "CanPause", true) : flag(props, "CanPlay", true));
	return !out->stopped || out->title[0];
}

const struct media_player *media_pick(const struct media_player *p, int n) {
	const struct media_player *best = NULL;
	for (int i = 0; i < n; i++) {
		int a = p[i].playing ? 2 : !p[i].stopped;
		int b = !best ? -1 : best->playing ? 2 : !best->stopped;
		if (a > b || (a == b && p[i].turn > best->turn)) {
			best = &p[i];
		}
	}
	return best;
}

/* A player's name on the bus. playerctld only repeats the others. */
static bool is_player(const char *name) {
	return g_str_has_prefix(name, PREFIX ".") &&
		strcmp(name, PREFIX ".playerctld") != 0;
}

/* ---- Watching them -------------------------------------------------------- */

static struct media_player *find(const char *owner) {
	for (int i = 0; i < m.nplayers; i++) {
		if (strcmp(m.players[i].owner, owner) == 0) {
			return &m.players[i];
		}
	}
	return NULL;
}

static void drop(const char *owner) {
	struct media_player *p = find(owner);
	if (p) {
		*p = m.players[--m.nplayers];
		m.changed();
	}
}

static void got_properties(GObject *source, GAsyncResult *res,
		gpointer data) {
	char *owner = data;
	GError *error = NULL;
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, &error);
	bool cancelled = g_error_matches(error, G_IO_ERROR,
		G_IO_ERROR_CANCELLED);
	g_clear_error(&error);
	if (cancelled || !m.on) {
		/* The panel closed, or closed and opened again. */
	} else if (!reply) {
		drop(owner);
	} else {
		struct media_player now = {0};
		GVariant *props = g_variant_get_child_value(reply, 0);
		bool any = media_parse(props, &now);
		g_variant_unref(props);
		struct media_player *p = find(owner);
		if (!any) {
			drop(owner);
		} else if (p || m.nplayers < MEDIA_PLAYERS) {
			g_strlcpy(now.owner, owner, sizeof(now.owner));
			now.turn = p ? p->turn : 0;
			if (now.playing && !(p && p->playing)) {
				now.turn = ++m.turn;
			}
			if (!p) {
				p = &m.players[m.nplayers++];
				*p = (struct media_player){0};
			}
			if (memcmp(p, &now, sizeof(now)) != 0) {
				*p = now;
				m.changed();
			}
		}
	}
	if (reply) {
		g_variant_unref(reply);
	}
	g_free(owner);
}

static void ask(const char *owner) {
	if (strlen(owner) < sizeof(m.players[0].owner)) {
		g_dbus_connection_call(m.bus, owner, PATH, PROPERTIES, "GetAll",
			g_variant_new("(s)", PLAYER), G_VARIANT_TYPE("(a{sv})"),
			G_DBUS_CALL_FLAGS_NO_AUTO_START, PATIENCE, m.cancel,
			got_properties, g_strdup(owner));
	}
}

static void got_owner(GObject *source, GAsyncResult *res, gpointer data) {
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	if (reply) {
		const char *owner;
		g_variant_get(reply, "(&s)", &owner);
		if (m.on) {
			ask(owner);
		}
		g_variant_unref(reply);
	}
}

static void got_names(GObject *source, GAsyncResult *res, gpointer data) {
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	if (!reply) {
		return;
	}
	GVariantIter *names;
	const char *name;
	int n = 0;
	g_variant_get(reply, "(as)", &names);
	while (m.on && g_variant_iter_next(names, "&s", &name)) {
		if (is_player(name) && n++ < MEDIA_PLAYERS) {
			g_dbus_connection_call(m.bus, BUS, "/org/freedesktop/DBus", BUS,
				"GetNameOwner", g_variant_new("(s)", name),
				G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, PATIENCE,
				m.cancel, got_owner, NULL);
		}
	}
	g_variant_iter_free(names);
	g_variant_unref(reply);
}

static void owner_changed(GDBusConnection *bus, const char *sender,
		const char *path, const char *interface, const char *signal,
		GVariant *args, gpointer data) {
	const char *name, *before, *after;
	if (!m.on || !g_variant_is_of_type(args, G_VARIANT_TYPE("(sss)"))) {
		return;
	}
	g_variant_get(args, "(&s&s&s)", &name, &before, &after);
	if (!is_player(name)) {
		return;
	}
	if (before[0]) {
		drop(before);
	}
	if (after[0]) {
		ask(after);
	}
}

/* Asked again rather than read from the signal, which may only say that
 * something is out of date. */
static void properties_changed(GDBusConnection *bus, const char *sender,
		const char *path, const char *interface, const char *signal,
		GVariant *args, gpointer data) {
	if (m.on && sender) {
		ask(sender);
	}
}

static void start(void) {
	m.names = g_dbus_connection_signal_subscribe(m.bus, BUS, BUS,
		"NameOwnerChanged", "/org/freedesktop/DBus", PREFIX,
		G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE, owner_changed, NULL, NULL);
	m.properties = g_dbus_connection_signal_subscribe(m.bus, NULL, PROPERTIES,
		"PropertiesChanged", PATH, PLAYER, G_DBUS_SIGNAL_FLAGS_NONE,
		properties_changed, NULL, NULL);
	g_dbus_connection_call(m.bus, BUS, "/org/freedesktop/DBus", BUS,
		"ListNames", NULL, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE,
		PATIENCE, m.cancel, got_names, NULL);
}

static void got_bus(GObject *source, GAsyncResult *res, gpointer data) {
	GDBusConnection *bus = g_bus_get_finish(res, NULL);
	if (!bus) {
		return;
	}
	if (m.bus) {
		g_object_unref(bus); /* opened, closed and opened again */
		return;
	}
	m.bus = bus;
	if (m.on) {
		start();
	}
}

void media_watch(bool on, void (*changed)(void)) {
	if (on == m.on) {
		return;
	}
	m.on = on;
	m.changed = changed;
	if (on) {
		m.cancel = g_cancellable_new();
		if (m.bus) {
			start();
		} else {
			g_bus_get(G_BUS_TYPE_SESSION, NULL, got_bus, NULL);
		}
		return;
	}
	g_cancellable_cancel(m.cancel);
	g_clear_object(&m.cancel);
	if (m.names) {
		g_dbus_connection_signal_unsubscribe(m.bus, m.names);
		g_dbus_connection_signal_unsubscribe(m.bus, m.properties);
		m.names = m.properties = 0;
	}
	m.nplayers = 0;
}

const struct media_player *media_now(void) {
	return media_pick(m.players, m.nplayers);
}

static const char *const methods[MEDIA_BUTTONS] = {
	[MEDIA_PREVIOUS] = "Previous",
	[MEDIA_PLAY] = "PlayPause",
	[MEDIA_NEXT] = "Next",
};

void media_press(const struct media_player *p, enum media_button button) {
	if (m.bus && p->owner[0] && p->can[button]) {
		g_dbus_connection_call(m.bus, p->owner, PATH, PLAYER, methods[button],
			NULL, NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, PATIENCE, NULL, NULL,
			NULL);
	}
}

/* ---- For the menu --------------------------------------------------------- */

/* Without a history, the first that plays, or else is paused. */
static GDBusConnection *read_now(struct media_player *out) {
	GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	GVariant *reply = bus ? g_dbus_connection_call_sync(bus, BUS,
		"/org/freedesktop/DBus", BUS, "ListNames", NULL,
		G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, PATIENCE, NULL,
		NULL) : NULL;
	struct media_player all[MEDIA_PLAYERS] = {0};
	int n = 0;
	/* The menu gives up after a while: all of them together in PATIENCE. */
	gint64 end = g_get_monotonic_time() + PATIENCE * 1000;
	if (reply) {
		GVariantIter *names;
		const char *name;
		g_variant_get(reply, "(as)", &names);
		while (n < MEDIA_PLAYERS && g_variant_iter_next(names, "&s", &name)) {
			int left = (int)((end - g_get_monotonic_time()) / 1000);
			if (!is_player(name) || strlen(name) >= sizeof(all[n].owner) ||
					left <= 0) {
				continue;
			}
			GVariant *r = g_dbus_connection_call_sync(bus, name, PATH,
				PROPERTIES, "GetAll", g_variant_new("(s)", PLAYER),
				G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
				left, NULL, NULL);
			if (!r) {
				continue;
			}
			GVariant *props = g_variant_get_child_value(r, 0);
			if (media_parse(props, &all[n])) {
				g_strlcpy(all[n].owner, name, sizeof(all[n].owner));
				n++;
			}
			g_variant_unref(props);
			g_variant_unref(r);
		}
		g_variant_iter_free(names);
		g_variant_unref(reply);
	}
	const struct media_player *best = media_pick(all, n);
	if (!best) {
		g_clear_object(&bus);
		return NULL;
	}
	*out = *best;
	return bus;
}

bool media_read_now(struct media_player *out) {
	GDBusConnection *bus = read_now(out);
	if (!bus) {
		return false;
	}
	g_object_unref(bus);
	return true;
}

bool media_press_now(enum media_button button) {
	struct media_player p;
	GDBusConnection *bus = read_now(&p);
	if (!bus) {
		return false;
	}
	GVariant *r = p.can[button] ? g_dbus_connection_call_sync(bus, p.owner,
		PATH, PLAYER, methods[button], NULL, NULL,
		G_DBUS_CALL_FLAGS_NO_AUTO_START, PATIENCE, NULL, NULL) : NULL;
	bool ok = r != NULL;
	if (r) {
		g_variant_unref(r);
	}
	g_object_unref(bus);
	return ok;
}

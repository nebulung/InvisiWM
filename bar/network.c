// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "network.h"

#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_SETTINGS NM ".Settings.Connection"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define OBJECTS "org.freedesktop.DBus.ObjectManager"
#define SAVED 128
#define TIMEOUT 5000

/* An access point's flags, NM80211ApFlags and NM80211ApSecurityFlags. */
#define AP_PRIVACY 0x1
#define KEY_PSK 0x100
#define KEY_8021X 0x200
#define KEY_SAE 0x400

/* ---- The list ----------------------------------------------------------- */

/* One object's properties on iface, or NULL. */
static GVariant *props_of(GVariant *object, const char *iface) {
	return g_variant_lookup_value(object, iface, G_VARIANT_TYPE_VARDICT);
}

static GVariant *object_props(GVariant *objects, const char *path,
		const char *iface) {
	GVariant *object = g_variant_lookup_value(objects, path,
		G_VARIANT_TYPE("a{sa{sv}}"));
	GVariant *props = object ? props_of(object, iface) : NULL;
	if (object) {
		g_variant_unref(object);
	}
	return props;
}

static bool flag(GVariant *props, const char *key) {
	gboolean v = false;
	g_variant_lookup(props, key, "b", &v);
	return v;
}

static guint32 number(GVariant *props, const char *key) {
	guint32 v = 0;
	g_variant_lookup(props, key, "u", &v);
	return v;
}

/* A path or a string, "/" being none. */
static void text(GVariant *props, const char *key, char *out, size_t size) {
	GVariant *v = g_variant_lookup_value(props, key, NULL);
	const char *s = "";
	if (v && (g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) ||
			g_variant_is_of_type(v, G_VARIANT_TYPE_OBJECT_PATH))) {
		s = g_variant_get_string(v, NULL);
	}
	snprintf(out, size, "%s", strcmp(s, "/") == 0 ? "" : s);
	if (v) {
		g_variant_unref(v);
	}
}

/* A network's name, which may be any bytes. */
static void ssid(GVariant *dict, const char *key, char *out, size_t size) {
	out[0] = '\0';
	GVariant *v = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_BYTESTRING);
	if (v) {
		gsize n;
		const char *bytes = g_variant_get_fixed_array(v, &n, 1);
		char *valid = g_utf8_make_valid(bytes ? bytes : "",
			bytes ? (gssize)strnlen(bytes, n) : 0);
		for (char *c = valid; *c; c++) {
			*c = (unsigned char)*c < 0x20 || *c == 0x7f ? ' ' : *c;
		}
		snprintf(out, size, "%s", valid);
		g_free(valid);
		g_variant_unref(v);
	}
}

/* One more of the list; or, for a Wi-Fi network already in it from another
 * access point, that one if this is no better. */
static struct network *slot(struct network_list *out, enum network_kind kind,
		const char *name, int strength) {
	int weakest = -1;
	for (int i = 0; i < out->count; i++) {
		struct network *n = &out->n[i];
		if (n->kind != NETWORK_WIFI) {
			continue;
		}
		if (kind == NETWORK_WIFI && strcmp(n->name, name) == 0) {
			return n->active || n->busy || n->strength >= strength ? NULL : n;
		}
		if (!n->active && !n->busy && (weakest < 0 ||
				n->strength < out->n[weakest].strength)) {
			weakest = i;
		}
	}
	if (out->count < NETWORKS) {
		return &out->n[out->count++];
	}
	return weakest >= 0 && (kind != NETWORK_WIFI ||
		out->n[weakest].strength < strength) ? &out->n[weakest] : NULL;
}

/* The active connection that uses device (or connection, for a VPN). */
static void find_live(GVariant *objects, struct network *n,
		const char *device, const char *connection) {
	GVariantIter iter;
	const char *path;
	GVariant *object;
	g_variant_iter_init(&iter, objects);
	while (g_variant_iter_next(&iter, "{&o@a{sa{sv}}}", &path, &object)) {
		GVariant *a = props_of(object, NM ".Connection.Active");
		if (a) {
			char own[NETWORK_PATH];
			text(a, "Connection", own, sizeof(own));
			bool ours = connection && strcmp(own, connection) == 0;
			GVariant *devices = g_variant_lookup_value(a, "Devices",
				G_VARIANT_TYPE("ao"));
			for (gsize i = 0; device && devices && !flag(a, "Vpn") &&
					i < g_variant_n_children(devices); i++) {
				const char *d;
				g_variant_get_child(devices, i, "&o", &d);
				ours = ours || strcmp(d, device) == 0;
			}
			guint32 state = number(a, "State");
			if (ours && (state == 1 || state == 2)) {
				snprintf(n->live, sizeof(n->live), "%s", path);
				snprintf(n->connection, sizeof(n->connection), "%s", own);
				n->active = state == 2;
				n->busy = state == 1;
				if (n->kind != NETWORK_WIFI) {
					text(a, "Id", n->name, sizeof(n->name));
				}
			}
			if (devices) {
				g_variant_unref(devices);
			}
			g_variant_unref(a);
		}
		g_variant_unref(object);
	}
}

static void add_wifi(GVariant *objects, const char *device,
		GVariant *wireless, struct network_list *out) {
	struct network live = {.kind = NETWORK_WIFI};
	find_live(objects, &live, device, NULL);
	char active[NETWORK_PATH];
	text(wireless, "ActiveAccessPoint", active, sizeof(active));
	GVariant *aps = g_variant_lookup_value(wireless, "AccessPoints",
		G_VARIANT_TYPE("ao"));
	for (gsize i = 0; aps && i < g_variant_n_children(aps); i++) {
		const char *path;
		g_variant_get_child(aps, i, "&o", &path);
		GVariant *ap = object_props(objects, path, NM ".AccessPoint");
		if (!ap) {
			continue;
		}
		struct network n = {.kind = NETWORK_WIFI};
		ssid(ap, "Ssid", n.name, sizeof(n.name));
		guchar strength = 0;
		g_variant_lookup(ap, "Strength", "y", &strength);
		n.strength = strength > 100 ? 100 : strength;
		guint32 keys = number(ap, "WpaFlags") | number(ap, "RsnFlags");
		n.secure = keys & (KEY_PSK | KEY_SAE);
		n.sae = (keys & KEY_SAE) && !(keys & KEY_PSK);
		n.other = !n.secure && ((keys & KEY_8021X) ||
			(!keys && (number(ap, "Flags") & AP_PRIVACY)));
		snprintf(n.device, sizeof(n.device), "%s", device);
		snprintf(n.ap, sizeof(n.ap), "%s", path);
		if (strcmp(path, active) == 0 && live.live[0]) {
			n.active = live.active;
			n.busy = live.busy;
			memcpy(n.live, live.live, sizeof(n.live));
			memcpy(n.connection, live.connection, sizeof(n.connection));
			n.saved = true;
			for (int k = 0; k < out->count; k++) {
				if (out->n[k].kind == NETWORK_WIFI &&
						strcmp(out->n[k].name, n.name) == 0) {
					out->n[k].strength = -1;   /* this one, not that */
				}
			}
		}
		struct network *to = n.name[0] ?   /* else it hides its name */
			slot(out, NETWORK_WIFI, n.name, n.strength) : NULL;
		if (to) {
			*to = n;
		}
		g_variant_unref(ap);
	}
	if (aps) {
		g_variant_unref(aps);
	}
}

static int rank(const struct network *n) {
	return n->active ? 0 : n->busy ? 1 : n->saved ? 2 : 3;
}

/* Strengths change all the time: only big differences count, so lines keep
 * their places. */
static int order(const void *a, const void *b) {
	const struct network *x = a, *y = b;
	if (x->kind != y->kind) {
		return (int)x->kind - (int)y->kind;
	}
	if (rank(x) != rank(y)) {
		return rank(x) - rank(y);
	}
	int by = y->strength / 25 - x->strength / 25;
	return by ? by : strcasecmp(x->name, y->name);
}

void network_parse(GVariant *objects, const struct network_saved *saved,
		int nsaved, struct network_list *out) {
	*out = (struct network_list){0};
	if (!objects || !g_variant_is_of_type(objects,
			G_VARIANT_TYPE("a{oa{sa{sv}}}"))) {
		return;
	}
	GVariant *nm = object_props(objects, NM_PATH, NM);
	if (!nm) {
		return;
	}
	out->there = true;
	out->wifi_on = flag(nm, "WirelessEnabled");
	g_variant_unref(nm);
	GVariantIter iter;
	const char *path;
	GVariant *object;
	g_variant_iter_init(&iter, objects);
	while (g_variant_iter_next(&iter, "{&o@a{sa{sv}}}", &path, &object)) {
		GVariant *device = props_of(object, NM ".Device");
		GVariant *wireless = props_of(object, NM ".Device.Wireless");
		GVariant *wired = props_of(object, NM ".Device.Wired");
		if (device && wireless) {
			out->wifi = true;
			add_wifi(objects, path, wireless, out);
		} else if (device && wired && number(device, "State") >= 30) {
			/* Below that it has no cable, or isn't NetworkManager's. */
			struct network *n = slot(out, NETWORK_WIRED, "", 0);
			if (n) {
				*n = (struct network){.kind = NETWORK_WIRED, .saved = true};
				snprintf(n->name, sizeof(n->name), "Wired");
				snprintf(n->device, sizeof(n->device), "%s", path);
				find_live(objects, n, path, NULL);
			}
		}
		if (device) {
			g_variant_unref(device);
		}
		if (wireless) {
			g_variant_unref(wireless);
		}
		if (wired) {
			g_variant_unref(wired);
		}
		g_variant_unref(object);
	}
	for (int i = 0; i < nsaved; i++) {
		const struct network_saved *s = &saved[i];
		bool vpn = strcmp(s->type, "vpn") == 0 ||
			strcmp(s->type, "wireguard") == 0;
		struct network *n = vpn ? slot(out, NETWORK_VPN, s->name, 0) : NULL;
		if (n) {
			*n = (struct network){.kind = NETWORK_VPN, .saved = true};
			memcpy(n->name, s->name, sizeof(n->name));
			memcpy(n->connection, s->path, sizeof(n->connection));
			find_live(objects, n, NULL, s->path);
		}
		for (int k = 0; k < out->count && s->ssid[0]; k++) {
			n = &out->n[k];
			if (n->kind == NETWORK_WIFI && !n->live[0] &&
					strcmp(n->name, s->ssid) == 0) {
				n->saved = true;
				memcpy(n->connection, s->path, sizeof(n->connection));
			}
		}
	}
	qsort(out->n, (size_t)out->count, sizeof(out->n[0]), order);
}

/* ---- Keeping it fresh --------------------------------------------------- */

static struct {
	GDBusConnection *bus;
	bool on;
	void (*changed)(void);
	guint sub, soon;
	bool reading, again, scan;
	unsigned started;        /* how many times it was read */
	GVariant *objects;       /* while the names of new ones are asked for */
	int asking;
	struct network_saved saved[SAVED];
	int nsaved;
	struct network_list list;
	char error[200];
	/* The one being joined, until it is or isn't. */
	struct {
		char live[NETWORK_PATH], name[128];
		char fresh[NETWORK_PATH];    /* saved just for this; "" if before */
		unsigned from;               /* reads up to this one are too old */
	} trying;
} w;

static void read_again(void);

static void tell(void) {
	if (w.changed) {
		w.changed();
	}
}

/* What a call that failed says, without D-Bus's own words. */
static void failed(const char *what, GError *error) {
	g_dbus_error_strip_remote_error(error);
	snprintf(w.error, sizeof(w.error), "%s: %s", what, error->message);
	g_error_free(error);
}

static void call(const char *path, const char *iface, const char *method,
		GVariant *args, GAsyncReadyCallback done, gpointer data) {
	g_dbus_connection_call(w.bus, NM, path, iface, method, args, NULL,
		G_DBUS_CALL_FLAGS_NONE, TIMEOUT, NULL, done, data);
}

/* Whether the one being joined was, or wasn't. */
static void look_at_trying(GVariant *objects) {
	if (!w.trying.live[0] || w.started <= w.trying.from) {
		return;
	}
	GVariant *a = object_props(objects, w.trying.live,
		NM ".Connection.Active");
	guint32 state = a ? number(a, "State") : 4;
	if (a) {
		g_variant_unref(a);
	}
	if (state == 1) {
		return;
	}
	if (state != 2) {
		snprintf(w.error, sizeof(w.error), "Couldn't connect to %s%s",
			w.trying.name, w.trying.fresh[0] ?
			". Is the password right?" : "");
		if (w.trying.fresh[0]) {
			/* Else a wrong password would be kept, and used again. */
			call(w.trying.fresh, NM_SETTINGS, "Delete", NULL, NULL, NULL);
		}
	}
	memset(&w.trying, 0, sizeof(w.trying));
}

static void listen(void);

static void parsed(void) {
	look_at_trying(w.objects);
	network_parse(w.objects, w.saved, w.nsaved, &w.list);
	g_clear_pointer(&w.objects, g_variant_unref);
	w.reading = false;
	listen();
	if (w.scan) {
		w.scan = false;
		for (int i = 0; i < w.list.count; i++) {
			/* One card is all most have; more scan by themselves. */
			if (w.list.n[i].kind == NETWORK_WIFI) {
				GVariantBuilder none;
				g_variant_builder_init(&none, G_VARIANT_TYPE_VARDICT);
				call(w.list.n[i].device, NM ".Device.Wireless", "RequestScan",
					g_variant_new("(a{sv})", &none), NULL, NULL);
				break;
			}
		}
	}
	tell();
	if (w.again) {
		w.again = false;
		read_again();
	}
}

static void got_settings(GObject *source, GAsyncResult *res, gpointer data) {
	struct network_saved *s = data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	if (r && g_variant_is_of_type(r, G_VARIANT_TYPE("(a{sa{sv}})")) &&
			w.nsaved < SAVED) {
		GVariant *all = g_variant_get_child_value(r, 0);
		GVariant *c = props_of(all, "connection");
		GVariant *wifi = props_of(all, "802-11-wireless");
		if (c) {
			text(c, "id", s->name, sizeof(s->name));
			text(c, "type", s->type, sizeof(s->type));
			g_variant_unref(c);
		}
		if (wifi) {
			ssid(wifi, "ssid", s->ssid, sizeof(s->ssid));
			g_variant_unref(wifi);
		}
		g_variant_unref(all);
		w.saved[w.nsaved++] = *s;
	}
	if (r) {
		g_variant_unref(r);
	}
	g_free(s);
	if (--w.asking == 0) {
		parsed();
	}
}

static void got_objects(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	if (!r) {
		w.reading = w.again = false;
		w.list = (struct network_list){0};
		tell();
		return;
	}
	w.objects = g_variant_get_child_value(r, 0);
	g_variant_unref(r);
	/* The saved ones: forget those gone, ask what the new ones are. */
	int kept = 0;
	for (int i = 0; i < w.nsaved; i++) {
		GVariant *c = object_props(w.objects, w.saved[i].path, NM_SETTINGS);
		if (c) {
			g_variant_unref(c);
			w.saved[kept++] = w.saved[i];
		}
	}
	w.nsaved = kept;
	w.asking = 1;
	GVariantIter iter;
	const char *path;
	GVariant *object;
	g_variant_iter_init(&iter, w.objects);
	while (g_variant_iter_next(&iter, "{&o@a{sa{sv}}}", &path, &object)) {
		GVariant *c = props_of(object, NM_SETTINGS);
		bool known = !c || strlen(path) >= NETWORK_PATH || w.asking > SAVED;
		for (int i = 0; i < kept; i++) {
			known = known || strcmp(w.saved[i].path, path) == 0;
		}
		if (!known) {
			struct network_saved *s = g_new0(struct network_saved, 1);
			snprintf(s->path, sizeof(s->path), "%s", path);
			w.asking++;
			call(path, NM_SETTINGS, "GetSettings", NULL, got_settings, s);
		}
		if (c) {
			g_variant_unref(c);
		}
		g_variant_unref(object);
	}
	if (--w.asking == 0) {
		parsed();
	}
}

static void read_again(void) {
	if (!w.bus) {
		return;
	}
	if (w.reading) {
		w.again = true;
		return;
	}
	w.reading = true;
	w.started++;
	g_dbus_connection_call(w.bus, NM, "/org/freedesktop", OBJECTS,
		"GetManagedObjects", NULL, G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
		G_DBUS_CALL_FLAGS_NONE, TIMEOUT, NULL, got_objects, NULL);
}

static gboolean read_soon(gpointer data) {
	(void)data;
	w.soon = 0;
	read_again();
	return G_SOURCE_REMOVE;
}

/* Many come at once; looked at when they have had their say. */
static void any_signal(GDBusConnection *c, const char *sender,
		const char *path, const char *iface, const char *member,
		GVariant *params, gpointer data) {
	(void)c;
	(void)sender;
	(void)path;
	(void)iface;
	(void)member;
	(void)params;
	(void)data;
	if (!w.soon) {
		w.soon = g_timeout_add(300, read_soon, NULL);
	}
}

/* Hear of changes while the panel is open, or one is being joined. */
static void listen(void) {
	bool want = w.bus && (w.on || w.trying.live[0]);
	if (want && !w.sub) {
		w.sub = g_dbus_connection_signal_subscribe(w.bus, NM, NULL, NULL, NULL,
			NULL, G_DBUS_SIGNAL_FLAGS_NONE, any_signal, NULL, NULL);
	} else if (!want && w.sub) {
		g_dbus_connection_signal_unsubscribe(w.bus, w.sub);
		w.sub = 0;
	}
}

static void got_bus(GObject *source, GAsyncResult *res, gpointer data) {
	(void)source;
	(void)data;
	GDBusConnection *bus = g_bus_get_finish(res, NULL);
	if (w.bus || !bus) {
		g_clear_object(&bus);
	} else {
		w.bus = bus;
		g_dbus_connection_set_exit_on_close(bus, false);
	}
	listen();
	read_again();
	if (!w.bus) {
		tell();
	}
}

void network_watch(bool on, void (*changed)(void)) {
	w.on = on;
	w.changed = changed;
	w.scan = on;
	if (on) {
		w.error[0] = '\0';
		if (w.bus) {
			listen();
			read_again();
		} else {
			g_bus_get(G_BUS_TYPE_SYSTEM, NULL, got_bus, NULL);
		}
	} else {
		listen();
	}
}

const struct network_list *network_now(void) {
	return &w.list;
}

const char *network_error(void) {
	return w.error;
}

/* ---- Joining and leaving ------------------------------------------------ */

static const char *or_none(const char *path) {
	return path[0] ? path : "/";
}

static void joined(GObject *source, GAsyncResult *res, gpointer data) {
	char *name = data;
	GError *error = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, &error);
	if (!r) {
		char what[160];
		snprintf(what, sizeof(what), "Couldn't connect to %s", name);
		failed(what, error);
		tell();
	} else {
		memset(&w.trying, 0, sizeof(w.trying));
		const char *live = NULL, *fresh = "";
		if (g_variant_is_of_type(r, G_VARIANT_TYPE("(oo)"))) {
			g_variant_get(r, "(&o&o)", &fresh, &live);
		} else if (g_variant_is_of_type(r, G_VARIANT_TYPE("(o)"))) {
			g_variant_get(r, "(&o)", &live);
		}
		if (live && strlen(live) < NETWORK_PATH &&
				strlen(fresh) < NETWORK_PATH) {
			snprintf(w.trying.live, sizeof(w.trying.live), "%s", live);
			snprintf(w.trying.fresh, sizeof(w.trying.fresh), "%s", fresh);
			snprintf(w.trying.name, sizeof(w.trying.name), "%s", name);
			w.trying.from = w.started;
		}
		g_variant_unref(r);
		listen();
		read_again();
	}
	g_free(name);
}

void network_join(const struct network *n, const char *password) {
	if (!w.bus) {
		return;
	}
	w.error[0] = '\0';
	if (n->saved) {
		call(NM_PATH, NM, "ActivateConnection", g_variant_new("(ooo)",
			or_none(n->connection), or_none(n->device), or_none(n->ap)),
			joined, g_strdup(n->name));
		return;
	}
	/* NetworkManager fills in the rest from the access point. */
	GVariantBuilder all, security;
	g_variant_builder_init(&all, G_VARIANT_TYPE("a{sa{sv}}"));
	if (n->secure && password) {
		g_variant_builder_init(&security, G_VARIANT_TYPE_VARDICT);
		g_variant_builder_add(&security, "{sv}", "key-mgmt",
			g_variant_new_string(n->sae ? "sae" : "wpa-psk"));
		g_variant_builder_add(&security, "{sv}", "psk",
			g_variant_new_string(password));
		g_variant_builder_add(&all, "{sa{sv}}", "802-11-wireless-security",
			&security);
	}
	call(NM_PATH, NM, "AddAndActivateConnection", g_variant_new(
		"(a{sa{sv}}oo)", &all, or_none(n->device), or_none(n->ap)), joined,
		g_strdup(n->name));
}

static void done(GObject *source, GAsyncResult *res, gpointer data) {
	GError *error = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, &error);
	if (r) {
		g_variant_unref(r);
		read_again();
	} else {
		failed(data, error);
		tell();
	}
}

static GVariant *wifi_args(bool on) {
	return g_variant_new("(ssv)", NM, "WirelessEnabled",
		g_variant_new_boolean(on));
}

void network_leave(const struct network *n) {
	if (w.bus && n->live[0]) {
		w.error[0] = '\0';
		if (w.trying.fresh[0]) {
			/* Given up on: its password was never proved right. */
			call(w.trying.fresh, NM_SETTINGS, "Delete", NULL, NULL, NULL);
		}
		memset(&w.trying, 0, sizeof(w.trying));
		call(NM_PATH, NM, "DeactivateConnection", g_variant_new("(o)",
			n->live), done, "Couldn't disconnect");
	}
}

void network_wifi(bool on) {
	if (w.bus) {
		w.error[0] = '\0';
		w.scan = on;
		call(NM_PATH, PROPERTIES, "Set", wifi_args(on), done,
			"Couldn't switch Wi-Fi");
	}
}

/* ---- For the helpers ---------------------------------------------------- */

static GVariant *call_now(const char *path, const char *iface,
		const char *method, GVariant *args) {
	GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
	if (!bus) {
		if (args) {
			g_variant_unref(g_variant_ref_sink(args));
		}
		return NULL;
	}
	GError *error = NULL;
	GVariant *r = g_dbus_connection_call_sync(bus, NM, path, iface, method,
		args, NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
	if (error) {
		fprintf(stderr, "invisiwm-bar: %s: %s\n", method, error->message);
		g_error_free(error);
	}
	g_object_unref(bus);
	return r;
}

void network_read_now(struct network_list *out) {
	GVariant *r = call_now("/org/freedesktop", OBJECTS, "GetManagedObjects",
		NULL);
	GVariant *objects = r ? g_variant_get_child_value(r, 0) : NULL;
	network_parse(objects, NULL, 0, out);
	if (r) {
		g_variant_unref(objects);
		g_variant_unref(r);
	}
}

bool network_leave_now(const char *live) {
	GVariant *r = call_now(NM_PATH, NM, "DeactivateConnection",
		g_variant_new("(o)", live));
	if (r) {
		g_variant_unref(r);
	}
	return r != NULL;
}

bool network_wifi_now(bool on) {
	GVariant *r = call_now(NM_PATH, PROPERTIES, "Set", wifi_args(on));
	if (r) {
		g_variant_unref(r);
	}
	return r != NULL;
}

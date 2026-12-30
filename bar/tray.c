// SPDX-License-Identifier: GPL-2.0-or-later
/* The systembar's tray: see tray.h.
 *
 * Everything here runs in GLib's default main context, which the bar's own
 * poll() loop drives. Calls to
 * apps are never waited for: an app that hangs can't hang the bar. Their
 * replies and signals find their item again by its id, as an item may have
 * gone in the meantime. */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <gio/gio.h>

#include "icons.h"
#include "tray.h"

#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define ITEM_KDE "org.kde.StatusNotifierItem"
#define ITEM_FDO "org.freedesktop.StatusNotifierItem"
#define ITEM_PATH "/StatusNotifierItem"
#define DBUSMENU "com.canonical.dbusmenu"
#define MAX_PIXMAP 1024     /* the widest pixmap taken, in pixels */
#define MAX_ITEMS 64
#define CALL_TIMEOUT 5000   /* ms an app has to answer */

struct item {
	char *id;               /* bus then path, as watchers give it */
	char *bus, *path;
	const char *iface;      /* ITEM_KDE, or ITEM_FDO if that failed */
	char *icon_name, *attention_name, *theme_path;
	char *title, *status, *menu;
	GVariant *pixmaps, *attention_pixmaps;  /* a(iiay), or NULL */
	bool item_is_menu;
	bool loaded;            /* its properties came at least once */
	bool fetching, again;   /* GetAll on its way; and once more after */
	GCancellable *cancel;
	guint sub, watch;
	/* What tray_icon gave last. */
	cairo_surface_t *surface;
	bool owned;             /* surface is ours, not the icon cache's */
	int surface_px;
	bool surface_attention;
};

/* An item registered with us, while we are the watcher. */
struct reg {
	char *id;
	guint watch;
};

static struct {
	struct tray_callbacks cb;
	GDBusConnection *bus;
	bool own;               /* we hold WATCHER */
	guint own_id, host_id, watch_id, object_id, remote_sub;
	char *remote;           /* the other watcher's unique name */
	struct item *items[MAX_ITEMS];
	int nitems;
	struct reg regs[MAX_ITEMS];
	int nregs;
	char host_name[80];
	unsigned generation;
} t;

/* ---- Safe names and the menu text ------------------------------------- */

bool tray_safe_bus(const char *bus) {
	if (!bus || !g_dbus_is_name(bus)) {
		return false;
	}
	for (const char *p = bus; *p; p++) {
		if (!g_ascii_isalnum(*p) && !strchr("._:-", *p)) {
			return false;
		}
	}
	return true;
}

bool tray_safe_path(const char *path) {
	return path && g_variant_is_object_path(path);
}

void tray_quote(GString *s, const char *text) {
	g_string_append_c(s, '"');
	for (const char *p = text; *p; p++) {
		char c = *p;
		if (c == '"' || c == '\\' || c == '$') {
			g_string_append_c(s, '\\');
		}
		g_string_append_c(s, (unsigned char)c < 0x20 ? ' ' : c);
	}
	g_string_append_c(s, '"');
}

static const char *prop_string(GVariant *props, const char *key,
		const char *otherwise) {
	const char *v;
	return g_variant_lookup(props, key, "&s", &v) ? v : otherwise;
}

static bool prop_bool(GVariant *props, const char *key, bool otherwise) {
	gboolean v;
	return g_variant_lookup(props, key, "b", &v) ? v : otherwise;
}

static int prop_int(GVariant *props, const char *key, int otherwise) {
	gint32 v;
	return g_variant_lookup(props, key, "i", &v) ? v : otherwise;
}

char *tray_menu_text(GVariant *layout, const char *self, const char *bus,
		const char *path) {
	GString *s = g_string_new(NULL);
	if (!layout || !g_variant_is_of_type(layout,
			G_VARIANT_TYPE("(ia{sv}av)"))) {
		g_string_append(s, "Separator = \"No menu\"\n");
		return g_string_free(s, false);
	}
	GVariant *children = g_variant_get_child_value(layout, 2);
	size_t n = g_variant_n_children(children);
	bool any = false, separator = false;
	for (size_t i = 0; i < n; i++) {
		GVariant *boxed = g_variant_get_child_value(children, i);
		GVariant *child = g_variant_get_variant(boxed);
		g_variant_unref(boxed);
		if (!g_variant_is_of_type(child, G_VARIANT_TYPE("(ia{sv}av)"))) {
			g_variant_unref(child);
			continue;
		}
		gint32 id;
		GVariant *props, *grand;
		g_variant_get(child, "(i@a{sv}@av)", &id, &props, &grand);
		const char *type = prop_string(props, "type", "standard");
		const char *label = prop_string(props, "label", "");
		bool submenu = g_variant_n_children(grand) > 0 ||
			strcmp(prop_string(props, "children-display", ""), "submenu") == 0;
		if (!prop_bool(props, "visible", true)) {
			/* Not shown. */
		} else if (strcmp(type, "separator") == 0) {
			separator = any;  /* none first, and one for several */
		} else if (!prop_bool(props, "enabled", true)) {
			if (label[0]) {
				if (separator) {
					g_string_append(s, "Separator = \"\"\n");
					separator = false;
				}
				/* A line that can't be picked: shown as a heading. */
				g_string_append(s, "Separator = ");
				tray_quote(s, label);
				g_string_append_c(s, '\n');
				any = true;
			}
		} else {
			if (separator) {
				g_string_append(s, "Separator = \"\"\n");
				separator = false;
			}
			char command[PATH_MAX + 512];
			snprintf(command, sizeof(command), "%s --tray-%s %s %s %d", self,
				submenu ? "menu" : "event", bus, path, id);
			g_string_append(s, submenu ? "Pipe = " : "Entry = ");
			tray_quote(s, label);
			g_string_append(s, submenu ? " Command = " : " Actions = ");
			if (!submenu) {
				char action[sizeof(command) + 16];
				snprintf(action, sizeof(action), "Execute %s", command);
				tray_quote(s, action);
			} else {
				tray_quote(s, command);
			}
			if (!submenu && prop_string(props, "toggle-type", "")[0] &&
					prop_int(props, "toggle-state", 0) == 1) {
				g_string_append(s, " Mark = \"yes\"");
			}
			g_string_append_c(s, '\n');
			any = true;
		}
		g_variant_unref(props);
		g_variant_unref(grand);
		g_variant_unref(child);
	}
	g_variant_unref(children);
	return g_string_free(s, false);
}

bool tray_self(char *out, size_t size) {
	char path[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
	if (n <= 0) {
		return false;
	}
	path[n] = '\0';
	if (strchr(path, '\'') || (size_t)n + 3 > size) {
		return false;
	}
	snprintf(out, size, "'%s'", path);
	return true;
}

/* ---- The helpers: --tray-menu and --tray-event ------------------------- */

static GDBusConnection *helper_bus(const char *bus, const char *path) {
	if (!tray_safe_bus(bus) || !tray_safe_path(path)) {
		fprintf(stderr, "invisiwm-bar: not a bus name and path: %s %s\n",
			bus, path);
		return NULL;
	}
	GError *error = NULL;
	GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
	if (!c) {
		fprintf(stderr, "invisiwm-bar: no session bus: %s\n", error->message);
		g_error_free(error);
	}
	return c;
}

int tray_menu_main(const char *bus, const char *path, int id) {
	GDBusConnection *c = helper_bus(bus, path);
	char self[PATH_MAX + 3];
	if (!c || !tray_self(self, sizeof(self))) {
		printf("Separator = \"No menu\"\n");
		return 1;
	}
	/* Asked first, as apps may fill the menu only now; what it says
	 * doesn't matter. */
	GVariant *r = g_dbus_connection_call_sync(c, bus, path, DBUSMENU,
		"AboutToShow", g_variant_new("(i)", id), NULL,
		G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL);
	if (r) {
		g_variant_unref(r);
	}
	const char *none[] = {NULL};
	GError *error = NULL;
	r = g_dbus_connection_call_sync(c, bus, path, DBUSMENU, "GetLayout",
		g_variant_new("(ii^as)", id, -1, none),
		G_VARIANT_TYPE("(u(ia{sv}av))"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL,
		&error);
	if (!r) {
		fprintf(stderr, "invisiwm-bar: %s's menu: %s\n", bus, error->message);
		g_error_free(error);
		printf("Separator = \"No menu\"\n");
		g_object_unref(c);
		return 1;
	}
	GVariant *layout = g_variant_get_child_value(r, 1);
	char *text = tray_menu_text(layout, self, bus, path);
	fputs(text, stdout);
	g_free(text);
	g_variant_unref(layout);
	g_variant_unref(r);
	g_object_unref(c);
	return 0;
}

int tray_event_main(const char *bus, const char *path, int id) {
	GDBusConnection *c = helper_bus(bus, path);
	if (!c) {
		return 1;
	}
	GError *error = NULL;
	GVariant *r = g_dbus_connection_call_sync(c, bus, path, DBUSMENU,
		"Event", g_variant_new("(isvu)", id, "clicked",
		g_variant_new_int32(0), (guint32)time(NULL)), NULL,
		G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
	if (!r) {
		fprintf(stderr, "invisiwm-bar: %s's menu: %s\n", bus, error->message);
		g_error_free(error);
		g_object_unref(c);
		return 1;
	}
	g_variant_unref(r);
	g_object_unref(c);
	return 0;
}

/* ---- Pixmaps ------------------------------------------------------------ */

cairo_surface_t *tray_pixmap(GVariant *pixmaps, int px) {
	if (!pixmaps || !g_variant_is_of_type(pixmaps,
			G_VARIANT_TYPE("a(iiay)"))) {
		return NULL;
	}
	GVariant *best = NULL;
	int best_w = 0, best_h = 0;
	size_t n = g_variant_n_children(pixmaps);
	for (size_t i = 0; i < n; i++) {
		gint32 w, h;
		GVariant *data;
		g_variant_get_child(pixmaps, i, "(ii@ay)", &w, &h, &data);
		bool good = w > 0 && h > 0 && w <= MAX_PIXMAP && h <= MAX_PIXMAP &&
			g_variant_get_size(data) == (size_t)w * h * 4;
		bool better = !best || (best_w < px ? w > best_w :
			w >= px && w < best_w);
		if (good && better) {
			if (best) {
				g_variant_unref(best);
			}
			best = data;
			best_w = w;
			best_h = h;
		} else {
			g_variant_unref(data);
		}
	}
	if (!best) {
		return NULL;
	}
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		best_w, best_h);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
		g_variant_unref(best);
		cairo_surface_destroy(s);
		return NULL;
	}
	cairo_surface_flush(s);
	const guint8 *b = g_variant_get_data(best);
	unsigned char *rows = cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s);
	for (int y = 0; y < best_h; y++) {
		uint32_t *row = (uint32_t *)(rows + (size_t)y * stride);
		for (int x = 0; x < best_w; x++, b += 4) {
			uint32_t a = b[0];
			uint32_t r = b[1] * a / 255, g = b[2] * a / 255,
				bl = b[3] * a / 255;
			row[x] = a << 24 | r << 16 | g << 8 | bl;
		}
	}
	cairo_surface_mark_dirty(s);
	g_variant_unref(best);
	return s;
}

/* ---- Items (the host) --------------------------------------------------- */

static void changed(void) {
	t.generation++;
	if (t.cb.changed) {
		t.cb.changed();
	}
}

static int find(const char *id) {
	for (int i = 0; i < t.nitems; i++) {
		if (strcmp(t.items[i]->id, id) == 0) {
			return i;
		}
	}
	return -1;
}

static struct item *item_of(const char *id) {
	int i = find(id);
	return i < 0 ? NULL : t.items[i];
}

static void drop_surface(struct item *it) {
	if (it->surface && it->owned) {
		cairo_surface_destroy(it->surface);
	}
	it->surface = NULL;
	it->surface_px = 0;
}

static void set_string(char **slot, const char *v) {
	free(*slot);
	*slot = v && v[0] ? strdup(v) : NULL;
}

static void set_pixmaps(GVariant **slot, GVariant *v) {
	if (*slot) {
		g_variant_unref(*slot);
	}
	*slot = v && g_variant_is_of_type(v, G_VARIANT_TYPE("a(iiay)")) ?
		g_variant_ref(v) : NULL;
}

static void fetch(struct item *it);
static struct item *nth(int i);

static void got_properties(GObject *source, GAsyncResult *res, gpointer data) {
	char *id = data;
	GError *error = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, &error);
	struct item *it = error && g_error_matches(error, G_IO_ERROR,
		G_IO_ERROR_CANCELLED) ? NULL : item_of(id);
	g_free(id);
	if (!it) {
		if (r) {
			g_variant_unref(r);
		}
		g_clear_error(&error);
		return;
	}
	it->fetching = false;
	if (!r) {
		if (strcmp(it->iface, ITEM_KDE) == 0 && !it->loaded) {
			it->iface = ITEM_FDO;   /* the other name some apps use */
			g_error_free(error);
			fetch(it);
			return;
		}
		fprintf(stderr, "invisiwm-bar: tray icon %s: %s\n", it->id,
			error->message);
		g_error_free(error);
		return;
	}
	GVariant *props = g_variant_get_child_value(r, 0);
	set_string(&it->icon_name, prop_string(props, "IconName", NULL));
	set_string(&it->attention_name,
		prop_string(props, "AttentionIconName", NULL));
	set_string(&it->theme_path, prop_string(props, "IconThemePath", NULL));
	set_string(&it->title, prop_string(props, "Title", NULL));
	set_string(&it->status, prop_string(props, "Status", NULL));
	const char *menu;
	if (!g_variant_lookup(props, "Menu", "&o", &menu)) {
		menu = NULL;
	}
	set_string(&it->menu, menu && strcmp(menu, "/") != 0 ? menu : NULL);
	it->item_is_menu = prop_bool(props, "ItemIsMenu", false);
	GVariant *v = g_variant_lookup_value(props, "IconPixmap",
		G_VARIANT_TYPE("a(iiay)"));
	set_pixmaps(&it->pixmaps, v);
	if (v) {
		g_variant_unref(v);
	}
	v = g_variant_lookup_value(props, "AttentionIconPixmap",
		G_VARIANT_TYPE("a(iiay)"));
	set_pixmaps(&it->attention_pixmaps, v);
	if (v) {
		g_variant_unref(v);
	}
	g_variant_unref(props);
	g_variant_unref(r);
	drop_surface(it);
	it->loaded = true;
	changed();
	if (it->again) {
		it->again = false;
		fetch(it);
	}
}

static void fetch(struct item *it) {
	if (it->fetching) {
		it->again = true;   /* signals come in bursts */
		return;
	}
	it->fetching = true;
	g_dbus_connection_call(t.bus, it->bus, it->path,
		"org.freedesktop.DBus.Properties", "GetAll",
		g_variant_new("(s)", it->iface), G_VARIANT_TYPE("(a{sv})"),
		G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT, it->cancel, got_properties,
		g_strdup(it->id));
}

static void item_signal(GDBusConnection *c, const char *sender,
		const char *path, const char *iface, const char *member,
		GVariant *params, gpointer data) {
	(void)c;
	(void)sender;
	(void)path;
	struct item *it = item_of(data);
	if (!it || (strcmp(iface, ITEM_KDE) != 0 && strcmp(iface, ITEM_FDO) != 0)) {
		return;
	}
	if (strcmp(member, "NewStatus") == 0 &&
			g_variant_is_of_type(params, G_VARIANT_TYPE("(s)"))) {
		const char *status;
		g_variant_get(params, "(&s)", &status);
		set_string(&it->status, status);
		changed();
	} else if (strncmp(member, "New", 3) == 0) {
		fetch(it);
	}
}

static void host_remove(const char *id);

static void item_vanished(GDBusConnection *c, const char *name,
		gpointer data) {
	(void)c;
	(void)name;
	host_remove(data);
}

/* id is "bus/path", or a bus alone for the usual path. */
static void host_add(const char *id) {
	if (find(id) >= 0 || t.nitems == MAX_ITEMS) {
		return;
	}
	const char *slash = strchr(id, '/');
	char *bus = slash ? g_strndup(id, slash - id) : g_strdup(id);
	const char *path = slash ? slash : ITEM_PATH;
	if (!g_dbus_is_name(bus) || !g_variant_is_object_path(path)) {
		fprintf(stderr, "invisiwm-bar: not a tray icon: %s\n", id);
		g_free(bus);
		return;
	}
	struct item *it = calloc(1, sizeof(*it));
	it->id = strdup(id);
	it->bus = strdup(bus);
	it->path = strdup(path);
	g_free(bus);
	it->iface = ITEM_KDE;
	it->cancel = g_cancellable_new();
	it->sub = g_dbus_connection_signal_subscribe(t.bus, it->bus, NULL, NULL,
		it->path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, item_signal,
		g_strdup(it->id), g_free);
	it->watch = g_bus_watch_name_on_connection(t.bus, it->bus,
		G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, item_vanished,
		g_strdup(it->id), g_free);
	t.items[t.nitems++] = it;
	fetch(it);
}

static void host_remove(const char *id) {
	int i = find(id);
	if (i < 0) {
		return;
	}
	struct item *it = t.items[i];
	memmove(&t.items[i], &t.items[i + 1],
		(t.nitems - i - 1) * sizeof(t.items[0]));
	t.nitems--;
	g_cancellable_cancel(it->cancel);
	g_object_unref(it->cancel);
	g_dbus_connection_signal_unsubscribe(t.bus, it->sub);
	g_bus_unwatch_name(it->watch);
	drop_surface(it);
	set_pixmaps(&it->pixmaps, NULL);
	set_pixmaps(&it->attention_pixmaps, NULL);
	free(it->id);
	free(it->bus);
	free(it->path);
	free(it->icon_name);
	free(it->attention_name);
	free(it->theme_path);
	free(it->title);
	free(it->status);
	free(it->menu);
	free(it);
	changed();
}

static void host_clear(void) {
	while (t.nitems > 0) {
		char *id = strdup(t.items[t.nitems - 1]->id);
		host_remove(id);
		free(id);
	}
}

/* ---- Being the watcher -------------------------------------------------- */

static const char watcher_xml[] =
	"<node><interface name='" WATCHER "'>"
	"<method name='RegisterStatusNotifierItem'>"
	"<arg type='s' direction='in'/></method>"
	"<method name='RegisterStatusNotifierHost'>"
	"<arg type='s' direction='in'/></method>"
	"<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
	"<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
	"<property name='ProtocolVersion' type='i' access='read'/>"
	"<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierHostRegistered'/>"
	"<signal name='StatusNotifierHostUnregistered'/>"
	"</interface></node>";

static void emit(const char *signal, const char *id) {
	g_dbus_connection_emit_signal(t.bus, NULL, WATCHER_PATH, WATCHER, signal,
		id ? g_variant_new("(s)", id) : NULL, NULL);
}

static int find_reg(const char *id) {
	for (int i = 0; i < t.nregs; i++) {
		if (strcmp(t.regs[i].id, id) == 0) {
			return i;
		}
	}
	return -1;
}

static void unregister(const char *id) {
	int i = find_reg(id);
	if (i < 0) {
		return;
	}
	char *gone = t.regs[i].id;
	g_bus_unwatch_name(t.regs[i].watch);
	memmove(&t.regs[i], &t.regs[i + 1], (t.nregs - i - 1) * sizeof(t.regs[0]));
	t.nregs--;
	emit("StatusNotifierItemUnregistered", gone);
	host_remove(gone);
	free(gone);
}

static void reg_vanished(GDBusConnection *c, const char *name, gpointer data) {
	(void)c;
	(void)name;
	unregister(data);
}

static void regs_clear(void) {
	while (t.nregs > 0) {
		t.nregs--;
		g_bus_unwatch_name(t.regs[t.nregs].watch);
		free(t.regs[t.nregs].id);
	}
}

static void watcher_call(GDBusConnection *c, const char *sender,
		const char *path, const char *iface, const char *method,
		GVariant *params, GDBusMethodInvocation *call, gpointer data) {
	(void)c;
	(void)path;
	(void)iface;
	(void)data;
	if (strcmp(method, "RegisterStatusNotifierHost") == 0) {
		emit("StatusNotifierHostRegistered", NULL);
		g_dbus_method_invocation_return_value(call, NULL);
		return;
	}
	const char *service;
	g_variant_get(params, "(&s)", &service);
	/* A bus name, for the usual path; or a path, on the caller's bus, as
	 * libappindicator gives. */
	const char *bus = service[0] == '/' ? sender : service;
	const char *item_path = service[0] == '/' ? service : ITEM_PATH;
	if (!g_dbus_is_name(bus) || !g_variant_is_object_path(item_path)) {
		g_dbus_method_invocation_return_dbus_error(call,
			"org.freedesktop.DBus.Error.InvalidArgs",
			"not a bus name or object path");
		return;
	}
	if (!t.own) {
		g_dbus_method_invocation_return_dbus_error(call,
			"org.freedesktop.DBus.Error.Failed", "not the watcher now");
		return;
	}
	char *id = g_strconcat(bus, item_path, NULL);
	if (find_reg(id) < 0 && t.nregs < MAX_ITEMS) {
		struct reg *r = &t.regs[t.nregs++];
		r->id = strdup(id);
		r->watch = g_bus_watch_name_on_connection(t.bus, bus,
			G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, reg_vanished,
			g_strdup(id), g_free);
		emit("StatusNotifierItemRegistered", id);
		host_add(id);
	}
	g_free(id);
	g_dbus_method_invocation_return_value(call, NULL);
}

static GVariant *watcher_get(GDBusConnection *c, const char *sender,
		const char *path, const char *iface, const char *property,
		GError **error, gpointer data) {
	(void)c;
	(void)sender;
	(void)path;
	(void)iface;
	(void)data;
	if (strcmp(property, "RegisteredStatusNotifierItems") == 0) {
		GVariantBuilder b;
		g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
		for (int i = 0; t.own && i < t.nregs; i++) {
			g_variant_builder_add(&b, "s", t.regs[i].id);
		}
		return g_variant_builder_end(&b);
	}
	if (strcmp(property, "IsStatusNotifierHostRegistered") == 0) {
		return g_variant_new_boolean(true);
	}
	if (strcmp(property, "ProtocolVersion") == 0) {
		return g_variant_new_int32(0);
	}
	g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY,
		"no property %s", property);
	return NULL;
}

static const GDBusInterfaceVTable watcher_vtable = {
	watcher_call, watcher_get, NULL, {0},
};

/* ---- Showing another watcher's icons ------------------------------------ */

static void remote_drop(void) {
	if (t.remote_sub) {
		g_dbus_connection_signal_unsubscribe(t.bus, t.remote_sub);
		t.remote_sub = 0;
	}
	g_free(t.remote);
	t.remote = NULL;
}

static void remote_signal(GDBusConnection *c, const char *sender,
		const char *path, const char *iface, const char *member,
		GVariant *params, gpointer data) {
	(void)c;
	(void)path;
	(void)iface;
	(void)data;
	if (t.own || !t.remote || strcmp(sender, t.remote) != 0 ||
			!g_variant_is_of_type(params, G_VARIANT_TYPE("(s)"))) {
		return;
	}
	const char *id;
	g_variant_get(params, "(&s)", &id);
	if (strcmp(member, "StatusNotifierItemRegistered") == 0) {
		host_add(id);
	} else if (strcmp(member, "StatusNotifierItemUnregistered") == 0) {
		host_remove(id);
	}
}

static void got_remote_items(GObject *source, GAsyncResult *res,
		gpointer data) {
	(void)data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	if (!r) {
		return;
	}
	GVariant *v;
	g_variant_get(r, "(v)", &v);
	if (!t.own && g_variant_is_of_type(v, G_VARIANT_TYPE("as"))) {
		GVariantIter iter;
		const char *id;
		g_variant_iter_init(&iter, v);
		while (g_variant_iter_next(&iter, "&s", &id)) {
			host_add(id);
		}
	}
	g_variant_unref(v);
	g_variant_unref(r);
}

static void watcher_appeared(GDBusConnection *c, const char *name,
		const char *owner, gpointer data) {
	(void)name;
	(void)data;
	if (t.own || strcmp(owner, g_dbus_connection_get_unique_name(c)) == 0) {
		return;   /* that's us */
	}
	remote_drop();
	host_clear();
	t.remote = g_strdup(owner);
	t.remote_sub = g_dbus_connection_signal_subscribe(c, owner, WATCHER, NULL,
		WATCHER_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, remote_signal, NULL,
		NULL);
	g_dbus_connection_call(c, owner, WATCHER_PATH, WATCHER,
		"RegisterStatusNotifierHost", g_variant_new("(s)", t.host_name),
		NULL, G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT, NULL, NULL, NULL);
	g_dbus_connection_call(c, owner, WATCHER_PATH,
		"org.freedesktop.DBus.Properties", "Get",
		g_variant_new("(ss)", WATCHER, "RegisteredStatusNotifierItems"),
		G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT, NULL,
		got_remote_items, NULL);
}

static void watcher_vanished(GDBusConnection *c, const char *name,
		gpointer data) {
	(void)c;
	(void)name;
	(void)data;
	if (!t.own && t.remote) {
		remote_drop();
		host_clear();
	}
}

static void name_acquired(GDBusConnection *c, const char *name,
		gpointer data) {
	(void)c;
	(void)name;
	(void)data;
	remote_drop();
	host_clear();
	t.own = true;
	/* Apps register again on seeing the name change hands. */
	emit("StatusNotifierHostRegistered", NULL);
}

static void name_lost(GDBusConnection *c, const char *name, gpointer data) {
	(void)c;
	(void)name;
	(void)data;
	if (t.own) {
		t.own = false;
		regs_clear();
		host_clear();
	}
	/* Still queued for the name; meanwhile watcher_appeared shows the
	 * other one's icons. */
}

/* ---- Starting, and the main loop ---------------------------------------- */

bool tray_start(const struct tray_callbacks *callbacks) {
	t.cb = *callbacks;
	/* No bus said, and none where it usually is: nothing to complain of,
	 * and GLib mustn't go and start one. */
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char usual[PATH_MAX];
	snprintf(usual, sizeof(usual), "%s/bus", runtime ? runtime : "");
	if (!getenv("DBUS_SESSION_BUS_ADDRESS") &&
			(!runtime || access(usual, F_OK) != 0)) {
		return false;
	}
	GError *error = NULL;
	t.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
	if (!t.bus) {
		fprintf(stderr, "invisiwm-bar: no tray, as there is no session bus: "
			"%s\n", error->message);
		g_error_free(error);
		return false;
	}
	g_dbus_connection_set_exit_on_close(t.bus, false);
	GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(watcher_xml, NULL);
	t.object_id = g_dbus_connection_register_object(t.bus, WATCHER_PATH,
		node->interfaces[0], &watcher_vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(node);
	snprintf(t.host_name, sizeof(t.host_name),
		"org.kde.StatusNotifierHost-%d", (int)getpid());
	t.host_id = g_bus_own_name_on_connection(t.bus, t.host_name,
		G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
	t.own_id = g_bus_own_name_on_connection(t.bus, WATCHER,
		G_BUS_NAME_OWNER_FLAGS_NONE, name_acquired, name_lost, NULL, NULL);
	t.watch_id = g_bus_watch_name_on_connection(t.bus, WATCHER,
		G_BUS_NAME_WATCHER_FLAGS_NONE, watcher_appeared, watcher_vanished,
		NULL, NULL);
	return true;
}

void tray_stop(void) {
	if (!t.bus) {
		return;
	}
	host_clear();
	regs_clear();
	remote_drop();
	g_bus_unwatch_name(t.watch_id);
	g_bus_unown_name(t.own_id);
	g_bus_unown_name(t.host_id);
	g_dbus_connection_unregister_object(t.bus, t.object_id);
	g_dbus_connection_flush_sync(t.bus, NULL, NULL);
	g_object_unref(t.bus);
	t.bus = NULL;
}

void tray_forget_icons(void) {
	for (int i = 0; i < t.nitems; i++) {
		drop_surface(t.items[i]);
	}
}

bool tray_symbolic(int i) {
	struct item *it = nth(i);
	return it && it->surface && !it->owned && (it->surface_attention ?
		it->attention_name : it->icon_name) &&
		g_str_has_suffix(it->surface_attention ? it->attention_name :
		it->icon_name, "-symbolic");
}

/* ---- What the bar shows and does ---------------------------------------- */

static bool shown(const struct item *it) {
	return it->loaded && !(it->status && strcmp(it->status, "Passive") == 0);
}

static struct item *nth(int i) {
	for (int k = 0; k < t.nitems; k++) {
		if (shown(t.items[k]) && i-- == 0) {
			return t.items[k];
		}
	}
	return NULL;
}

int tray_count(void) {
	int n = 0;
	for (int k = 0; k < t.nitems; k++) {
		n += shown(t.items[k]);
	}
	return n;
}

unsigned tray_generation(void) {
	return t.generation;
}

const char *tray_title(int i) {
	struct item *it = nth(i);
	return it ? (it->title ? it->title : it->bus) : NULL;
}

/* name in the app's own folder of icons, as a full path, or NULL. */
static cairo_surface_t *icon_in(struct icons *icons, const char *dir,
		const char *name, int px) {
	static const char *const sub[] = {"", "/hicolor/scalable/apps",
		"/hicolor/scalable/status", "/hicolor/256x256/apps",
		"/hicolor/128x128/apps", "/hicolor/64x64/apps", "/hicolor/48x48/apps",
		"/hicolor/32x32/apps", "/hicolor/24x24/apps", "/hicolor/22x22/apps",
		"/hicolor/16x16/apps", "/hicolor/48x48/status",
		"/hicolor/24x24/status", "/hicolor/22x22/status",
		"/hicolor/16x16/status"};
	static const char *const ext[] = {".svg", ".png"};
	for (size_t i = 0; i < G_N_ELEMENTS(sub); i++) {
		for (size_t e = 0; e < G_N_ELEMENTS(ext); e++) {
			char path[PATH_MAX];
			snprintf(path, sizeof(path), "%s%s/%s%s", dir, sub[i], name,
				ext[e]);
			if (access(path, R_OK) == 0) {
				cairo_surface_t *s = icons_get(icons, path, px);
				if (s) {
					return s;
				}
			}
		}
	}
	return NULL;
}

static cairo_surface_t *named(struct icons *icons, const struct item *it,
		const char *name, int px) {
	if (!name || !icons || strstr(name, "..")) {
		return NULL;
	}
	cairo_surface_t *s = NULL;
	if (it->theme_path && name[0] != '/') {
		s = icon_in(icons, it->theme_path, name, px);
	}
	return s ? s : icons_get(icons, name, px);
}

cairo_surface_t *tray_icon(int i, int px, struct icons *icons) {
	struct item *it = nth(i);
	if (!it) {
		return NULL;
	}
	bool attention = it->status && strcmp(it->status, "NeedsAttention") == 0 &&
		(it->attention_name || it->attention_pixmaps);
	if (it->surface && it->surface_px == px &&
			it->surface_attention == attention) {
		return it->surface;
	}
	drop_surface(it);
	cairo_surface_t *s = attention ?
		named(icons, it, it->attention_name, px) :
		named(icons, it, it->icon_name, px);
	bool owned = false;
	if (!s) {
		s = tray_pixmap(attention ? it->attention_pixmaps : it->pixmaps, px);
		owned = s != NULL;
	}
	if (!s && attention) {
		s = named(icons, it, it->icon_name, px);
		if (!s) {
			s = tray_pixmap(it->pixmaps, px);
			owned = s != NULL;
		}
	}
	it->surface = s;
	it->owned = owned;
	it->surface_px = px;
	it->surface_attention = attention;
	return s;
}

static void show_menu(const struct item *it) {
	if (it->menu && t.cb.show_menu && tray_safe_bus(it->bus) &&
			tray_safe_path(it->menu)) {
		t.cb.show_menu(it->bus, it->menu);
	}
}

/* Activate failed: libappindicator's icons have only their menu. */
static void activated(GObject *source, GAsyncResult *res, gpointer data) {
	char *id = data;
	GError *error = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, &error);
	if (r) {
		g_variant_unref(r);
	} else {
		struct item *it = item_of(id);
		if (it) {
			show_menu(it);
		}
		g_error_free(error);
	}
	g_free(id);
}

void tray_click(int i, int button) {
	struct item *it = nth(i);
	if (!it) {
		return;
	}
	if (button == 3 || (button == 1 && it->item_is_menu && it->menu)) {
		if (it->menu) {
			show_menu(it);
		} else {
			g_dbus_connection_call(t.bus, it->bus, it->path, it->iface,
				"ContextMenu", g_variant_new("(ii)", 0, 0), NULL,
				G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT, NULL, NULL, NULL);
		}
		return;
	}
	bool secondary = button == 2;
	g_dbus_connection_call(t.bus, it->bus, it->path, it->iface,
		secondary ? "SecondaryActivate" : "Activate",
		g_variant_new("(ii)", 0, 0), NULL, G_DBUS_CALL_FLAGS_NONE,
		CALL_TIMEOUT, NULL, secondary ? NULL : activated,
		secondary ? NULL : g_strdup(it->id));
}

void tray_scroll(int i, int delta, bool horizontal) {
	struct item *it = nth(i);
	if (it) {
		g_dbus_connection_call(t.bus, it->bus, it->path, it->iface, "Scroll",
			g_variant_new("(is)", delta, horizontal ? "horizontal" :
			"vertical"), NULL, G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT, NULL,
			NULL, NULL);
	}
}

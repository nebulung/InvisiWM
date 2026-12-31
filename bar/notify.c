// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "notify.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <pango/pango.h>

#include "image.h"
#include "png.h"

#define SERVICE "org.freedesktop.Notifications"
#define SERVICE_PATH "/org/freedesktop/Notifications"
#define MAX_TITLE 300
#define MAX_BODY 2000
#define MAX_LABEL 80
#define MAX_KEY 256
#define KEPT_IMAGE 256       /* pixels across, once it is ours */
#define MAX_PICTURE 4096     /* the same in a file */
#define TICK 100             /* milliseconds */

/* NotificationClosed's reasons. */
enum { EXPIRED = 1, DISMISSED = 2, CLOSED = 3 };

static const char service_xml[] =
	"<node><interface name='" SERVICE "'>"
	"<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
	"<method name='Notify'>"
	"<arg type='s' direction='in'/><arg type='u' direction='in'/>"
	"<arg type='s' direction='in'/><arg type='s' direction='in'/>"
	"<arg type='s' direction='in'/><arg type='as' direction='in'/>"
	"<arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
	"<arg type='u' direction='out'/></method>"
	"<method name='CloseNotification'><arg type='u' direction='in'/></method>"
	"<method name='GetServerInformation'>"
	"<arg type='s' direction='out'/><arg type='s' direction='out'/>"
	"<arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
	"<signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
	"<signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
	"<signal name='ActivationToken'><arg type='u'/><arg type='s'/></signal>"
	"</interface></node>";

static struct {
	GDBusConnection *bus;
	guint object, name;
	bool own;
	struct notify_settings set;
	void (*changed)(void);
	struct notice *n[NOTIFY_MAX + 1];  /* the newest first */
	int count;
	uint32_t last_id;
	bool held;
	guint tick;
	gint64 ticked;           /* g_get_monotonic_time() at the last tick */
} s;

/* ---- Text and pictures ---------------------------------------------------- */

/* text in valid UTF-8, at most max bytes, not cut inside a character. */
static char *clean(const char *text, size_t max) {
	char *part = g_strndup(text, max);
	const char *end;
	if (strlen(part) == max && !g_utf8_validate(part, -1, &end) &&
			max - (size_t)(end - part) < 4) {
		part[end - part] = '\0';
	}
	char *valid = g_utf8_make_valid(part, -1);
	g_free(part);
	return valid;
}

char *notify_plain(const char *text, size_t max) {
	char *out = clean(text, max);
	for (char *c = out; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			*c = ' ';
		}
	}
	return g_strstrip(out);
}

/* The length of the entity at p, "&amp;" and such, or 0 if it is only an
 * ampersand. */
static size_t entity(const char *p) {
	static const char *const known[] = {"&amp;", "&lt;", "&gt;", "&quot;",
		"&apos;"};
	for (size_t i = 0; i < G_N_ELEMENTS(known); i++) {
		if (g_str_has_prefix(p, known[i])) {
			return strlen(known[i]);
		}
	}
	if (p[1] != '#') {
		return 0;
	}
	bool hex = p[2] == 'x';
	const char *digits = p + (hex ? 3 : 2);
	char *end;
	guint64 v = g_ascii_strtoull(digits, &end, hex ? 16 : 10);
	return g_ascii_isxdigit(digits[0]) && *end == ';' && v >= 0x20 &&
		v != 0x7f && v <= 0x10ffff && g_unichar_validate((gunichar)v) ?
		(size_t)(end - p) + 1 : 0;
}

/* Whether what is after a '<' reads as a tag; name gets the tag's, in small
 * letters. */
static const char *tag_end(const char *p, char *name, size_t size,
		bool *closing) {
	const char *c = p + 1;
	*closing = *c == '/';
	c += *closing;
	size_t n = 0;
	while (g_ascii_isalpha(*c) && n + 1 < size) {
		name[n++] = g_ascii_tolower(*c++);
	}
	name[n] = '\0';
	if (!n || !strchr(" \t\n/>", *c) || !*c) {
		return NULL;
	}
	/* Past quoted attributes, which may hold a '>'. */
	char quote = 0;
	for (; *c; c++) {
		if (quote) {
			quote = *c == quote ? 0 : quote;
		} else if (*c == '"' || *c == '\'') {
			quote = *c;
		} else if (*c == '>') {
			return c;
		}
	}
	return NULL;
}

char *notify_markup(const char *raw, size_t max) {
	char *text = clean(raw, max);
	GString *out = g_string_new(NULL);
	char open[16];               /* b, i or u */
	int nopen = 0;
	for (const char *p = text; *p;) {
		char name[12];
		bool closing;
		const char *end = *p == '<' ? tag_end(p, name, sizeof(name),
			&closing) : NULL;
		size_t len;
		if (end) {
			char kind = strcmp(name, "a") == 0 ? 'u' :
				strcmp(name, "strong") == 0 ? 'b' :
				strcmp(name, "em") == 0 ? 'i' :
				!name[1] && strchr("biu", name[0]) ? name[0] : 0;
			if (kind && !closing && end[-1] != '/' &&
					nopen < (int)sizeof(open)) {
				open[nopen++] = kind;
				g_string_append_printf(out, "<%c>", kind);
			} else if (kind && closing && nopen &&
					open[nopen - 1] == kind) {
				nopen--;
				g_string_append_printf(out, "</%c>", kind);
			} else if (strcmp(name, "br") == 0 || (closing &&
					strcmp(name, "p") == 0)) {
				g_string_append_c(out, '\n');
			}
			p = end + 1;
		} else if (*p == '&' && (len = entity(p))) {
			g_string_append_len(out, p, (gssize)len);
			p += len;
		} else if (*p == '&' || *p == '<' || *p == '>') {
			g_string_append(out, *p == '&' ? "&amp;" : *p == '<' ? "&lt;" :
				"&gt;");
			p++;
		} else {
			if ((unsigned char)*p >= 0x20 && *p != 0x7f) {
				g_string_append_c(out, *p);
			} else if (*p == '\n') {
				g_string_append_c(out, '\n');
			} else if (*p == '\t') {
				g_string_append_c(out, ' ');
			}
			p++;
		}
	}
	while (nopen) {
		g_string_append_printf(out, "</%c>", open[--nopen]);
	}
	char *made = g_strstrip(g_string_free(out, false));
	if (!pango_parse_markup(made, -1, 0, NULL, NULL, NULL, NULL)) {
		g_free(made);
		made = g_markup_escape_text(text, -1);
	}
	g_free(text);
	return made;
}

cairo_surface_t *notify_image(GVariant *data) {
	if (!data || !g_variant_is_of_type(data, G_VARIANT_TYPE("(iiibiiay)"))) {
		return NULL;
	}
	gint32 w, h, stride, bits, channels;
	gboolean alpha;
	GVariant *bytes;
	g_variant_get(data, "(iiibii@ay)", &w, &h, &stride, &alpha, &bits,
		&channels, &bytes);
	cairo_surface_t *image = NULL;
	size_t size = g_variant_get_size(bytes);
	if (w > 0 && h > 0 && w <= NOTIFY_MAX_IMAGE && h <= NOTIFY_MAX_IMAGE &&
			bits == 8 && channels == (alpha ? 4 : 3) &&
			stride >= w * channels && stride <= 1 << 20 &&
			/* The last line may stop short of the stride. */
			size >= (size_t)stride * (h - 1) + (size_t)w * channels) {
		image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	}
	if (!image || cairo_surface_status(image) != CAIRO_STATUS_SUCCESS) {
		g_variant_unref(bytes);
		if (image) {
			cairo_surface_destroy(image);
		}
		return NULL;
	}
	const guint8 *from = g_variant_get_data(bytes);
	unsigned char *to = cairo_image_surface_get_data(image);
	int to_stride = cairo_image_surface_get_stride(image);
	for (int y = 0; y < h; y++) {
		const guint8 *b = from + (size_t)y * stride;
		uint32_t *row = (uint32_t *)(void *)(to + (size_t)y * to_stride);
		for (int x = 0; x < w; x++, b += channels) {
			uint32_t a = alpha ? b[3] : 255;
			row[x] = a << 24 | (b[0] * a / 255) << 16 |
				(b[1] * a / 255) << 8 | b[2] * a / 255;
		}
	}
	cairo_surface_mark_dirty(image);
	g_variant_unref(bytes);
	return image;
}

/* image, made smaller if it is larger than any notification shows it: fifty of
 * them may be kept. */
static cairo_surface_t *shrink(cairo_surface_t *image) {
	int w = image ? cairo_image_surface_get_width(image) : 0;
	int h = image ? cairo_image_surface_get_height(image) : 0;
	int side = w > h ? w : h;
	if (side <= KEPT_IMAGE) {
		return image;
	}
	double k = (double)KEPT_IMAGE / side;
	int to_w = (int)(w * k) > 0 ? (int)(w * k) : 1;
	int to_h = (int)(h * k) > 0 ? (int)(h * k) : 1;
	cairo_surface_t *small = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		to_w, to_h);
	cairo_t *cr = cairo_create(small);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, image, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(image);
	return small;
}

/* An icon's name, or the full path in it or in a file:// address. NULL if it
 * is neither. */
static char *icon_name(const char *v) {
	if (!v || !v[0] || strlen(v) >= PATH_MAX) {
		return NULL;
	}
	if (g_str_has_prefix(v, "file://")) {
		return g_filename_from_uri(v, NULL, NULL);
	}
	return v[0] == '/' || !strchr(v, '/') ? g_strdup(v) : NULL;
}

/* Use the icon called v, or the picture at that path. That is read now: apps
 * delete theirs soon after. */
static void take_icon(struct notice *n, const char *v) {
	char *icon = icon_name(v);
	if (!icon || icon[0] != '/' || g_str_has_suffix(icon, ".svg")) {
		n->icon = icon;
		return;
	}
	char err[128];
	int fd = picture_open(icon, err, sizeof(err));
	if (fd >= 0) {
		n->image = image_thumb_fd(fd, MAX_PICTURE, KEPT_IMAGE, err,
			sizeof(err));
	}
	g_free(icon);
}

/* ---- What is kept --------------------------------------------------------- */

static void tell(const struct notice *n, const char *signal,
		GVariant *params) {
	g_variant_ref_sink(params);
	if (s.bus && n->sender && !n->sender_gone) {
		g_dbus_connection_emit_signal(s.bus, n->sender, SERVICE_PATH, SERVICE,
			signal, params, NULL);
	}
	g_variant_unref(params);
}

static void notice_empty(struct notice *n) {
	if (n->sender_watch) {
		g_bus_unwatch_name(n->sender_watch);
	}
	g_free(n->sender);
	g_free(n->app);
	g_free(n->title);
	g_free(n->body);
	g_free(n->icon);
	g_free(n->app_id);
	if (n->image) {
		cairo_surface_destroy(n->image);
	}
	for (int i = 0; i < n->nactions; i++) {
		g_free(n->actions[i].key);
		g_free(n->actions[i].label);
	}
	*n = (struct notice){0};
}

static int index_of(uint32_t id) {
	for (int i = 0; i < s.count; i++) {
		if (s.n[i]->id == id) {
			return i;
		}
	}
	return -1;
}

static void changed(void) {
	if (s.changed) {
		s.changed();
	}
}

static void drop(int i, int reason) {
	struct notice *n = s.n[i];
	memmove(&s.n[i], &s.n[i + 1],
		(size_t)(s.count - i - 1) * sizeof(s.n[0]));
	s.count--;
	tell(n, "NotificationClosed", g_variant_new("(uu)", n->id, reason));
	notice_empty(n);
	g_free(n);
}

/* No longer popped up: into the history, if it is for that. */
static void retire(int i) {
	s.n[i]->live = false;
	if (s.n[i]->transient) {
		drop(i, EXPIRED);
	}
}

static gboolean tick(gpointer data) {
	(void)data;
	gint64 now = g_get_monotonic_time();
	gint64 ms = (now - s.ticked) / 1000;
	s.ticked = now;
	notify_pass(ms > 60000 ? 60000 : (int)ms);
	for (int i = 0; i < s.count; i++) {
		if (s.n[i]->live && s.n[i]->left >= 0) {
			return G_SOURCE_CONTINUE;
		}
	}
	s.tick = 0;
	return G_SOURCE_REMOVE;
}

void notify_pass(int ms) {
	if (s.held) {
		return;
	}
	bool any = false;
	for (int i = s.count - 1; i >= 0; i--) {
		struct notice *n = s.n[i];
		if (n->live && n->left >= 0) {
			n->left = n->left > ms ? n->left - ms : 0;
			if (n->left == 0) {
				retire(i);
				any = true;
			}
		}
	}
	if (any) {
		changed();
	}
}

/* Not more live at once than there may be: the oldest make way, and critical
 * ones only for others like them. */
static void make_way(void) {
	for (;;) {
		int live = 0, last = -1, last_critical = -1;
		for (int i = 0; i < s.count; i++) {
			if (s.n[i]->live) {
				live++;
				if (s.n[i]->urgency == NOTIFY_CRITICAL) {
					last_critical = i;
				} else {
					last = i;
				}
			}
		}
		if (live <= (s.set.most > 0 ? s.set.most : 1)) {
			return;
		}
		retire(last >= 0 ? last : last_critical);
	}
}

static void sender_vanished(GDBusConnection *c, const char *name,
		gpointer data) {
	(void)c;
	(void)data;
	bool any = false;
	for (int i = 0; i < s.count; i++) {
		if (s.n[i]->sender && !s.n[i]->sender_gone &&
				strcmp(s.n[i]->sender, name) == 0) {
			s.n[i]->sender_gone = any = true;
		}
	}
	if (any) {
		changed();   /* its buttons do nothing now */
	}
}

static void take_hints(struct notice *n, GVariant *hints, const char *icon) {
	guchar urgency;
	gboolean flag;
	const char *text;
	if (g_variant_lookup(hints, "urgency", "y", &urgency)) {
		n->urgency = urgency > NOTIFY_CRITICAL ? NOTIFY_CRITICAL :
			(enum notify_urgency)urgency;
	}
	if (g_variant_lookup(hints, "resident", "b", &flag)) {
		n->resident = flag;
	}
	if (g_variant_lookup(hints, "transient", "b", &flag)) {
		n->transient = flag;
	}
	if (g_variant_lookup(hints, "desktop-entry", "&s", &text) && text[0] &&
			!strchr(text, '/') && strlen(text) < 256) {
		n->app_id = g_strdup(text);
	}
	/* The picture sent, one named, the icon, and an older name for the first:
	 * in the order that the specification gives. */
	static const char *const data_keys[] = {"image-data", "image_data"};
	static const char *const path_keys[] = {"image-path", "image_path"};
	for (int i = 0; i < 2 && !n->image; i++) {
		GVariant *v = g_variant_lookup_value(hints, data_keys[i], NULL);
		if (v) {
			n->image = shrink(notify_image(v));
			g_variant_unref(v);
		}
	}
	for (int i = 0; i < 2 && !n->image && !n->icon; i++) {
		if (g_variant_lookup(hints, path_keys[i], "&s", &text)) {
			take_icon(n, text);
		}
	}
	if (!n->image && !n->icon) {
		take_icon(n, icon);
	}
	if (!n->image && !n->icon) {
		GVariant *v = g_variant_lookup_value(hints, "icon_data", NULL);
		if (v) {
			n->image = shrink(notify_image(v));
			g_variant_unref(v);
		}
	}
}

uint32_t notify_add(const char *sender, GVariant *params) {
	const char *app, *icon, *title, *body;
	guint32 replaces;
	gint32 expire;
	GVariant *actions, *hints;
	g_variant_get(params, "(&su&s&s&s@as@a{sv}i)", &app, &replaces, &icon,
		&title, &body, &actions, &hints, &expire);
	int at = replaces ? index_of(replaces) : -1;
	struct notice *n = at >= 0 ? s.n[at] : g_new0(struct notice, 1);
	uint32_t id = at >= 0 ? n->id : 0;
	while (!id || (at < 0 && index_of(id) >= 0)) {
		id = ++s.last_id;
	}
	notice_empty(n);
	n->id = id;
	n->urgency = NOTIFY_NORMAL;
	n->app = notify_plain(app, MAX_LABEL);
	n->title = notify_plain(title, MAX_TITLE);
	n->body = notify_markup(body, MAX_BODY);
	n->when = time(NULL);
	take_hints(n, hints, icon);
	gsize len;
	const char **words = g_variant_get_strv(actions, &len);
	for (gsize i = 0; i + 1 < len; i += 2) {
		if (strcmp(words[i], "default") == 0) {
			n->can_open = true;
		} else if (n->nactions < NOTIFY_ACTIONS && words[i + 1][0] &&
				strlen(words[i]) <= MAX_KEY) {
			n->actions[n->nactions].key = g_strdup(words[i]);
			n->actions[n->nactions++].label = notify_plain(words[i + 1],
				MAX_LABEL);
		}
	}
	g_free(words);
	g_variant_unref(actions);
	g_variant_unref(hints);
	if (sender) {
		n->sender = g_strdup(sender);
		if (s.bus) {
			n->sender_watch = g_bus_watch_name_on_connection(s.bus, sender,
				G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, sender_vanished, NULL,
				NULL);
		}
	}
	/* To the front, as news; also one that takes another's place. */
	int from = at >= 0 ? at : s.count++;
	memmove(&s.n[1], &s.n[0], (size_t)from * sizeof(s.n[0]));
	s.n[0] = n;
	int seconds = n->urgency == NOTIFY_LOW ? (s.set.seconds + 1) / 2 :
		s.set.seconds;
	n->left = n->urgency == NOTIFY_CRITICAL && expire <= 0 ? -1 :
		expire > 0 ? expire : expire == 0 || seconds <= 0 ? -1 :
		seconds * 1000;
	n->live = !s.set.quiet || n->urgency == NOTIFY_CRITICAL;
	if (!n->live && n->transient) {
		drop(0, EXPIRED);
	}
	while (s.count > NOTIFY_MAX) {
		drop(s.count - 1, EXPIRED);
	}
	make_way();
	if (s.bus && !s.tick) {
		s.ticked = g_get_monotonic_time();
		s.tick = g_timeout_add(TICK, tick, NULL);
	}
	changed();
	return id;
}

/* ---- What the bar asks ---------------------------------------------------- */

int notify_count(void) {
	return s.count;
}

const struct notice *notify_at(int i) {
	return i >= 0 && i < s.count ? s.n[i] : NULL;
}

const struct notice *notify_find(uint32_t id) {
	return notify_at(index_of(id));
}

int notify_unseen(void) {
	int n = 0;
	for (int i = 0; i < s.count; i++) {
		n += !s.n[i]->seen;
	}
	return n;
}

void notify_all_seen(void) {
	bool any = false;
	for (int i = s.count - 1; i >= 0; i--) {
		any = any || !s.n[i]->seen || s.n[i]->live;
		s.n[i]->seen = true;
		if (s.n[i]->live) {
			retire(i);
		}
	}
	if (any) {
		changed();
	}
}

void notify_hold(bool held) {
	s.held = held;
}

void notify_dismiss(uint32_t id) {
	int i = index_of(id);
	if (i >= 0) {
		drop(i, DISMISSED);
		changed();
	}
}

void notify_dismiss_all(void) {
	if (!s.count) {
		return;
	}
	while (s.count) {
		drop(s.count - 1, DISMISSED);
	}
	changed();
}

void notify_act(uint32_t id, const char *key, const char *token) {
	const struct notice *n = notify_find(id);
	if (!n) {
		return;
	}
	if (token) {
		tell(n, "ActivationToken", g_variant_new("(us)", id, token));
	}
	tell(n, "ActionInvoked", g_variant_new("(us)", id, key));
	if (!n->resident) {
		notify_dismiss(id);
	}
}

void notify_set(const struct notify_settings *settings) {
	s.set = *settings;
	bool any = false;
	for (int i = s.count - 1; s.set.quiet && i >= 0; i--) {
		if (s.n[i]->live && s.n[i]->urgency != NOTIFY_CRITICAL) {
			retire(i);
			any = true;
		}
	}
	if (any) {
		changed();
	}
}

bool notify_quiet(void) {
	return s.set.quiet;
}

bool notify_present(void) {
	return s.own;
}

/* ---- The service ---------------------------------------------------------- */

static void method_call(GDBusConnection *c, const char *sender,
		const char *path, const char *iface, const char *method,
		GVariant *params, GDBusMethodInvocation *call, gpointer data) {
	(void)c;
	(void)path;
	(void)iface;
	(void)data;
	if (strcmp(method, "GetCapabilities") == 0) {
		static const char *const can[] = {"actions", "body", "body-markup",
			"icon-static", "persistence", NULL};
		g_dbus_method_invocation_return_value(call,
			g_variant_new("(^as)", can));
	} else if (strcmp(method, "Notify") == 0) {
		uint32_t id = notify_add(sender, params);
		g_dbus_method_invocation_return_value(call,
			g_variant_new("(u)", id));
	} else if (strcmp(method, "CloseNotification") == 0) {
		guint32 id;
		g_variant_get(params, "(u)", &id);
		int i = index_of(id);
		g_dbus_method_invocation_return_value(call, NULL);
		if (i >= 0) {
			drop(i, CLOSED);
			changed();
		}
	} else {
		g_dbus_method_invocation_return_value(call, g_variant_new("(ssss)",
			"VisiWM", "VisiWM", "0.1", "1.2"));
	}
}

static const GDBusInterfaceVTable vtable = {.method_call = method_call};

static void name_acquired(GDBusConnection *c, const char *name,
		gpointer data) {
	(void)c;
	(void)name;
	(void)data;
	s.own = true;
	changed();
}

static void name_lost(GDBusConnection *c, const char *name, gpointer data) {
	(void)c;
	(void)name;
	(void)data;
	if (s.own) {
		s.own = false;
		changed();
	}
}

bool notify_start(const struct notify_settings *settings,
		void (*changed_fn)(void)) {
	s.set = *settings;
	s.changed = changed_fn;
	if (s.bus) {
		return true;
	}
	/* As for the tray: with no bus, GLib mustn't go and start one. */
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char usual[PATH_MAX];
	snprintf(usual, sizeof(usual), "%s/bus", runtime ? runtime : "");
	if (!getenv("DBUS_SESSION_BUS_ADDRESS") &&
			(!runtime || access(usual, F_OK) != 0)) {
		return false;
	}
	s.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	if (!s.bus) {
		return false;   /* the tray said why */
	}
	g_dbus_connection_set_exit_on_close(s.bus, false);
	GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(service_xml, NULL);
	s.object = g_dbus_connection_register_object(s.bus, SERVICE_PATH,
		node->interfaces[0], &vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(node);
	s.name = g_bus_own_name_on_connection(s.bus, SERVICE,
		G_BUS_NAME_OWNER_FLAGS_NONE, name_acquired, name_lost, NULL, NULL);
	return true;
}

void notify_forget(void) {
	while (s.count) {
		struct notice *n = s.n[--s.count];
		notice_empty(n);
		g_free(n);
	}
}

void notify_stop(void) {
	s.changed = NULL;
	if (!s.bus) {
		return;
	}
	while (s.count) {
		drop(s.count - 1, EXPIRED);
	}
	if (s.tick) {
		g_source_remove(s.tick);
		s.tick = 0;
	}
	g_bus_unown_name(s.name);
	g_dbus_connection_unregister_object(s.bus, s.object);
	g_dbus_connection_flush_sync(s.bus, NULL, NULL);
	g_clear_object(&s.bus);
	s.own = false;
}

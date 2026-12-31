// SPDX-License-Identifier: GPL-2.0-or-later
/* The systembar's own status icons: see status.h. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gio/gio.h>

#include "status.h"

#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define POLL_SECONDS 10     /* the battery, and a network's strength */
#define RETRY_SECONDS 10    /* pactl again, after it failed or ended */

struct state {
	bool present;
	int percent;
	char names[STATUS_NAMES][STATUS_NAME_SIZE];
	const char *list[STATUS_NAMES + 1];
	char text[96];
};

static struct {
	void (*changed)(void);
	struct state s[STATUS_KINDS];
	/* Volume */
	GSubprocess *subscribe;
	GDataInputStream *events;
	bool muted, reading, read_again;
	bool setting;            /* a pactl that sets the volume is running */
	int want;                /* the volume to set after it, or -1 */
	guint retry;
	bool sinks_watch, sinks_reading, sinks_again;
	struct status_sink sinks[STATUS_SINKS];
	int nsinks;
	char *sinks_current;
	/* Battery */
	bool charging;
	int minutes;
	/* Network */
	GDBusConnection *system;
	bool nm;
	guint nm_watch, nm_sub, nm_soon;
	bool asking, ask_again;
	char type[64];
	unsigned state;
	int strength;
	/* The bell */
	int unseen;
	bool quiet;
} st;

static void set_names(struct state *s,
		char names[STATUS_NAMES][STATUS_NAME_SIZE]) {
	int n = 0;
	for (int i = 0; i < STATUS_NAMES; i++) {
		memcpy(s->names[i], names[i], STATUS_NAME_SIZE);
		if (s->names[i][0]) {
			s->list[n++] = s->names[i];
		}
	}
	s->list[n] = NULL;
}

static void clear(char names[STATUS_NAMES][STATUS_NAME_SIZE]) {
	memset(names, 0, STATUS_NAMES * STATUS_NAME_SIZE);
}

static void changed(void) {
	if (st.changed) {
		st.changed();
	}
}

/* ---- Names -------------------------------------------------------------- */

void status_volume_names(int percent, bool muted,
		char names[STATUS_NAMES][STATUS_NAME_SIZE]) {
	clear(names);
	const char *level = muted || percent <= 0 ? "muted" : percent <= 33 ?
		"low" : percent <= 66 ? "medium" : "high";
	snprintf(names[0], STATUS_NAME_SIZE, "audio-volume-%s-symbolic", level);
	snprintf(names[1], STATUS_NAME_SIZE, "audio-volume-%s", level);
	snprintf(names[2], STATUS_NAME_SIZE, "audio-speakers-symbolic");
}

static const char *battery_word(int percent) {
	return percent < 5 ? "empty" : percent < 15 ? "caution" : percent < 40 ?
		"low" : percent < 80 ? "good" : "full";
}

void status_battery_names(int percent, bool charging, bool full,
		char names[STATUS_NAMES][STATUS_NAME_SIZE]) {
	clear(names);
	if (percent < 0) {
		percent = 0;
	}
	int level = (percent + 5) / 10 * 10;
	if (level > 100) {
		level = 100;
	}
	if (full) {
		snprintf(names[0], STATUS_NAME_SIZE,
			"battery-level-100-charged-symbolic");
		snprintf(names[1], STATUS_NAME_SIZE, "battery-full-charged-symbolic");
		snprintf(names[2], STATUS_NAME_SIZE, "battery-full-charging-symbolic");
		snprintf(names[3], STATUS_NAME_SIZE, "battery-full-charged");
		return;
	}
	const char *word = battery_word(percent);
	const char *how = charging ? "-charging" : "";
	snprintf(names[0], STATUS_NAME_SIZE, "battery-level-%d%s-symbolic", level,
		how);
	snprintf(names[1], STATUS_NAME_SIZE, "battery-%s%s-symbolic", word, how);
	snprintf(names[2], STATUS_NAME_SIZE, "battery-%s%s", word, how);
	snprintf(names[3], STATUS_NAME_SIZE, "battery-symbolic");
}

void status_network_names(const char *type, unsigned state, int strength,
		char names[STATUS_NAMES][STATUS_NAME_SIZE]) {
	clear(names);
	bool wireless = strcmp(type, "802-11-wireless") == 0;
	if (state >= 40 && state < 50) {
		snprintf(names[0], STATUS_NAME_SIZE, "network-%s-acquiring-symbolic",
			wireless ? "wireless" : "wired");
		snprintf(names[1], STATUS_NAME_SIZE, "network-idle-symbolic");
		snprintf(names[2], STATUS_NAME_SIZE, "network-idle");
		return;
	}
	if (state < 50 || !type[0]) {
		snprintf(names[0], STATUS_NAME_SIZE, "network-offline-symbolic");
		snprintf(names[1], STATUS_NAME_SIZE,
			"network-wired-disconnected-symbolic");
		snprintf(names[2], STATUS_NAME_SIZE, "network-offline");
		return;
	}
	if (wireless) {
		const char *word = strength < 0 ? NULL : strength < 20 ? "none" :
			strength < 40 ? "weak" : strength < 60 ? "ok" : strength < 80 ?
			"good" : "excellent";
		int n = 0;
		if (word) {
			snprintf(names[n++], STATUS_NAME_SIZE,
				"network-wireless-signal-%s-symbolic", word);
		}
		snprintf(names[n++], STATUS_NAME_SIZE, "network-wireless-symbolic");
		snprintf(names[n++], STATUS_NAME_SIZE, "network-wireless");
		return;
	}
	if (strcmp(type, "vpn") == 0 || strcmp(type, "wireguard") == 0) {
		snprintf(names[0], STATUS_NAME_SIZE, "network-vpn-symbolic");
	} else if (strcmp(type, "gsm") == 0 || strcmp(type, "cdma") == 0) {
		snprintf(names[0], STATUS_NAME_SIZE,
			"network-cellular-connected-symbolic");
	} else if (strcmp(type, "bluetooth") == 0) {
		snprintf(names[0], STATUS_NAME_SIZE, "bluetooth-active-symbolic");
	} else {
		snprintf(names[0], STATUS_NAME_SIZE, "network-wired-symbolic");
	}
	snprintf(names[1], STATUS_NAME_SIZE, "network-wired-symbolic");
	snprintf(names[2], STATUS_NAME_SIZE, "network-wired");
}

/* ---- Volume ------------------------------------------------------------- */

int status_parse_volume(const char *out) {
	/* "Volume: front-left: 26214 /  40% / -23.88 dB, ...": the first. */
	const char *p = out ? strchr(out, '%') : NULL;
	if (!p) {
		return -1;
	}
	const char *q = p;
	while (q > out && isdigit((unsigned char)q[-1])) {
		q--;
	}
	return q == p ? -1 : atoi(q);
}

static void volume_show(void) {
	struct state *s = &st.s[STATUS_VOLUME];
	char names[STATUS_NAMES][STATUS_NAME_SIZE];
	status_volume_names(s->percent, st.muted, names);
	set_names(s, names);
	if (st.muted) {
		snprintf(s->text, sizeof(s->text), "Volume %d%%, muted", s->percent);
	} else {
		snprintf(s->text, sizeof(s->text), "Volume %d%%", s->percent);
	}
	changed();
}

static void let_go(GObject *source, GAsyncResult *res, gpointer data) {
	(void)res;
	(void)data;
	g_object_unref(source);
}

/* A program, its output for reading or for nobody. In English: pactl says
 * "yes" and "Name:" in the user's language otherwise. */
static GSubprocess *run(const char *const *argv, bool read) {
	GSubprocessLauncher *l = g_subprocess_launcher_new((read ?
		G_SUBPROCESS_FLAGS_STDOUT_PIPE : G_SUBPROCESS_FLAGS_STDOUT_SILENCE) |
		G_SUBPROCESS_FLAGS_STDERR_SILENCE);
	g_subprocess_launcher_setenv(l, "LC_ALL", "C.UTF-8", true);
	GSubprocess *p = g_subprocess_launcher_spawnv(l, argv, NULL);
	g_object_unref(l);
	return p;
}

static void run_quietly(const char *const *argv) {
	GSubprocess *p = run(argv, false);
	if (p) {
		/* Kept until it ends, then let go. */
		g_subprocess_wait_async(p, NULL, let_go,
			NULL);
	}
}

static void volume_read(void);
static void sinks_read(void);

static void got_mute(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	char *out = NULL;
	if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, &out,
			NULL, NULL) && out) {
		st.muted = strstr(out, "yes") != NULL;
	}
	g_free(out);
	g_object_unref(source);
	st.reading = false;
	if (st.s[STATUS_VOLUME].present) {
		volume_show();
	}
	if (st.read_again) {
		st.read_again = false;
		volume_read();
	}
}

static void got_volume(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	char *out = NULL;
	int percent = -1;
	if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, &out,
			NULL, NULL)) {
		percent = status_parse_volume(out);
	}
	g_free(out);
	g_object_unref(source);
	struct state *s = &st.s[STATUS_VOLUME];
	bool was = s->present;
	s->present = percent >= 0;
	if (!st.setting) {   /* else it is old news: read again after that */
		s->percent = percent;
	}
	const char *argv[] = {"pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL};
	GSubprocess *p = s->present ? run(argv, true) : NULL;
	if (p) {
		g_subprocess_communicate_utf8_async(p, NULL, NULL, got_mute, NULL);
		return;
	}
	st.reading = false;
	if (was && !s->present) {
		changed();
	}
}

static void volume_read(void) {
	if (st.reading) {
		st.read_again = true;
		return;
	}
	const char *argv[] = {"pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL};
	GSubprocess *p = run(argv, true);
	if (!p) {
		return;
	}
	st.reading = true;
	g_subprocess_communicate_utf8_async(p, NULL, NULL, got_volume, NULL);
}

/* ---- Outputs ------------------------------------------------------------ */

int status_parse_sinks(const char *out, const char *current,
		struct status_sink *sinks, int max) {
	int n = 0;
	struct status_sink *s = NULL;
	for (const char *line = out; line && *line; ) {
		const char *end = strchrnul(line, '\n');
		int len = (int)(end - line);
		if (strncmp(line, "Sink #", 6) == 0) {
			s = n < max ? &sinks[n++] : NULL;
			if (s) {
				*s = (struct status_sink){0};
			}
		} else if (s && !s->name[0] && strncmp(line, "\tName: ", 7) == 0) {
			snprintf(s->name, sizeof(s->name), "%.*s", len - 7, line + 7);
			s->current = current && strcmp(s->name, current) == 0;
		} else if (s && !s->label[0] &&
				strncmp(line, "\tDescription: ", 14) == 0) {
			snprintf(s->label, sizeof(s->label), "%.*s", len - 14, line + 14);
		}
		line = *end ? end + 1 : end;
	}
	for (int i = 0; i < n; i++) {
		if (!sinks[i].label[0]) {
			snprintf(sinks[i].label, sizeof(sinks[i].label), "%.*s",
				(int)sizeof(sinks[i].label) - 1, sinks[i].name);
		}
	}
	return n;
}

static void sinks_read(void);

static void sinks_done(void) {
	st.sinks_reading = false;
	if (st.sinks_again) {
		st.sinks_again = false;
		sinks_read();
	}
}

static void got_sinks(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	char *out = NULL;
	if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, &out,
			NULL, NULL)) {
		st.nsinks = status_parse_sinks(out, st.sinks_current, st.sinks,
			STATUS_SINKS);
	}
	g_free(out);
	g_object_unref(source);
	sinks_done();
	changed();
}

static void got_current(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	char *out = NULL;
	g_clear_pointer(&st.sinks_current, g_free);
	if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, &out,
			NULL, NULL) && out) {
		st.sinks_current = g_strdup(g_strchomp(out));
	}
	g_free(out);
	g_object_unref(source);
	const char *argv[] = {"pactl", "list", "sinks", NULL};
	GSubprocess *p = run(argv, true);
	if (p) {
		g_subprocess_communicate_utf8_async(p, NULL, NULL, got_sinks, NULL);
	} else {
		sinks_done();
	}
}

static void sinks_read(void) {
	if (!st.sinks_watch) {
		return;
	}
	if (st.sinks_reading) {
		st.sinks_again = true;
		return;
	}
	const char *argv[] = {"pactl", "get-default-sink", NULL};
	GSubprocess *p = run(argv, true);
	if (p) {
		st.sinks_reading = true;
		g_subprocess_communicate_utf8_async(p, NULL, NULL, got_current, NULL);
	}
}

void status_sinks_watch(bool on) {
	st.sinks_watch = on;
	sinks_read();
}

int status_sinks(const struct status_sink **sinks) {
	*sinks = st.sinks;
	return st.nsinks;
}

void status_sink_use(const char *name) {
	const char *argv[] = {"pactl", "set-default-sink", name, NULL};
	run_quietly(argv);
	for (int i = 0; i < st.nsinks; i++) {
		st.sinks[i].current = strcmp(st.sinks[i].name, name) == 0;
	}
	changed();
}

static void subscribe_start(void);

static gboolean subscribe_retry(gpointer data) {
	(void)data;
	st.retry = 0;
	subscribe_start();
	return G_SOURCE_REMOVE;
}

static void subscribe_stop(void) {
	if (st.subscribe) {
		g_subprocess_force_exit(st.subscribe);
		g_subprocess_wait_async(st.subscribe, NULL,
			let_go, NULL);
		st.subscribe = NULL;
	}
	g_clear_object(&st.events);
	if (!st.retry) {
		st.retry = g_timeout_add_seconds(RETRY_SECONDS, subscribe_retry, NULL);
	}
}

static void got_event(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	if (G_DATA_INPUT_STREAM(source) != st.events) {
		return;   /* from one stopped since */
	}
	char *line = g_data_input_stream_read_line_finish(st.events, res, NULL,
		NULL);
	if (!line) {
		/* pactl ended: the sound server went, or restarts. */
		subscribe_stop();
		if (st.s[STATUS_VOLUME].present) {
			st.s[STATUS_VOLUME].present = false;
			changed();
		}
		return;
	}
	if (strstr(line, "sink") || strstr(line, "server")) {
		volume_read();
		sinks_read();
	}
	g_free(line);
	g_data_input_stream_read_line_async(st.events, G_PRIORITY_DEFAULT, NULL,
		got_event, NULL);
}

static void subscribe_start(void) {
	const char *argv[] = {"pactl", "subscribe", NULL};
	st.subscribe = run(argv, true);
	if (!st.subscribe) {
		subscribe_stop();
		return;
	}
	st.events = g_data_input_stream_new(
		g_subprocess_get_stdout_pipe(st.subscribe));
	g_data_input_stream_read_line_async(st.events, G_PRIORITY_DEFAULT, NULL,
		got_event, NULL);
	volume_read();
}

static void volume_apply(int percent);

static void volume_applied(GObject *source, GAsyncResult *res,
		gpointer data) {
	(void)res;
	(void)data;
	g_object_unref(source);
	st.setting = false;
	int want = st.want;
	st.want = -1;
	if (want >= 0) {
		volume_apply(want);
	} else {
		volume_read();   /* what it really came to */
	}
}

static void volume_apply(int percent) {
	if (st.setting) {
		st.want = percent;
		return;
	}
	char arg[16];
	snprintf(arg, sizeof(arg), "%d%%", percent);
	const char *argv[] = {"pactl", "set-sink-volume", "@DEFAULT_SINK@", arg,
		NULL};
	GSubprocess *p = run(argv, false);
	if (p) {
		st.setting = true;
		g_subprocess_wait_async(p, NULL, volume_applied, NULL);
	}
}

void status_volume_set(int percent) {
	struct state *s = &st.s[STATUS_VOLUME];
	percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
	if (!s->present || percent == s->percent) {
		return;
	}
	if (st.muted && percent > s->percent) {
		status_volume_mute();
	}
	s->percent = percent;   /* shown now; pactl confirms it */
	volume_apply(percent);
	volume_show();
}

void status_volume_step(int delta) {
	status_volume_set(st.s[STATUS_VOLUME].percent + delta);
}

void status_volume_mute(void) {
	if (!st.s[STATUS_VOLUME].present) {
		return;
	}
	st.muted = !st.muted;
	const char *argv[] = {"pactl", "set-sink-mute", "@DEFAULT_SINK@",
		st.muted ? "1" : "0", NULL};
	run_quietly(argv);
	volume_show();
}

bool status_volume_muted(void) {
	return st.muted;
}

/* ---- Network ------------------------------------------------------------ */

static bool read_line(const char *path, char *out, size_t size) {
	FILE *f = fopen(path, "r");
	if (!f) {
		return false;
	}
	bool ok = fgets(out, (int)size, f) != NULL;
	fclose(f);
	if (ok) {
		out[strcspn(out, "\n")] = '\0';
	}
	return ok;
}

/* A wireless link's quality, 0..100, from /proc/net/wireless; or -1. */
static int wireless_quality(const char *ifname) {
	FILE *f = fopen("/proc/net/wireless", "r");
	if (!f) {
		return -1;
	}
	char line[256];
	int q = -1;
	size_t len = strlen(ifname);
	while (fgets(line, sizeof(line), f)) {
		const char *p = line;
		while (*p == ' ') {
			p++;
		}
		double link;
		if (strncmp(p, ifname, len) == 0 && p[len] == ':' &&
				sscanf(p + len + 1, "%*s %lf", &link) == 1) {
			q = (int)(link * 100 / 70);
			q = q > 100 ? 100 : q < 0 ? 0 : q;
		}
	}
	fclose(f);
	return q;
}

/* Without NetworkManager: the first real interface that is up. */
static bool network_sysfs(void) {
	DIR *d = opendir("/sys/class/net");
	if (!d) {
		return false;
	}
	bool any = false;
	snprintf(st.type, sizeof(st.type), "%s", "");
	st.state = 20;
	st.strength = -1;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') {
			continue;
		}
		char path[512], value[64];
		snprintf(path, sizeof(path), "/sys/class/net/%s/device", e->d_name);
		if (access(path, F_OK) != 0) {
			continue;   /* lo, bridges, tunnels and the like */
		}
		any = true;
		snprintf(path, sizeof(path), "/sys/class/net/%s/operstate", e->d_name);
		if (st.state == 70 || !read_line(path, value, sizeof(value)) ||
				strcmp(value, "up") != 0) {
			continue;
		}
		st.state = 70;
		snprintf(path, sizeof(path), "/sys/class/net/%s/wireless", e->d_name);
		if (access(path, F_OK) == 0) {
			snprintf(st.type, sizeof(st.type), "802-11-wireless");
			st.strength = wireless_quality(e->d_name);
		} else {
			snprintf(st.type, sizeof(st.type), "802-3-ethernet");
		}
	}
	closedir(d);
	return any;
}

static void network_show(bool present) {
	struct state *s = &st.s[STATUS_NETWORK];
	char names[STATUS_NAMES][STATUS_NAME_SIZE];
	status_network_names(st.type, st.state, st.strength, names);
	bool same = s->present == present && s->list[0] &&
		strcmp(s->names[0], names[0]) == 0;
	s->present = present;
	s->percent = -1;
	set_names(s, names);
	bool wireless = strcmp(st.type, "802-11-wireless") == 0;
	if (st.state >= 40 && st.state < 50) {
		snprintf(s->text, sizeof(s->text), "Connecting");
	} else if (st.state < 50 || !st.type[0]) {
		snprintf(s->text, sizeof(s->text), "Offline");
	} else if (wireless && st.strength >= 0) {
		snprintf(s->text, sizeof(s->text), "Wi-Fi %d%%", st.strength);
	} else {
		snprintf(s->text, sizeof(s->text), "%s", wireless ? "Wi-Fi" :
			strcmp(st.type, "vpn") == 0 ? "VPN" : "Wired");
	}
	if (!same) {
		changed();
	}
}

static void network_ask(void);

static void asked(void) {
	st.asking = false;
	network_show(true);
	if (st.ask_again) {
		st.ask_again = false;
		network_ask();
	}
}

static void got_strength(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	if (r) {
		GVariant *v;
		g_variant_get(r, "(v)", &v);
		if (g_variant_is_of_type(v, G_VARIANT_TYPE_BYTE)) {
			st.strength = g_variant_get_byte(v);
		}
		g_variant_unref(v);
		g_variant_unref(r);
	}
	asked();
}

static void got_access_point(GObject *source, GAsyncResult *res,
		gpointer data) {
	(void)data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	const char *ap = NULL;
	GVariant *v = NULL;
	if (r) {
		g_variant_get(r, "(v)", &v);
		if (g_variant_is_of_type(v, G_VARIANT_TYPE_OBJECT_PATH)) {
			ap = g_variant_get_string(v, NULL);
		}
	}
	if (ap && strcmp(ap, "/") != 0 && st.system) {
		g_dbus_connection_call(st.system, NM, ap, PROPERTIES, "Get",
			g_variant_new("(ss)", NM ".AccessPoint", "Strength"),
			G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL,
			got_strength, NULL);
	} else {
		asked();
	}
	if (v) {
		g_variant_unref(v);
	}
	if (r) {
		g_variant_unref(r);
	}
}

static void got_nm(GObject *source, GAsyncResult *res, gpointer data) {
	(void)data;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),
		res, NULL);
	if (!r) {
		st.asking = false;
		network_show(network_sysfs());
		return;
	}
	GVariant *props = g_variant_get_child_value(r, 0);
	guint32 state = 0;
	const char *type = "", *primary = "/";
	g_variant_lookup(props, "State", "u", &state);
	g_variant_lookup(props, "PrimaryConnectionType", "&s", &type);
	g_variant_lookup(props, "PrimaryConnection", "&o", &primary);
	st.state = state;
	snprintf(st.type, sizeof(st.type), "%s", type);
	st.strength = -1;
	bool wireless = strcmp(type, "802-11-wireless") == 0 &&
		strcmp(primary, "/") != 0;
	if (wireless) {
		g_dbus_connection_call(st.system, NM, primary, PROPERTIES, "Get",
			g_variant_new("(ss)", NM ".Connection.Active", "SpecificObject"),
			G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL,
			got_access_point, NULL);
	}
	g_variant_unref(props);
	g_variant_unref(r);
	if (!wireless) {
		asked();
	}
}

static void network_ask(void) {
	if (!st.nm || !st.system) {
		network_show(network_sysfs());
		return;
	}
	if (st.asking) {
		st.ask_again = true;
		return;
	}
	st.asking = true;
	g_dbus_connection_call(st.system, NM, NM_PATH, PROPERTIES, "GetAll",
		g_variant_new("(s)", NM), G_VARIANT_TYPE("(a{sv})"),
		G_DBUS_CALL_FLAGS_NONE, 3000, NULL, got_nm, NULL);
}

static gboolean nm_now(gpointer data) {
	(void)data;
	st.nm_soon = 0;
	network_ask();
	return G_SOURCE_REMOVE;
}

/* NetworkManager says a lot at once, an access point's strength among it:
 * looked at once it has had its say. */
static void nm_signal(GDBusConnection *c, const char *sender,
		const char *path, const char *iface, const char *member,
		GVariant *params, gpointer data) {
	(void)c;
	(void)sender;
	(void)path;
	(void)iface;
	(void)member;
	(void)params;
	(void)data;
	if (!st.nm_soon) {
		st.nm_soon = g_timeout_add(500, nm_now, NULL);
	}
}

static void nm_appeared(GDBusConnection *c, const char *name,
		const char *owner, gpointer data) {
	(void)name;
	(void)owner;
	(void)data;
	st.nm = true;
	if (!st.nm_sub) {
		st.nm_sub = g_dbus_connection_signal_subscribe(c, NM, PROPERTIES,
			"PropertiesChanged", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
			nm_signal, NULL, NULL);
	}
	network_ask();
}

static void nm_vanished(GDBusConnection *c, const char *name, gpointer data) {
	(void)name;
	(void)data;
	st.nm = false;
	if (st.nm_sub) {
		g_dbus_connection_signal_unsubscribe(c, st.nm_sub);
		st.nm_sub = 0;
	}
	network_ask();
}

static void got_system(GObject *source, GAsyncResult *res, gpointer data) {
	(void)source;
	(void)data;
	st.system = g_bus_get_finish(res, NULL);
	if (!st.system) {
		network_ask();
		return;
	}
	g_dbus_connection_set_exit_on_close(st.system, false);
	st.nm_watch = g_bus_watch_name_on_connection(st.system, NM,
		G_BUS_NAME_WATCHER_FLAGS_NONE, nm_appeared, nm_vanished, NULL, NULL);
}

/* ---- Battery ------------------------------------------------------------ */

static void battery_read(void) {
	const char *dir = getenv("VISIWM_POWER_SUPPLY");   /* for tests */
	dir = dir && dir[0] ? dir : "/sys/class/power_supply";
	DIR *d = opendir(dir);
	int n = 0;
	double sum = 0, weights = 0, rate = 0;
	bool charging = false, plugged = false, filled = true;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') {
			continue;
		}
		char path[512], value[64];
		snprintf(path, sizeof(path), "%s/%s/type",
			dir, e->d_name);
		if (!read_line(path, value, sizeof(value))) {
			continue;
		}
		if (strcmp(value, "Mains") == 0 || strcmp(value, "USB") == 0) {
			snprintf(path, sizeof(path), "%s/%s/online",
				dir, e->d_name);
			plugged = plugged || (read_line(path, value, sizeof(value)) &&
				strcmp(value, "1") == 0);
			continue;
		}
		if (strcmp(value, "Battery") != 0) {
			continue;
		}
		/* A mouse's or a headset's: not the computer's. */
		snprintf(path, sizeof(path), "%s/%s/scope",
			dir, e->d_name);
		if (read_line(path, value, sizeof(value)) &&
				strcmp(value, "Device") == 0) {
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s/present",
			dir, e->d_name);
		if (read_line(path, value, sizeof(value)) && strcmp(value, "0") == 0) {
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s/capacity",
			dir, e->d_name);
		if (!read_line(path, value, sizeof(value))) {
			continue;
		}
		int capacity = atoi(value);
		double weight = 1;
		const char *full[] = {"energy_full", "charge_full"};
		for (int i = 0; i < 2; i++) {
			snprintf(path, sizeof(path), "%s/%s/%s", dir,
				e->d_name, full[i]);
			if (read_line(path, value, sizeof(value)) && atof(value) > 0) {
				weight = atof(value);
				break;
			}
		}
		/* What it draws or takes now, in the unit of its size. */
		const char *flow[] = {"power_now", "current_now"};
		for (int i = 0; i < 2 && weight > 1; i++) {
			snprintf(path, sizeof(path), "%s/%s/%s", dir, e->d_name, flow[i]);
			if (read_line(path, value, sizeof(value))) {
				rate += fabs(atof(value));
				break;
			}
		}
		sum += capacity * weight;
		weights += weight;
		n++;
		snprintf(path, sizeof(path), "%s/%s/status",
			dir, e->d_name);
		if (read_line(path, value, sizeof(value))) {
			charging = charging || strcmp(value, "Charging") == 0;
			filled = filled && (strcmp(value, "Full") == 0 ||
				strcmp(value, "Not charging") == 0 || capacity >= 98);
		}
	}
	if (d) {
		closedir(d);
	}
	struct state *s = &st.s[STATUS_BATTERY];
	int percent = n ? (int)(sum / weights + 0.5) : -1;
	bool full = n && plugged && !charging && filled;
	char names[STATUS_NAMES][STATUS_NAME_SIZE];
	status_battery_names(percent, charging, full, names);
	int minutes = -1;
	if (rate > 0 && !full && (charging || !plugged)) {
		/* capacity is a percent, so sum is 100 times what is in them. */
		double left = charging ? weights - sum / 100 : sum / 100;
		double m = left / rate * 60;
		minutes = m < 0 || m > 5999 ? -1 : (int)(m + 0.5);
	}
	bool same = s->present == (n > 0) && s->percent == percent &&
		st.minutes == minutes && st.charging == charging &&
		s->list[0] && strcmp(s->names[0], names[0]) == 0;
	st.minutes = minutes;
	st.charging = charging;
	s->present = n > 0;
	s->percent = percent;
	set_names(s, names);
	snprintf(s->text, sizeof(s->text), "Battery %d%%%s", percent,
		full ? ", full" : charging ? ", charging" : "");
	if (!same) {
		changed();
	}
}

static gboolean poll_tick(gpointer data) {
	(void)data;
	battery_read();
	if (st.s[STATUS_NETWORK].present &&
			strcmp(st.type, "802-11-wireless") == 0) {
		network_ask();
	} else if (!st.nm) {
		network_ask();   /* /sys says nothing when it changes */
	}
	return G_SOURCE_CONTINUE;
}

/* ---- What the bar asks -------------------------------------------------- */

void status_start(void (*changed_fn)(void)) {
	st.changed = changed_fn;
	for (int k = 0; k < STATUS_KINDS; k++) {
		st.s[k].percent = -1;
	}
	st.strength = st.minutes = st.want = -1;
	battery_read();
	network_show(network_sysfs());
	g_bus_get(G_BUS_TYPE_SYSTEM, NULL, got_system, NULL);
	subscribe_start();
	g_timeout_add_seconds(POLL_SECONDS, poll_tick, NULL);
}

bool status_present(enum status_kind kind) {
	return kind < STATUS_KINDS && st.s[kind].present;
}

const char *const *status_icons(enum status_kind kind) {
	return st.s[kind].list;
}

int status_percent(enum status_kind kind) {
	return kind == STATUS_NETWORK || kind == STATUS_NOTICES ? -1 :
		st.s[kind].percent;
}

const char *status_text(enum status_kind kind) {
	return st.s[kind].text;
}

void status_bell_set(bool present, int unseen, bool quiet) {
	struct state *s = &st.s[STATUS_NOTICES];
	char names[STATUS_NAMES][STATUS_NAME_SIZE] = {{0}};
	static const char *const on[] = {"notification-symbolic",
		"notifications-symbolic", "xsi-notifications-symbolic",
		"preferences-system-notifications-symbolic"};
	static const char *const off[] = {"notification-disabled-symbolic",
		"notifications-disabled-symbolic", "xsi-notifications-disabled-symbolic",
		"preferences-system-notifications-symbolic"};
	for (int i = 0; i < STATUS_NAMES; i++) {
		snprintf(names[i], sizeof(names[i]), "%s", quiet ? off[i] : on[i]);
	}
	set_names(s, names);
	s->present = present;
	st.unseen = unseen;
	st.quiet = quiet;
	snprintf(s->text, sizeof(s->text), quiet ? "Do not disturb" :
		"%d new notifications", unseen);
}

int status_bell_unseen(void) {
	return st.unseen;
}

bool status_bell_quiet(void) {
	return st.quiet;
}

int status_battery_minutes(void) {
	return st.minutes;
}

bool status_battery_charging(void) {
	return st.charging;
}

/* What argv prints, or NULL. Free it with g_free. */
static char *output_of(const char *const *argv) {
	GSubprocess *p = run(argv, true);
	char *out = NULL;
	if (p) {
		g_subprocess_communicate_utf8(p, NULL, NULL, &out, NULL, NULL);
		g_object_unref(p);
	}
	return out;
}

void status_read_now(enum status_kind kind) {
	if (kind == STATUS_BATTERY) {
		battery_read();
		return;
	}
	if (kind != STATUS_VOLUME) {
		return;
	}
	struct state *s = &st.s[STATUS_VOLUME];
	const char *volume[] = {"pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL};
	const char *mute[] = {"pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL};
	const char *current[] = {"pactl", "get-default-sink", NULL};
	const char *list[] = {"pactl", "list", "sinks", NULL};
	char *out = output_of(volume);
	s->percent = status_parse_volume(out);
	s->present = s->percent >= 0;
	g_free(out);
	if (!s->present) {
		return;
	}
	out = output_of(mute);
	st.muted = out && strstr(out, "yes");
	g_free(out);
	volume_show();
	char *name = output_of(current);
	out = output_of(list);
	st.nsinks = status_parse_sinks(out, name ? g_strchomp(name) : NULL,
		st.sinks, STATUS_SINKS);
	g_free(name);
	g_free(out);
}

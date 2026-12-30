// SPDX-License-Identifier: GPL-2.0-or-later
/* The systembar's own status icons: see status.h. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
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
	guint retry;
	/* Network */
	GDBusConnection *system;
	bool nm;
	guint nm_watch, nm_sub, nm_soon;
	bool asking, ask_again;
	char type[64];
	unsigned state;
	int strength;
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

static void run_quietly(const char *const *argv) {
	GSubprocess *p = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
		G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
	if (p) {
		/* Kept until it ends, then let go. */
		g_subprocess_wait_async(p, NULL, let_go,
			NULL);
	}
}

static void volume_read(void);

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
	s->percent = percent;
	GSubprocess *p = s->present ? g_subprocess_new(
		G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
		NULL, "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL) : NULL;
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
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
		G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "pactl", "get-sink-volume",
		"@DEFAULT_SINK@", NULL);
	if (!p) {
		return;
	}
	st.reading = true;
	g_subprocess_communicate_utf8_async(p, NULL, NULL, got_volume, NULL);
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
	}
	g_free(line);
	g_data_input_stream_read_line_async(st.events, G_PRIORITY_DEFAULT, NULL,
		got_event, NULL);
}

static void subscribe_start(void) {
	st.subscribe = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
		G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "pactl", "subscribe", NULL);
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

void status_volume_step(int delta) {
	struct state *s = &st.s[STATUS_VOLUME];
	if (!s->present) {
		return;
	}
	int v = s->percent + delta;
	v = v < 0 ? 0 : v > 100 ? 100 : v;
	char arg[16];
	snprintf(arg, sizeof(arg), "%d%%", v);
	const char *argv[] = {"pactl", "set-sink-volume", "@DEFAULT_SINK@", arg,
		NULL};
	run_quietly(argv);
	s->percent = v;   /* shown now; pactl's event confirms it */
	volume_show();
}

void status_volume_mute(void) {
	if (!st.s[STATUS_VOLUME].present) {
		return;
	}
	const char *argv[] = {"pactl", "set-sink-mute", "@DEFAULT_SINK@",
		"toggle", NULL};
	run_quietly(argv);
	st.muted = !st.muted;
	volume_show();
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
	DIR *d = opendir("/sys/class/power_supply");
	int n = 0;
	double sum = 0, weights = 0;
	bool charging = false, plugged = false, filled = true;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') {
			continue;
		}
		char path[512], value[64];
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/type",
			e->d_name);
		if (!read_line(path, value, sizeof(value))) {
			continue;
		}
		if (strcmp(value, "Mains") == 0 || strcmp(value, "USB") == 0) {
			snprintf(path, sizeof(path), "/sys/class/power_supply/%s/online",
				e->d_name);
			plugged = plugged || (read_line(path, value, sizeof(value)) &&
				strcmp(value, "1") == 0);
			continue;
		}
		if (strcmp(value, "Battery") != 0) {
			continue;
		}
		/* A mouse's or a headset's: not the computer's. */
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/scope",
			e->d_name);
		if (read_line(path, value, sizeof(value)) &&
				strcmp(value, "Device") == 0) {
			continue;
		}
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/present",
			e->d_name);
		if (read_line(path, value, sizeof(value)) && strcmp(value, "0") == 0) {
			continue;
		}
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/capacity",
			e->d_name);
		if (!read_line(path, value, sizeof(value))) {
			continue;
		}
		int capacity = atoi(value);
		double weight = 1;
		const char *full[] = {"energy_full", "charge_full"};
		for (int i = 0; i < 2; i++) {
			snprintf(path, sizeof(path), "/sys/class/power_supply/%s/%s",
				e->d_name, full[i]);
			if (read_line(path, value, sizeof(value)) && atof(value) > 0) {
				weight = atof(value);
				break;
			}
		}
		sum += capacity * weight;
		weights += weight;
		n++;
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/status",
			e->d_name);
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
	bool same = s->present == (n > 0) && s->percent == percent &&
		s->list[0] && strcmp(s->names[0], names[0]) == 0;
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
	st.strength = -1;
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
	return kind == STATUS_NETWORK ? -1 : st.s[kind].percent;
}

const char *status_text(enum status_kind kind) {
	return st.s[kind].text;
}

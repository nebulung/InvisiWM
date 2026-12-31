// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "status_view.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "media.h"
#include "network.h"
#include "tray.h"

/* The rows' ids. */
enum {
	ID_NONE, ID_VOLUME, ID_SETTINGS, ID_WIFI, ID_PASSWORD, ID_PLAYER,
	ID_SINK = 100,
	ID_NETWORK = 200,
};

static struct {
	enum status_kind kind;
	bool open;
	const char *settings;
	/* What the rows were made of, so that a click means what was seen. */
	struct status_sink sinks[STATUS_SINKS];
	struct media_player player;
	struct network_list net;
	bool asking;             /* for the password of: */
	struct network ask;
	const char *problem;     /* with what was typed, or NULL */
} v;

static const char *const names[STATUS_KINDS] = {
	[STATUS_VOLUME] = "volume",
	[STATUS_NETWORK] = "network",
	[STATUS_BATTERY] = "battery",
	[STATUS_NOTICES] = "notifications",
};

enum status_kind status_kind_of(const char *name) {
	for (int k = 0; k < STATUS_KINDS; k++) {
		if (strcmp(name, names[k]) == 0) {
			return (enum status_kind)k;
		}
	}
	return STATUS_KINDS;
}

const char *status_kind_name(enum status_kind kind) {
	return names[kind];
}

void status_view_open(struct status_panel *p, enum status_kind kind,
		const char *settings, void (*changed)(void)) {
	v.kind = kind;
	v.open = true;
	v.settings = settings;
	v.asking = false;
	v.problem = NULL;
	status_panel_open(p);
	if (kind == STATUS_VOLUME) {
		status_sinks_watch(true);
		media_watch(true, changed);
	} else if (kind == STATUS_NETWORK) {
		network_watch(true, changed);
	}
	status_view_fill(p);
}

void status_view_close(struct status_panel *p) {
	if (!v.open) {
		return;
	}
	v.open = v.asking = false;
	status_panel_open(p);   /* what was typed goes */
	status_sinks_watch(false);
	media_watch(false, NULL);
	network_watch(false, NULL);
}

/* ---- Rows ----------------------------------------------------------------- */

static void set_icons(struct status_row *r,
		char icons[STATUS_NAMES][STATUS_NAME_SIZE]) {
	_Static_assert(STATUS_NAMES == STATUS_ROW_ICONS &&
		sizeof(r->icon) == STATUS_NAMES * STATUS_NAME_SIZE, "the same icons");
	if (r) {
		memcpy(r->icon, icons, sizeof(r->icon));
	}
}

static void one_icon(struct status_row *r, const char *name) {
	if (r) {
		snprintf(r->icon[0], sizeof(r->icon[0]), "%s-symbolic", name);
		snprintf(r->icon[1], sizeof(r->icon[1]), "%s", name);
	}
}

static void fill_settings(struct status_panel *p, const char *label) {
	if (v.settings && v.settings[0]) {
		status_panel_add(p, STATUS_ROW_GAP, ID_NONE, "", "");
		one_icon(status_panel_add(p, STATUS_ROW_ITEM, ID_SETTINGS, label, ""),
			"preferences-system");
	}
}

/* What is playing, if anything is. */
static void fill_player(struct status_panel *p,
		const struct media_player *player) {
	if (!player) {
		return;
	}
	v.player = *player;
	char label[400];
	snprintf(label, sizeof(label), "%s%s%s", player->title[0] ?
		player->title : player->playing ? "Playing" : "Paused",
		player->artist[0] ? " \u2013 " : "", player->artist);
	struct status_row *r = status_panel_add(p, STATUS_ROW_PLAYER, ID_PLAYER,
		"", "");
	if (!r) {
		return;
	}
	g_strlcpy(r->label, label, sizeof(r->label));
	const char *end;
	if (!g_utf8_validate(r->label, -1, &end)) {
		r->label[end - r->label] = '\0';
	}
	r->playing = player->playing;
	for (int b = 0; b < MEDIA_BUTTONS; b++) {
		r->value |= player->can[b] ? 1 << b : 0;
	}
}

static void fill_volume(struct status_panel *p, int percent, bool muted,
		const struct media_player *player, const struct status_sink *sinks,
		int nsinks) {
	status_panel_add(p, STATUS_ROW_TITLE, ID_NONE, "Volume",
		muted ? "Muted" : "");
	if (percent < 0) {
		status_panel_add(p, STATUS_ROW_NOTE, ID_NONE,
			"No sound: neither PipeWire nor PulseAudio answers pactl.", "");
		fill_player(p, player);
		return;
	}
	struct status_row *r = status_panel_add(p, STATUS_ROW_SLIDER, ID_VOLUME,
		"", "");
	char icons[STATUS_NAMES][STATUS_NAME_SIZE];
	status_volume_names(percent, muted, icons);
	set_icons(r, icons);
	r->value = percent > 100 ? 100 : percent;
	r->muted = muted;
	fill_player(p, player);
	if (nsinks > 0) {
		status_panel_add(p, STATUS_ROW_GAP, ID_NONE, "", "");
		status_panel_add(p, STATUS_ROW_HEADING, ID_NONE, "Play through", "");
	}
	for (int i = 0; i < nsinks; i++) {
		v.sinks[i] = sinks[i];
		r = status_panel_add(p, STATUS_ROW_ITEM, ID_SINK + i, sinks[i].label,
			"");
		one_icon(r, strstr(sinks[i].name, "bluez") ? "audio-headphones" :
			strstr(sinks[i].name, "hdmi") ? "video-display" :
			"audio-speakers");
		if (r) {
			r->current = sinks[i].current;
		}
	}
}

static void network_row(struct status_panel *p, int i) {
	const struct network *n = &v.net.n[i];
	const char *detail = n->active ? "Connected" : n->busy ? "Connecting..." :
		n->kind != NETWORK_WIFI ? "" : n->saved ? "Saved" :
		n->secure || n->other ? "Secured" : "Open";
	struct status_row *r = status_panel_add(p, STATUS_ROW_ITEM,
		ID_NETWORK + i, n->name, detail);
	char icons[STATUS_NAMES][STATUS_NAME_SIZE];
	status_network_names(n->kind == NETWORK_WIFI ? "802-11-wireless" :
		n->kind == NETWORK_VPN ? "vpn" : "802-3-ethernet", 70,
		n->kind == NETWORK_WIFI ? n->strength : -1, icons);
	set_icons(r, icons);
	if (r) {
		r->current = n->active;
	}
	if (v.asking && strcmp(n->name, v.ask.name) == 0 &&
			n->kind == NETWORK_WIFI) {
		status_panel_add(p, STATUS_ROW_INPUT, ID_PASSWORD, "Password", "");
		status_panel_add(p, STATUS_ROW_NOTE, ID_NONE, v.problem ? v.problem :
			"Enter connects, Esc goes back.", "");
	}
}

static void fill_network(struct status_panel *p, const char *detail,
		const char *error) {
	status_panel_add(p, STATUS_ROW_TITLE, ID_NONE, "Network", detail);
	if (error[0]) {
		status_panel_add(p, STATUS_ROW_NOTE, ID_NONE, error, "");
	}
	if (!v.net.there) {
		status_panel_add(p, STATUS_ROW_NOTE, ID_NONE,
			"The networks are listed here where NetworkManager runs.", "");
		return;
	}
	int wifi = 0;
	for (int i = 0; i < v.net.count; i++) {
		if (v.net.n[i].kind != NETWORK_WIFI) {
			network_row(p, i);
		} else {
			wifi++;
		}
	}
	if (!v.net.wifi) {
		return;
	}
	status_panel_add(p, STATUS_ROW_GAP, ID_NONE, "", "");
	one_icon(status_panel_add(p, STATUS_ROW_ITEM, ID_WIFI, "Wi-Fi",
		v.net.wifi_on ? "On" : "Off"), "network-wireless");
	for (int i = 0; v.net.wifi_on && i < v.net.count; i++) {
		if (v.net.n[i].kind == NETWORK_WIFI) {
			network_row(p, i);
		}
	}
	if (v.net.wifi_on && !wifi) {
		status_panel_add(p, STATUS_ROW_NOTE, ID_NONE, "No networks in reach",
			"");
	}
}

/* "2 h 10 min left", or "" if there is no telling. */
static void time_left(char *out, size_t size, int minutes, bool charging) {
	out[0] = '\0';
	if (minutes < 0) {
		return;
	}
	const char *what = charging ? "until full" : "left";
	if (minutes >= 60) {
		snprintf(out, size, "%d h %d min %s", minutes / 60, minutes % 60, what);
	} else {
		snprintf(out, size, "%d min %s", minutes, what);
	}
}

static void fill_battery(struct status_panel *p, int percent,
		const char *state, const char *left) {
	status_panel_add(p, STATUS_ROW_TITLE, ID_NONE, "Battery", state);
	if (percent < 0) {
		status_panel_add(p, STATUS_ROW_NOTE, ID_NONE,
			"This computer has no battery.", "");
		return;
	}
	struct status_row *r = status_panel_add(p, STATUS_ROW_GAUGE, ID_NONE, "",
		"");
	r->value = percent > 100 ? 100 : percent;
	if (left[0]) {
		status_panel_add(p, STATUS_ROW_NOTE, ID_NONE, left, "");
	}
}

/* What the battery is doing: status_text's, past the percent. */
static const char *battery_state(void) {
	const char *comma = strchr(status_text(STATUS_BATTERY), ',');
	return !comma ? "" : strcmp(comma, ", full") == 0 ? "Full" : "Charging";
}

void status_view_fill(struct status_panel *p) {
	status_panel_clear(p);
	if (v.kind == STATUS_VOLUME) {
		const struct status_sink *sinks;
		int n = status_sinks(&sinks);
		fill_volume(p, status_present(STATUS_VOLUME) ?
			status_percent(STATUS_VOLUME) : -1, status_volume_muted(),
			media_now(), sinks, n);
		fill_settings(p, "Sound settings...");
	} else if (v.kind == STATUS_NETWORK) {
		v.net = *network_now();
		bool there = false;
		for (int i = 0; v.asking && i < v.net.count; i++) {
			there = there || strcmp(v.net.n[i].name, v.ask.name) == 0;
		}
		if (v.asking && (!there || !v.net.wifi_on)) {
			v.asking = false;
			explicit_bzero(p->input, sizeof(p->input));
		}
		fill_network(p, status_text(STATUS_NETWORK), network_error());
		fill_settings(p, "Network settings...");
	} else {
		char left[64];
		time_left(left, sizeof(left), status_battery_minutes(),
			status_battery_charging());
		fill_battery(p, status_present(STATUS_BATTERY) ?
			status_percent(STATUS_BATTERY) : -1, battery_state(), left);
		fill_settings(p, "Power settings...");
	}
}

/* ---- What it is told ------------------------------------------------------ */

static void stop_asking(struct status_panel *p) {
	v.asking = false;
	v.problem = NULL;
	explicit_bzero(p->input, sizeof(p->input));
}

static bool choose_network(struct status_panel *p, const struct network *n) {
	stop_asking(p);
	if (n->active || n->busy) {
		network_leave(n);
	} else if (n->saved || !(n->secure || n->other)) {
		network_join(n, NULL);
	} else if (n->secure) {
		v.asking = true;
		v.ask = *n;
	} else {
		return true;   /* more than a password: the settings program's */
	}
	return false;
}

bool status_view_do(struct status_panel *p, struct status_event e) {
	bool settings = false;
	switch (e.what) {
	case STATUS_SAME:
	case STATUS_DRAW:
		return false;
	case STATUS_BUTTON:
		if (e.id == ID_PLAYER) {
			media_press(&v.player, (enum media_button)e.value);
		} else {
			status_volume_mute();
		}
		break;
	case STATUS_SLID:
		status_volume_set(e.value);
		break;
	case STATUS_CANCELLED:
		stop_asking(p);
		break;
	case STATUS_TYPED: {
		size_t n = strlen(p->input);
		if (!v.asking) {
			break;
		}
		if (!v.ask.sae && (n < 8 || n > 64)) {
			v.problem = "A password has 8 to 63 characters.";
			break;
		}
		if (n == 0) {
			break;
		}
		network_join(&v.ask, p->input);
		stop_asking(p);
		break;
	}
	case STATUS_CHOSEN:
		if (e.id == ID_SETTINGS) {
			settings = true;
		} else if (e.id == ID_WIFI) {
			network_wifi(!v.net.wifi_on);
		} else if (e.id >= ID_SINK && e.id < ID_SINK + STATUS_SINKS) {
			status_sink_use(v.sinks[e.id - ID_SINK].name);
		} else if (e.id >= ID_NETWORK && e.id < ID_NETWORK + v.net.count) {
			settings = choose_network(p, &v.net.n[e.id - ID_NETWORK]);
		}
		break;
	}
	status_view_fill(p);
	return settings;
}

/* ---- The preview ---------------------------------------------------------- */

void status_view_sample(struct status_panel *p, enum status_kind kind) {
	status_panel_open(p);
	v.settings = "sample";
	if (kind == STATUS_VOLUME) {
		static const struct status_sink sinks[] = {
			{"speakers", "Built-in Speakers", true},
			{"bluez", "Headphones", false}, {"hdmi", "Monitor", false}};
		static const struct media_player player = {.title = "Blue Monday",
			.artist = "New Order", .playing = true,
			.can = {true, true, true}};
		fill_volume(p, 65, false, &player, sinks, 3);
		fill_settings(p, "Sound settings...");
	} else if (kind == STATUS_NETWORK) {
		v.net = (struct network_list){true, true, true, {
			{NETWORK_WIRED, .name = "Wired", .saved = true},
			{NETWORK_VPN, .name = "Office", .saved = true},
			{NETWORK_WIFI, .name = "Home", .strength = 85, .secure = true,
				.saved = true, .active = true},
			{NETWORK_WIFI, .name = "Upstairs", .strength = 60, .secure = true},
			{NETWORK_WIFI, .name = "Coffee House", .strength = 35}}, 5};
		v.asking = true;
		v.ask = v.net.n[3];
		snprintf(p->input, sizeof(p->input), "password");
		fill_network(p, "Wi-Fi 85%", "");
		fill_settings(p, "Network settings...");
	} else {
		fill_battery(p, 72, "Charging", "0 h 48 min until full");
		fill_settings(p, "Power settings...");
	}
	/* The pointer on the second line there is to choose. */
	for (int i = 0, n = 0; i < p->nrows; i++) {
		if (p->rows[i].kind == STATUS_ROW_ITEM && ++n == 2) {
			p->hover = (struct status_hit){STATUS_PART_ROW, i};
		}
	}
}

/* ---- The menus ------------------------------------------------------------ */

void menu_line(GString *s, const char *label, const char *action,
		bool mark) {
	g_string_append(s, "Entry = ");
	tray_quote(s, label);
	g_string_append(s, " Actions = ");
	tray_quote(s, action);
	g_string_append(s, mark ? " Mark = \"yes\"\n" : "\n");
}

void menu_plain(char *out, size_t size, const char *before,
		const char *text) {
	size_t n = (size_t)snprintf(out, size, "%s", before);
	for (; *text && n + 3 < size; text++) {
		out[n++] = *text;
		if (*text == '_') {
			out[n++] = '_';
		}
	}
	/* Not half a character. */
	out[n] = '\0';
	const char *end;
	if (!g_utf8_validate(out, -1, &end)) {
		out[end - out] = '\0';
	}
}

static bool safe_word(const char *word) {
	return word[0] && word[0] != '-' && strspn(word, "abcdefghijklmnopqrstuvwxyz"
		"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:+-") == strlen(word);
}

static void player_menu(GString *s, const char *self) {
	static const struct {
		enum media_button button;
		const char *label, *word;
	} lines[] = {{MEDIA_PLAY, "_Play", "play"}, {MEDIA_NEXT, "_Next", "next"},
		{MEDIA_PREVIOUS, "P_revious", "previous"}};
	struct media_player player;
	if (!media_read_now(&player)) {
		return;
	}
	g_string_append(s, "Separator = ");
	tray_quote(s, player.title[0] ? player.title : "Playing");
	g_string_append_c(s, '\n');
	for (int i = 0; i < 3; i++) {
		if (player.can[lines[i].button]) {
			char action[PATH_MAX + 60];
			snprintf(action, sizeof(action), "Execute %s --status-do media %s",
				self, lines[i].word);
			menu_line(s, i == 0 && player.playing ? "_Pause" : lines[i].label,
				action, false);
		}
	}
}

static void volume_menu(GString *s, const char *self) {
	const char *mute = "Execute pactl set-sink-mute @DEFAULT_SINK@ toggle";
	const struct status_sink *sinks;
	status_read_now(STATUS_VOLUME);
	if (!status_present(STATUS_VOLUME)) {
		g_string_append(s, "Separator = \"No sound\"\n");
		return;
	}
	menu_line(s, "_Mute", mute, status_volume_muted());
	menu_line(s, "_Volume...", "ShowVolume", false);
	player_menu(s, self);
	int n = status_sinks(&sinks);
	if (n > 1) {
		g_string_append(s, "Separator = \"Play through\"\n");
	}
	for (int i = 0; n > 1 && i < n; i++) {
		if (safe_word(sinks[i].name)) {
			char label[300], action[400];
			menu_plain(label, sizeof(label), "", sinks[i].label);
			snprintf(action, sizeof(action),
				"Execute pactl set-default-sink %s", sinks[i].name);
			menu_line(s, label, action, sinks[i].current);
		}
	}
}

static void network_menu(GString *s, const char *self) {
	struct network_list *list = g_new0(struct network_list, 1);
	network_read_now(list);
	menu_line(s, "_Networks...", "ShowNetwork", false);
	char action[PATH_MAX + 256], label[300];
	if (list->wifi) {
		snprintf(action, sizeof(action), "Execute %s --status-do wifi %s", self,
			list->wifi_on ? "off" : "on");
		menu_line(s, "_Wi-Fi", action, list->wifi_on);
	}
	for (int i = 0; i < list->count; i++) {
		const struct network *n = &list->n[i];
		if (n->live[0] && tray_safe_path(n->live)) {
			menu_plain(label, sizeof(label), "Disconnect ", n->name);
			snprintf(action, sizeof(action),
				"Execute %s --status-do disconnect %s", self, n->live);
			menu_line(s, label, action, false);
		}
	}
	g_free(list);
}

static void battery_menu(GString *s) {
	status_read_now(STATUS_BATTERY);
	if (!status_present(STATUS_BATTERY)) {
		g_string_append(s, "Separator = \"No battery\"\n");
		return;
	}
	char left[64];
	time_left(left, sizeof(left), status_battery_minutes(),
		status_battery_charging());
	g_string_append(s, "Separator = ");
	tray_quote(s, left[0] ? left : status_text(STATUS_BATTERY));
	g_string_append_c(s, '\n');
	menu_line(s, "_Battery...", "ShowBattery", false);
}

static void notices_menu(GString *s) {
	menu_line(s, "_Notifications...", "ShowNotifications", false);
	menu_line(s, "_Do not disturb", "ToggleDoNotDisturb",
		status_bell_quiet());
	menu_line(s, "C_lear all", "ClearNotifications", false);
}

int status_menu_main(enum status_kind kind, const char *settings) {
	char self[PATH_MAX + 3];
	if (kind >= STATUS_KINDS || !tray_self(self, sizeof(self))) {
		return 2;
	}
	GString *s = g_string_new(NULL);
	static const char *const more[STATUS_KINDS] = {
		[STATUS_VOLUME] = "_Sound settings...",
		[STATUS_NETWORK] = "Network _settings...",
		[STATUS_BATTERY] = "Power _settings...",
	};
	if (kind == STATUS_VOLUME) {
		volume_menu(s, self);
	} else if (kind == STATUS_NETWORK) {
		network_menu(s, self);
	} else if (kind == STATUS_NOTICES) {
		notices_menu(s);
	} else {
		battery_menu(s);
	}
	g_string_append(s, "Separator = \"\"\n");
	if (settings[0] && more[kind]) {
		menu_line(s, more[kind], settings, false);
	}
	menu_line(s, "_Configure systembar...", "ShowBarPanel", false);
	fputs(s->str, stdout);
	g_string_free(s, true);
	return 0;
}

int status_do_main(const char *what, const char *arg) {
	if (strcmp(what, "wifi") == 0) {
		return network_wifi_now(strcmp(arg, "on") == 0) ? 0 : 1;
	}
	if (strcmp(what, "media") == 0) {
		return strcmp(arg, "play") == 0 ? !media_press_now(MEDIA_PLAY) :
			strcmp(arg, "next") == 0 ? !media_press_now(MEDIA_NEXT) :
			strcmp(arg, "previous") == 0 ? !media_press_now(MEDIA_PREVIOUS) : 2;
	}
	if (strcmp(what, "disconnect") == 0 && g_variant_is_object_path(arg)) {
		return network_leave_now(arg) ? 0 : 1;
	}
	return 2;
}

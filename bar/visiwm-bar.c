// SPDX-License-Identifier: GPL-2.0-or-later
/* visiwm-bar: VisiWM's systembar.
 *
 * A separate program, so a crash in it never takes the window manager down.
 * It's a layer-shell panel on each monitor holding, in the order bar.conf
 * gives, a start button, the workspaces, a button for each window and a
 * clock, all drawn from the theme's Bar blocks.
 *
 * Windows come from wlr-foreign-toplevel, as any taskbar's would. The
 * workspaces, the theme's name and the start button's action go through
 * VisiWM's control socket, whose "watch" request tells the bar when to
 * look again.
 *
 * The start menu (start_menu.c) is a second panel, open only while it is
 * used, and starts apps itself. The calendar (calendar.c), from a click on the
 * clock, opens in the same way. So do the bar's settings (bar_panel.c), what is
 * on it and in what order, from "Configure..." in the Systembar menu that a
 * right click opens.
 *
 * It is also what apps send their notifications to (notify.c): each pops up
 * on a small surface of its own (struct toast), and the bell in the tray opens
 * the list of them (notify_view.c). */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <cairo.h>
#include <pango/pangocairo.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

#include "app_ids.h"
#include "bar_panel.h"
#include "blur_math.h"
#include "calendar.h"
#include "conf.h"
#include "draw.h"
#include "icons.h"
#include "notify.h"
#include "notify_view.h"
#include "start_menu.h"
#include "status.h"
#include "status_view.h"
#include "theme.h"
#include "tray.h"
#include "visiwm-glass-client-protocol.h"
#include "wlr-foreign-toplevel-client-protocol.h"
#include "wlr-layer-shell-client-protocol.h"
#include "xdg-activation-client-protocol.h"

#define MAX_WORKSPACES 64
#define MAX_HITS 256
#define MAX_SHORTCUTS 64
#define SHORTCUTS_FILE "bar-shortcuts"
#define ICON_GAP 6  /* between a window's icon and its name */

struct task {
	struct wl_list link;  /* app.tasks, oldest first */
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char *title, *app_id;
	bool activated, minimized, has_parent;
	bool looked;          /* icon is the answer for this app_id */
	char *icon;           /* its app's, a name or a path; or NULL */
};

struct hit {
	int x0, x1;
	enum item_kind kind;
	int workspace;        /* ITEM_WORKSPACES: from 0; ITEM_TRAY: the icon;
	                       * ITEM_SHORTCUTS: into app.shortcuts */
	struct task *task;    /* ITEM_TASKS */
	unsigned generation;  /* ITEM_TRAY: tray_generation() then */
};

struct output;

struct bar {
	struct output *output;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer;
	int width, height;    /* logical pixels; width from the compositor */
	bool configured;
	int hover;            /* index into hits, or -1 */
	struct hit hits[MAX_HITS];
	int nhits;
	int separator_x[BAR_MAX_ITEMS];  /* upright ones */
	int nseparators;
};

struct output {
	struct wl_list link;  /* app.outputs */
	struct wl_output *wl;
	uint32_t global;
	char *name;
	int scale;
	int pixels_w, pixels_h;  /* its mode */
	bool turned;             /* by a quarter */
	bool done;
	struct bar *bar;
	struct shield *shield;
};

/* Under the open start menu, all over each monitor and seen through: a click
 * on it closes the menu. */
struct shield {
	struct output *output;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer;
};

struct workspace {
	char name[128];
	bool shown;
};

/* The last four in status_kind's order, from POPUP_STATUS on; the list of
 * notifications isn't a status panel like the other three. */
enum popup {
	POPUP_START, POPUP_PANEL, POPUP_CALENDAR,
	POPUP_STATUS,
	POPUP_NOTICES = POPUP_STATUS + STATUS_NOTICES,
};

/* A notification that has popped up. */
#define MAX_TOASTS 8
struct toast {
	uint32_t id;             /* 0: free */
	struct output *output;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer;
	struct notice_card card;
	int offset;              /* from the edge it is at, as last set */
	bool configured;         /* at the card's size */
};

static struct {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct zwlr_foreign_toplevel_manager_v1 *toplevels;
	struct visiwm_glass_manager_v1 *glass; /* NULL: no blur to be had */
	struct visiwm_preview_manager_v1 *preview; /* or NULL */
	struct task *previewed; /* whose button the pointer came to last; only
	                         * to compare */
	struct wl_cursor_theme *cursor_theme;
	int cursor_scale;
	struct wl_surface *cursor_surface;
	struct wl_list outputs;
	struct wl_list tasks;

	/* Where the pointer is. */
	struct bar *pointer_bar;
	double pointer_x;

	struct theme *theme;
	char theme_name[256];
	/* bar.conf */
	bool top, reserve;
	enum window_buttons buttons;
	bool chose_items, chose_buttons, chose_position;  /* set in bar-choices.conf */
	char monitors[1024];
	char clock[128];
	char start_action[1024];
	/* What a left click on each status icon does; "" nothing. */
	char status_action[STATUS_KINDS][1024];
	/* What the last line of their panels and menus does; "" none. */
	char status_settings[STATUS_KINDS][1024];
	bool status_words[STATUS_KINDS];  /* the percent beside the icon */
	double scrolled;         /* the wheel, not yet a step of the volume */
	struct bar_items items;

	struct start_menu menu;
	struct bar_panel panel;
	struct calendar calendar;
	struct status_panel status;
	struct notice_list notices;
	char clock_action[1024];
	struct icons *icons;     /* read when the menu first opens */
	char icon_theme[256];
	struct app_list installed;  /* to know a window's app by */
	time_t installed_at;     /* when that was read; 0: not yet */
	/* The bar's shortcuts: ids, as in SHORTCUTS_FILE, and what is known of
	 * their apps once shortcuts_read. */
	char *shortcuts[MAX_SHORTCUTS];
	int nshortcuts;
	struct {
		char *name, *icon;   /* name: NULL if it isn't installed */
	} shortcut_apps[MAX_SHORTCUTS];
	bool shortcuts_read;
	int files_fd;            /* inotify, for that file */
	/* The start menu's window, while it is open; or that of the bar's
	 * settings or the calendar. */
	struct {
		bool open;
		enum popup popup;
		struct output *output;
		int left;            /* its left edge; -1: in the middle */
		struct wl_surface *surface;   /* once the shield has its size */
		struct zwlr_layer_surface_v1 *layer;
		bool configured, redraw;
		int edge, margin;    /* its distance from the bar's edge and the left */
		int height;          /* as configured */
		int most;            /* the room there is beside the bar */
		bool pointer, dragging;
		double x, y;
	} start;
	/* The oldest first, nearest the edge. */
	struct toast toasts[MAX_TOASTS];
	struct toast *over;      /* the one with the pointer */
	struct notice_hit toast_hover;
	bool news;               /* the notifications are others than shown */
	bool notify_on;          /* bar.conf's Notifications */
	struct notify_settings notify;
	enum notice_place place;
	bool chose_place, chose_quiet;  /* set in bar-choices.conf */
	struct xdg_activation_v1 *activation;  /* NULL: none to be had */
	uint32_t serial;         /* the last click's or key's */
	bool on_shield;          /* the pointer is on a shield */
	/* Where the last right click on a bar was, so the settings that its
	 * menu opens open there. */
	struct output *clicked;
	int clicked_x;
	char *pending;           /* actions to run once the menu has gone */

	struct wl_keyboard *keyboard;
	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *xkb_state;
	struct xkb_compose_state *compose;
	int repeat_rate, repeat_delay, repeat_fd;
	uint32_t repeat_key;     /* evdev's; 0: none */

	struct workspace workspaces[MAX_WORKSPACES];
	int nworkspaces;

	int watch_fd, clock_fd;
	bool redraw, reload, running;
} app;

/* ---- The control socket ------------------------------------------------- */

static bool socket_path(char *path, size_t size) {
	const char *env = getenv("VISIWM_SOCK");
	if (env && env[0]) {
		snprintf(path, size, "%s", env);
		return true;
	}
	const char *dir = getenv("XDG_RUNTIME_DIR");
	const char *display = getenv("WAYLAND_DISPLAY");
	if (!dir || !dir[0] || !display || !display[0] || strchr(display, '/')) {
		return false;
	}
	snprintf(path, size, "%s/visiwm.%s.sock", dir, display);
	return true;
}

static int ctl_connect(void) {
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	if (!socket_path(addr.sun_path, sizeof(addr.sun_path))) {
		return -1;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		fd = -1;
	}
	return fd;
}

/* Send request and return the whole reply, or NULL. Free it. */
static char *ctl(const char *request) {
	int fd = ctl_connect();
	if (fd < 0) {
		return NULL;
	}
	size_t len = strlen(request);
	char *line = malloc(len + 2);
	memcpy(line, request, len);
	line[len] = '\n';
	bool ok = write(fd, line, len + 1) == (ssize_t)(len + 1);
	free(line);
	size_t size = 4096, have = 0;
	char *buf = malloc(size);
	ssize_t n;
	while (ok && (n = read(fd, buf + have, size - have - 1)) > 0) {
		have += n;
		if (have + 1 == size) {
			size *= 2;
			buf = realloc(buf, size);
		}
	}
	close(fd);
	buf[have] = '\0';
	if (!ok || strncmp(buf, "ok\n", 3) != 0) {
		if (have) {
			fprintf(stderr, "visiwm-bar: %s: %s", request, buf);
		}
		free(buf);
		return NULL;
	}
	return buf;
}

static void run_action(const char *action) {
	char request[4000];
	snprintf(request, sizeof(request), "action %s", action);
	free(ctl(request));
}

/* What a workspace's button says: its name, or just its number if it has
 * none of its own ("Workspace 3"). */
static void label_workspace(struct workspace *w, int number, const char *name) {
	char unnamed[32];
	snprintf(unnamed, sizeof(unnamed), "Workspace %d", number);
	if (strcmp(name, unnamed) == 0) {
		snprintf(w->name, sizeof(w->name), "%d", number);
	} else {
		snprintf(w->name, sizeof(w->name), "%s", name);
	}
}

static void read_workspaces(void) {
	char *reply = ctl("workspaces");
	if (!reply) {
		return;
	}
	app.nworkspaces = 0;
	char *save, *line = strtok_r(reply + 3, "\n", &save);
	for (; line && app.nworkspaces < MAX_WORKSPACES;
			line = strtok_r(NULL, "\n", &save)) {
		/* number, "shown" or "-", name */
		char *shown = strchr(line, '\t');
		char *name = shown ? strchr(shown + 1, '\t') : NULL;
		if (!name) {
			continue;
		}
		struct workspace *w = &app.workspaces[app.nworkspaces++];
		w->shown = strncmp(shown + 1, "shown", 5) == 0;
		label_workspace(w, atoi(line), name + 1);
	}
	free(reply);
	app.redraw = true;
}

/* ---- Settings and theme ------------------------------------------------- */

/* The user's file called name in VisiWM's folder, with end after it. */
static bool config_path(char *path, size_t size, const char *name,
		const char *end) {
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	int n = xdg && xdg[0] ?
		snprintf(path, size, "%s/visiwm/%s%s", xdg, name, end) :
		snprintf(path, size, "%s/.config/visiwm/%s%s", home ? home : "",
			name, end);
	return n > 0 && (size_t)n < size;
}

/* Have word of changes to the shortcuts' file: the menu of a shortcut makes
 * them from outside. Its folder may not be there until something is kept. */
static void watch_files(void) {
	char path[4096];
	if (app.files_fd > 0 && config_path(path, sizeof(path), "", "")) {
		inotify_add_watch(app.files_fd, path,
			IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE | IN_ONLYDIR);
	}
}

/* Write text to that file: beside it and put in its place, so it is never
 * half there. */
static void config_write(const char *name, const char *text) {
	char path[4096], tmp[4096];
	if (!config_path(path, sizeof(path), name, "") ||
			!config_path(tmp, sizeof(tmp), name, ".new")) {
		return;
	}
	for (char *s = path + 1; (s = strchr(s, '/')); s++) {
		*s = '\0';
		mkdir(path, 0755);
		*s = '/';
	}
	FILE *f = fopen(tmp, "we");
	bool ok = f && fputs(text, f) >= 0;
	if (f) {
		ok = fclose(f) == 0 && ok;
	}
	if (!ok || rename(tmp, path) != 0) {
		fprintf(stderr, "visiwm-bar: can't write %s: %s\n", path,
			strerror(errno));
	}
	watch_files();
}

static void warn(void *data, const char *name, int line, const char *msg) {
	fprintf(stderr, "visiwm-bar: %s:%d: %s\n", name, line, msg);
}

static bool yes(const char *v, bool otherwise) {
	if (!v) {
		return otherwise;
	}
	if (strcasecmp(v, "yes") == 0) {
		return true;
	}
	if (strcasecmp(v, "no") == 0) {
		return false;
	}
	fprintf(stderr, "visiwm-bar: expected yes or no, got \"%s\"\n", v);
	return otherwise;
}

static void copy(char *out, size_t size, const char *v, const char *otherwise) {
	snprintf(out, size, "%s", v ? v : otherwise);
}

/* The system bar.conf, then the user's on top. Returns false if the bar
 * is turned off. */
/* The start menu's buttons: each Button and the Actions after it. If the
 * user's file, whose entries start at system, has any, it has all. */
static void load_buttons(const struct conf *conf, size_t system) {
	struct start_menu *m = &app.menu;
	for (int i = 0; i < m->nbuttons; i++) {
		free(m->buttons[i].label);
		free(m->buttons[i].actions);
		free(m->buttons[i].icon);
	}
	m->nbuttons = 0;
	size_t from = 0;
	for (size_t i = system; i < conf->len; i++) {
		if (strcasecmp(conf->entries[i].section, "StartMenu") == 0 &&
				strcasecmp(conf->entries[i].key, "Button") == 0) {
			from = system;
		}
	}
	bool open = false;    /* the last Button has no Actions yet */
	bool iconless = false;  /* nor an Icon */
	for (size_t i = from; i < conf->len; i++) {
		const struct conf_entry *e = &conf->entries[i];
		if (strcasecmp(e->section, "StartMenu") != 0) {
			continue;
		}
		if (strcasecmp(e->key, "Button") == 0) {
			iconless = false;
			if (!e->value[0]) {
				open = false;  /* none at all */
			} else if (m->nbuttons == START_MAX_BUTTONS ||
					strlen(e->value) > 64) {
				warn(NULL, e->file, e->line, "StartMenu Button: at most 12, "
					"each of at most 64 bytes; skipped");
				open = false;
			} else {
				m->buttons[m->nbuttons].label = strdup(e->value);
				m->buttons[m->nbuttons].icon = strdup("");
				m->buttons[m->nbuttons++].actions = strdup("");
				open = iconless = true;
			}
		} else if (strcasecmp(e->key, "Actions") == 0 && open) {
			free(m->buttons[m->nbuttons - 1].actions);
			m->buttons[m->nbuttons - 1].actions = strdup(e->value);
			open = false;
		} else if (strcasecmp(e->key, "Icon") == 0 && iconless) {
			free(m->buttons[m->nbuttons - 1].icon);
			m->buttons[m->nbuttons - 1].icon = strdup(e->value);
			iconless = false;
		}
	}
}

/* What the calendar shows, from bar.conf. */
static void load_calendar(const struct conf *conf) {
	struct calendar *c = &app.calendar;
	copy(c->time_format, sizeof(c->time_format),
		conf_get(conf, "Calendar", "Time"), "%H:%M:%S");
	copy(c->date_format, sizeof(c->date_format),
		conf_get(conf, "Calendar", "Date"), "%A, %-d %B %Y");
	c->week_numbers = yes(conf_get(conf, "Calendar", "WeekNumbers"), false);
	c->first_weekday = calendar_locale_weekday();
	const char *day = conf_get(conf, "Calendar", "FirstDay");
	static const char *const days[] = {"Sunday", "Monday", "Tuesday",
		"Wednesday", "Thursday", "Friday", "Saturday"};
	int found = -1;
	for (int i = 0; day && i < 7; i++) {
		found = strcasecmp(day, days[i]) == 0 ? i : found;
	}
	if (found >= 0) {
		c->first_weekday = found;
	} else if (day && day[0]) {
		fprintf(stderr, "visiwm-bar: Calendar FirstDay: a day such as "
			"Monday, not \"%s\"\n", day);
	}
}

/* A whole number from least to most. */
static int number(const struct conf *conf, const char *key, int least,
		int most, int otherwise) {
	const char *v = conf_get(conf, "Notifications", key);
	char *end;
	long n = v ? strtol(v, &end, 10) : otherwise;
	if (v && (end == v || *end || n < least || n > most)) {
		fprintf(stderr, "visiwm-bar: Notifications %s: a number from %d to "
			"%d, not \"%s\"\n", key, least, most, v);
		return otherwise;
	}
	return (int)n;
}

static void load_notify(const struct conf *conf) {
	app.notify_on = yes(conf_get(conf, "Notifications", "Enabled"), true);
	app.notify.seconds = number(conf, "Seconds", 0, 3600, 6);
	app.notify.most = number(conf, "Most", 1, MAX_TOASTS, 4);
	app.notify.quiet = yes(conf_get(conf, "Notifications", "DoNotDisturb"),
		false);
	const char *v = conf_get(conf, "Notifications", "Position");
	app.place = PLACE_TOP_RIGHT;
	int i = 0;
	while (v && i < PLACE_KINDS &&
			strcasecmp(v, notice_place_names[i]) != 0) {
		i++;
	}
	if (i < PLACE_KINDS) {
		app.place = (enum notice_place)i;
	} else {
		fprintf(stderr, "visiwm-bar: Notifications Position: TopRight, Top, "
			"TopLeft, BottomLeft, Bottom or BottomRight, not \"%s\"\n", v);
	}
}

static void forget_shortcuts(void) {
	for (int i = 0; i < MAX_SHORTCUTS; i++) {
		free(app.shortcut_apps[i].name);
		free(app.shortcut_apps[i].icon);
		app.shortcut_apps[i].name = app.shortcut_apps[i].icon = NULL;
	}
	app.shortcuts_read = false;
}

static void load_shortcuts(void) {
	char path[4096];
	forget_shortcuts();
	if (config_path(path, sizeof(path), SHORTCUTS_FILE, "")) {
		app_ids_load(app.shortcuts, &app.nshortcuts, MAX_SHORTCUTS, path);
	}
}

static bool load_settings(void) {
	struct conf conf;
	conf_init(&conf);
	const char *system[] = {VISIWM_SOURCE_BAR, VISIWM_INSTALLED_BAR};
	for (size_t i = 0; i < 2; i++) {
		if (access(system[i], R_OK) == 0) {
			conf_add_file(&conf, system[i], warn, NULL);
			break;
		}
	}
	char user[4096];
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0]) {
		snprintf(user, sizeof(user), "%s/visiwm/bar.conf", xdg);
	} else {
		snprintf(user, sizeof(user), "%s/.config/visiwm/bar.conf",
			home ? home : "");
	}
	size_t system_entries = conf.len;
	if (access(user, R_OK) == 0) {
		conf_add_file(&conf, user, warn, NULL);
	}
	/* What was chosen in the bar's own panel wins over both. */
	size_t before = conf.len;
	if (config_path(user, sizeof(user), "bar-choices.conf", "") &&
			access(user, R_OK) == 0) {
		conf_add_file(&conf, user, warn, NULL);
	}
	app.chose_items = app.chose_buttons = app.chose_position = false;
	app.chose_place = app.chose_quiet = false;
	for (size_t i = before; i < conf.len; i++) {
		if (strcasecmp(conf.entries[i].section, "Bar") == 0) {
			const char *key = conf.entries[i].key;
			app.chose_items |= strcasecmp(key, "Items") == 0;
			app.chose_buttons |= strcasecmp(key, "WindowButtons") == 0;
			app.chose_position |= strcasecmp(key, "Position") == 0;
		} else if (strcasecmp(conf.entries[i].section,
				"Notifications") == 0) {
			const char *key = conf.entries[i].key;
			app.chose_place |= strcasecmp(key, "Position") == 0;
			app.chose_quiet |= strcasecmp(key, "DoNotDisturb") == 0;
		}
	}
	load_buttons(&conf, system_entries);
	bool enabled = yes(conf_get(&conf, "Bar", "Enabled"), true);
	const char *pos = conf_get(&conf, "Bar", "Position");
	app.top = pos && strcasecmp(pos, "Top") == 0;
	if (pos && !app.top && strcasecmp(pos, "Bottom") != 0) {
		fprintf(stderr, "visiwm-bar: Position: Top or Bottom, not "
			"\"%s\"\n", pos);
	}
	const char *buttons = conf_get(&conf, "Bar", "WindowButtons");
	app.buttons = BUTTONS_TEXT;
	int look = 0;
	while (buttons && look < BUTTONS_KINDS &&
			strcasecmp(buttons, window_button_names[look]) != 0) {
		look++;
	}
	if (look < BUTTONS_KINDS) {
		app.buttons = (enum window_buttons)look;
	} else {
		fprintf(stderr, "visiwm-bar: WindowButtons: Text, Icons or Both, not "
			"\"%s\"\n", buttons);
	}
	app.reserve = yes(conf_get(&conf, "Bar", "Reserve"), true);
	copy(app.monitors, sizeof(app.monitors),
		conf_get(&conf, "Bar", "Monitors"), "All");
	copy(app.clock, sizeof(app.clock), conf_get(&conf, "Bar", "Clock"),
		"%H:%M");
	copy(app.start_action, sizeof(app.start_action),
		conf_get(&conf, "Bar", "StartAction"), "ShowStartMenu");
	copy(app.clock_action, sizeof(app.clock_action),
		conf_get(&conf, "Bar", "ClockAction"), "ShowCalendar");
	load_calendar(&conf);
	load_notify(&conf);
	copy(app.icon_theme, sizeof(app.icon_theme),
		conf_get(&conf, "StartMenu", "IconTheme"), "");
	static const char *const status_keys[STATUS_KINDS][2] = {
		[STATUS_VOLUME] = {"VolumeAction", "ShowVolume"},
		[STATUS_NETWORK] = {"NetworkAction", "ShowNetwork"},
		[STATUS_BATTERY] = {"BatteryAction", "ShowBattery"},
		[STATUS_NOTICES] = {"NotificationsAction", "ShowNotifications"},
	};
	static const char *const settings_keys[STATUS_KINDS][2] = {
		[STATUS_VOLUME] = {"VolumeSettings", "Execute pavucontrol"},
		[STATUS_NETWORK] = {"NetworkSettings",
			"Execute nm-connection-editor"},
		[STATUS_BATTERY] = {"BatterySettings", ""},
		[STATUS_NOTICES] = {"NotificationsSettings", ""},
	};
	for (int k = 0; k < STATUS_KINDS; k++) {
		copy(app.status_action[k], sizeof(app.status_action[k]),
			conf_get(&conf, "Bar", status_keys[k][0]), status_keys[k][1]);
		copy(app.status_settings[k], sizeof(app.status_settings[k]),
			conf_get(&conf, "Bar", settings_keys[k][0]), settings_keys[k][1]);
	}
	const char *text = conf_get(&conf, "Bar", "StatusText");
	bool volume = text && strcasestr(text, "Volume");
	bool battery = !text || strcasestr(text, "Battery");
	bool named = !text || volume || battery;
	app.status_words[STATUS_VOLUME] = named ? volume : yes(text, false);
	app.status_words[STATUS_BATTERY] = named ? battery : yes(text, false);
	tray_forget_icons();
	icons_destroy(app.icons);
	app.icons = NULL;
	apps_finish(&app.installed);
	app.installed_at = 0;
	load_shortcuts();
	watch_files();
	struct task *task;
	wl_list_for_each(task, &app.tasks, link) {
		task->looked = false;
	}
	char items[256];
	copy(items, sizeof(items), conf_get(&conf, "Bar", "Items"),
		"Start Shortcuts Workspaces Tasks Tray Clock");
	char bad[80];
	if (!bar_items_parse(&app.items, items, bad, sizeof(bad))) {
		fprintf(stderr, "visiwm-bar: Items: \"%s\" is not Start, Shortcuts, "
			"Workspaces, Tasks, Clock, Tray or Spacer, or is one too many\n", bad);
	}
	conf_finish(&conf);
	return enabled;
}

static void load_theme(void) {
	char *reply = ctl("theme");
	char name[256] = "";
	if (reply) {
		sscanf(reply + 3, "%255[^\n]", name);
		free(reply);
	}
	char user[4096];
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0]) {
		snprintf(user, sizeof(user), "%s/visiwm/themes", xdg);
	} else {
		snprintf(user, sizeof(user), "%s/.config/visiwm/themes",
			home ? home : "");
	}
	const char *dirs[] = {user, VISIWM_SOURCE_THEMES,
		VISIWM_INSTALLED_THEMES, NULL};
	theme_destroy(app.theme);
	app.theme = name[0] ? theme_load(name, dirs, warn, NULL) :
		theme_builtin();
	snprintf(app.theme_name, sizeof(app.theme_name), "%s", name);
}

/* ---- Measuring and drawing ---------------------------------------------- */

static int text_width(cairo_t *cr, const char *font, const char *text) {
	PangoLayout *l = draw_layout(cr, font, text, -1);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	g_object_unref(l);
	return w;
}

static int text_height(cairo_t *cr, const char *font) {
	PangoLayout *l = draw_layout(cr, font, "Ag", -1);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	g_object_unref(l);
	return h;
}

static int max(int a, int b) {
	return a > b ? a : b;
}

/* The bar's height: the theme's, else the tallest part's text and
 * padding. */
static int bar_height(void) {
	const struct theme *t = app.theme;
	if (t->bar.height > 0) {
		return t->bar.height;
	}
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	int text = max(text_height(cr, t->bar.font),
		text_height(cr, t->bar.clock_font));
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	const struct theme_box *p[] = {&t->bar.start.padding,
		&t->bar.workspace.padding, &t->bar.task.padding,
		&t->bar.clock.padding};
	int pad = 0;
	for (size_t i = 0; i < 4; i++) {
		pad = max(pad, p[i]->top + p[i]->bottom);
	}
	/* Room for icons the theme gives a size. */
	text = max(text, t->bar.tray_icon_size + t->bar.tray.padding.top +
		t->bar.tray.padding.bottom - pad);
	/* Also while the window buttons show only text, so the bar keeps its
	 * height when that changes. */
	text = max(text, t->bar.task_icon_size + t->bar.task.padding.top +
		t->bar.task.padding.bottom - pad);
	text = max(text, t->bar.shortcut_icon_size +
		t->bar.shortcut.padding.top + t->bar.shortcut.padding.bottom - pad);
	text = max(text, t->bar.status_icon_size + t->bar.status.padding.top +
		t->bar.status.padding.bottom - pad);
	return text + pad + t->bar.padding.top + t->bar.padding.bottom;
}

static void clock_text(char *buf, size_t size) {
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	if (strftime(buf, size, app.clock, &tm) == 0) {
		buf[0] = '\0';
	}
}

static bool task_shown(const struct task *task) {
	return !task->has_parent;
}

static const struct theme_bar_item *hit_look(const struct bar *bar, int i) {
	const struct theme *t = app.theme;
	const struct hit *h = &bar->hits[i];
	bool hover = bar->hover == i;
	switch (h->kind) {
	case ITEM_START:
		return hover ? &t->bar.start_hover : &t->bar.start;
	case ITEM_WORKSPACES:
		if (app.workspaces[h->workspace].shown) {
			return hover ? &t->bar.workspace_current_hover :
				&t->bar.workspace_current;
		}
		return hover ? &t->bar.workspace_hover : &t->bar.workspace;
	case ITEM_TASKS:
		if (h->task->activated) {
			return hover ? &t->bar.task_focused_hover : &t->bar.task_focused;
		}
		if (h->task->minimized) {
			return hover ? &t->bar.task_iconified_hover :
				&t->bar.task_iconified;
		}
		return hover ? &t->bar.task_hover : &t->bar.task;
	case ITEM_CLOCK:
		return hover ? &t->bar.clock_hover : &t->bar.clock;
	case ITEM_TRAY:
		return hover ? &t->bar.tray_hover : &t->bar.tray;
	case ITEM_SHORTCUTS:
		return hover ? &t->bar.shortcut_hover : &t->bar.shortcut;
	case ITEM_NETWORK:
	case ITEM_VOLUME:
	case ITEM_BATTERY:
	case ITEM_BELL:
		return hover ? &t->bar.status_hover : &t->bar.status;
	case ITEM_SPACER:
	case ITEM_KINDS:
		break;
	}
	return &t->bar.task;
}

static void add_hit(struct bar *bar, int x0, int x1, enum item_kind kind,
		int workspace, struct task *task) {
	if (bar->nhits < MAX_HITS) {
		bar->hits[bar->nhits++] = (struct hit){x0, x1, kind, workspace, task,
			tray_generation()};
	}
}

/* The status icons at the end of the tray, in order. */
static const enum status_kind tray_status[STATUS_KINDS] = {
	STATUS_NETWORK, STATUS_VOLUME, STATUS_BATTERY, STATUS_NOTICES,
};
static const enum item_kind tray_part[STATUS_KINDS] = {
	ITEM_NETWORK, ITEM_VOLUME, ITEM_BATTERY, ITEM_BELL,
};

/* The status icon an item shows. */
static enum status_kind status_of(enum item_kind kind) {
	return kind == ITEM_VOLUME ? STATUS_VOLUME : kind == ITEM_NETWORK ?
		STATUS_NETWORK : kind == ITEM_BELL ? STATUS_NOTICES : STATUS_BATTERY;
}

/* The inner height of a bar's parts, in logical pixels. */
static int inner_height(const struct bar *bar) {
	const struct theme *t = app.theme;
	return bar->height - t->bar.padding.top - t->bar.padding.bottom;
}

/* A theme's IconSize; or 16, what symbolic icons are drawn for, if the bar
 * has room. */
static int icon_size(const struct bar *bar, int size,
		const struct theme_box *pad) {
	int room = max(inner_height(bar) - pad->top - pad->bottom, 8);
	return size > 0 ? size : room < 16 ? room : 16;
}

/* What a status icon says in words beside it, if anything. */
static void status_words(enum status_kind kind, char *out, size_t size) {
	int percent = status_percent(kind);
	out[0] = '\0';
	if (app.status_words[kind] && percent >= 0) {
		snprintf(out, size, "%d%%", percent);
	} else if (kind == STATUS_NOTICES && status_bell_unseen() > 0) {
		snprintf(out, size, "%d", status_bell_unseen());
	}
}

/* What it says if there is no icon to be had for it. */
static void status_instead(enum status_kind kind, char *out, size_t size) {
	if (kind == STATUS_NETWORK) {
		snprintf(out, size, "%s", strcmp(status_text(kind), "Offline") == 0 ?
			"Offline" : "Net");
	} else if (kind == STATUS_NOTICES) {
		snprintf(out, size, "%s", status_bell_quiet() ? "Quiet" : "0");
	} else {
		snprintf(out, size, "%d%%", status_percent(kind));
	}
}

/* The first there is of the icons called names: from dir, a folder of the
 * theme's own (or NULL), drawn as it is; else from the icon theme, where a
 * symbolic one is a shape to be filled with the text's colour (*tint). */
static cairo_surface_t *named_icon(const char *const *names, const char *dir,
		int px, bool *tint) {
	*tint = false;
	for (int i = 0; names && names[i] && dir; i++) {
		static const char *const ext[] = {".png", ".svg"};
		for (int e = 0; e < 2; e++) {
			char path[4096];
			snprintf(path, sizeof(path), "%s/%s%s", dir, names[i], ext[e]);
			if (access(path, R_OK) == 0) {
				cairo_surface_t *s = icons_get(app.icons, path, px);
				if (s) {
					return s;
				}
			}
		}
	}
	for (int i = 0; names && names[i]; i++) {
		cairo_surface_t *s = icons_get(app.icons, names[i], px);
		if (s) {
			*tint = strstr(names[i], "-symbolic") != NULL;
			return s;
		}
	}
	return NULL;
}

static cairo_surface_t *status_surface(enum status_kind kind, int px,
		bool *tint) {
	return named_icon(status_icons(kind), app.theme->bar.status_icons, px,
		tint);
}

static void read_installed(time_t now) {
	apps_finish(&app.installed);
	apps_load(&app.installed);
	app.installed_at = now;
	icons_retry(app.icons);
}

static time_t uptime(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + 1;  /* never 0 */
}

/* The installed app with that id, or NULL. */
static const struct app *app_by_id(const struct app_list *list,
		const char *id) {
	for (size_t i = 0; i < list->len; i++) {
		if (strcmp(list->apps[i].id, id) == 0) {
			return &list->apps[i];
		}
	}
	return NULL;
}

/* Find the shortcuts' names and icons. */
static void look_up_shortcuts(void) {
	if (app.shortcuts_read) {
		return;
	}
	forget_shortcuts();
	app.shortcuts_read = true;
	if (app.nshortcuts && !app.installed_at) {
		read_installed(uptime());
	}
	for (int i = 0; i < app.nshortcuts; i++) {
		const struct app *a = app_by_id(&app.installed, app.shortcuts[i]);
		if (a) {
			app.shortcut_apps[i].name = strdup(a->name);
			app.shortcut_apps[i].icon = a->icon ? strdup(a->icon) : NULL;
		}
	}
}

static cairo_surface_t *shortcut_surface(int i, int px, bool *tint) {
	const char *icon = app.shortcut_apps[i].icon;
	cairo_surface_t *s = icon ? icons_get(app.icons, icon, px) : NULL;
	if (s) {
		*tint = icon[0] != '/' && g_str_has_suffix(icon, "-symbolic");
		return s;
	}
	static const char *const any[] = {"application-x-executable",
		"application-default-icon", NULL};
	return named_icon(any, NULL, px, tint);
}

/* Find the icon of a window's app, by the app_id it gives itself. */
static void look_up_task(struct task *task) {
	time_t now = uptime();
	const struct app *a = app_of_window(&app.installed, task->app_id);
	/* It may have been installed since; but a window that keeps changing
	 * its name shouldn't keep the bar reading. */
	if (!a && (!app.installed_at || now - app.installed_at >= 10)) {
		read_installed(now);
		a = app_of_window(&app.installed, task->app_id);
	}
	free(task->icon);
	task->icon = a && a->icon ? strdup(a->icon) : NULL;
	task->looked = true;
}

/* A window's icon: its app's; one called what the window calls itself; or
 * the one for any app. NULL if there is none of them. */
static cairo_surface_t *task_surface(struct task *task, int px) {
	if (!task->looked) {
		look_up_task(task);
	}
	cairo_surface_t *s = task->icon ?
		icons_get(app.icons, task->icon, px) : NULL;
	/* A window may call itself anything: never a path. */
	if (!s && task->app_id && task->app_id[0] &&
			!strchr(task->app_id, '/')) {
		s = icons_get(app.icons, task->app_id, px);
		if (!s) {
			char *lower = g_ascii_strdown(task->app_id, -1);
			s = icons_get(app.icons, lower, px);
			g_free(lower);
		}
	}
	bool tint;
	static const char *const any[] = {"application-x-executable",
		"application-default-icon", NULL};
	return s ? s : named_icon(any, NULL, px, &tint);
}

/* A window's name, for its button. */
static const char *task_text(const struct task *task) {
	return task->title && task->title[0] ? task->title : task->app_id;
}

/* The room a separator before item i takes, or 0: there is one where the
 * tray, with something in it, and the clock meet. */
static int separator_room(int i) {
	const struct theme *t = app.theme;
	if (i < 1 || t->bar.separator_width <= 0) {
		return 0;
	}
	int a = app.items.kind[i - 1], b = app.items.kind[i];
	if (!((a == ITEM_TRAY && b == ITEM_CLOCK) ||
			(a == ITEM_CLOCK && b == ITEM_TRAY))) {
		return 0;
	}
	bool any = tray_count() > 0;
	for (int k = 0; k < STATUS_KINDS; k++) {
		any = any || status_present(tray_status[k]);
	}
	return any ? t->bar.separator_padding.left + t->bar.separator_width +
		t->bar.separator_padding.right : 0;
}

/* Work out where everything goes: bar->hits, left to right. */
static void layout(struct bar *bar, cairo_t *cr) {
	const struct theme *t = app.theme;
	if (!app.icons) {
		app.icons = icons_create(app.icon_theme);
	}
	int x0 = t->bar.padding.left, x1 = bar->width - t->bar.padding.right;
	int gap = t->bar.spacing;
	char clock[256];
	clock_text(clock, sizeof(clock));
	/* The widths of everything but the windows. */
	int fixed = 0, ntasks = 0, nparts = 0, nspacers = 0;
	bool tasks = false;
	struct task *task;
	wl_list_for_each(task, &app.tasks, link) {
		ntasks += task_shown(task);
	}
	int start_w = t->bar.start_width > 0 ? t->bar.start_width :
		text_width(cr, t->bar.font, t->bar.start_label) +
		t->bar.start.padding.left + t->bar.start.padding.right;
	int clock_w = text_width(cr, t->bar.clock_font, clock) +
		t->bar.clock.padding.left + t->bar.clock.padding.right;
	int tray_px = icon_size(bar, t->bar.tray_icon_size, &t->bar.tray.padding);
	int tray_w = tray_px + t->bar.tray.padding.left +
		t->bar.tray.padding.right;
	int ntray = tray_count();
	int shortcut_w = icon_size(bar, t->bar.shortcut_icon_size,
		&t->bar.shortcut.padding) + t->bar.shortcut.padding.left +
		t->bar.shortcut.padding.right;
	int status_px = icon_size(bar, t->bar.status_icon_size,
		&t->bar.status.padding);
	int status_w[STATUS_KINDS];
	for (int k = 0; k < STATUS_KINDS; k++) {
		char words[16];
		status_words(k, words, sizeof(words));
		bool tint;
		bool picture = status_surface(k, status_px * (bar->output ?
			bar->output->scale : 1),
			&tint) != NULL;
		if (!picture && !words[0]) {
			status_instead(k, words, sizeof(words));
		}
		status_w[k] = (picture ? status_px : 0) +
			(words[0] ? text_width(cr, t->bar.font, words) +
			(picture ? t->bar.spacing : 0) : 0) +
			t->bar.status.padding.left + t->bar.status.padding.right;
	}
	int ws_w[MAX_WORKSPACES];
	for (int i = 0; i < app.nworkspaces; i++) {
		ws_w[i] = text_width(cr, t->bar.font, app.workspaces[i].name) +
			t->bar.workspace.padding.left + t->bar.workspace.padding.right;
	}
	for (int i = 0; i < app.items.n; i++) {
		int sep = separator_room(i);
		fixed += sep;
		nparts += sep > 0;
		switch (app.items.kind[i]) {
		case ITEM_START:
			fixed += start_w;
			nparts++;
			break;
		case ITEM_CLOCK:
			fixed += clock_w;
			nparts++;
			break;
		case ITEM_TRAY:
			fixed += tray_w * ntray;
			nparts += ntray;
			for (int k = 0; k < STATUS_KINDS; k++) {
				if (status_present(tray_status[k])) {
					fixed += status_w[tray_status[k]];
					nparts++;
				}
			}
			break;
		case ITEM_SHORTCUTS:
			look_up_shortcuts();
			for (int k = 0; k < app.nshortcuts; k++) {
				if (app.shortcut_apps[k].name) {
					fixed += shortcut_w;
					nparts++;
				}
			}
			break;
		case ITEM_WORKSPACES:
			for (int w = 0; w < app.nworkspaces; w++) {
				fixed += ws_w[w];
				nparts++;
			}
			break;
		case ITEM_TASKS:
			tasks = true;
			nparts += ntasks;
			break;
		case ITEM_SPACER:
			nspacers++;
			break;
		case ITEM_NETWORK: /* parts of the tray, never items */
		case ITEM_VOLUME:
		case ITEM_BATTERY:
		case ITEM_BELL:
		case ITEM_KINDS:
			break;
		}
	}
	int room = x1 - x0 - fixed - gap * max(nparts - 1, 0);
	int task_w = tasks && ntasks ? room / ntasks : 0;
	int most = app.buttons != BUTTONS_ICONS ? t->bar.task_width :
		icon_size(bar, t->bar.task_icon_size, &t->bar.task.padding) +
		t->bar.task.padding.left + t->bar.task.padding.right;
	if (task_w > most) {
		task_w = most;
	}
	/* What is left over goes to the spacers. With none it goes after the
	 * windows, so what follows the Tasks item sits at the right. */
	int spare = max(room - (tasks ? task_w * ntasks : 0), 0);
	int spacer_w = nspacers ? spare / nspacers : 0;
	bar->nhits = 0;
	bar->nseparators = 0;
	int x = x0;
	for (int i = 0; i < app.items.n; i++) {
		int sep = separator_room(i);
		if (sep > 0) {
			bar->separator_x[bar->nseparators++] =
				x + t->bar.separator_padding.left;
			x += sep + gap;
		}
		switch (app.items.kind[i]) {
		case ITEM_START:
			add_hit(bar, x, x + start_w, ITEM_START, 0, NULL);
			x += start_w + gap;
			break;
		case ITEM_CLOCK:
			add_hit(bar, x, x + clock_w, ITEM_CLOCK, 0, NULL);
			x += clock_w + gap;
			break;
		case ITEM_TRAY:
			for (int k = 0; k < ntray; k++) {
				add_hit(bar, x, x + tray_w, ITEM_TRAY, k, NULL);
				x += tray_w + gap;
			}
			for (int k = 0; k < STATUS_KINDS; k++) {
				enum status_kind sk = tray_status[k];
				if (status_present(sk)) {
					add_hit(bar, x, x + status_w[sk], tray_part[k], 0, NULL);
					x += status_w[sk] + gap;
				}
			}
			break;
		case ITEM_SHORTCUTS:
			for (int k = 0; k < app.nshortcuts; k++) {
				if (app.shortcut_apps[k].name) {
					add_hit(bar, x, x + shortcut_w, ITEM_SHORTCUTS, k, NULL);
					x += shortcut_w + gap;
				}
			}
			break;
		case ITEM_WORKSPACES:
			for (int w = 0; w < app.nworkspaces; w++) {
				add_hit(bar, x, x + ws_w[w], ITEM_WORKSPACES, w, NULL);
				x += ws_w[w] + gap;
			}
			break;
		case ITEM_TASKS:
			if (task_w > 0) {
				wl_list_for_each(task, &app.tasks, link) {
					if (task_shown(task)) {
						add_hit(bar, x, x + task_w, ITEM_TASKS, 0, task);
						x += task_w + gap;
					}
				}
			}
			x += nspacers ? 0 : spare;
			break;
		case ITEM_SPACER:
			x += spacer_w;
			break;
		case ITEM_NETWORK: /* parts of the tray, never items */
		case ITEM_VOLUME:
		case ITEM_BATTERY:
		case ITEM_BELL:
		case ITEM_KINDS:
			break;
		}
	}
}

static void draw_part(cairo_t *cr, const struct theme_bar_item *look,
		const char *font, const char *text, bool centre, double x, double y,
		double w, double h) {
	draw_item(cr, app.theme, look, x, y, w, h);
	int room = (int)w - look->padding.left - look->padding.right;
	if (!text || !text[0] || room <= 0) {
		return;
	}
	PangoLayout *l = draw_layout(cr, font, text, room);
	int tw, th;
	pango_layout_get_pixel_size(l, &tw, &th);
	double tx = x + look->padding.left + (centre ? (room - tw) / 2.0 : 0);
	double inner = h - look->padding.top - look->padding.bottom;
	double ty = y + look->padding.top + (inner - th) / 2.0;
	draw_colour(cr, &look->text);
	cairo_move_to(cr, (int)tx, (int)ty);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

/* s, scaled to size square at x, y; in colour if given, as a symbolic icon
 * is: its shape filled with the part's text colour. */
static void draw_icon(cairo_t *cr, cairo_surface_t *s, double x, double y,
		int size, const struct theme_colour *colour) {
	int w = cairo_image_surface_get_width(s);
	int h = cairo_image_surface_get_height(s);
	if (w <= 0 || h <= 0) {
		return;
	}
	double k = (double)size / (w > h ? w : h);
	cairo_save(cr);
	cairo_translate(cr, (int)(x + (size - w * k) / 2),
		(int)(y + (size - h * k) / 2));
	cairo_scale(cr, k, k);
	if (colour) {
		draw_colour(cr, colour);
		cairo_mask_surface(cr, s, 0, 0);
	} else {
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
	}
	cairo_restore(cr);
}

static void buffer_release(void *data, struct wl_buffer *buffer) {
	wl_buffer_destroy(buffer);
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_release,
};

/* Tell the compositor where the picture just drawn for surface is glass, by
 * the theme's Blur section, so it can blur what shows through. It takes
 * effect with the picture, at the next commit. */
static void send_glass(struct wl_surface *surface, const void *data, int pw,
		int ph, int stride, int scale) {
	if (!app.glass) {
		return;
	}
	if (!app.theme || app.theme->blur.radius <= 0) {
		visiwm_glass_manager_v1_set_glass(app.glass, surface, NULL);
		return;
	}
	pixman_region32_t px;
	blur_glass_region_max(&px, data, pw, ph, stride,
		(app.theme->blur.glass * 255 + 50) / 100, BLUR_MAX_RECTS);
	struct wl_region *region = wl_compositor_create_region(app.compositor);
	int n;
	const pixman_box32_t *b = pixman_region32_rectangles(&px, &n);
	for (int i = 0; i < n; i++) {
		/* Into logical pixels, rounding outwards. */
		int x1 = b[i].x1 / scale, y1 = b[i].y1 / scale;
		int x2 = (b[i].x2 + scale - 1) / scale;
		int y2 = (b[i].y2 + scale - 1) / scale;
		wl_region_add(region, x1, y1, x2 - x1, y2 - y1);
	}
	pixman_region32_fini(&px);
	visiwm_glass_manager_v1_set_glass(app.glass, surface, region);
	wl_region_destroy(region);
}

/* A new picture for surface, w by h logical pixels, drawn by draw (NULL:
 * seen through). */
static void present(struct wl_surface *surface, int w, int h, int scale,
		void (*draw)(void *data, cairo_surface_t *s, int scale), void *data_) {
	int pw = w * scale, ph = h * scale;
	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, pw);
	size_t size = (size_t)stride * ph;
	int fd = memfd_create("visiwm-bar", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) != 0) {
		perror("visiwm-bar: memfd");
		if (fd >= 0) {
			close(fd);
		}
		return;
	}
	if (draw) {
		void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
			0);
		if (data == MAP_FAILED) {
			close(fd);
			return;
		}
		cairo_surface_t *s = cairo_image_surface_create_for_data(data,
			CAIRO_FORMAT_ARGB32, pw, ph, stride);
		draw(data_, s, scale);
		cairo_surface_flush(s);
		send_glass(surface, data, pw, ph, stride, scale);
		cairo_surface_destroy(s);
		munmap(data, size);
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(app.shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, pw, ph,
		stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(buffer, &buffer_listener, NULL);

	wl_surface_set_buffer_scale(surface, scale);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, pw, ph);
	wl_surface_commit(surface);
}

/* The box of an icon or the clock. A tint over nothing goes snugly around
 * what is in it, w by h in the middle of the bar's height from x, rather
 * than over the whole part with its uneven padding. */
static void draw_behind(cairo_t *cr, const struct bar *bar,
		const struct hit *hit, const struct theme_bar_item *look, double x,
		double w, double h) {
	double top = app.theme->bar.padding.top, all = inner_height(bar);
	if (!draw_is_open_tint(look)) {
		draw_item(cr, app.theme, look, hit->x0, top, hit->x1 - hit->x0, all);
		return;
	}
	draw_look(cr, app.theme, &look->look, hit->x0, top, hit->x1 - hit->x0,
		all);
	const int around = 6;
	h = h + 2 * around < all ? h + 2 * around : all;
	draw_tint(cr, look, (int)x - around, (int)(top + (all - h) / 2),
		(int)w + 2 * around, (int)h);
}

/* A window's button with its app's icon, and its name beside it if that is
 * wanted and there is room. */
static void draw_task(cairo_t *cr, const struct bar *bar,
		const struct hit *hit, const struct theme_bar_item *look, double y,
		double h, int scale) {
	const struct theme *t = app.theme;
	const char *text = task_text(hit->task);
	int w = hit->x1 - hit->x0;
	int room = w - look->padding.left - look->padding.right;
	int px = icon_size(bar, t->bar.task_icon_size, &look->padding);
	px = px < room ? px : room;
	bool icons_only = app.buttons == BUTTONS_ICONS;
	draw_item(cr, t, look, hit->x0, y, w, h);
	const struct theme_bar_item plain = {{0}, look->padding, look->text,
		false};
	cairo_surface_t *s = px > 0 ? task_surface(hit->task, px * scale) : NULL;
	if (!s) {
		char letter[8] = "?";
		if (icons_only && text && text[0]) {
			snprintf(letter, sizeof(letter), "%.*s",
				(int)(g_utf8_next_char(text) - text), text);
		}
		draw_part(cr, &plain, t->bar.font, icons_only ? letter : text,
			icons_only, hit->x0, y, w, h);
		return;
	}
	double x = hit->x0 + look->padding.left +
		(icons_only ? (room - px) / 2 : 0);
	double inner = h - look->padding.top - look->padding.bottom;
	/* As faint as its text is beside that of the other buttons. */
	double full = t->bar.task.text.a;
	double alpha = full > 0 && look->text.a < full ? look->text.a / full : 1;
	if (alpha < 1) {
		cairo_push_group(cr);
	}
	draw_icon(cr, s, x, y + look->padding.top + (inner - px) / 2, px, NULL);
	if (alpha < 1) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, alpha);
	}
	if (!icons_only) {
		struct theme_bar_item rest = plain;
		rest.padding.left = 0;
		x += px + ICON_GAP;
		draw_part(cr, &rest, t->bar.font, text, false, x, y, hit->x1 - x, h);
	}
}

/* Draw bar into s, scale pixels to a logical pixel. */
static void paint(void *data, cairo_surface_t *s, int scale) {
	struct bar *bar = data;
	const struct theme *t = app.theme;
	cairo_t *cr = cairo_create(s);
	cairo_scale(cr, scale, scale);
	draw_look(cr, t, &t->bar.look, 0, 0, bar->width, bar->height);
	layout(bar, cr);
	double y = t->bar.padding.top;
	double h = bar->height - t->bar.padding.top - t->bar.padding.bottom;
	for (int i = 0; i < bar->nseparators; i++) {
		const struct theme_box *p = &t->bar.separator_padding;
		draw_look(cr, t, &t->bar.separator, bar->separator_x[i],
			y + p->top, t->bar.separator_width, h - p->top - p->bottom);
	}
	char clock[256];
	clock_text(clock, sizeof(clock));
	for (int i = 0; i < bar->nhits; i++) {
		const struct hit *hit = &bar->hits[i];
		const struct theme_bar_item *look = hit_look(bar, i);
		const char *text = NULL, *font = t->bar.font;
		bool centre = true;
		switch (hit->kind) {
		case ITEM_START:
			text = t->bar.start_label;
			break;
		case ITEM_WORKSPACES:
			text = app.workspaces[hit->workspace].name;
			break;
		case ITEM_TASKS:
			if (app.buttons != BUTTONS_TEXT) {
				draw_task(cr, bar, hit, look, y, h, scale);
				continue;
			}
			text = task_text(hit->task);
			centre = false;
			break;
		case ITEM_CLOCK:
			text = clock;
			font = t->bar.clock_font;
			if (draw_is_open_tint(look)) {
				double room = hit->x1 - hit->x0 - look->padding.left -
					look->padding.right;
				double w = text_width(cr, font, text);
				draw_behind(cr, bar, hit, look, hit->x0 + look->padding.left +
					(room - w) / 2, w, text_height(cr, font));
				draw_part(cr, &(struct theme_bar_item){{0}, look->padding,
					look->text, false}, font, text, true, hit->x0, y,
					hit->x1 - hit->x0, h);
				continue;
			}
			break;
		case ITEM_TRAY:
		case ITEM_SHORTCUTS: {
			bool tray = hit->kind == ITEM_TRAY, tint = false;
			int px = icon_size(bar, tray ? t->bar.tray_icon_size :
				t->bar.shortcut_icon_size, &look->padding);
			cairo_surface_t *s = tray ? tray_icon(hit->workspace, px * scale,
				app.icons) : shortcut_surface(hit->workspace, px * scale,
				&tint);
			tint = tray ? tray_symbolic(hit->workspace) : tint;
			double room = hit->x1 - hit->x0 - look->padding.left -
				look->padding.right;
			draw_behind(cr, bar, hit, look, hit->x0 + look->padding.left +
				(room - px) / 2, px, px);
			if (s) {
				draw_icon(cr, s, hit->x0 + look->padding.left +
					(room - px) / 2, y + (h - px) / 2, px,
					tint ? &look->text : NULL);
			} else {
				const char *title = tray ? tray_title(hit->workspace) :
					app.shortcut_apps[hit->workspace].name;
				char letter[8] = "?";
				if (title && title[0]) {
					snprintf(letter, sizeof(letter), "%.*s",
						(int)(g_utf8_next_char(title) - title), title);
				}
				draw_part(cr, &(struct theme_bar_item){{0}, look->padding,
					look->text, false}, font, letter, true, hit->x0, y,
					hit->x1 - hit->x0, h);
			}
			continue;
		}
		case ITEM_NETWORK:
		case ITEM_VOLUME:
		case ITEM_BATTERY:
		case ITEM_BELL: {
			enum status_kind k = status_of(hit->kind);
			int px = icon_size(bar, t->bar.status_icon_size, &look->padding);
			draw_behind(cr, bar, hit, look, hit->x0 + look->padding.left,
				hit->x1 - hit->x0 - look->padding.left - look->padding.right,
				px);
			bool tint;
			cairo_surface_t *s = status_surface(k, px * scale, &tint);
			char words[16];
			status_words(k, words, sizeof(words));
			double x = hit->x0 + look->padding.left;
			if (s) {
				draw_icon(cr, s, x, y + (h - px) / 2, px,
					tint ? &look->text : NULL);
				x += px + t->bar.spacing;
			} else if (!words[0]) {
				status_instead(k, words, sizeof(words));
			}
			if (words[0]) {
				struct theme_bar_item plain = {{0}, look->padding, look->text,
					false};
				plain.padding.left = 0;
				draw_part(cr, &plain, font, words, false, x, y,
					hit->x1 - x, h);
			}
			continue;
		}
		case ITEM_SPACER:
		case ITEM_KINDS:
			break;
		}
		draw_part(cr, look, font, text, centre, hit->x0, y,
			hit->x1 - hit->x0, h);
	}
	cairo_destroy(cr);
	cairo_surface_flush(s);
}

static void draw_bar(struct bar *bar) {
	if (bar->configured && bar->width > 0 && bar->height > 0) {
		present(bar->surface, bar->width, bar->height, bar->output->scale,
			paint, bar);
	}
}

static void redraw_all(void) {
	struct output *o;
	wl_list_for_each(o, &app.outputs, link) {
		if (o->bar) {
			draw_bar(o->bar);
		}
	}
	app.redraw = false;
}

/* ---- Bars ---------------------------------------------------------------- */

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *layer,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct bar *bar = data;
	zwlr_layer_surface_v1_ack_configure(layer, serial);
	bar->width = width;
	if (height) {
		bar->height = height;
	}
	bar->configured = true;
	draw_bar(bar);
}

static void bar_destroy(struct bar *bar);

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *layer) {
	struct bar *bar = data;
	bar->output->bar = NULL;
	bar_destroy(bar);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = layer_configure,
	.closed = layer_closed,
};

/* Whether the Monitors setting takes in this output. */
static bool wanted(const struct output *o) {
	if (strcasecmp(app.monitors, "All") == 0) {
		return true;
	}
	if (!o->name) {
		return false;
	}
	char list[1024];
	snprintf(list, sizeof(list), "%s", app.monitors);
	char *save;
	for (char *w = strtok_r(list, " \t,", &save); w;
			w = strtok_r(NULL, " \t,", &save)) {
		if (strcmp(w, o->name) == 0) {
			return true;
		}
	}
	return false;
}

/* Along the edge of the monitor that the bar is on, from its left. */
static uint32_t bar_edge(void) {
	return ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		(app.top ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP :
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
}

static void bar_create(struct output *o) {
	if (o->bar || !wanted(o) || !app.layer_shell) {
		return;
	}
	struct bar *bar = calloc(1, sizeof(*bar));
	bar->output = o;
	bar->hover = -1;
	bar->height = bar_height();
	bar->surface = wl_compositor_create_surface(app.compositor);
	bar->layer = zwlr_layer_shell_v1_get_layer_surface(app.layer_shell,
		bar->surface, o->wl, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "visiwm-bar");
	zwlr_layer_surface_v1_add_listener(bar->layer, &layer_listener, bar);
	zwlr_layer_surface_v1_set_size(bar->layer, 0, bar->height);
	zwlr_layer_surface_v1_set_anchor(bar->layer,
		bar_edge() | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	int zone = app.theme->bar.reserve >= 0 ? app.theme->bar.reserve :
		bar->height;
	zwlr_layer_surface_v1_set_exclusive_zone(bar->layer,
		app.reserve ? zone : 0);
	wl_surface_commit(bar->surface);
	o->bar = bar;
}

/* ---- The start menu ------------------------------------------------------- */

static cairo_surface_t *app_icon(void *data, const struct app *a, int px) {
	cairo_surface_t *s = a->icon ? icons_get(app.icons, a->icon, px) : NULL;
	bool tint;
	static const char *const any[] = {"application-x-executable",
		"application-default-icon", NULL};
	return s ? s : named_icon(any, app.theme->start_menu.icons, px, &tint);
}

static cairo_surface_t *menu_icon(void *data, const char *const *names,
		int px, bool *tint) {
	return named_icon(names, app.theme->start_menu.icons, px, tint);
}

static bool is_shortcut(void *data, const struct app *a) {
	return app_ids_find(app.shortcuts, app.nshortcuts, a->id) >= 0;
}

static void prepare_icons(void) {
	if (!app.icons) {
		app.icons = icons_create(app.icon_theme);
	}
	icons_retry(app.icons);
	app.menu.icon = app_icon;
	app.menu.named_icon = menu_icon;
	app.menu.is_shortcut = is_shortcut;
}

/* The apps pinned in the start menu. */
static void load_pins(void) {
	char path[4096];
	if (config_path(path, sizeof(path), "pinned-apps", "")) {
		app_ids_load(app.menu.pinned, &app.menu.npinned, START_MAX_PINNED,
			path);
	}
}

static void save_ids(const char *name, char *const *ids, int n) {
	char *text = app_ids_print(ids, n);
	if (text) {
		config_write(name, text);
	}
	free(text);
}

static void arm_clock(void);

static void start_close(void) {
	struct output *o;
	wl_list_for_each(o, &app.outputs, link) {
		if (o->shield) {
			zwlr_layer_surface_v1_destroy(o->shield->layer);
			wl_surface_destroy(o->shield->surface);
			free(o->shield);
			o->shield = NULL;
		}
	}
	if (app.start.surface) {
		zwlr_layer_surface_v1_destroy(app.start.layer);
		wl_surface_destroy(app.start.surface);
	}
	memset(&app.start, 0, sizeof(app.start));
	app.on_shield = false;
	app.repeat_key = 0;
	status_view_close(&app.status);
	app.menu.nshown = 0;
	apps_finish(&app.menu.apps);
}

static void paint_start(void *data, cairo_surface_t *s, int scale) {
	cairo_t *cr = cairo_create(s);
	cairo_scale(cr, scale, scale);
	if (app.start.popup == POPUP_PANEL) {
		bar_panel_paint(&app.panel, cr);
	} else if (app.start.popup == POPUP_CALENDAR) {
		calendar_paint(&app.calendar, cr);
	} else if (app.start.popup == POPUP_NOTICES) {
		notice_list_paint(&app.notices, cr, scale);
	} else if (app.start.popup >= POPUP_STATUS) {
		status_panel_paint(&app.status, cr, scale);
	} else {
		start_menu_paint(&app.menu, cr, scale);
	}
	cairo_destroy(cr);
	cairo_surface_flush(s);
}

static void draw_start(void) {
	struct start_menu *m = &app.menu;
	app.start.redraw = false;
	if (app.start.configured && app.start.popup == POPUP_CALENDAR) {
		calendar_layout(&app.calendar, app.theme);
		present(app.start.surface, app.calendar.width, app.calendar.height,
			app.start.output->scale, paint_start, NULL);
	} else if (app.start.configured && (app.start.popup == POPUP_PANEL ||
			app.start.popup >= POPUP_STATUS)) {
		int w, h;
		if (app.start.popup == POPUP_PANEL) {
			bar_panel_layout(&app.panel, app.theme);
			w = app.panel.width;
			h = app.panel.height;
		} else if (app.start.popup == POPUP_NOTICES) {
			notice_list_layout(&app.notices, app.theme, app.start.most);
			w = app.notices.width;
			h = app.notices.height;
		} else {
			status_panel_layout(&app.status, app.theme);
			w = app.status.width;
			h = app.status.height;
			if (app.start.most > 0 && h > app.start.most) {
				h = app.start.most;   /* the rest is off the monitor */
			}
		}
		if (h != app.start.height) {
			/* Drawn once VisiWM has made room. */
			zwlr_layer_surface_v1_set_size(app.start.layer, w, h);
			wl_surface_commit(app.start.surface);
			return;
		}
		present(app.start.surface, w, h, app.start.output->scale, paint_start,
			NULL);
	} else if (app.start.configured) {
		/* The scroll bar comes and goes with what is listed. */
		start_menu_layout(m, app.theme, m->width, m->height);
		present(app.start.surface, m->width, m->height,
			app.start.output->scale, paint_start, NULL);
	}
}

static void start_configure(void *data, struct zwlr_layer_surface_v1 *layer,
		uint32_t serial, uint32_t width, uint32_t height) {
	zwlr_layer_surface_v1_ack_configure(layer, serial);
	if (width && height && app.start.popup == POPUP_START) {
		app.menu.width = width;
		app.menu.height = height;
	}
	app.start.height = height;
	app.start.configured = true;
	draw_start();
}

static void start_closed(void *data, struct zwlr_layer_surface_v1 *layer) {
	start_close();
}

static const struct zwlr_layer_surface_v1_listener start_listener = {
	.configure = start_configure,
	.closed = start_closed,
};

/* Beside the bar. Takes effect with the surface's next commit. */
static void start_place(void) {
	int edge = app.start.edge;
	zwlr_layer_surface_v1_set_anchor(app.start.layer, bar_edge());
	zwlr_layer_surface_v1_set_margin(app.start.layer, app.top ? edge : 0, 0,
		app.top ? 0 : edge, app.start.margin);
}

/* The bars, and the panel with them, to the edge app.top says. */
static void bars_move(void) {
	struct output *o;
	wl_list_for_each(o, &app.outputs, link) {
		if (o->bar) {
			zwlr_layer_surface_v1_set_anchor(o->bar->layer,
				bar_edge() | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
			wl_surface_commit(o->bar->surface);
		}
	}
	if (app.start.layer) {
		start_place();
		wl_surface_commit(app.start.surface);
	}
}

/* The menu itself, on a monitor w by h, beside its bar. */
static void start_create(int w, int h) {
	struct output *o = app.start.output;
	const struct theme *t = app.theme;
	int edge = (o->bar ? o->bar->height : 0) + t->start_menu.gap;
	int width = t->start_menu.width < w ? t->start_menu.width : w;
	int height = t->start_menu.height;
	if (app.start.popup == POPUP_PANEL) {
		bar_panel_layout(&app.panel, t);
		width = app.panel.width;
		height = app.panel.height;
	} else if (app.start.popup == POPUP_CALENDAR) {
		calendar_layout(&app.calendar, t);
		width = app.calendar.width;
		height = app.calendar.height;
	} else if (app.start.popup == POPUP_NOTICES) {
		notice_list_layout(&app.notices, t, h - edge);
		width = app.notices.width;
		height = app.notices.height;
	} else if (app.start.popup >= POPUP_STATUS) {
		status_panel_layout(&app.status, t);
		width = app.status.width;
		height = app.status.height;
	}
	app.start.most = h - edge;
	if (height > h - edge) {
		height = h - edge;
	}
	if (width < 1 || height < 1) {
		start_close();
		return;
	}
	int left = app.start.left < 0 ? (w - width) / 2 :
		app.start.left;
	if (app.start.popup >= POPUP_CALENDAR && app.start.left >= 0) {
		left -= width / 2;  /* its middle at the clock's or the icon's */
		int most = w - width - t->bar.padding.right;
		left = left > most ? most : left;  /* in line with the bar's end */
	}
	left = left > w - width ? w - width : left;
	left = left > 0 ? left : 0;
	app.menu.width = width;
	app.menu.height = height;
	app.start.surface = wl_compositor_create_surface(app.compositor);
	app.start.layer = zwlr_layer_shell_v1_get_layer_surface(app.layer_shell,
		app.start.surface, o->wl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		app.start.popup == POPUP_PANEL ? "visiwm-bar-panel" :
		app.start.popup == POPUP_CALENDAR ? "visiwm-calendar" :
		app.start.popup == POPUP_NOTICES ? "visiwm-notifications" :
		app.start.popup >= POPUP_STATUS ? "visiwm-status" :
		"visiwm-start-menu");
	struct zwlr_layer_surface_v1 *layer = app.start.layer;
	zwlr_layer_surface_v1_add_listener(layer, &start_listener, NULL);
	zwlr_layer_surface_v1_set_size(layer, width, height);
	app.start.edge = edge;
	app.start.margin = left;
	start_place();
	zwlr_layer_surface_v1_set_exclusive_zone(layer, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(layer, 1);
	wl_surface_commit(app.start.surface);
}

static void shield_configure(void *data, struct zwlr_layer_surface_v1 *layer,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct shield *shield = data;
	zwlr_layer_surface_v1_ack_configure(layer, serial);
	if (!width || !height) {
		return;
	}
	present(shield->surface, width, height, 1, NULL, NULL);
	if (shield->output == app.start.output && !app.start.surface) {
		start_create(width, height);
	}
}

static const struct zwlr_layer_surface_v1_listener shield_listener = {
	.configure = shield_configure,
	.closed = start_closed,
};

static bool is_status(enum item_kind kind) {
	return kind == ITEM_VOLUME || kind == ITEM_NETWORK ||
		kind == ITEM_BATTERY || kind == ITEM_BELL;
}

static cairo_surface_t *panel_icon(void *data, const char *const *names,
		int px, bool *tint) {
	(void)data;
	return named_icon(names, app.theme->status_panel.icons, px, tint);
}

/* Something in the open status panel is no longer as it shows. */
static void status_news(void) {
	if (app.start.open && app.start.popup >= POPUP_STATUS &&
			app.start.popup != POPUP_NOTICES) {
		status_view_fill(&app.status);
		app.start.redraw = true;
	}
}

static void time_now(struct tm *tm) {
	time_t now = time(NULL);
	localtime_r(&now, tm);
}

static void notices_open(void);

/* Open it on o, its left edge at the start button's; or the calendar, over
 * the clock; or the bar's settings, at left (-1: in the middle). Or close it
 * if it is open. */
static void start_toggle(struct output *o, enum popup popup, int left) {
	if (app.start.open) {
		bool same = app.start.popup == popup;
		start_close();
		if (same) {
			return;
		}
	}
	if (!o || !o->done) {
		return;
	}
	app.start.open = true;
	app.start.output = o;
	app.start.popup = popup;
	app.start.left = left;
	for (int i = 0; o->bar && i < o->bar->nhits; i++) {
		const struct hit *h = &o->bar->hits[i];
		if (popup == POPUP_START && h->kind == ITEM_START) {
			app.start.left = h->x0;
		} else if (popup == POPUP_CALENDAR && h->kind == ITEM_CLOCK) {
			app.start.left = (h->x0 + h->x1) / 2;
		} else if (popup >= POPUP_STATUS && is_status(h->kind) &&
				status_of(h->kind) == (enum status_kind)(popup - POPUP_STATUS)) {
			app.start.left = (h->x0 + h->x1) / 2;
		}
	}
	if (popup == POPUP_PANEL) {
		bar_panel_open(&app.panel, &app.items, app.buttons, app.top,
			app.place);
	} else if (popup == POPUP_CALENDAR) {
		struct tm now;
		time_now(&now);
		calendar_open(&app.calendar, &now);
		arm_clock();  /* it may show seconds where the bar doesn't */
	} else if (popup == POPUP_NOTICES) {
		notices_open();
	} else if (popup >= POPUP_STATUS) {
		enum status_kind kind = (enum status_kind)(popup - POPUP_STATUS);
		app.status.named_icon = panel_icon;
		status_view_open(&app.status, kind, app.status_settings[kind],
			status_news);
	} else {
		apps_load(&app.menu.apps);
		prepare_icons();
		load_pins();
		for (int i = 0; app.shortcuts_read && i < app.nshortcuts; i++) {
			if (!app.shortcut_apps[i].name) {
				/* It may have been installed since. */
				app.installed_at = 0;
				app.shortcuts_read = false;
				app.redraw = true;
			}
		}
		start_menu_open(&app.menu);
	}
	struct output *each;
	wl_list_for_each(each, &app.outputs, link) {
		if (!each->done) {
			continue;
		}
		struct shield *shield = calloc(1, sizeof(*shield));
		shield->output = each;
		shield->surface = wl_compositor_create_surface(app.compositor);
		shield->layer = zwlr_layer_shell_v1_get_layer_surface(app.layer_shell,
			shield->surface, each->wl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
			"visiwm-start-shield");
		zwlr_layer_surface_v1_add_listener(shield->layer, &shield_listener,
			shield);
		zwlr_layer_surface_v1_set_anchor(shield->layer,
			ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
		zwlr_layer_surface_v1_set_exclusive_zone(shield->layer, -1);
		wl_surface_commit(shield->surface);
		each->shield = shield;
	}
}

/* The ShowStartMenu, ShowBarPanel and ShowCalendar actions: on the monitor called name, or
 * any with a bar. */
static void start_toggle_on(const char *name, enum popup popup) {
	struct output *o, *found = NULL;
	wl_list_for_each(o, &app.outputs, link) {
		if (o->name && strcmp(o->name, name) == 0) {
			found = o;
			break;
		}
		if (!found || (o->bar && !found->bar)) {
			found = o;
		}
	}
	int left = popup == POPUP_START ? 0 : -1;
	if (popup == POPUP_PANEL && found && found == app.clicked) {
		left = app.clicked_x;
	}
	app.clicked = NULL;
	start_toggle(found, popup, left);
}

static void open_app(const struct app *a) {
	char *terminal = NULL;
	if (a->terminal) {
		char *reply = ctl("terminal");
		terminal = strdup(reply ? reply + 3 : "");
		terminal[strcspn(terminal, "\n")] = '\0';
		free(reply);
	}
	if (!app_start(a, terminal)) {
		fprintf(stderr, "visiwm-bar: couldn't start %s (%s)\n", a->name,
			a->exec);
	}
	free(terminal);
}

/* Start the app with that id, as its file is now: an update may have changed
 * its command. */
static bool open_id(const char *id) {
	struct app_list list = {0};
	apps_load(&list);
	const struct app *a = app_by_id(&list, id);
	if (a) {
		open_app(a);
	}
	apps_finish(&list);
	return a != NULL;
}

static void toggle_pin(int shown);
static void toggle_shortcut(int shown);

/* An app or a button was chosen: do it, and close. */
static void start_choose(struct start_hit hit) {
	if (hit.kind == START_APP) {
		const struct app *a = start_menu_app(&app.menu, hit.index);
		if (a) {
			open_app(a);
		}
	} else if (hit.kind == START_CHOICE && hit.index != START_OPEN) {
		app.menu.asking = false;
		app.start.redraw = true;
		if (hit.index == START_PIN) {
			toggle_pin(app.menu.asked);
		} else {
			toggle_shortcut(app.menu.asked);
		}
		return;
	} else if (hit.kind == START_CHOICE) {
		start_choose((struct start_hit){START_APP, app.menu.asked});
		return;
	} else if (hit.kind == START_BUTTON) {
		free(app.pending);
		app.pending = strdup(app.menu.buttons[hit.index].actions);
	} else {
		return;
	}
	start_close();
}

static void toggle_pin(int shown) {
	const struct app *a = start_menu_app(&app.menu, shown);
	if (a && start_menu_toggle_pin(&app.menu, a)) {
		save_ids("pinned-apps", app.menu.pinned, app.menu.npinned);
		app.start.redraw = true;
	}
}

/* Keep what was chosen in the bar itself; the rest still follows bar.conf. */
static void save_choices(void) {
	char items[256], text[600], chosen[300] = "", position[40] = "";
	char buttons[48] = "", place[60] = "";
	bar_items_print(&app.items, items, sizeof(items));
	if (app.chose_items) {
		snprintf(chosen, sizeof(chosen), "Bar { Items = \"%s\" }\n", items);
	}
	if (app.chose_buttons) {
		snprintf(buttons, sizeof(buttons), "Bar { WindowButtons = \"%s\" }\n",
			window_button_names[app.buttons]);
	}
	if (app.chose_position) {
		snprintf(position, sizeof(position), "Bar { Position = \"%s\" }\n",
			app.top ? "Top" : "Bottom");
	}
	if (app.chose_place) {
		snprintf(place, sizeof(place),
			"Notifications { Position = \"%s\" }\n",
			notice_place_names[app.place]);
	}
	snprintf(text, sizeof(text), "# Chosen in the systembar's own panel, "
		"and read after bar.conf, so it wins.\n# Delete this file to go "
		"back to bar.conf.\n%s%s%s%s%s", chosen, buttons, position, place,
		!app.chose_quiet ? "" : app.notify.quiet ?
		"Notifications { DoNotDisturb = \"yes\" }\n" :
		"Notifications { DoNotDisturb = \"no\" }\n");
	config_write("bar-choices.conf", text);
}

static void toggle_shortcut(int shown) {
	const struct app *a = start_menu_app(&app.menu, shown);
	if (!a) {
		return;
	}
	bool on = !is_shortcut(NULL, a);
	if (!app_ids_toggle(app.shortcuts, &app.nshortcuts, MAX_SHORTCUTS,
			a->id)) {
		return;
	}
	forget_shortcuts();
	app.installed_at = 0;  /* the start menu's list may be newer */
	save_ids(SHORTCUTS_FILE, app.shortcuts, app.nshortcuts);
	if (on && bar_items_add_shortcuts(&app.items)) {
		app.chose_items = true;
		save_choices();
	}
	app.redraw = true;
}

static void toasts_close(void);

/* Something was done in the bar's settings: show it on the bar and keep
 * it. */
static void panel_done(enum panel_result result) {
	if (result == PANEL_SAME) {
		return;
	}
	app.start.redraw = true;
	bool was_top = app.top;
	if (result == PANEL_CHANGED) {
		/* Only what was changed here is kept: the rest still follows
		 * bar.conf. */
		if (app.panel.top != app.top) {
			app.top = app.panel.top;
			app.chose_position = true;
		} else if (app.panel.buttons != app.buttons) {
			app.buttons = app.panel.buttons;
			app.chose_buttons = true;
		} else if (app.panel.place != app.place) {
			app.place = app.panel.place;
			app.chose_place = true;
			toasts_close();
			app.news = true;   /* there again, where they go now */
		} else {
			app.items = app.panel.items;
			app.chose_items = true;
		}
		save_choices();
	} else if (result == PANEL_RESET) {
		char path[4096];
		if (config_path(path, sizeof(path), "bar-choices.conf", "")) {
			unlink(path);
		}
		/* Not something that the panel shows. */
		bool quiet = app.notify.quiet, chose_quiet = app.chose_quiet;
		load_settings();
		if (chose_quiet) {
			app.notify.quiet = quiet;
			app.chose_quiet = true;
			save_choices();
		}
		toasts_close();
		app.news = true;
		bar_panel_open(&app.panel, &app.items, app.buttons, app.top,
			app.place);
	}
	if (result != PANEL_DRAW) {
		app.redraw = true;
	}
	if (app.top != was_top) {
		bars_move();
	}
}

/* Something was done in a status panel. */
static void status_done(struct status_event event) {
	if (event.what == STATUS_SAME) {
		return;
	}
	app.start.redraw = true;
	const char *settings = app.status_settings[app.start.popup - POPUP_STATUS];
	if (status_view_do(&app.status, event) && settings[0]) {
		free(app.pending);
		app.pending = strdup(settings);
		start_close();
	}
}

static void notices_button(uint32_t button, bool pressed);
static void notices_sym(xkb_keysym_t sym);

static void start_button(uint32_t button, bool pressed) {
	if (app.start.popup == POPUP_NOTICES) {
		notices_button(button, pressed);
		return;
	}
	if (app.start.popup >= POPUP_STATUS) {
		if (button == BTN_LEFT && pressed) {
			status_done(status_panel_press(&app.status, app.start.x,
				app.start.y));
		} else if (button == BTN_LEFT) {
			status_panel_release(&app.status);
			app.start.redraw = true;
		} else if (button == BTN_MIDDLE && pressed &&
				app.start.popup == POPUP_STATUS + STATUS_VOLUME) {
			status_volume_mute();
		}
		return;
	}
	if (app.start.popup == POPUP_CALENDAR) {
		if (button == BTN_LEFT && pressed &&
				calendar_press(&app.calendar, app.start.x, app.start.y)) {
			app.start.redraw = true;
		}
		return;
	}
	if (app.start.popup == POPUP_PANEL) {
		if (button != BTN_LEFT) {
			return;
		}
		if (pressed) {
			panel_done(bar_panel_press(&app.panel, app.start.x, app.start.y));
		} else {
			bar_panel_release(&app.panel);
		}
		return;
	}
	struct start_menu *m = &app.menu;
	if (!pressed) {
		app.start.dragging = false;
		return;
	}
	struct start_hit hit = start_menu_hit(m, app.start.x, app.start.y);
	if (m->asking && hit.kind != START_CHOICE) {
		/* A click beside it puts it away, and a right one may ask anew. */
		m->asking = false;
		app.start.redraw = true;
		if (button != BTN_RIGHT) {
			return;
		}
		hit = start_menu_hit(m, app.start.x, app.start.y);
	}
	if (button == BTN_RIGHT && hit.kind == START_APP) {
		start_menu_ask(m, hit.index, (int)app.start.x, (int)app.start.y);
		app.start.redraw = true;
	}
	if (button != BTN_LEFT) {
		return;
	}
	if (hit.kind == START_SCROLLBAR) {
		app.start.dragging = true;
		start_menu_drag(m, app.start.y);
		app.start.redraw = true;
	} else if (hit.kind == START_CATEGORY) {
		start_menu_choose_category(m, hit.index);
		app.start.redraw = true;
	} else {
		start_choose(hit);
	}
}

static void start_motion(double x, double y) {
	app.start.x = x;
	app.start.y = y;
	if (app.start.popup == POPUP_PANEL) {
		panel_done(bar_panel_motion(&app.panel, x, y));
	} else if (app.start.popup == POPUP_CALENDAR) {
		if (calendar_set_hover(&app.calendar,
				calendar_hit(&app.calendar, x, y))) {
			app.start.redraw = true;
		}
	} else if (app.start.popup == POPUP_NOTICES) {
		app.start.redraw = notice_list_motion(&app.notices, x, y) ||
			app.start.redraw;
	} else if (app.start.popup >= POPUP_STATUS) {
		status_done(status_panel_motion(&app.status, x, y));
	} else if (app.start.dragging) {
		start_menu_drag(&app.menu, y);
		app.start.redraw = true;
	} else if (start_menu_set_hover(&app.menu,
			start_menu_hit(&app.menu, x, y))) {
		app.start.redraw = true;
	}
}

/* ---- Keys in the start menu ----------------------------------------------- */

static void panel_sym(xkb_keysym_t sym) {
	static const struct {
		xkb_keysym_t sym;
		enum panel_key key;
	} keys[] = {
		{XKB_KEY_Up, PANEL_KEY_UP}, {XKB_KEY_KP_Up, PANEL_KEY_UP},
		{XKB_KEY_Down, PANEL_KEY_DOWN}, {XKB_KEY_KP_Down, PANEL_KEY_DOWN},
		{XKB_KEY_Left, PANEL_KEY_EARLIER},
		{XKB_KEY_KP_Left, PANEL_KEY_EARLIER},
		{XKB_KEY_Right, PANEL_KEY_LATER}, {XKB_KEY_KP_Right, PANEL_KEY_LATER},
		{XKB_KEY_Return, PANEL_KEY_ENTER}, {XKB_KEY_KP_Enter, PANEL_KEY_ENTER},
		{XKB_KEY_space, PANEL_KEY_ENTER},
		{XKB_KEY_Delete, PANEL_KEY_DELETE},
		{XKB_KEY_KP_Delete, PANEL_KEY_DELETE},
		{XKB_KEY_BackSpace, PANEL_KEY_DELETE},
	};
	if (sym == XKB_KEY_Escape) {
		start_close();
		return;
	}
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (keys[i].sym == sym) {
			panel_done(bar_panel_key(&app.panel, keys[i].key));
			return;
		}
	}
}

static void calendar_sym(xkb_keysym_t sym) {
	static const struct {
		xkb_keysym_t sym;
		enum calendar_key key;
	} keys[] = {
		{XKB_KEY_Up, CALENDAR_KEY_UP}, {XKB_KEY_KP_Up, CALENDAR_KEY_UP},
		{XKB_KEY_Down, CALENDAR_KEY_DOWN},
		{XKB_KEY_KP_Down, CALENDAR_KEY_DOWN},
		{XKB_KEY_Left, CALENDAR_KEY_LEFT},
		{XKB_KEY_KP_Left, CALENDAR_KEY_LEFT},
		{XKB_KEY_Right, CALENDAR_KEY_RIGHT},
		{XKB_KEY_KP_Right, CALENDAR_KEY_RIGHT},
		{XKB_KEY_Page_Up, CALENDAR_KEY_PAGE_UP},
		{XKB_KEY_KP_Page_Up, CALENDAR_KEY_PAGE_UP},
		{XKB_KEY_Page_Down, CALENDAR_KEY_PAGE_DOWN},
		{XKB_KEY_KP_Page_Down, CALENDAR_KEY_PAGE_DOWN},
		{XKB_KEY_Home, CALENDAR_KEY_TODAY},
		{XKB_KEY_KP_Home, CALENDAR_KEY_TODAY},
		{XKB_KEY_t, CALENDAR_KEY_TODAY},
		{XKB_KEY_Return, CALENDAR_KEY_ENTER},
		{XKB_KEY_KP_Enter, CALENDAR_KEY_ENTER},
		{XKB_KEY_space, CALENDAR_KEY_ENTER},
		{XKB_KEY_BackSpace, CALENDAR_KEY_BACK},
	};
	if (sym == XKB_KEY_Escape) {
		start_close();
		return;
	}
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (keys[i].sym == sym) {
			calendar_key(&app.calendar, keys[i].key);
			app.start.redraw = true;
			return;
		}
	}
}

static void status_sym(xkb_keysym_t sym, const char *text) {
	static const struct {
		xkb_keysym_t sym;
		enum status_key key;
	} keys[] = {
		{XKB_KEY_Up, STATUS_KEY_UP}, {XKB_KEY_KP_Up, STATUS_KEY_UP},
		{XKB_KEY_ISO_Left_Tab, STATUS_KEY_UP},
		{XKB_KEY_Down, STATUS_KEY_DOWN}, {XKB_KEY_KP_Down, STATUS_KEY_DOWN},
		{XKB_KEY_Tab, STATUS_KEY_DOWN},
		{XKB_KEY_Left, STATUS_KEY_LEFT}, {XKB_KEY_KP_Left, STATUS_KEY_LEFT},
		{XKB_KEY_Right, STATUS_KEY_RIGHT},
		{XKB_KEY_KP_Right, STATUS_KEY_RIGHT},
		{XKB_KEY_Return, STATUS_KEY_ENTER},
		{XKB_KEY_KP_Enter, STATUS_KEY_ENTER},
		{XKB_KEY_BackSpace, STATUS_KEY_BACKSPACE},
	};
	if (sym == XKB_KEY_Escape) {
		struct status_event e = status_panel_key(&app.status,
			STATUS_KEY_ESCAPE);
		if (e.what == STATUS_SAME) {
			start_close();
		} else {
			status_done(e);
		}
		return;
	}
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (keys[i].sym == sym) {
			status_done(status_panel_key(&app.status, keys[i].key));
			return;
		}
	}
	if (text[0]) {
		status_done(status_panel_type(&app.status, text));
	}
}

static void start_sym(xkb_keysym_t sym, const char *text) {
	if (app.start.popup == POPUP_NOTICES) {
		notices_sym(sym);
		return;
	}
	if (app.start.popup >= POPUP_STATUS) {
		status_sym(sym, text);
		return;
	}
	if (app.start.popup == POPUP_PANEL) {
		panel_sym(sym);
		return;
	}
	if (app.start.popup == POPUP_CALENDAR) {
		calendar_sym(sym);
		return;
	}
	struct start_menu *m = &app.menu;
	static const struct {
		xkb_keysym_t sym;
		enum start_key key;
	} keys[] = {
		{XKB_KEY_Up, START_KEY_UP}, {XKB_KEY_KP_Up, START_KEY_UP},
		{XKB_KEY_Down, START_KEY_DOWN}, {XKB_KEY_KP_Down, START_KEY_DOWN},
		{XKB_KEY_Left, START_KEY_LEFT}, {XKB_KEY_KP_Left, START_KEY_LEFT},
		{XKB_KEY_Right, START_KEY_RIGHT},
		{XKB_KEY_KP_Right, START_KEY_RIGHT},
		{XKB_KEY_Page_Up, START_KEY_PAGE_UP},
		{XKB_KEY_KP_Page_Up, START_KEY_PAGE_UP},
		{XKB_KEY_Page_Down, START_KEY_PAGE_DOWN},
		{XKB_KEY_KP_Page_Down, START_KEY_PAGE_DOWN},
		{XKB_KEY_Home, START_KEY_HOME}, {XKB_KEY_KP_Home, START_KEY_HOME},
		{XKB_KEY_End, START_KEY_END}, {XKB_KEY_KP_End, START_KEY_END},
		{XKB_KEY_Tab, START_KEY_TAB},
		{XKB_KEY_ISO_Left_Tab, START_KEY_BACK_TAB},
		{XKB_KEY_BackSpace, START_KEY_BACKSPACE},
	};
	app.start.redraw = true;
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (keys[i].sym == sym) {
			start_menu_key(m, keys[i].key);
			return;
		}
	}
	if (sym == XKB_KEY_Escape) {
		if (m->query[0] || m->asking) {
			start_menu_key(m, START_KEY_CLEAR);
		} else {
			start_close();
		}
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (m->focus == START_CATEGORY && !m->asking) {
			start_menu_key(m, START_KEY_RIGHT);
		} else {
			start_choose(start_menu_chosen(m));
		}
	} else if (sym == XKB_KEY_Menu) {
		if (m->asking) {
			m->asking = false;
		} else if (m->focus == START_APP) {
			start_menu_ask(m, m->selected, -1, 0);
		}
	} else if (text[0]) {
		start_menu_type(m, text);
	}
}

static void press_key(uint32_t key) {
	if (!app.start.configured || !app.xkb_state) {
		return;
	}
	xkb_keysym_t sym = xkb_state_key_get_one_sym(app.xkb_state, key + 8);
	char text[64] = "";
	static const char *const mods[] = {XKB_MOD_NAME_CTRL, XKB_MOD_NAME_ALT,
		XKB_MOD_NAME_LOGO};
	bool held = false;
	for (size_t i = 0; i < 3; i++) {
		held = held || xkb_state_mod_name_is_active(app.xkb_state, mods[i],
			XKB_STATE_MODS_EFFECTIVE) > 0;
	}
	if (app.compose && !held && xkb_compose_state_feed(app.compose, sym) ==
			XKB_COMPOSE_FEED_ACCEPTED) {
		enum xkb_compose_status status =
			xkb_compose_state_get_status(app.compose);
		if (status == XKB_COMPOSE_COMPOSING) {
			return;
		}
		if (status == XKB_COMPOSE_COMPOSED) {
			xkb_compose_state_get_utf8(app.compose, text, sizeof(text));
			xkb_compose_state_reset(app.compose);
			start_sym(XKB_KEY_NoSymbol, text);
			return;
		}
		if (status == XKB_COMPOSE_CANCELLED) {
			xkb_compose_state_reset(app.compose);
			return;
		}
	}
	if (!held) {
		xkb_state_key_get_utf8(app.xkb_state, key + 8, text, sizeof(text));
	}
	start_sym(sym, text);
}

static void set_repeat(uint32_t key) {
	app.repeat_key = key;
	struct itimerspec when = {0};
	if (key && app.repeat_rate > 0) {
		when.it_value.tv_sec = app.repeat_delay / 1000;
		when.it_value.tv_nsec = app.repeat_delay % 1000 * 1000000L + 1;
		when.it_interval.tv_sec = app.repeat_rate == 1;
		when.it_interval.tv_nsec = app.repeat_rate == 1 ? 0 :
			1000000000L / app.repeat_rate;
	}
	timerfd_settime(app.repeat_fd, 0, &when, NULL);
}

static void keyboard_keymap(void *data, struct wl_keyboard *k,
		uint32_t format, int32_t fd, uint32_t size) {
	char *text = format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size ?
		mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
	close(fd);
	if (text == MAP_FAILED) {
		return;
	}
	if (!app.xkb) {
		app.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	}
	struct xkb_keymap *keymap = app.xkb ? xkb_keymap_new_from_buffer(app.xkb,
		text, strnlen(text, size), XKB_KEYMAP_FORMAT_TEXT_V1,
		XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
	munmap(text, size);
	if (!keymap) {
		return;
	}
	xkb_state_unref(app.xkb_state);
	xkb_keymap_unref(app.keymap);
	app.keymap = keymap;
	app.xkb_state = xkb_state_new(keymap);
	if (!app.compose) {
		const char *locale = getenv("LC_ALL");
		locale = locale && locale[0] ? locale : getenv("LC_CTYPE");
		locale = locale && locale[0] ? locale : getenv("LANG");
		struct xkb_compose_table *table = xkb_compose_table_new_from_locale(
			app.xkb, locale && locale[0] ? locale : "C",
			XKB_COMPOSE_COMPILE_NO_FLAGS);
		if (table) {
			app.compose = xkb_compose_state_new(table,
				XKB_COMPOSE_STATE_NO_FLAGS);
			xkb_compose_table_unref(table);
		}
	}
}

static void keyboard_enter(void *data, struct wl_keyboard *k, uint32_t serial,
		struct wl_surface *surface, struct wl_array *keys) {
}

/* Something else took the keyboard, such as a menu of VisiWM's. */
static void keyboard_leave(void *data, struct wl_keyboard *k, uint32_t serial,
		struct wl_surface *surface) {
	set_repeat(0);
	if (app.start.surface && surface == app.start.surface) {
		start_close();
	}
}

static void keyboard_key(void *data, struct wl_keyboard *k, uint32_t serial,
		uint32_t time, uint32_t key, uint32_t state) {
	app.serial = serial;
	if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		set_repeat(app.keymap && xkb_keymap_key_repeats(app.keymap, key + 8) ?
			key : 0);
		press_key(key);
	} else if (key == app.repeat_key) {
		set_repeat(0);
	}
}

static void keyboard_modifiers(void *data, struct wl_keyboard *k,
		uint32_t serial, uint32_t depressed, uint32_t latched,
		uint32_t locked, uint32_t group) {
	if (app.xkb_state) {
		xkb_state_update_mask(app.xkb_state, depressed, latched, locked, 0, 0,
			group);
	}
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *k,
		int32_t rate, int32_t delay) {
	app.repeat_rate = rate;
	app.repeat_delay = delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_keymap,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = keyboard_modifiers,
	.repeat_info = keyboard_repeat_info,
};

/* ---- Notifications ------------------------------------------------------- */

static void set_cursor(uint32_t serial, int scale);

/* A notification's picture: what came with it, the icon it names, or that of
 * its app. */
static cairo_surface_t *notice_picture(const struct notice *n, int px,
		bool *tint) {
	*tint = false;
	if (n->image) {
		return n->image;
	}
	if (!app.icons) {
		app.icons = icons_create(app.icon_theme);
	}
	cairo_surface_t *s = n->icon ? icons_get(app.icons, n->icon, px) : NULL;
	if (s) {
		*tint = n->icon[0] != '/' && g_str_has_suffix(n->icon, "-symbolic");
		return s;
	}
	if (n->app_id) {
		if (!app.installed_at) {
			read_installed(uptime());
		}
		const struct app *a = app_of_window(&app.installed, n->app_id);
		s = a && a->icon ? icons_get(app.icons, a->icon, px) : NULL;
	}
	return s;
}

/* Something about them is different: seen to in the main loop. */
static void notices_changed(void) {
	app.news = true;
}

/* Start or stop being the service, and have it follow bar.conf. */
static void notify_apply(void) {
	if (app.notify_on) {
		notify_start(&app.notify, notices_changed);
		notify_set(&app.notify);
	} else {
		notify_stop();
	}
	app.news = true;
}

static void toast_close(struct toast *t) {
	if (app.over == t) {
		app.over = NULL;
		notify_hold(false);
	}
	if (t->surface) {
		zwlr_layer_surface_v1_destroy(t->layer);
		wl_surface_destroy(t->surface);
	}
	*t = (struct toast){0};
}

/* All of them, to be put up afresh by the next notices_show. */
static void toasts_close(void) {
	for (int i = 0; i < MAX_TOASTS; i++) {
		toast_close(&app.toasts[i]);
	}
}

static void toast_paint(void *data, cairo_surface_t *s, int scale) {
	const struct toast *t = data;
	const struct notice *n = notify_find(t->id);
	cairo_t *cr = cairo_create(s);
	cairo_scale(cr, scale, scale);
	if (n) {
		notice_card_paint(&t->card, n, app.theme, true, app.over == t ?
			app.toast_hover : (struct notice_hit){0}, cr, scale,
			notice_picture);
	}
	cairo_destroy(cr);
	cairo_surface_flush(s);
}

static void toast_draw(struct toast *t) {
	if (t->configured) {
		present(t->surface, t->card.box.w, t->card.box.h, t->output->scale,
			toast_paint, t);
	}
}

static void toast_configure(void *data, struct zwlr_layer_surface_v1 *layer,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct toast *t = data;
	zwlr_layer_surface_v1_ack_configure(layer, serial);
	t->configured = (int)width == t->card.box.w &&
		(int)height == t->card.box.h;
	toast_draw(t);
}

static void toast_closed(void *data, struct zwlr_layer_surface_v1 *layer) {
	toast_close(data);
}

static const struct zwlr_layer_surface_v1_listener toast_listener = {
	.configure = toast_configure,
	.closed = toast_closed,
};

static bool place_top(void) {
	return app.place <= PLACE_TOP_LEFT;
}

/* Which edges of the monitor a toast keeps to. */
static uint32_t place_anchor(void) {
	uint32_t side = app.place == PLACE_TOP_RIGHT ||
		app.place == PLACE_BOTTOM_RIGHT ? ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT :
		app.place == PLACE_TOP_LEFT || app.place == PLACE_BOTTOM_LEFT ?
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT : 0;
	return side | (place_top() ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP :
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
}

/* Where new ones go: with those there are, else on the monitor in use. */
static struct output *toast_output(void) {
	for (int i = 0; i < MAX_TOASTS; i++) {
		if (app.toasts[i].id) {
			return app.toasts[i].output;
		}
	}
	char name[128] = "";
	char *reply = ctl("session");
	const char *line = reply ? strstr(reply, "\nmonitor\t") : NULL;
	if (line) {
		sscanf(line, "\nmonitor\t%127[^\n]", name);
	}
	free(reply);
	struct output *o, *found = NULL;
	wl_list_for_each(o, &app.outputs, link) {
		if (o->done && (!found || (o->name && strcmp(o->name, name) == 0))) {
			found = o;
		}
	}
	return found;
}

/* Put toast t, whose card is laid out, offset from the edge. resize: the
 * card has another size than before. */
static void toast_put(struct toast *t, const struct notice *n, int offset,
		bool resize) {
	bool fresh = !t->surface;
	if (fresh) {
		t->surface = wl_compositor_create_surface(app.compositor);
		/* A critical one is over a fullscreen window too. */
		t->layer = zwlr_layer_shell_v1_get_layer_surface(app.layer_shell,
			t->surface, t->output->wl, n->urgency == NOTIFY_CRITICAL ?
			ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY :
			ZWLR_LAYER_SHELL_V1_LAYER_TOP, "visiwm-notification");
		zwlr_layer_surface_v1_add_listener(t->layer, &toast_listener, t);
		zwlr_layer_surface_v1_set_anchor(t->layer, place_anchor());
	}
	bool moved = fresh || offset != t->offset;
	if (moved) {
		int side = app.theme->notification.margin;
		t->offset = offset;
		zwlr_layer_surface_v1_set_margin(t->layer, place_top() ? offset : 0,
			side, place_top() ? 0 : offset, side);
	}
	if (fresh || resize) {
		t->configured = false;   /* drawn once VisiWM has made room */
		zwlr_layer_surface_v1_set_size(t->layer, t->card.box.w,
			t->card.box.h);
	}
	if (moved || resize) {
		wl_surface_commit(t->surface);
	}
	toast_draw(t);
}

/* Have the toasts be the notifications that are live. */
static void toasts_update(void) {
	struct toast *all = app.toasts;
	int count = 0;
	for (int i = 0; i < MAX_TOASTS; i++) {
		const struct notice *n = all[i].id ? notify_find(all[i].id) : NULL;
		if (!n || !n->live) {
			toast_close(&all[i]);
		}
	}
	/* Close up: those there are keep their order, and the listeners' data
	 * its place, so they are sorted through an array of pointers. */
	static uint32_t order[MAX_TOASTS];
	uint32_t next[MAX_TOASTS];
	for (int i = 0; i < MAX_TOASTS; i++) {
		const struct notice *n = order[i] ? notify_find(order[i]) : NULL;
		if (n && n->live) {
			next[count++] = order[i];
		}
	}
	for (int i = notify_count() - 1; i >= 0; i--) {
		const struct notice *n = notify_at(i);
		bool there = !n->live;
		for (int k = 0; k < count; k++) {
			there = there || next[k] == n->id;
		}
		if (!there && count < MAX_TOASTS) {
			next[count++] = n->id;
		}
	}
	memset(order, 0, sizeof(order));
	memcpy(order, next, (size_t)count * sizeof(next[0]));
	struct output *o = count ? toast_output() : NULL;
	if (!o) {
		return;   /* no monitor: once there is one */
	}
	int bar = o->bar && app.reserve ? o->bar->height : 0;
	int room = (o->turned ? o->pixels_w : o->pixels_h) / o->scale - bar;
	int wide = (o->turned ? o->pixels_h : o->pixels_w) / o->scale -
		2 * app.theme->notification.margin;
	int width = app.theme->notification.width;
	width = wide > 0 && width > wide ? wide : width;
	int offset = app.theme->notification.margin;
	for (int i = 0; i < count; i++) {
		struct toast *t = NULL, *spare = NULL;
		for (int k = 0; k < MAX_TOASTS; k++) {
			if (all[k].id == next[i]) {
				t = &all[k];
			} else if (!all[k].id && !spare) {
				spare = &all[k];
			}
		}
		const struct notice *n = notify_find(next[i]);
		struct notice_card card;
		notice_card_layout(&card, n, app.theme, true, 0, 0, width,
			notice_picture);
		/* No room for it: it waits in the list. */
		if (i > 0 && room > 0 && offset + card.box.h > room) {
			if (t) {
				toast_close(t);
			}
			continue;
		}
		if (!t) {
			t = spare;
			t->id = next[i];
			t->output = o;
		}
		bool resize = t->card.box.h != card.box.h ||
			t->card.box.w != card.box.w;
		t->card = card;
		toast_put(t, n, offset, resize);
		offset += card.box.h + app.theme->notification.gap;
	}
}

/* The notifications changed: the bell, the list if it is open, and those
 * that pop up. */
static void notices_show(void) {
	app.news = false;
	bool open = app.start.open && app.start.popup == POPUP_NOTICES;
	if (open) {
		notify_all_seen();   /* they are in sight there */
		app.news = false;
		app.start.redraw = true;
	}
	status_bell_set(notify_present(), notify_unseen(), notify_quiet());
	app.redraw = true;
	toasts_update();
}

static void notices_open(void) {
	app.notices.picture = notice_picture;
	icons_retry(app.icons);
	notice_list_open(&app.notices);
	app.news = true;
}

/* Do not disturb on or off, and kept so. */
static void quiet_toggle(void) {
	app.notify.quiet = !app.notify.quiet;
	app.chose_quiet = true;
	save_choices();
	notify_set(&app.notify);
	app.news = true;
}

/* What was clicked, while the leave to come to the front that goes with the
 * click is on its way. */
struct use {
	uint32_t id;
	char *key;
};

static void token_done(void *data, struct xdg_activation_token_v1 *token,
		const char *text) {
	struct use *use = data;
	notify_act(use->id, use->key, text);
	xdg_activation_token_v1_destroy(token);
	free(use->key);
	free(use);
}

static const struct xdg_activation_token_v1_listener token_listener = {
	.done = token_done,
};

/* Tell n's app that one of its actions was clicked on surface. */
static void notice_use(const struct notice *n, const char *key,
		struct wl_surface *surface) {
	if (!app.activation) {
		notify_act(n->id, key, NULL);
		return;
	}
	struct use *use = calloc(1, sizeof(*use));
	use->id = n->id;
	use->key = strdup(key);
	struct xdg_activation_token_v1 *token =
		xdg_activation_v1_get_activation_token(app.activation);
	xdg_activation_token_v1_add_listener(token, &token_listener, use);
	xdg_activation_token_v1_set_serial(token, app.serial, app.seat);
	xdg_activation_token_v1_set_surface(token, surface);
	xdg_activation_token_v1_commit(token);
}

/* Bring a window of n's app to the front, if there is one. */
static bool notice_raise(const struct notice *n) {
	const char *names[] = {n->app_id, n->app};
	for (int i = 0; i < 2; i++) {
		struct task *task;
		wl_list_for_each_reverse(task, &app.tasks, link) {
			if (names[i] && names[i][0] && task->app_id &&
					strcasecmp(task->app_id, names[i]) == 0) {
				zwlr_foreign_toplevel_handle_v1_activate(task->handle,
					app.seat);
				return true;
			}
		}
	}
	return false;
}

/* A click, or Enter, on a part of a notification. Returns whether it leads
 * away, to a window. */
static bool notice_press(struct notice_hit hit, struct wl_surface *surface) {
	const struct notice *n = notify_find(hit.id);
	if (!n) {
		return false;
	}
	if (hit.part == NOTICE_ACTION && hit.index < n->nactions) {
		notice_use(n, n->actions[hit.index].key, surface);
		return true;
	}
	if (hit.part == NOTICE_CARD && n->can_open && !n->sender_gone) {
		notice_use(n, "default", surface);
		return true;
	}
	bool away = hit.part == NOTICE_CARD && notice_raise(n);
	notify_dismiss(hit.id);
	return away;
}

static void toast_motion(double x, double y) {
	struct notice_hit hit = notice_card_hit(&app.over->card, x, y);
	if (hit.part != app.toast_hover.part ||
			hit.index != app.toast_hover.index) {
		app.toast_hover = hit;
		toast_draw(app.over);
	}
}

/* The pointer came to surface, if that is a toast. */
static void toast_enter(struct wl_surface *surface, uint32_t serial, double x,
		double y) {
	for (int i = 0; surface && i < MAX_TOASTS; i++) {
		if (app.toasts[i].surface == surface) {
			app.over = &app.toasts[i];
			app.toast_hover = (struct notice_hit){0};
			notify_hold(true);   /* it is being read */
			set_cursor(serial, app.over->output->scale);
			toast_motion(x, y);
		}
	}
}

static void toast_leave(void) {
	struct toast *t = app.over;
	if (t) {
		app.over = NULL;
		notify_hold(false);
		toast_draw(t);
	}
}

static void toast_press(uint32_t button) {
	if (button == BTN_LEFT) {
		notice_press(app.toast_hover, app.over->surface);
	} else if (button == BTN_RIGHT || button == BTN_MIDDLE) {
		notify_dismiss(app.over->id);
	}
}

/* ---- The list of them ----------------------------------------------------- */

static void notices_choose(struct notice_hit hit) {
	switch (hit.part) {
	case NOTICE_QUIET:
		quiet_toggle();
		break;
	case NOTICE_CLEAR:
		notify_dismiss_all();
		break;
	case NOTICE_CARD:
	case NOTICE_CLOSE:
	case NOTICE_ACTION:
		if (notice_press(hit, app.start.surface)) {
			start_close();
		}
		break;
	case NOTICE_NONE:
	case NOTICE_SCROLLBAR:
		break;
	}
}

static void notices_button(uint32_t button, bool pressed) {
	struct notice_list *l = &app.notices;
	if (!pressed) {
		if (l->dragging) {
			l->dragging = false;
			app.start.redraw = true;
		}
		return;
	}
	struct notice_hit hit = notice_list_hit(l, app.start.x, app.start.y);
	if (button == BTN_LEFT && hit.part == NOTICE_SCROLLBAR) {
		l->dragging = true;
		notice_list_motion(l, app.start.x, app.start.y);
		app.start.redraw = true;
	} else if (button == BTN_LEFT) {
		notices_choose(hit);
	} else if ((button == BTN_RIGHT || button == BTN_MIDDLE) && hit.id) {
		notify_dismiss(hit.id);
	}
}

static void notices_sym(xkb_keysym_t sym) {
	static const struct {
		xkb_keysym_t sym;
		enum notice_key key;
	} keys[] = {
		{XKB_KEY_Up, NOTICE_KEY_UP}, {XKB_KEY_KP_Up, NOTICE_KEY_UP},
		{XKB_KEY_ISO_Left_Tab, NOTICE_KEY_UP},
		{XKB_KEY_Down, NOTICE_KEY_DOWN}, {XKB_KEY_KP_Down, NOTICE_KEY_DOWN},
		{XKB_KEY_Tab, NOTICE_KEY_DOWN},
		{XKB_KEY_Left, NOTICE_KEY_LEFT}, {XKB_KEY_KP_Left, NOTICE_KEY_LEFT},
		{XKB_KEY_Right, NOTICE_KEY_RIGHT},
		{XKB_KEY_KP_Right, NOTICE_KEY_RIGHT},
		{XKB_KEY_Page_Up, NOTICE_KEY_PAGE_UP},
		{XKB_KEY_KP_Page_Up, NOTICE_KEY_PAGE_UP},
		{XKB_KEY_Page_Down, NOTICE_KEY_PAGE_DOWN},
		{XKB_KEY_KP_Page_Down, NOTICE_KEY_PAGE_DOWN},
		{XKB_KEY_Home, NOTICE_KEY_HOME}, {XKB_KEY_KP_Home, NOTICE_KEY_HOME},
		{XKB_KEY_End, NOTICE_KEY_END}, {XKB_KEY_KP_End, NOTICE_KEY_END},
	};
	struct notice_list *l = &app.notices;
	app.start.redraw = true;
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (keys[i].sym == sym) {
			notice_list_key(l, keys[i].key);
			return;
		}
	}
	if (sym == XKB_KEY_Escape) {
		start_close();
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
			sym == XKB_KEY_space) {
		struct notice_hit hit = l->hover;
		if (hit.part == NOTICE_CLOSE) {
			notice_list_going(l, hit.id);
		}
		notices_choose(hit);
	} else if ((sym == XKB_KEY_Delete || sym == XKB_KEY_KP_Delete ||
			sym == XKB_KEY_BackSpace) && l->hover.id) {
		uint32_t id = l->hover.id;
		notice_list_going(l, id);
		notify_dismiss(id);
	} else if (sym == XKB_KEY_d) {
		quiet_toggle();
	}
}

/* Made-up ones, for a theme maker: one popped up, or the list. */
static cairo_surface_t *notices_preview(bool toast) {
	static const struct {
		const char *app, *icon, *title, *body;
		enum notify_urgency urgency;
		const char *buttons[2];
	} made[] = {
		{"Battery", "battery-caution-symbolic", "Battery low",
			"10 minutes left", NOTIFY_CRITICAL, {0}},
		{"Files", "folder", "Copied 24 files",
			"To <b>Pictures</b>, on the backup disk", NOTIFY_LOW, {0}},
		{"Mail", "mail-unread-symbolic", "Lunch on Friday?",
			"Hi! Some of us are going to the new place by the river. It "
			"opens at noon, and there should be room for all.",
			NOTIFY_NORMAL, {"Reply", "Mark as read"}},
	};
	for (size_t i = 0; i < sizeof(made) / sizeof(made[0]); i++) {
		GVariantBuilder actions, hints;
		g_variant_builder_init(&actions, G_VARIANT_TYPE("as"));
		for (int b = 0; b < 2 && made[i].buttons[b]; b++) {
			g_variant_builder_add(&actions, "s", made[i].buttons[b]);
			g_variant_builder_add(&actions, "s", made[i].buttons[b]);
		}
		g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
		g_variant_builder_add(&hints, "{sv}", "urgency",
			g_variant_new_byte(made[i].urgency));
		GVariant *all = g_variant_ref_sink(g_variant_new("(susssasa{sv}i)",
			made[i].app, 0, made[i].icon, made[i].title, made[i].body,
			&actions, &hints, -1));
		notify_add(NULL, all);
		g_variant_unref(all);
	}
	const struct notice *n = notify_at(0);
	struct notice_list *l = &app.notices;
	struct notice_card card;
	int w, h;
	if (toast) {
		notice_card_layout(&card, n, app.theme, true, 0, 0,
			app.theme->notification.width, notice_picture);
		w = card.box.w;
		h = card.box.h;
	} else {
		l->picture = notice_picture;
		notice_list_open(l);
		notice_list_layout(l, app.theme, 0);
		l->hover = (struct notice_hit){NOTICE_CARD, notify_at(1)->id, 0};
		w = l->width;
		h = l->height;
	}
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w,
		h);
	cairo_t *cr = cairo_create(s);
	if (toast) {
		notice_card_paint(&card, n, app.theme, true, (struct notice_hit){
			NOTICE_ACTION, n->id, 0}, cr, 1, notice_picture);
	} else {
		notice_list_paint(l, cr, 1);
	}
	cairo_destroy(cr);
	return s;
}


static void bar_destroy(struct bar *bar) {
	if (app.pointer_bar == bar) {
		app.pointer_bar = NULL;
	}
	zwlr_layer_surface_v1_destroy(bar->layer);
	wl_surface_destroy(bar->surface);
	free(bar);
}

/* Settings or theme changed: start every bar again. */
static void rebuild(void) {
	start_close();
	toasts_close();
	app.news = true;
	struct output *o;
	wl_list_for_each(o, &app.outputs, link) {
		if (o->bar) {
			bar_destroy(o->bar);
			o->bar = NULL;
		}
		if (o->done) {
			bar_create(o);
		}
	}
}

/* ---- Outputs ------------------------------------------------------------- */

static void output_geometry(void *data, struct wl_output *wl, int32_t x,
		int32_t y, int32_t pw, int32_t ph, int32_t subpixel, const char *make,
		const char *model, int32_t transform) {
	((struct output *)data)->turned = transform & 1;
}

static void output_mode(void *data, struct wl_output *wl, uint32_t flags,
		int32_t w, int32_t h, int32_t refresh) {
	struct output *o = data;
	if (flags & WL_OUTPUT_MODE_CURRENT) {
		o->pixels_w = w;
		o->pixels_h = h;
	}
}

static void output_done(void *data, struct wl_output *wl) {
	struct output *o = data;
	o->done = true;
	if (app.start.open) {
		start_close();  /* its size or scale may have changed */
	}
	toasts_close();
	app.news = true;
	if (o->bar) {
		draw_bar(o->bar);  /* the scale may have changed */
	} else {
		bar_create(o);
	}
}

static void output_scale(void *data, struct wl_output *wl, int32_t scale) {
	struct output *o = data;
	o->scale = scale > 0 ? scale : 1;
}

static void output_name(void *data, struct wl_output *wl, const char *name) {
	struct output *o = data;
	free(o->name);
	o->name = strdup(name);
}

static void output_description(void *data, struct wl_output *wl,
		const char *description) {
}

static const struct wl_output_listener output_listener = {
	.geometry = output_geometry,
	.mode = output_mode,
	.done = output_done,
	.scale = output_scale,
	.name = output_name,
	.description = output_description,
};

static void output_destroy(struct output *o) {
	toasts_close();
	app.news = true;   /* on another monitor */
	if (app.start.open) {
		start_close();
	}
	if (o->bar) {
		bar_destroy(o->bar);
	}
	if (wl_output_get_version(o->wl) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
		wl_output_release(o->wl);
	} else {
		wl_output_destroy(o->wl);
	}
	wl_list_remove(&o->link);
	free(o->name);
	free(o);
}

/* ---- Windows ------------------------------------------------------------- */

static void set_string(char **out, const char *v) {
	free(*out);
	*out = strdup(v ? v : "");
}

static void tl_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		const char *title) {
	set_string(&((struct task *)data)->title, title);
}

static void tl_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		const char *app_id) {
	struct task *task = data;
	set_string(&task->app_id, app_id);
	task->looked = false;
}

static void tl_output_enter(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
}

static void tl_output_leave(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
}

static void tl_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct wl_array *state) {
	struct task *task = data;
	task->activated = task->minimized = false;
	uint32_t *s;
	wl_array_for_each(s, state) {
		if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) {
			task->activated = true;
		} else if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) {
			task->minimized = true;
		}
	}
}

static void tl_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
	app.redraw = true;
}

static void forget_task(struct task *task) {
	struct output *o;
	wl_list_for_each(o, &app.outputs, link) {
		struct bar *bar = o->bar;
		for (int i = 0; bar && i < bar->nhits; i++) {
			if (bar->hits[i].task == task) {
				/* Gone until the next redraw lays the bar out again. */
				bar->hits[i].kind = ITEM_CLOCK;
				bar->hits[i].task = NULL;
			}
		}
	}
}

static void tl_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
	struct task *task = data;
	forget_task(task);
	zwlr_foreign_toplevel_handle_v1_destroy(h);
	wl_list_remove(&task->link);
	free(task->title);
	free(task->app_id);
	free(task->icon);
	free(task);
	app.redraw = true;
}

static void tl_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct zwlr_foreign_toplevel_handle_v1 *parent) {
	((struct task *)data)->has_parent = parent != NULL;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener tl_listener = {
	.title = tl_title,
	.app_id = tl_app_id,
	.output_enter = tl_output_enter,
	.output_leave = tl_output_leave,
	.state = tl_state,
	.done = tl_done,
	.closed = tl_closed,
	.parent = tl_parent,
};

static void mgr_toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *m,
		struct zwlr_foreign_toplevel_handle_v1 *h) {
	struct task *task = calloc(1, sizeof(*task));
	task->handle = h;
	wl_list_insert(app.tasks.prev, &task->link);
	zwlr_foreign_toplevel_handle_v1_add_listener(h, &tl_listener, task);
}

static void mgr_finished(void *data,
		struct zwlr_foreign_toplevel_manager_v1 *m) {
}

static const struct zwlr_foreign_toplevel_manager_v1_listener mgr_listener = {
	.toplevel = mgr_toplevel,
	.finished = mgr_finished,
};

/* ---- The pointer --------------------------------------------------------- */

static int hit_at(const struct bar *bar, double x) {
	for (int i = 0; i < bar->nhits; i++) {
		if (x >= bar->hits[i].x0 && x < bar->hits[i].x1 &&
				(bar->hits[i].kind != ITEM_TASKS || bar->hits[i].task)) {
			return i;
		}
	}
	return -1;
}

static void set_hover(struct bar *bar, int hover) {
	if (bar && bar->hover != hover) {
		bar->hover = hover;
		draw_bar(bar);
	}
}

/* Tell the compositor which window's button the pointer is on, if any: it
 * shows the window over it. */
static void preview_hovered(struct bar *bar) {
	const struct hit *h = bar && bar->hover >= 0 && bar->hover < bar->nhits ?
		&bar->hits[bar->hover] : NULL;
	struct task *task = h && h->kind == ITEM_TASKS ? h->task : NULL;
	if (!app.preview || task == app.previewed) {
		return;
	}
	app.previewed = task;
	if (task) {
		visiwm_preview_manager_v1_hover(app.preview, wl_proxy_get_id(
			(struct wl_proxy *)task->handle), bar->surface, (int)h->x0, 0,
			(int)(h->x1 - h->x0), bar->height);
	} else {
		visiwm_preview_manager_v1_hide(app.preview);
	}
}

static struct bar *bar_of(struct wl_surface *surface) {
	struct output *o;
	wl_list_for_each(o, &app.outputs, link) {
		if (o->bar && o->bar->surface == surface) {
			return o->bar;
		}
	}
	return NULL;
}

static void set_cursor(uint32_t serial, int scale) {
	if (!app.cursor_theme || app.cursor_scale != scale) {
		if (app.cursor_theme) {
			wl_cursor_theme_destroy(app.cursor_theme);
		}
		app.cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"),
			24 * scale, app.shm);
		app.cursor_scale = scale;
	}
	struct wl_cursor *cursor = app.cursor_theme ?
		wl_cursor_theme_get_cursor(app.cursor_theme, "default") : NULL;
	if (!cursor && app.cursor_theme) {
		cursor = wl_cursor_theme_get_cursor(app.cursor_theme, "left_ptr");
	}
	if (!cursor) {
		return;
	}
	struct wl_cursor_image *image = cursor->images[0];
	if (!app.cursor_surface) {
		app.cursor_surface = wl_compositor_create_surface(app.compositor);
	}
	wl_surface_set_buffer_scale(app.cursor_surface, scale);
	wl_surface_attach(app.cursor_surface, wl_cursor_image_get_buffer(image),
		0, 0);
	wl_surface_damage_buffer(app.cursor_surface, 0, 0, image->width,
		image->height);
	wl_surface_commit(app.cursor_surface);
	wl_pointer_set_cursor(app.pointer, serial, app.cursor_surface,
		image->hotspot_x / scale, image->hotspot_y / scale);
}

static void pointer_enter(void *data, struct wl_pointer *p, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y) {
	app.pointer_bar = bar_of(surface);
	app.pointer_x = wl_fixed_to_double(x);
	if (surface && surface == app.start.surface) {
		app.start.pointer = true;
		set_cursor(serial, app.start.output->scale);
		start_motion(wl_fixed_to_double(x), wl_fixed_to_double(y));
	}
	toast_enter(surface, serial, wl_fixed_to_double(x),
		wl_fixed_to_double(y));
	struct output *o;
	wl_list_for_each(o, &app.outputs, link) {
		if (surface && o->shield && o->shield->surface == surface) {
			app.on_shield = true;
			set_cursor(serial, o->scale);
		}
	}
	if (app.pointer_bar) {
		set_cursor(serial, app.pointer_bar->output->scale);
		set_hover(app.pointer_bar, hit_at(app.pointer_bar, app.pointer_x));
		preview_hovered(app.pointer_bar);
	}
}

static void pointer_leave(void *data, struct wl_pointer *p, uint32_t serial,
		struct wl_surface *surface) {
	set_hover(app.pointer_bar, -1);
	preview_hovered(NULL);
	app.pointer_bar = NULL;
	app.on_shield = false;
	toast_leave();
	if (app.start.pointer) {
		app.start.pointer = app.start.dragging = false;
		if (app.start.popup == POPUP_PANEL) {
			panel_done(bar_panel_leave(&app.panel));
		} else if (app.start.popup == POPUP_CALENDAR) {
			app.start.redraw = calendar_set_hover(&app.calendar,
				(struct calendar_hit){0}) || app.start.redraw;
		} else if (app.start.popup == POPUP_NOTICES) {
			app.start.redraw = notice_list_leave(&app.notices) ||
				app.start.redraw;
		} else if (app.start.popup >= POPUP_STATUS) {
			status_done(status_panel_leave(&app.status));
		} else if (start_menu_set_hover(&app.menu, (struct start_hit){0})) {
			app.start.redraw = true;
		}
	}
}

static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time,
		wl_fixed_t x, wl_fixed_t y) {
	app.pointer_x = wl_fixed_to_double(x);
	if (app.over) {
		toast_motion(wl_fixed_to_double(x), wl_fixed_to_double(y));
	}
	if (app.start.pointer) {
		start_motion(wl_fixed_to_double(x), wl_fixed_to_double(y));
	}
	if (app.pointer_bar) {
		set_hover(app.pointer_bar, hit_at(app.pointer_bar, app.pointer_x));
		preview_hovered(app.pointer_bar);
	}
}

/* The actions that open their panels: on the bar clicked, not where the
 * focus is. */
static const char *const status_show[STATUS_KINDS] = {
	[STATUS_VOLUME] = "ShowVolume",
	[STATUS_NETWORK] = "ShowNetwork",
	[STATUS_BATTERY] = "ShowBattery",
	[STATUS_NOTICES] = "ShowNotifications",
};

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial,
		uint32_t time, uint32_t button, uint32_t state) {
	app.serial = serial;
	if (app.preview && app.previewed) {
		visiwm_preview_manager_v1_hide(app.preview);
	}
	if (app.over) {
		if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
			toast_press(button);
		}
		return;
	}
	if (app.start.pointer) {
		start_button(button, state == WL_POINTER_BUTTON_STATE_PRESSED);
		return;
	}
	if (app.on_shield) {
		if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
			start_close();
		}
		return;
	}
	struct bar *bar = app.pointer_bar;
	if (!bar || state != WL_POINTER_BUTTON_STATE_PRESSED) {
		return;
	}
	int i = hit_at(bar, app.pointer_x);
	const struct hit *h = i < 0 ? NULL : &bar->hits[i];
	if (h && h->kind == ITEM_TRAY) {
		if (h->generation == tray_generation()) {
			tray_click(h->workspace, button == BTN_LEFT ? 1 :
				button == BTN_MIDDLE ? 2 : button == BTN_RIGHT ? 3 : 0);
		}
		return;
	}
	if (button == BTN_RIGHT && h && is_status(h->kind)) {
		char self[2048], menu[2200];
		if (tray_self(self, sizeof(self))) {
			snprintf(menu, sizeof(menu), "ShowPipeMenu %s --status-menu %s",
				self, status_kind_name(status_of(h->kind)));
			app.clicked = bar->output;   /* it leads to the settings too */
			app.clicked_x = (int)app.pointer_x;
			run_action(menu);
		}
		return;
	}
	if (button == BTN_RIGHT && h && h->kind == ITEM_SHORTCUTS &&
			h->workspace < app.nshortcuts) {
		/* Escaped, so whatever the file is called it is one plain word. */
		char self[2048];
		char *id = g_uri_escape_string(app.shortcuts[h->workspace], NULL,
			false);
		char *menu = tray_self(self, sizeof(self)) ? g_strdup_printf(
			"ShowPipeMenu %s --shortcut-menu %s", self, id) : NULL;
		if (menu) {
			app.clicked = bar->output;
			app.clicked_x = (int)app.pointer_x;
			run_action(menu);
		}
		g_free(menu);
		g_free(id);
		return;
	}
	if (button == BTN_RIGHT) {
		app.clicked = bar->output;
		app.clicked_x = (int)app.pointer_x;
		run_action("ShowMenu Systembar");
		return;
	}
	if (!h) {
		return;
	}
	char action[64];
	switch (h->kind) {
	case ITEM_START:
		if (button == BTN_LEFT &&
				strcasecmp(app.start_action, "ShowStartMenu") == 0) {
			start_toggle(bar->output, POPUP_START, 0);  /* on this monitor */
		} else if (button == BTN_LEFT) {
			run_action(app.start_action);
		}
		break;
	case ITEM_SHORTCUTS:
		if (button == BTN_LEFT && h->workspace < app.nshortcuts &&
				!open_id(app.shortcuts[h->workspace])) {
			app.installed_at = 0;  /* it has gone */
			app.shortcuts_read = false;
			app.redraw = true;
		}
		break;
	case ITEM_WORKSPACES:
		if (button == BTN_LEFT) {
			snprintf(action, sizeof(action), "GoToDesktop %d",
				h->workspace + 1);
			run_action(action);
		}
		break;
	case ITEM_TASKS:
		if (button == BTN_LEFT && h->task->activated) {
			zwlr_foreign_toplevel_handle_v1_set_minimized(h->task->handle);
		} else if (button == BTN_LEFT) {
			zwlr_foreign_toplevel_handle_v1_activate(h->task->handle,
				app.seat);
		} else if (button == BTN_MIDDLE) {
			zwlr_foreign_toplevel_handle_v1_close(h->task->handle);
		}
		break;
	case ITEM_NETWORK:
	case ITEM_VOLUME:
	case ITEM_BATTERY:
	case ITEM_BELL: {
		enum status_kind k = status_of(h->kind);
		if (button == BTN_MIDDLE && k == STATUS_VOLUME) {
			status_volume_mute();
		} else if (button == BTN_LEFT && strcasecmp(app.status_action[k],
				status_show[k]) == 0) {
			start_toggle(bar->output, POPUP_STATUS + k, 0);
		} else if (button == BTN_LEFT && app.status_action[k][0]) {
			run_action(app.status_action[k]);
		}
		break;
	}
	case ITEM_CLOCK:
		if (button == BTN_LEFT &&
				strcasecmp(app.clock_action, "ShowCalendar") == 0) {
			start_toggle(bar->output, POPUP_CALENDAR, 0);
		} else if (button == BTN_LEFT && app.clock_action[0]) {
			run_action(app.clock_action);
		}
		break;
	case ITEM_TRAY:
	case ITEM_SPACER:
	case ITEM_KINDS:
		break;
	}
}

static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time,
		uint32_t axis, wl_fixed_t value) {
	if (app.start.pointer && app.start.popup == POPUP_CALENDAR) {
		if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && calendar_wheel(
				&app.calendar, wl_fixed_to_double(value))) {
			calendar_set_hover(&app.calendar, calendar_hit(&app.calendar,
				app.start.x, app.start.y));
			app.start.redraw = true;
		}
	} else if (app.start.pointer && app.start.popup == POPUP_NOTICES) {
		if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && notice_list_wheel(
				&app.notices, (int)(wl_fixed_to_double(value) * 3))) {
			notice_list_motion(&app.notices, app.start.x, app.start.y);
			app.start.redraw = true;
		}
	} else if (app.start.pointer && app.start.popup >= POPUP_STATUS &&
			axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
		status_done(status_panel_wheel(&app.status,
			wl_fixed_to_double(value)));
	} else if (app.start.pointer && app.start.popup == POPUP_START &&
			axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
		start_menu_wheel(&app.menu, app.start.x, app.start.y,
			(int)(wl_fixed_to_double(value) * 3));
		app.start.redraw = true;
	}
	struct bar *bar = app.pointer_bar;
	int i = bar ? hit_at(bar, app.pointer_x) : -1;
	if (i >= 0 && bar->hits[i].kind == ITEM_WORKSPACES &&
			axis == WL_POINTER_AXIS_VERTICAL_SCROLL && value != 0) {
		run_action(value > 0 ? "GoToDesktop next" : "GoToDesktop previous");
	}
	if (i < 0 || (bar->hits[i].kind != ITEM_VOLUME &&
			bar->hits[i].kind != ITEM_TRAY)) {
		app.scrolled = 0;
		return;
	}
	/* A wheel's notch is 10; a touchpad's go in many small ones. */
	app.scrolled += wl_fixed_to_double(value);
	int steps = (int)(app.scrolled / 10);
	if (steps == 0) {
		return;
	}
	app.scrolled -= steps * 10;
	const struct hit *h = &bar->hits[i];
	if (h->kind == ITEM_VOLUME && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
		status_volume_step(-5 * steps);   /* up is louder */
	} else if (h->kind == ITEM_TRAY && h->generation == tray_generation()) {
		tray_scroll(h->workspace, steps * 120,
			axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL);
	}
}

static void pointer_frame(void *data, struct wl_pointer *p) {
}

static void pointer_axis_source(void *data, struct wl_pointer *p,
		uint32_t source) {
}

static void pointer_axis_stop(void *data, struct wl_pointer *p, uint32_t time,
		uint32_t axis) {
}

static void pointer_axis_discrete(void *data, struct wl_pointer *p,
		uint32_t axis, int32_t discrete) {
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
};

static void seat_capabilities(void *data, struct wl_seat *seat,
		uint32_t caps) {
	bool has = caps & WL_SEAT_CAPABILITY_POINTER;
	if (has && !app.pointer) {
		app.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(app.pointer, &pointer_listener, NULL);
	} else if (!has && app.pointer) {
		wl_pointer_release(app.pointer);
		app.pointer = NULL;
		app.pointer_bar = NULL;
		app.start.pointer = app.on_shield = false;
		toast_leave();
	}
	has = caps & WL_SEAT_CAPABILITY_KEYBOARD;
	if (has && !app.keyboard) {
		app.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(app.keyboard, &keyboard_listener, NULL);
	} else if (!has && app.keyboard) {
		wl_keyboard_release(app.keyboard);
		app.keyboard = NULL;
		set_repeat(0);
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) {
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

/* ---- Globals ------------------------------------------------------------- */

static uint32_t version(uint32_t offered, uint32_t ours) {
	return offered < ours ? offered : ours;
}

static void registry_global(void *data, struct wl_registry *r, uint32_t name,
		const char *interface, uint32_t ver) {
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		app.compositor = wl_registry_bind(r, name, &wl_compositor_interface,
			version(ver, 4));
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		app.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0 && !app.seat) {
		app.seat = wl_registry_bind(r, name, &wl_seat_interface,
			version(ver, 5));
		wl_seat_add_listener(app.seat, &seat_listener, NULL);
	} else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
		app.layer_shell = wl_registry_bind(r, name,
			&zwlr_layer_shell_v1_interface, version(ver, 1));
	} else if (strcmp(interface,
			zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
		app.toplevels = wl_registry_bind(r, name,
			&zwlr_foreign_toplevel_manager_v1_interface, version(ver, 3));
		zwlr_foreign_toplevel_manager_v1_add_listener(app.toplevels,
			&mgr_listener, NULL);
	} else if (strcmp(interface,
			visiwm_glass_manager_v1_interface.name) == 0) {
		app.glass = wl_registry_bind(r, name,
			&visiwm_glass_manager_v1_interface, 1);
	} else if (strcmp(interface,
			visiwm_preview_manager_v1_interface.name) == 0) {
		app.preview = wl_registry_bind(r, name,
			&visiwm_preview_manager_v1_interface, 1);
	} else if (strcmp(interface, xdg_activation_v1_interface.name) == 0) {
		app.activation = wl_registry_bind(r, name,
			&xdg_activation_v1_interface, 1);
	} else if (strcmp(interface, wl_output_interface.name) == 0) {
		struct output *o = calloc(1, sizeof(*o));
		o->global = name;
		o->scale = 1;
		o->wl = wl_registry_bind(r, name, &wl_output_interface,
			version(ver, 4));
		wl_output_add_listener(o->wl, &output_listener, o);
		wl_list_insert(app.outputs.prev, &o->link);
	}
}

static void registry_global_remove(void *data, struct wl_registry *r,
		uint32_t name) {
	struct output *o, *tmp;
	wl_list_for_each_safe(o, tmp, &app.outputs, link) {
		if (o->global == name) {
			output_destroy(o);
		}
	}
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

/* ---- The clock and the main loop ---------------------------------------- */

/* Tick on the next second if the clock shows seconds, else the next
 * minute. */
static void arm_clock(void) {
	static const char *const seconds[] = {"%S", "%T", "%s", "%r", "%X",
		"%c", "%+"};
	bool every_second = false;
	for (size_t i = 0; i < sizeof(seconds) / sizeof(seconds[0]); i++) {
		every_second = every_second || strstr(app.clock, seconds[i]) ||
			(app.start.open && app.start.popup == POPUP_CALENDAR &&
			strstr(app.calendar.time_format, seconds[i]));
	}
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	time_t next = every_second ? now.tv_sec + 1 : (now.tv_sec / 60 + 1) * 60;
	struct itimerspec when = {.it_value = {.tv_sec = next}};
	timerfd_settime(app.clock_fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET,
		&when, NULL);
}

static bool watch(void) {
	app.watch_fd = ctl_connect();
	if (app.watch_fd < 0) {
		return false;
	}
	if (write(app.watch_fd, "watch\n", 6) != 6) {
		close(app.watch_fd);
		app.watch_fd = -1;
		return false;
	}
	return true;
}

/* Read everything again, if VisiWM said to. */
static void reload(void) {
	if (!app.reload) {
		return;
	}
	app.reload = false;
	if (!load_settings()) {
		app.running = false;  /* Enabled = "no" now */
		return;
	}
	load_theme();
	read_workspaces();
	arm_clock();
	rebuild();
	notify_apply();
}

/* Open what a line asks for; after a reload that came just before it, which
 * would close it again. */
static void open_asked(const char *name, enum popup popup) {
	reload();
	if (app.running) {
		start_toggle_on(name, popup);
	}
}

/* Lines from the watch connection. Returns false once VisiWM has gone. */
static bool read_watch(void) {
	static char buf[4096];
	static size_t have;
	ssize_t n = read(app.watch_fd, buf + have, sizeof(buf) - 1 - have);
	if (n <= 0) {
		return n < 0 && (errno == EAGAIN || errno == EINTR);
	}
	have += n;
	buf[have] = '\0';
	char *line = buf, *nl;
	while ((nl = strchr(line, '\n'))) {
		*nl = '\0';
		if (strcmp(line, "changed") == 0) {
			read_workspaces();
		} else if (strcmp(line, "reload") == 0) {
			app.reload = true;
		} else if (strncmp(line, "start ", 6) == 0) {
			open_asked(line + 6, POPUP_START);
		} else if (strncmp(line, "panel ", 6) == 0) {
			open_asked(line + 6, POPUP_PANEL);
		} else if (strncmp(line, "calendar ", 9) == 0) {
			open_asked(line + 9, POPUP_CALENDAR);
		} else if (strncmp(line, "volume ", 7) == 0) {
			open_asked(line + 7, POPUP_STATUS + STATUS_VOLUME);
		} else if (strncmp(line, "network ", 8) == 0) {
			open_asked(line + 8, POPUP_STATUS + STATUS_NETWORK);
		} else if (strncmp(line, "battery ", 8) == 0) {
			open_asked(line + 8, POPUP_STATUS + STATUS_BATTERY);
		} else if (strncmp(line, "notifications ", 14) == 0) {
			open_asked(line + 14, POPUP_NOTICES);
		} else if (strcmp(line, "quiet") == 0) {
			quiet_toggle();
		} else if (strcmp(line, "clear") == 0) {
			notify_dismiss_all();
		} else if (strcmp(line, "menu") == 0) {
			start_close();
		}
		line = nl + 1;
	}
	have = strlen(line);
	memmove(buf, line, have + 1);
	if (have == sizeof(buf) - 1) {
		have = 0;  /* a line that long is nothing we know */
	}
	return true;
}

static void handle_signal(int sig) {
	app.running = false;
}

static int write_preview(cairo_surface_t *s, const char *file) {
	notify_forget();
	cairo_status_t status = cairo_surface_write_to_png(s, file);
	cairo_surface_destroy(s);
	theme_destroy(app.theme);
	start_menu_finish(&app.menu);
	apps_finish(&app.installed);
	icons_destroy(app.icons);
	if (status != CAIRO_STATUS_SUCCESS) {
		fprintf(stderr, "visiwm-bar: %s: %s\n", file,
			cairo_status_to_string(status));
		return 1;
	}
	return 0;
}

/* --preview: the bar with made-up windows, or with --preview-calendar the
 * calendar, or with --preview-start the start menu with the apps there are, as a PNG, for theme makers. */
static int preview(const char *file, const char *theme_name, bool start,
		bool panel, bool calendar, bool toast, enum status_kind status) {
	char user[4096];
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	snprintf(user, sizeof(user), xdg && xdg[0] ? "%s/visiwm/themes" :
		"%s/.config/visiwm/themes", xdg && xdg[0] ? xdg : home ? home : "");
	const char *dirs[] = {user, VISIWM_SOURCE_THEMES,
		VISIWM_INSTALLED_THEMES, NULL};
	app.theme = theme_name ? theme_load(theme_name, dirs, warn, NULL) :
		theme_builtin();
	if (calendar) {
		struct calendar *c = &app.calendar;
		struct tm now;
		time_now(&now);
		calendar_open(c, &now);
		calendar_layout(c, app.theme);
		calendar_key(c, c->today.day > 15 ? CALENDAR_KEY_UP :
			CALENDAR_KEY_DOWN);
		calendar_set_hover(c, (struct calendar_hit){CALENDAR_CELL, 10});
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
			c->width, c->height);
		cairo_t *cr = cairo_create(s);
		calendar_paint(c, cr);
		cairo_destroy(cr);
		return write_preview(s, file);
	}
	if (toast || status == STATUS_NOTICES) {
		return write_preview(notices_preview(toast), file);
	}
	if (status < STATUS_KINDS) {
		app.icons = icons_create(app.icon_theme);
		app.status.named_icon = panel_icon;
		status_view_sample(&app.status, status);
		status_panel_layout(&app.status, app.theme);
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
			app.status.width, app.status.height);
		cairo_t *cr = cairo_create(s);
		status_panel_paint(&app.status, cr, 1);
		cairo_destroy(cr);
		return write_preview(s, file);
	}
	if (panel) {
		bar_panel_open(&app.panel, &app.items, app.buttons, app.top,
			app.place);
		app.panel.hover = (struct panel_hit){PANEL_LATER, 1};
		bar_panel_layout(&app.panel, app.theme);
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
			app.panel.width, app.panel.height);
		cairo_t *cr = cairo_create(s);
		bar_panel_paint(&app.panel, cr);
		cairo_destroy(cr);
		return write_preview(s, file);
	}
	if (start) {
		struct start_menu *m = &app.menu;
		int w = app.theme->start_menu.width, h = app.theme->start_menu.height;
		apps_load(&m->apps);
		prepare_icons();
		start_menu_open(m);
		start_menu_layout(m, app.theme, w, h);
		start_menu_set_hover(m, (struct start_hit){START_APP, 2});
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
			w, h);
		cairo_t *cr = cairo_create(s);
		start_menu_paint(m, cr, 1);
		cairo_destroy(cr);
		return write_preview(s, file);
	}
	app.nworkspaces = 4;
	for (int i = 0; i < 4; i++) {
		char name[32];
		snprintf(name, sizeof(name), "Workspace %d", i + 1);
		label_workspace(&app.workspaces[i], i + 1, name);
		app.workspaces[i].shown = i == 0;
	}
	static const char *const titles[] = {"Terminal", "Files - Home",
		"Notes.txt - Editor"};
	static const char *const ids[] = {"foot", "org.gnome.Nautilus",
		"org.gnome.TextEditor"};
	struct task tasks[3] = {0};
	for (int i = 0; i < 3; i++) {
		tasks[i].title = (char *)titles[i];
		tasks[i].app_id = (char *)ids[i];
		tasks[i].activated = i == 0;
		tasks[i].minimized = i == 2;
		wl_list_insert(app.tasks.prev, &tasks[i].link);
	}
	struct output output = {.scale = 1};
	struct bar bar = {.output = &output, .width = 1280,
		.height = bar_height(), .hover = -1};
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		bar.width, bar.height);
	paint(&bar, s, 1);
	return write_preview(s, file);
}

/* ---- The tray and the status icons ---------------------------------------- */

static void tray_changed(void) {
	app.redraw = true;
}

static void status_changed(void) {
	app.redraw = true;
	status_news();
}

static void tray_menu(const char *bus, const char *path) {
	char self[2048], action[3800];
	if (!tray_self(self, sizeof(self)) ||
			strlen(self) + strlen(bus) + strlen(path) + 40 > sizeof(action)) {
		return;
	}
	int n = snprintf(action, sizeof(action),
		"ShowPipeMenu %s --tray-menu %s %s 0", self, bus, path);
	if (n > 0 && (size_t)n < sizeof(action)) {
		run_action(action);
	}
}

/* --shortcut-menu ID: print the menu of a shortcut. The id is escaped as in a
 * URI, here and in what the menu does. */
static int shortcut_menu_main(const char *escaped) {
	char self[2048], label[300];
	char *id = g_uri_unescape_string(escaped, NULL);
	load_shortcuts();
	int at = id ? app_ids_find(app.shortcuts, app.nshortcuts, id) : -1;
	g_free(id);
	if (at < 0 || !tray_self(self, sizeof(self))) {
		printf("Separator = \"No menu\"\n");
		return 1;
	}
	look_up_shortcuts();
	const char *name = app.shortcut_apps[at].name;
	char *word = g_uri_escape_string(app.shortcuts[at], NULL, false);
	GString *s = g_string_new("Separator = ");
	menu_plain(label, sizeof(label), "", name ? name : app.shortcuts[at]);
	tray_quote(s, label);
	g_string_append_c(s, '\n');
	int before = 0, after = 0;
	for (int i = 0; i < app.nshortcuts; i++) {
		if (app.shortcut_apps[i].name) {
			before += i < at;
			after += i > at;
		}
	}
	const struct {
		const char *label, *what;
		bool offered;
	} lines[] = {
		{"_Open", "open", name != NULL},
		{"Move _left", "left", before > 0},
		{"Move _right", "right", after > 0},
		{"_Unpin from systembar", "remove", true},
	};
	for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
		if (lines[i].offered) {
			char *action = g_strdup_printf("Execute %s --shortcut-do %s %s",
				self, lines[i].what, word);
			menu_line(s, lines[i].label, action, false);
			g_free(action);
		}
	}
	g_string_append(s, "Separator = \"\"\n");
	menu_line(s, "_Configure systembar...", "ShowBarPanel", false);
	fputs(s->str, stdout);
	g_string_free(s, true);
	g_free(word);
	return 0;
}

/* --shortcut-do open|left|right|remove ID. The bar sees its file change. */
static int shortcut_do_main(const char *what, const char *escaped) {
	char *id = g_uri_unescape_string(escaped, NULL);
	load_shortcuts();
	int at = id ? app_ids_find(app.shortcuts, app.nshortcuts, id) : -1;
	int step = strcmp(what, "left") == 0 ? -1 : strcmp(what, "right") == 0;
	bool ok = at >= 0;
	if (ok && strcmp(what, "open") == 0) {
		ok = open_id(id);
	} else if (ok && strcmp(what, "remove") == 0) {
		app_ids_toggle(app.shortcuts, &app.nshortcuts, MAX_SHORTCUTS, id);
		save_ids(SHORTCUTS_FILE, app.shortcuts, app.nshortcuts);
	} else if (ok && step) {
		/* Past those that aren't installed, so it moves on the bar too. */
		look_up_shortcuts();
		int to = at + step;
		while (to >= 0 && to < app.nshortcuts &&
				!app.shortcut_apps[to].name) {
			to += step;
		}
		app_ids_move(app.shortcuts, app.nshortcuts, at, to);
		save_ids(SHORTCUTS_FILE, app.shortcuts, app.nshortcuts);
	} else {
		ok = false;
	}
	g_free(id);
	return ok ? 0 : 1;
}

/* Something in the settings' folder changed: read the shortcuts again if it
 * was them. */
static void files_changed(void) {
	char buf[4096] __attribute__((aligned(8)));
	ssize_t n;
	bool ours = false;
	while ((n = read(app.files_fd, buf, sizeof(buf))) > 0) {
		for (char *p = buf; p < buf + n;) {
			const struct inotify_event *e = (const void *)p;
			ours |= (e->mask & IN_Q_OVERFLOW) ||
				(e->len && strcmp(e->name, SHORTCUTS_FILE) == 0);
			p += sizeof(*e) + e->len;
		}
	}
	if (ours) {
		load_shortcuts();
		app.redraw = true;
	}
}

/* GLib's main context, which the tray and the status icons run in, polled
 * along with everything else. */
_Static_assert(sizeof(GPollFD) == sizeof(struct pollfd),
	"GLib's GPollFD is a struct pollfd");
static gint glib_priority;

static int glib_prepare(struct pollfd *fds, int max, int *timeout) {
	GMainContext *ctx = g_main_context_default();
	g_main_context_prepare(ctx, &glib_priority);
	int wait = -1;
	int n = g_main_context_query(ctx, glib_priority, &wait, (GPollFD *)fds,
		max);
	if (n > max) {
		n = max;   /* the rest are looked at next time round */
		wait = 0;
	}
	if (wait >= 0 && (*timeout < 0 || wait < *timeout)) {
		*timeout = wait;
	}
	return n;
}

static void glib_done(struct pollfd *fds, int n) {
	GMainContext *ctx = g_main_context_default();
	g_main_context_check(ctx, glib_priority, (GPollFD *)fds, n);
	g_main_context_dispatch(ctx);
}

int main(int argc, char *argv[]) {
	setlocale(LC_TIME, "");  /* the names of days and months */
	wl_list_init(&app.tasks);  /* load_settings goes through them */
	bool calendar = argc > 1 && strcmp(argv[1], "--preview-calendar") == 0;
	if (argc >= 4 && argc <= 5 && strcmp(argv[1], "--tray-menu") == 0) {
		return tray_menu_main(argv[2], argv[3], argc == 5 ? atoi(argv[4]) : 0);
	}
	if (argc == 5 && strcmp(argv[1], "--tray-event") == 0) {
		return tray_event_main(argv[2], argv[3], atoi(argv[4]));
	}
	if (argc == 3 && strcmp(argv[1], "--status-menu") == 0) {
		enum status_kind kind = status_kind_of(argv[2]);
		load_settings();
		status_bell_set(true, 0, app.notify.quiet);
		return status_menu_main(kind, kind < STATUS_KINDS ?
			app.status_settings[kind] : "");
	}
	if (argc == 3 && strcmp(argv[1], "--shortcut-menu") == 0) {
		return shortcut_menu_main(argv[2]);
	}
	if (argc == 4 && strcmp(argv[1], "--shortcut-do") == 0) {
		return shortcut_do_main(argv[2], argv[3]);
	}
	if (argc == 4 && strcmp(argv[1], "--status-do") == 0) {
		return status_do_main(argv[2], argv[3]);
	}
	/* --preview-volume, -network, -battery and -notifications */
	enum status_kind status = argc > 1 && strncmp(argv[1], "--preview-",
		10) == 0 ? status_kind_of(argv[1] + 10) : STATUS_KINDS;
	bool toast = argc > 1 && strcmp(argv[1], "--preview-notification") == 0;
	bool start = argc > 1 && strcmp(argv[1], "--preview-start") == 0;
	bool panel = argc > 1 && strcmp(argv[1], "--preview-panel") == 0;
	if (argc >= 3 && argc <= 4 &&
			(start || panel || calendar || toast || status < STATUS_KINDS ||
			 strcmp(argv[1], "--preview") == 0)) {
		load_settings();  /* the Items and Clock; Enabled doesn't matter */
		return preview(argv[2], argc == 4 ? argv[3] : NULL, start, panel,
			calendar, toast, status);
	}
	if (argc > 1) {
		fprintf(stderr, "Usage: %s [--preview|--preview-start|--preview-panel|"
			"--preview-calendar|\n"
			"           --preview-volume|--preview-network|--preview-battery|\n"
			"           --preview-notification|--preview-notifications "
			"FILE.png [THEME]]\n"
			"       %s --tray-menu BUS PATH [ID] | --tray-event BUS PATH ID |\n"
			"           --status-menu KIND | --status-do WHAT ARG |\n"
			"           --shortcut-menu ID | --shortcut-do WHAT ID\n"
			"Settings: ~/.config/visiwm/bar.conf; the look: the theme's "
			"Bar, StartMenu, Calendar, StatusPanel, Notification,\n"
			"NotificationPanel and BarPanel blocks.\n", argv[0], argv[0]);
		return argc == 2 && (strcmp(argv[1], "-h") == 0 ||
			strcmp(argv[1], "--help") == 0) ? 0 : 2;
	}
	app.files_fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (!load_settings()) {
		return 0;  /* Enabled = "no" */
	}
	wl_list_init(&app.outputs);
	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "visiwm-bar: can't connect to the Wayland "
			"display\n");
		return 1;
	}
	if (!watch()) {
		fprintf(stderr, "visiwm-bar: can't reach VisiWM's control "
			"socket; is this VisiWM?\n");
		return 1;
	}
	load_theme();
	read_workspaces();
	app.repeat_fd = timerfd_create(CLOCK_MONOTONIC,
		TFD_CLOEXEC | TFD_NONBLOCK);
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, NULL);
	wl_display_roundtrip(app.display);
	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "visiwm-bar: the compositor lacks layer-shell\n");
		return 1;
	}
	app.clock_fd = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
	arm_clock();
	struct sigaction sa = {.sa_handler = handle_signal};
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	g_main_context_acquire(g_main_context_default());
	tray_start(&(struct tray_callbacks){tray_changed, tray_menu});
	status_start(status_changed);
	notify_apply();

	app.running = true;
	while (app.running) {
		reload();
		if (!app.running) {
			break;
		}
		if (app.redraw) {
			redraw_all();
		}
		if (app.news) {
			notices_show();
			continue;
		}
		if (app.start.redraw) {
			draw_start();
		}
		if (app.pending) {
			/* Not before the menu has gone and given the keyboard back: the
			 * action may open a menu of its own. */
			char *action = app.pending;
			app.pending = NULL;
			wl_display_roundtrip(app.display);
			run_action(action);
			free(action);
			continue;
		}
		while (wl_display_prepare_read(app.display) != 0) {
			wl_display_dispatch_pending(app.display);
		}
		if (wl_display_flush(app.display) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(app.display);
			break;
		}
		struct pollfd fds[5 + 32] = {
			{wl_display_get_fd(app.display), POLLIN, 0},
			{app.watch_fd, POLLIN, 0},
			{app.clock_fd, POLLIN, 0},
			{app.repeat_fd, POLLIN, 0},
			{app.files_fd, POLLIN, 0},
		};
		int timeout = -1;
		int nglib = glib_prepare(fds + 5, 32, &timeout);
		int polled = poll(fds, 5 + nglib, timeout);
		if (polled < 0) {
			for (int i = 0; i < 5 + nglib; i++) {
				fds[i].revents = 0;
			}
		}
		glib_done(fds + 5, nglib);
		if (polled < 0) {
			wl_display_cancel_read(app.display);
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (fds[0].revents & POLLIN) {
			if (wl_display_read_events(app.display) < 0) {
				break;
			}
		} else {
			wl_display_cancel_read(app.display);
		}
		if (fds[0].revents & (POLLHUP | POLLERR)) {
			break;
		}
		if (wl_display_dispatch_pending(app.display) < 0) {
			break;
		}
		if ((fds[1].revents & (POLLIN | POLLHUP | POLLERR)) && !read_watch()) {
			break;  /* VisiWM has gone */
		}
		if (fds[2].revents & POLLIN) {
			/* A tick, or the time was set (ECANCELED): either way, show
			 * the time now and wait for the next one. */
			uint64_t ticks;
			ssize_t r = read(app.clock_fd, &ticks, sizeof(ticks));
			(void)r;
			arm_clock();
			app.redraw = true;
			if (app.start.open && app.start.popup == POPUP_CALENDAR) {
				struct tm now;
				time_now(&now);
				calendar_tick(&app.calendar, &now);
				app.start.redraw = true;
			}
		}
		if (fds[3].revents & POLLIN) {
			uint64_t ticks;
			if (read(app.repeat_fd, &ticks, sizeof(ticks)) > 0 &&
					app.repeat_key) {
				press_key(app.repeat_key);
			}
		}
		if (fds[4].revents & POLLIN) {
			files_changed();
		}
	}
	start_close();
	notify_stop();
	tray_stop();

	struct output *o, *otmp;
	wl_list_for_each_safe(o, otmp, &app.outputs, link) {
		output_destroy(o);
	}
	struct task *task, *ttmp;
	wl_list_for_each_safe(task, ttmp, &app.tasks, link) {
		zwlr_foreign_toplevel_handle_v1_destroy(task->handle);
		free(task->title);
		free(task->app_id);
		free(task->icon);
		free(task);
	}
	start_menu_finish(&app.menu);
	forget_shortcuts();
	app_ids_clear(app.shortcuts, &app.nshortcuts);
	apps_finish(&app.installed);
	icons_destroy(app.icons);
	free(app.pending);
	xkb_compose_state_unref(app.compose);
	xkb_state_unref(app.xkb_state);
	xkb_keymap_unref(app.keymap);
	xkb_context_unref(app.xkb);
	theme_destroy(app.theme);
	if (app.cursor_theme) {
		wl_cursor_theme_destroy(app.cursor_theme);
	}
	wl_display_disconnect(app.display);
	return 0;
}

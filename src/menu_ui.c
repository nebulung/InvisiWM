// SPDX-License-Identifier: GPL-2.0-or-later
/* Menus on screen: ShowMenu opens one at the pointer, drawn with the
 * theme's Menu look. While it is open it has the pointer and the keyboard:
 * the arrows, Enter, Esc and each line's key letter work, and a click
 * outside closes it. Submenus open to the side, or to the other side at the
 * edge of the screen.
 *
 * Each open menu's lines are copied from menu.conf, or made here for the
 * built-in menus, so a reload or a window closing never pulls them away.
 *
 * A pipe menu runs its command each time it opens, without waiting for it:
 * the menu opens when the command ends. One that runs longer than
 * PIPE_TIMEOUT or prints more than MENU_MAX_PIPE_OUTPUT is killed, with
 * everything it started, and its menu says so.
 *
 * A menu can be pinned to the desktop, as in bbLean: its title is dragged,
 * which tears a submenu off, or Insert is pressed. It then stays, over the
 * windows, until its close mark is clicked or its title right-clicked. A
 * pinned menu leaves the keyboard and the pointer alone: only a press on it
 * makes it the open menu, server->menu, until what was chosen is done.
 *
 * Icons are read when a menu opens, sized for the theme's Menu IconSize,
 * and kept until it closes, so a changed file shows the next time. */
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <dirent.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <sys/stat.h>
#include "server.h"
#include "blur.h"
#include "cairo_buffer.h"
#include "choices.h"
#include "decode.h"
#include "draw.h"
#include "listing.h"
#include "menu.h"
#include "options.h"
#include "shadow.h"

#define MENU_DEPTH 16
/* How long the pointer rests on a line before its submenu opens, or
 * another line's submenu closes, in ms. */
#define SUBMENU_DELAY 200
/* How long a pipe menu's command may run, in ms. */
#define PIPE_TIMEOUT 5000
/* The most mistakes in its output that are logged, each time it runs. */
#define PIPE_MAX_WARNINGS 20
/* The most icons an open menu reads, and the largest file it reads. */
#define MAX_ICONS 256
#define MAX_ICON_FILE_SIDE 1024
/* How long an open menu waits for its icons to be decoded, all together, in
 * ms. Those not read by then are left out. */
#define ICONS_TIMEOUT 1000

struct row {
	enum menu_item_kind kind;
	char *label;
	int mnemonic;               /* byte index in label, or -1 */
	struct action_list actions; /* Entry */
	char *submenu;              /* Submenu: the menu it opens */
	char *command;              /* Pipe: the command that fills it */
	char *icon;                 /* its PNG's full path, or NULL */
	int text_h;
	unsigned view_id;           /* the window it acts on; 0: the menu's */
	bool note;                  /* a Separator that only says something */
	bool current;               /* the choice in use: the theme's mark */
	int y, h;                   /* in the menu's box; y < 0: scrolled away */
};

struct level {
	char *name;                 /* what fill_level takes; NULL: a pipe's */
	char *title;                /* or NULL */
	struct row *rows;
	size_t nrows;
	int selected;               /* or -1 */
	size_t first;               /* the first line shown */
	int title_h;
	bool title_hover;           /* the pointer is on its title */
	int close_x;                /* where a pinned menu's close mark starts */
	bool icons;                 /* a line has one: all lines make room */
	int parent_row;             /* the line in the menu before it */
	struct wlr_box box;         /* layout coordinates */
	struct wlr_scene_tree *tree; /* at box, holding: */
	struct shadow shadow;
	struct wlr_scene_buffer *buffer;
};

/* A pipe menu's command, running. */
struct pipe_job {
	int level, row;             /* the line that opens it */
	bool keyboard;              /* opened from the keyboard */
	char *name;                 /* for warnings */
	pid_t group;                /* its process group */
	int fd;                     /* what it prints */
	char *buf;
	size_t len, cap;
	struct wl_event_source *readable, *timer;
};

struct menu_ui {
	struct visiwm_server *server;
	bool pinned;
	struct wl_list link;        /* server->pinned_menus, if pinned */
	/* The level whose title the left button holds, or -1; whether it moved
	 * yet; and where the pointer and the menu were. */
	int drag;
	bool dragged;
	double drag_x, drag_y;
	int drag_box_x, drag_box_y;
	struct level levels[MENU_DEPTH];
	int depth;
	unsigned view_id;           /* the window it was opened for, or 0 */
	struct wlr_box area;        /* the monitor it is on, less panels */
	bool from_press;            /* opened by a button not yet let go */
	double open_x, open_y;
	struct wl_event_source *timer;
	int pending_level, pending_row;
	struct pipe_job *pipe;      /* or NULL */
	/* Icons read so far, at icon_px pixels; NULL where one couldn't be. */
	struct icon {
		char *path;
		cairo_surface_t *surface;
	} icons[MAX_ICONS];
	int nicons, icon_px;
	int64_t icons_waited;       /* for them, in ms */
};

static bool never_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	return false;
}

static struct view *view_by_id(struct visiwm_server *server,
		unsigned id) {
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		if (view->id == id) {
			return view;
		}
	}
	return NULL;
}

/* ---- Lines ------------------------------------------------------------ */

/* Text fit to draw: valid UTF-8 with no control characters. Takes label. */
static char *clean_label(char *label, int *mnemonic) {
	if (!label) {
		label = strdup("");
		*mnemonic = -1;
	}
	if (!g_utf8_validate(label, -1, NULL)) {
		char *valid = g_utf8_make_valid(label, -1);
		free(label);
		label = strdup(valid);
		g_free(valid);
		*mnemonic = -1; /* its place may have moved */
	}
	for (char *c = label; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			*c = ' ';
		}
	}
	return label;
}

/* Add a line, which owns label. */
static struct row *add_row(struct level *l, enum menu_item_kind kind,
		char *label, int mnemonic) {
	struct row *rows = realloc(l->rows, (l->nrows + 1) * sizeof(*rows));
	if (!rows) {
		abort();
	}
	l->rows = rows;
	struct row *r = &rows[l->nrows++];
	*r = (struct row){ .kind = kind, .mnemonic = mnemonic };
	r->label = clean_label(label, &r->mnemonic);
	return r;
}

/* A line of VisiWM's own: text with its _ before the key letter, or
 * taken as it is if plain. */
static void add_own(struct level *l, enum menu_item_kind kind,
		const char *text, bool plain, const char *actions,
		const char *submenu, unsigned view_id) {
	int mnemonic = -1;
	char *label = plain ? strndup(text, MENU_MAX_LABEL) :
		menu_label(text, &mnemonic);
	struct row *r = add_row(l, kind, label, mnemonic);
	r->view_id = view_id;
	r->note = kind == MENU_SEPARATOR && text[0];
	if (actions) {
		char err[200];
		if (!action_list_parse(&r->actions, actions, ACTION_IN_MENU, err,
				sizeof(err))) {
			wlr_log(WLR_ERROR, "built-in menu line \"%s\": %s", text, err);
		}
	}
	if (submenu) {
		r->submenu = strdup(submenu);
	}
}

static void level_finish(struct level *l) {
	for (size_t i = 0; i < l->nrows; i++) {
		free(l->rows[i].label);
		free(l->rows[i].submenu);
		free(l->rows[i].command);
		free(l->rows[i].icon);
		action_list_finish(&l->rows[i].actions);
	}
	free(l->rows);
	free(l->title);
	free(l->name);
	if (l->tree) {
		wlr_scene_node_destroy(&l->tree->node);
	}
	*l = (struct level){0};
}

static void level_create_nodes(struct level *l,
		struct wlr_scene_tree *parent) {
	l->tree = wlr_scene_tree_create(parent);
	shadow_create(&l->shadow, l->tree);
	l->buffer = wlr_scene_buffer_create(l->tree, NULL);
	l->buffer->point_accepts_input = never_accepts_input;
}

static const char *view_label(struct view *view) {
	const char *title = view->impl->get_title(view);
	if (!title || !title[0]) {
		title = view->impl->get_app_id(view);
	}
	return title && title[0] ? title : "(untitled)";
}

/* The window menu: what can be done to view. */
static void fill_window(struct menu_ui *ui, struct level *l,
		struct view *view) {
	if (!view) {
		add_own(l, MENU_SEPARATOR, "No window", true, NULL, NULL, 0);
		return;
	}
	const struct frame *f = view->frame;
	l->title = strndup(view_label(view), MENU_MAX_LABEL);
	if (ui->server->workspace_count > 1) {
		add_own(l, MENU_SUBMENU, "Send to _workspace", false, NULL,
			"@SendTo", 0);
		add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	}
	add_own(l, MENU_ENTRY, "_Iconify", false, "Iconify", NULL, 0);
	add_own(l, MENU_ENTRY, f->maximized ? "_Restore" : "Ma_ximize", false,
		"ToggleMaximize", NULL, 0);
	add_own(l, MENU_ENTRY, f->shaded ? "Un_shade" : "_Shade", false,
		"ToggleShade", NULL, 0);
	add_own(l, MENU_ENTRY, f->fullscreen ? "Leave _fullscreen" :
		"_Fullscreen", false, "ToggleFullscreen", NULL, 0);
	add_own(l, MENU_ENTRY, f->layer == FRAME_LAYER_ABOVE ?
		"Stop keeping _above" : "Keep _above others", false,
		"ToggleAlwaysOnTop", NULL, 0);
	add_own(l, MENU_ENTRY, f->sticky ? "Only on this _desktop" :
		"On every _desktop", false, "ToggleOmnipresent", NULL, 0);
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	add_own(l, MENU_ENTRY, "_Close", false, "Close", NULL, 0);
}

/* Windows, or only the iconified ones: choosing one shows it. */
static void fill_windows(struct menu_ui *ui, struct level *l,
		bool iconified_only) {
	struct view *view;
	wl_list_for_each(view, &ui->server->views, link) {
		if (view->dropdown || (iconified_only && !view->frame->iconified)) {
			continue;
		}
		char text[MENU_MAX_LABEL + 3];
		snprintf(text, sizeof(text), view->frame->iconified &&
			!iconified_only ? "[%s]" : "%s", view_label(view));
		add_own(l, MENU_ENTRY, text, true, "Focus; Raise", NULL, view->id);
	}
	if (l->nrows == 0) {
		add_own(l, MENU_SEPARATOR, iconified_only ? "No iconified windows" :
			"No windows", true, NULL, NULL, 0);
	}
}

static void fill_send_to(struct menu_ui *ui, struct level *l) {
	struct visiwm_server *server = ui->server;
	for (int i = 0; i < server->workspace_count; i++) {
		char buf[32], text[300], actions[32];
		const char *name = workspace_name(server, i, buf, sizeof(buf));
		if (i < 9) {
			snprintf(text, sizeof(text), "_%d  %s", i + 1, name);
		} else {
			snprintf(text, sizeof(text), "%d  %s", i + 1, name);
		}
		/* Underscores in the name are its own. */
		char escaped[600];
		size_t o = 0;
		for (const char *c = text; *c && o + 2 < sizeof(escaped); c++) {
			if (*c == '_' && c > text + (i < 9 ? 1 : 0)) {
				escaped[o++] = '_';
			}
			escaped[o++] = *c;
		}
		escaped[o] = '\0';
		snprintf(actions, sizeof(actions), "SendToDesktop %d", i + 1);
		add_own(l, MENU_ENTRY, escaped, false, actions, NULL, 0);
	}
}

struct theme_choice {
	char *folder, *name;
};

static int by_theme_name(const void *a, const void *b) {
	const struct theme_choice *x = a, *y = b;
	int c = g_utf8_collate(x->name, y->name);
	return c ? c : strcmp(x->folder, y->folder);
}

/* A theme's Name from its theme.conf, or NULL. */
static char *theme_title(const char *path) {
	struct conf conf;
	conf_init(&conf);
	char *name = NULL;
	if (conf_add_file(&conf, path, NULL, NULL)) {
		for (size_t i = 0; i < conf.len; i++) {
			if (strcasecmp(conf.entries[i].section, "Theme") == 0 &&
					strcasecmp(conf.entries[i].key, "Name") == 0 &&
					conf.entries[i].value[0]) {
				free(name);
				name = strndup(conf.entries[i].value, MENU_MAX_LABEL);
			}
		}
	}
	conf_finish(&conf);
	return name;
}

/* Every theme where VisiWM looks for one, by name; a folder name found
 * twice is the first, as the theme loader takes it. Choosing one applies
 * it and keeps it. */
static void fill_themes(struct menu_ui *ui, struct level *l) {
	char user[4096];
	const char *dirs[4];
	theme_dirs(user, dirs);
	struct theme_choice *found = NULL;
	size_t n = 0;
	for (int d = 0; dirs[d]; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *de;
		while (dir && (de = readdir(dir)) && n < MENU_MAX_ITEMS) {
			const char *folder = de->d_name;
			/* Only names an action can carry as they are. */
			if (folder[0] == '.' || strpbrk(folder, "\"\\'$;{}") ||
					strlen(folder) > 200) {
				continue;
			}
			bool seen = false;
			for (size_t i = 0; i < n && !seen; i++) {
				seen = strcmp(found[i].folder, folder) == 0;
			}
			char path[4400];
			snprintf(path, sizeof(path), "%s/%s/theme.conf", dirs[d], folder);
			struct stat st;
			if (seen || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
				continue;
			}
			char *name = theme_title(path);
			found = realloc(found, (n + 1) * sizeof(*found));
			found[n++] = (struct theme_choice){ strdup(folder),
				name ? name : strdup(folder) };
		}
		if (dir) {
			closedir(dir);
		}
	}
	if (n) {
		qsort(found, n, sizeof(*found), by_theme_name);
	}
	l->title = strdup("Themes");
	const char *current = ui->server->settings.theme;
	for (size_t i = 0; i < n; i++) {
		char actions[300];
		snprintf(actions, sizeof(actions), "SetTheme \"%s\"",
			found[i].folder);
		/* Two of the same name: each says which folder it is. */
		bool twin = (i > 0 && strcmp(found[i - 1].name, found[i].name) == 0)
			|| (i + 1 < n && strcmp(found[i + 1].name, found[i].name) == 0);
		char label[MENU_MAX_LABEL + 210];
		snprintf(label, sizeof(label), twin ? "%s (%s)" : "%s",
			found[i].name, found[i].folder);
		add_own(l, MENU_ENTRY, label, true, actions, NULL, 0);
		l->rows[l->nrows - 1].current = current &&
			strcmp(current, found[i].folder) == 0;
	}
	for (size_t i = 0; i < n; i++) {
		free(found[i].folder);
		free(found[i].name);
	}
	free(found);
	if (l->nrows == 0) {
		add_own(l, MENU_SEPARATOR, "No themes found", true, NULL, NULL, 0);
	}
}

/* Wallpapers: per monitor, a picture or folder chosen from the folders
 * where pictures are kept, written to choices.conf by SetWallpaper. A
 * folder's menu is called "@Wallpaper:" then the monitor, a tab and the
 * folder; "" is the monitor's first menu. */
#define WALLPAPER_MENU "@Wallpaper:"

/* What choices.conf holds for monitor's Image, as choice_get. */
static char *wallpaper_choice(const char *monitor) {
	char section[128];
	snprintf(section, sizeof(section), "Wallpaper.%s", monitor);
	return choice_get(section, "Image");
}

/* Settings: each option of options.h, its menu "@Option:" and its name,
 * with "From the settings" and its values; the one chosen is marked. */
#define OPTION_MENU "@Option:"

static void fill_settings(struct menu_ui *ui, struct level *l,
		const char *name) {
	if (strncmp(name, OPTION_MENU, strlen(OPTION_MENU)) != 0) {
		l->title = strdup("Settings");
		for (size_t i = 0; i < OPTIONS; i++) {
			if (strcmp(options[i].name, "DropDownSlide") == 0) {
				continue; /* with the drop-down apps */
			}
			char menu[100];
			snprintf(menu, sizeof(menu), OPTION_MENU "%s", options[i].name);
			add_own(l, MENU_SUBMENU, options[i].label, false, NULL, menu, 0);
			char *choice = choice_get(options[i].section, options[i].key);
			l->rows[l->nrows - 1].current = choice != NULL;
			free(choice);
		}
		add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
		add_own(l, MENU_SUBMENU, "_Monitors", false, NULL, "Monitors", 0);
		add_own(l, MENU_SUBMENU, "_Drop-down apps", false, NULL,
			"DropDowns", 0);
		add_own(l, MENU_ENTRY, "S_ystembar...", false, "ShowBarPanel", NULL,
			0);
		return;
	}
	const struct visi_option *o = option_find(name + strlen(OPTION_MENU));
	if (!o) {
		add_own(l, MENU_SEPARATOR, "No such setting", true, NULL, NULL, 0);
		return;
	}
	int unused = -1;
	char *title = menu_label(o->label, &unused);
	l->title = title;
	char *choice = choice_get(o->section, o->key);
	char actions[300];
	snprintf(actions, sizeof(actions), "SetOption %s", o->name);
	add_own(l, MENU_ENTRY, "From the _settings", false, actions, NULL, 0);
	l->rows[l->nrows - 1].current = !choice;
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	for (int i = 0; i < OPTION_MAX_VALUES && o->values[i].value; i++) {
		snprintf(actions, sizeof(actions), "SetOption %s \"%s\"", o->name,
			o->values[i].value);
		add_own(l, MENU_ENTRY, o->values[i].label, false, actions, NULL, 0);
		l->rows[l->nrows - 1].current = choice &&
			strcmp(choice, o->values[i].value) == 0;
	}
	free(choice);
}

/* Monitors: "@Monitor:" and a monitor's name is its menu; a tab and Mode,
 * Scale or Position after it, what there is to choose from. */
#define MONITOR_MENU "@Monitor:"

/* A choice of value for monitor's key; NULL: back to the settings. */
static void add_monitor_pick(struct level *l, const char *monitor,
		const char *key, const char *value, const char *label, bool current) {
	char actions[400];
	snprintf(actions, sizeof(actions), value ? "SetMonitor %s %s \"%s\"" :
		"SetMonitor %s %s", monitor, key, value);
	add_own(l, MENU_ENTRY, label, value != NULL, actions, NULL, 0);
	l->rows[l->nrows - 1].current = current;
}

static bool same_mode(const struct wlr_output_mode *a,
		const struct wlr_output_mode *b) {
	return a->width == b->width && a->height == b->height &&
		(a->refresh + 50) / 100 == (b->refresh + 50) / 100;
}

static void fill_modes(struct level *l, struct wlr_output *o) {
	struct wlr_output_mode *m, *seen;
	wl_list_for_each(m, &o->modes, link) {
		/* Some list the same one twice, or 60 and 59.997 Hz: one will do,
		 * the one in use if it is among them. */
		bool twin = m != o->current_mode && o->current_mode &&
			same_mode(m, o->current_mode);
		wl_list_for_each(seen, &o->modes, link) {
			if (seen == m || twin) {
				break;
			}
			twin = m != o->current_mode && same_mode(seen, m);
		}
		if (twin || m->width < MONITOR_MIN_SIDE ||
				m->height < MONITOR_MIN_SIDE / 2) {
			continue;
		}
		char value[64], label[80];
		snprintf(value, sizeof(value), "%dx%d@%.3f", m->width, m->height,
			m->refresh / 1000.0);
		snprintf(label, sizeof(label), "%d × %d, %.4g Hz", m->width,
			m->height, m->refresh / 1000.0);
		add_monitor_pick(l, o->name, "Mode", value, label,
			m == o->current_mode);
	}
	if (wl_list_empty(&o->modes)) {
		add_own(l, MENU_SEPARATOR, "Its window sets its size", true, NULL,
			NULL, 0);
	}
}

static void fill_scales(struct level *l, struct wlr_output *o) {
	static const char *const scales[] = {"1", "1.25", "1.5", "1.75", "2",
		"2.5", "3"};
	for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
		double scale = strtod(scales[i], NULL);
		/* Less room than this and the menus themselves don't fit. */
		if (i > 0 && (o->width / scale < 800 || o->height / scale < 480)) {
			break;
		}
		char label[20];
		snprintf(label, sizeof(label), "%.0f%%", scale * 100);
		add_monitor_pick(l, o->name, "Scale", scales[i], label,
			fabs(o->scale - scale) < 0.01);
	}
}

static void fill_places(struct menu_ui *ui, struct level *l,
		struct wlr_output *o, const char *choice) {
	static const char *const words[][2] = {{"LeftOf", "Left of"},
		{"RightOf", "Right of"}, {"Above", "Above"}, {"Below", "Below"}};
	struct visiwm_output *other;
	wl_list_for_each_reverse(other, &ui->server->outputs, link) {
		const char *name = other->wlr_output->name;
		for (int i = 0; i < 4 && other->wlr_output != o; i++) {
			char value[160], label[160];
			snprintf(value, sizeof(value), "%s %s", words[i][0], name);
			snprintf(label, sizeof(label), "%s %s", words[i][1], name);
			add_monitor_pick(l, o->name, "Position", value, label,
				choice && strcasecmp(choice, value) == 0);
		}
	}
}

/* "Monitors": the only monitor's menu, or a line for each; and those under
 * them. */
static void fill_monitors(struct menu_ui *ui, struct level *l,
		const char *name) {
	struct visiwm_server *server = ui->server;
	int count = wl_list_length(&server->outputs);
	struct visiwm_output *o, *found = NULL;
	char monitor[128] = "", menu[200];
	const char *key = "";
	if (strncmp(name, MONITOR_MENU, strlen(MONITOR_MENU)) == 0) {
		name += strlen(MONITOR_MENU);
		key = strchr(name, '\t');
		snprintf(monitor, sizeof(monitor), "%.*s",
			key ? (int)(key - name) : (int)strlen(name), name);
		key = key ? key + 1 : "";
	} else if (count > 1) {
		l->title = strdup("Monitors");
		wl_list_for_each_reverse(o, &server->outputs, link) {
			snprintf(menu, sizeof(menu), MONITOR_MENU "%s",
				o->wlr_output->name);
			add_own(l, MENU_SUBMENU, o->wlr_output->name, true, NULL, menu,
				0);
		}
		return;
	}
	wl_list_for_each(o, &server->outputs, link) {
		if (!monitor[0] || strcmp(o->wlr_output->name, monitor) == 0) {
			found = o;
		}
	}
	if (!found) {
		add_own(l, MENU_SEPARATOR, "No such monitor", true, NULL, NULL, 0);
		return;
	}
	struct wlr_output *wo = found->wlr_output;
	static const char *const keys[][2] = {{"Mode", "_Resolution"},
		{"Scale", "_Scale"}, {"Position", "_Position"}};
	if (!key[0]) {
		char title[200];
		snprintf(title, sizeof(title), "Monitor: %s", wo->name);
		l->title = strdup(title);
		for (int i = 0; i < (count > 1 ? 3 : 2); i++) {
			snprintf(menu, sizeof(menu), MONITOR_MENU "%s\t%s", wo->name,
				keys[i][0]);
			add_own(l, MENU_SUBMENU, keys[i][1], false, NULL, menu, 0);
		}
		return;
	}
	char section[160];
	snprintf(section, sizeof(section), "Monitors.%s", wo->name);
	char *choice = choice_get(section, key);
	add_monitor_pick(l, wo->name, key, NULL, "From the _settings", !choice);
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	if (strcmp(key, "Mode") == 0) {
		l->title = strdup("Resolution");
		fill_modes(l, wo);
	} else if (strcmp(key, "Scale") == 0) {
		l->title = strdup("Scale");
		fill_scales(l, wo);
	} else {
		l->title = strdup("Position");
		fill_places(ui, l, wo, choice);
	}
	free(choice);
}

/* "DropDowns": the drop-down apps. DROPDOWN_MENU and one's name is its
 * menu; a tab and one of its keys after it, what there is to choose from. */
#define DROPDOWN_MENU "@DropDown:"

static void add_dropdown_pick(struct level *l, const char *app,
		const char *key, const char *value, const char *label,
		const char *choice) {
	char actions[400];
	snprintf(actions, sizeof(actions), value ? "SetDropDown %s %s \"%s\"" :
		"SetDropDown %s %s", app, key, value);
	add_own(l, MENU_ENTRY, label, value != NULL, actions, NULL, 0);
	l->rows[l->nrows - 1].current = value ? choice &&
		strcasecmp(choice, value) == 0 : !choice;
}

/* What Width, Height, Edge and the rest can be picked from. */
static void fill_dropdown_values(struct menu_ui *ui, struct level *l,
		const struct dropdown_spec *s, const char *key) {
	static const char *const sizes[] = {"25%", "30%", "40%", "50%", "60%",
		"70%", "80%", "90%", "100%"};
	static const char *const edges[] = {"Top", "Bottom", "Left", "Right"};
	static const char *const along[2][3] = {{"Left", "Center", "Right"},
		{"Top", "Center", "Bottom"}};
	static const char *const gaps[][2] = {{"0", "None"}, {"4", "4 pixels"},
		{"8", "8 pixels"}, {"16", "16 pixels"}, {"32", "32 pixels"}};
	bool side = s->edge == DROPDOWN_LEFT || s->edge == DROPDOWN_RIGHT;
	char section[DROPDOWN_NAME_MAX + 20];
	snprintf(section, sizeof(section), "DropDowns.%s", s->name);
	char *choice = choice_get(section, key);
	if (choice && strcasecmp(choice, "Centre") == 0) {
		free(choice); /* as it was written until 2026-12-31 */
		choice = strdup("Center");
	}
	l->title = strdup(strcmp(key, "Edge") == 0 ? "Comes from the" :
		strcmp(key, "Gap") == 0 ? "Gap from the edge" : key);
	add_dropdown_pick(l, s->name, key, NULL, "From the _settings", choice);
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	if (strcmp(key, "Width") == 0 || strcmp(key, "Height") == 0) {
		for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
			add_dropdown_pick(l, s->name, key, sizes[i], sizes[i], choice);
		}
	} else if (strcmp(key, "Edge") == 0) {
		for (int i = 0; i < 4; i++) {
			add_dropdown_pick(l, s->name, key, edges[i], edges[i], choice);
		}
	} else if (strcmp(key, "Align") == 0) {
		for (int i = 0; i < 3; i++) {
			add_dropdown_pick(l, s->name, key, along[side][i],
				along[side][i], choice);
		}
	} else if (strcmp(key, "Gap") == 0) {
		for (size_t i = 0; i < sizeof(gaps) / sizeof(gaps[0]); i++) {
			add_dropdown_pick(l, s->name, key, gaps[i][0], gaps[i][1],
				choice);
		}
	} else if (strcmp(key, "Monitor") == 0) {
		add_dropdown_pick(l, s->name, key, "Mouse", "The mouse's", choice);
		add_dropdown_pick(l, s->name, key, "Active",
			"The focused window's", choice);
		struct visiwm_output *o;
		wl_list_for_each_reverse(o, &ui->server->outputs, link) {
			add_dropdown_pick(l, s->name, key, o->wlr_output->name,
				o->wlr_output->name, choice);
		}
	}
	free(choice);
}

static void fill_dropdowns(struct menu_ui *ui, struct level *l,
		const char *name) {
	const struct dropdown_config *dc = &ui->server->settings.dropdowns;
	char text[200], actions[200];
	if (strncmp(name, DROPDOWN_MENU, strlen(DROPDOWN_MENU)) != 0) {
		l->title = strdup("Drop-down apps");
		for (size_t i = 0; i < dc->len; i++) {
			snprintf(actions, sizeof(actions), DROPDOWN_MENU "%s",
				dc->specs[i].name);
			add_own(l, MENU_SUBMENU, dc->specs[i].name, true, NULL, actions,
				0);
		}
		add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
		add_own(l, MENU_ENTRY, "_Add an app...", false, "ShowDropDownDialog",
			NULL, 0);
		add_own(l, MENU_SUBMENU, "_Slide in and out", false, NULL,
			OPTION_MENU "DropDownSlide", 0);
		return;
	}
	name += strlen(DROPDOWN_MENU);
	const char *key = strchr(name, '\t');
	snprintf(text, sizeof(text), "%.*s", key ? (int)(key - name) :
		(int)strlen(name), name);
	const struct dropdown_spec *s = dropdown_find(dc, text);
	if (!s) {
		add_own(l, MENU_SEPARATOR, "No such drop-down app", true, NULL, NULL,
			0);
		return;
	}
	if (key) {
		fill_dropdown_values(ui, l, s, key + 1);
		return;
	}
	snprintf(text, sizeof(text), "Drop-down app: %s", s->name);
	l->title = strdup(text);
	snprintf(actions, sizeof(actions), "ToggleDropDown %s", s->name);
	add_own(l, MENU_ENTRY, "Sho_w or hide it", false, actions, NULL, 0);
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	const char *command = s->command ? s->command :
		strcasecmp(s->name, DROPDOWN_TERMINAL) == 0 ?
		ui->server->settings.terminal : "none";
	snprintf(text, sizeof(text), "Runs: %.60s%s", command,
		strlen(command) > 60 ? "..." : "");
	snprintf(actions, sizeof(actions), "ShowDropDownDialog %s Command",
		s->name);
	add_own(l, MENU_ENTRY, text, true, actions, NULL, 0);
	snprintf(text, sizeof(text), "Key: %.60s", s->key && s->key[0] ? s->key :
		"none");
	snprintf(actions, sizeof(actions), "ShowDropDownDialog %s Key", s->name);
	add_own(l, MENU_ENTRY, text, true, actions, NULL, 0);
	static const char *const keys[][2] = {{"Width", "_Width"},
		{"Height", "_Height"}, {"Edge", "Screen _edge"},
		{"Align", "A_long the edge"}, {"Gap", "_Gap from the edge"},
		{"Monitor", "_Monitor"}};
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		snprintf(actions, sizeof(actions), DROPDOWN_MENU "%s\t%s", s->name,
			keys[i][0]);
		add_own(l, MENU_SUBMENU, keys[i][1], false, NULL, actions, 0);
	}
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	snprintf(actions, sizeof(actions), "SetDropDown %s Remove", s->name);
	add_own(l, MENU_ENTRY, s->settled ? "Back to the _settings" : "_Remove",
		false, actions, NULL, 0);
}

/* A path an action can carry as it is, in quotes. */
static bool plain_path(const char *path) {
	for (const char *c = path; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			return false;
		}
	}
	return !strpbrk(path, "\"\\'$;{}") && strlen(path) < 4000;
}

const char *short_path(const char *path, char *out, size_t len) {
	const char *home = getenv("HOME");
	size_t n = home ? strlen(home) : 0;
	if (n > 1 && strncmp(path, home, n) == 0 &&
			(path[n] == '/' || path[n] == '\0')) {
		snprintf(out, len, "~%s", path + n);
	} else {
		snprintf(out, len, "%s", path);
	}
	return out;
}

void wallpaper_folder(char *out, size_t len) {
	const char *config = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (config && config[0] == '/') {
		snprintf(out, len, "%s/visiwm/wallpapers", config);
	} else {
		snprintf(out, len, "%s/.config/visiwm/wallpapers", home ? home : "");
	}
}

/* Is choice dir, or inside it? */
static bool within(const char *choice, const char *dir) {
	size_t n = strlen(dir);
	return choice && strncmp(choice, dir, n) == 0 &&
		(choice[n] == '\0' || choice[n] == '/');
}

static int by_path(const void *a, const void *b) {
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* A line that opens dir's menu for monitor. */
static void add_folder(struct level *l, const char *monitor, const char *dir,
		const char *label, const char *choice) {
	size_t n = strlen(WALLPAPER_MENU) + strlen(monitor) + strlen(dir) + 2;
	char *menu = malloc(n);
	snprintf(menu, n, WALLPAPER_MENU "%s\t%s", monitor, dir);
	add_own(l, MENU_SUBMENU, label, true, NULL, menu, 0);
	l->rows[l->nrows - 1].current = within(choice, dir);
	free(menu);
}

/* A line that sets monitor's picture to image, or with image NULL goes
 * back to the settings. */
static void add_pick(struct level *l, const char *monitor, const char *image,
		const char *label, bool current) {
	char actions[4200];
	snprintf(actions, sizeof(actions), image ? "SetWallpaper %s \"%s\"" :
		"SetWallpaper %s", monitor, image);
	add_own(l, MENU_ENTRY, label, true, actions, NULL, 0);
	l->rows[l->nrows - 1].current = current;
}

/* The folders of pictures: the user's own, the one the monitor's picture
 * is in, and the system's. */
static void fill_wallpaper_top(struct menu_ui *ui, struct level *l,
		const char *monitor, const char *choice) {
	add_pick(l, monitor, NULL, "From the settings", !choice);
	add_pick(l, monitor, "", "Color only", choice && !choice[0]);
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	char user[4096], shown[4096] = "", browse[200];
	wallpaper_folder(user, sizeof(user));
	struct wallpaper_props p = wallpaper_resolve(
		&ui->server->settings.wallpaper, ui->server->theme, monitor,
		ui->server->workspace);
	struct stat st;
	if (p.image && stat(p.image, &st) == 0) {
		snprintf(shown, sizeof(shown), "%s", p.image);
		char *slash = strrchr(shown, '/');
		if (!S_ISDIR(st.st_mode) && slash) {
			*slash = '\0';
		}
	}
	const char *dirs[] = {user, shown, "/usr/share/backgrounds"};
	char *real[3] = {0};
	size_t before = l->nrows;
	for (int d = 0; d < 3; d++) {
		real[d] = dirs[d][0] ? realpath(dirs[d], NULL) : NULL;
		bool seen = false;
		for (int e = 0; e < d && real[d]; e++) {
			seen = seen || (real[e] && strcmp(real[e], real[d]) == 0);
		}
		if (!real[d] || seen || stat(real[d], &st) != 0 ||
				!S_ISDIR(st.st_mode) || !plain_path(real[d])) {
			continue;
		}
		char label[MENU_MAX_LABEL];
		add_folder(l, monitor, real[d], short_path(real[d], label,
			sizeof(label)), choice);
	}
	for (int d = 0; d < 3; d++) {
		free(real[d]);
	}
	bool none = l->nrows == before;
	snprintf(browse, sizeof(browse), "ShowWallpaperBrowser %s", monitor);
	add_own(l, MENU_ENTRY, "_Browse...", false, browse, NULL, 0);
	if (none) {
		char label[MENU_MAX_LABEL], text[MENU_MAX_LABEL + 30];
		snprintf(text, sizeof(text), "Put pictures in %s",
			short_path(user, label, sizeof(label)));
		add_own(l, MENU_SEPARATOR, text, true, NULL, NULL, 0);
	}
}

/* dir's pictures and folders, and a slideshow of it. */
static void fill_wallpaper_folder(struct level *l, const char *monitor,
		const char *dir, const char *choice) {
	add_pick(l, monitor, dir, "Slideshow of this folder",
		choice && strcmp(choice, dir) == 0);
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	char **folders = NULL, **pictures = NULL;
	size_t nfolders = 0, npictures = 0;
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d)) && nfolders + npictures < MENU_MAX_ITEMS) {
		if (de->d_name[0] == '.') {
			continue;
		}
		size_t n = strlen(dir) + strlen(de->d_name) + 2;
		char *path = malloc(n);
		snprintf(path, n, "%s/%s", dir, de->d_name);
		struct stat st;
		if (!plain_path(path) || stat(path, &st) != 0) {
			free(path);
		} else if (S_ISDIR(st.st_mode)) {
			folders = realloc(folders, (nfolders + 1) * sizeof(*folders));
			folders[nfolders++] = path;
		} else if (S_ISREG(st.st_mode) && listing_is_picture(de->d_name)) {
			pictures = realloc(pictures, (npictures + 1) * sizeof(*pictures));
			pictures[npictures++] = path;
		} else {
			free(path);
		}
	}
	if (d) {
		closedir(d);
	}
	if (nfolders) {
		qsort(folders, nfolders, sizeof(*folders), by_path);
	}
	if (npictures) {
		qsort(pictures, npictures, sizeof(*pictures), by_path);
	}
	for (size_t i = 0; i < nfolders; i++) {
		add_folder(l, monitor, folders[i], strrchr(folders[i], '/') + 1,
			choice);
		free(folders[i]);
	}
	for (size_t i = 0; i < npictures; i++) {
		add_pick(l, monitor, pictures[i], strrchr(pictures[i], '/') + 1,
			choice && strcmp(choice, pictures[i]) == 0);
		free(pictures[i]);
	}
	free(folders);
	free(pictures);
	if (nfolders + npictures == 0) {
		add_own(l, MENU_SEPARATOR, "No pictures here", true, NULL, NULL, 0);
	}
}

/* "Wallpapers": the first monitor's menu, or with several a line for
 * each; and the menus under them. */
static void fill_wallpapers(struct menu_ui *ui, struct level *l,
		const char *name) {
	struct visiwm_server *server = ui->server;
	char monitor[128] = "", dir[4096] = "";
	if (strncmp(name, WALLPAPER_MENU, strlen(WALLPAPER_MENU)) == 0) {
		name += strlen(WALLPAPER_MENU);
		const char *tab = strchr(name, '\t');
		snprintf(monitor, sizeof(monitor), "%.*s",
			tab ? (int)(tab - name) : (int)strlen(name), name);
		snprintf(dir, sizeof(dir), "%s", tab ? tab + 1 : "");
	} else {
		int count = wl_list_length(&server->outputs);
		struct visiwm_output *o;
		if (count > 1) {
			l->title = strdup("Wallpaper");
			wl_list_for_each(o, &server->outputs, link) {
				size_t n = strlen(WALLPAPER_MENU) + strlen(o->wlr_output->name)
					+ 2;
				char *menu = malloc(n);
				snprintf(menu, n, WALLPAPER_MENU "%s\t",
					o->wlr_output->name);
				add_own(l, MENU_SUBMENU, o->wlr_output->name, true, NULL,
					menu, 0);
				free(menu);
			}
			return;
		}
		if (count == 1) {
			o = wl_container_of(server->outputs.next, o, link);
			snprintf(monitor, sizeof(monitor), "%s", o->wlr_output->name);
		}
	}
	if (!monitor[0]) {
		add_own(l, MENU_SEPARATOR, "No monitors", true, NULL, NULL, 0);
		return;
	}
	char *choice = wallpaper_choice(monitor);
	if (dir[0]) {
		char title[MENU_MAX_LABEL];
		l->title = strdup(short_path(dir, title, sizeof(title)));
		fill_wallpaper_folder(l, monitor, dir, choice);
	} else {
		char title[200];
		snprintf(title, sizeof(title), "Wallpaper: %s", monitor);
		l->title = strdup(title);
		fill_wallpaper_top(ui, l, monitor, choice);
	}
	free(choice);
}

/* Copy m's lines into l. */
static void fill_from_menu(struct level *l, const struct menu *m) {
	if (m->title) {
		l->title = strdup(m->title);
	}
	for (size_t i = 0; i < m->len; i++) {
		const struct menu_item *it = &m->items[i];
		struct row *r = add_row(l, it->kind, strdup(it->label),
			it->mnemonic);
		action_list_copy(&r->actions, &it->actions);
		if (it->menu) {
			r->submenu = strdup(it->menu);
		}
		if (it->command) {
			r->command = strdup(it->command);
		}
		if (it->icon && it->kind != MENU_SEPARATOR) {
			r->icon = strdup(it->icon);
		}
		r->current = it->mark;
	}
	if (l->nrows == 0) {
		add_own(l, MENU_SEPARATOR, "Empty", true, NULL, NULL, 0);
	}
}

/* Make l, just filled, ready to show. */
static void level_ready(struct level *l) {
	if (l->title) {
		int unused = -1;
		l->title = clean_label(l->title, &unused);
	}
	l->selected = -1;
	l->parent_row = -1;
}

/* Systembar: what a right click on the systembar opens, unless menu.conf
 * has a Systembar menu of its own. */
static void fill_systembar(struct menu_ui *ui, struct level *l) {
	const struct menu *m = menu_find(&ui->server->menus, "Systembar");
	if (m) {
		fill_from_menu(l, m);
		return;
	}
	l->title = strdup("Systembar");
	add_own(l, MENU_ENTRY, "_Configure...", false, "ShowBarPanel", NULL, 0);
	add_own(l, MENU_SEPARATOR, "", true, NULL, NULL, 0);
	add_own(l, MENU_SUBMENU, "_Settings", false, NULL, "Settings", 0);
}

/* Fill l with the menu called name. False if there is none. */
static bool fill_level(struct menu_ui *ui, struct level *l,
		const char *name) {
	struct visiwm_server *server = ui->server;
	if (strcasecmp(name, "Window") == 0) {
		fill_window(ui, l, view_by_id(server, ui->view_id));
	} else if (strcasecmp(name, "Windows") == 0) {
		fill_windows(ui, l, false);
	} else if (strcasecmp(name, "Iconified") == 0) {
		fill_windows(ui, l, true);
	} else if (strcasecmp(name, "Themes") == 0) {
		fill_themes(ui, l);
	} else if (strcasecmp(name, "Wallpapers") == 0 ||
			strncmp(name, WALLPAPER_MENU, strlen(WALLPAPER_MENU)) == 0) {
		fill_wallpapers(ui, l, name);
	} else if (strcasecmp(name, "Settings") == 0 ||
			strncmp(name, OPTION_MENU, strlen(OPTION_MENU)) == 0) {
		fill_settings(ui, l, name);
	} else if (strcasecmp(name, "DropDowns") == 0 ||
			strncmp(name, DROPDOWN_MENU, strlen(DROPDOWN_MENU)) == 0) {
		fill_dropdowns(ui, l, name);
	} else if (strcasecmp(name, "Monitors") == 0 ||
			strncmp(name, MONITOR_MENU, strlen(MONITOR_MENU)) == 0) {
		fill_monitors(ui, l, name);
	} else if (strcasecmp(name, "Systembar") == 0) {
		fill_systembar(ui, l);
	} else if (strcmp(name, "@SendTo") == 0) {
		fill_send_to(ui, l);
	} else {
		const struct menu *m = menu_find(&server->menus, name);
		if (!m) {
			return false;
		}
		fill_from_menu(l, m);
	}
	level_ready(l);
	free(l->name);
	l->name = strdup(name);
	return true;
}

static bool selectable(const struct row *r) {
	return r->kind != MENU_SEPARATOR;
}

/* ---- Drawing ---------------------------------------------------------- */

static void icons_finish(struct menu_ui *ui) {
	for (int i = 0; i < ui->nicons; i++) {
		free(ui->icons[i].path);
		cairo_surface_destroy(ui->icons[i].surface);
	}
	ui->nicons = 0;
}

/* The icon at path, px pixels square, its picture scaled to fit and
 * centered; NULL if it can't be read, which is logged once. */
static cairo_surface_t *icon_get(struct menu_ui *ui, const char *path,
		int px) {
	if (px != ui->icon_px) {
		icons_finish(ui);
		ui->icon_px = px;
	}
	for (int i = 0; i < ui->nicons; i++) {
		if (strcmp(ui->icons[i].path, path) == 0) {
			return ui->icons[i].surface;
		}
	}
	if (ui->nicons == MAX_ICONS) {
		return NULL;
	}
	char err[128];
	int64_t start = decode_now();
	cairo_surface_t *png = decode_wait(path, DECODE_PNG, MAX_ICON_FILE_SIDE,
		start + ICONS_TIMEOUT - ui->icons_waited, err, sizeof(err));
	ui->icons_waited += decode_now() - start;
	cairo_surface_t *icon = NULL;
	if (!png) {
		wlr_log(WLR_ERROR, "menu icon \"%s\": %s", path, err);
	} else {
		int w = cairo_image_surface_get_width(png);
		int h = cairo_image_surface_get_height(png);
		double fit = (double)px / (w > h ? w : h);
		icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
		cairo_t *cr = cairo_create(icon);
		cairo_translate(cr, (px - w * fit) / 2, (px - h * fit) / 2);
		cairo_scale(cr, fit, fit);
		cairo_set_source_surface(cr, png, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_destroy(png);
	}
	ui->icons[ui->nicons++] = (struct icon){strdup(path), icon};
	return icon;
}

static void text_size(cairo_t *cr, const char *font, const char *text,
		int max, int *w, int *h) {
	PangoLayout *layout = draw_layout(cr, font, text, max);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	g_object_unref(layout);
	*w = logical.width;
	*h = logical.height;
}

static void draw_label(cairo_t *cr, const char *font, const char *text,
		int mnemonic, int max, const struct theme_color *color,
		double x, double y) {
	/* max < 0: no limit; a limit is at least 1 pixel. */
	PangoLayout *layout = draw_layout(cr, font, text,
		max < 0 ? -1 : max > 0 ? max : 1);
	if (mnemonic >= 0 && (size_t)mnemonic < strlen(text)) {
		PangoAttrList *attrs = pango_attr_list_new();
		PangoAttribute *u = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
		u->start_index = mnemonic;
		u->end_index = g_utf8_next_char(text + mnemonic) - text;
		pango_attr_list_insert(attrs, u);
		pango_layout_set_attributes(layout, attrs);
		pango_attr_list_unref(attrs);
	}
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	draw_color(cr, color);
	cairo_move_to(cr, x - logical.x, y - logical.y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

/* Work out each line's height, the box's size, and which lines fit. */
static void measure(struct menu_ui *ui, struct level *l, cairo_t *cr) {
	const struct theme *t = ui->server->theme;
	const struct theme_box *pad = &t->menu.padding;
	const struct theme_box *ipad = &t->menu.item_padding;
	const struct theme_box *tpad = &t->menu.title_padding;
	const struct theme_box *spad = &t->menu.separator_padding;
	int max = ui->area.width / 2;
	int arrow_w, arrow_h, mark_w, mark_h, w, h;
	text_size(cr, t->menu.font, t->menu.arrow, -1, &arrow_w, &arrow_h);
	text_size(cr, t->menu.font, t->menu.mark, -1, &mark_w, &mark_h);
	int inner_w = 0;
	int icon = t->menu.icon_size;
	l->icons = false;
	for (size_t i = 0; icon > 0 && i < l->nrows; i++) {
		l->icons = l->icons || l->rows[i].icon;
	}
	int icon_room = l->icons ? icon + ipad->left : 0;
	l->title_h = 0;
	if (l->title) {
		text_size(cr, t->menu.title_font, l->title, max, &w, &h);
		int close_w, close_h;
		text_size(cr, t->menu.title_font, t->menu.close, -1, &close_w,
			&close_h);
		/* Room for the close mark, pinned or not: pinning mustn't change
		 * the width. */
		inner_w = w + tpad->left + 2 * tpad->right + close_w;
		l->title_h = h + tpad->top + tpad->bottom;
	}
	for (size_t i = 0; i < l->nrows; i++) {
		struct row *r = &l->rows[i];
		if (r->kind == MENU_SEPARATOR && !r->label[0]) {
			w = spad->left + spad->right;
			r->h = spad->top + t->menu.separator_height + spad->bottom;
		} else if (r->kind == MENU_SEPARATOR) {
			const struct theme_box *p = r->note ? &t->menu.note.padding :
				&t->menu.heading.padding;
			text_size(cr, r->note ? t->menu.font : t->menu.heading_font,
				r->label, max, &w, &h);
			w += p->left + p->right;
			r->h = h + p->top + p->bottom;
		} else {
			text_size(cr, t->menu.font, r->label, max, &w, &h);
			w += ipad->left + ipad->right + icon_room;
			if (r->kind != MENU_ENTRY) {
				w += arrow_w + ipad->right;
			}
			if (r->current) {
				w += mark_w + ipad->right;
			}
			r->text_h = h;
			if (l->icons && icon > h) {
				h = icon;
			}
			r->h = h + ipad->top + ipad->bottom;
		}
		inner_w = w > inner_w ? w : inner_w;
	}
	/* The lines that fit, from first; the selected one always among them. */
	int room = ui->area.height - pad->top - pad->bottom - l->title_h;
	if (l->selected >= 0 && (size_t)l->selected < l->first) {
		l->first = l->selected;
	}
	for (;;) {
		int y = 0;
		bool shown = true;
		for (size_t i = l->first; i < l->nrows; i++) {
			if (y + l->rows[i].h > room && i > l->first) {
				shown = l->selected < 0 || (size_t)l->selected < i;
				break;
			}
			y += l->rows[i].h;
		}
		if (shown || l->first + 1 >= l->nrows) {
			break;
		}
		l->first++;
	}
	int y = pad->top + l->title_h, used = 0;
	bool full = false;
	for (size_t i = 0; i < l->nrows; i++) {
		struct row *r = &l->rows[i];
		full = full || (i > l->first && used + r->h > room);
		if (i < l->first || full) {
			r->y = -1;
			continue;
		}
		r->y = y;
		y += r->h;
		used += r->h;
	}
	l->box.width = inner_w + pad->left + pad->right;
	l->box.height = y + pad->bottom;
	if (l->box.width < 1) {
		l->box.width = 1;
	}
}

static void draw_level(struct menu_ui *ui, struct level *l) {
	const struct theme *t = ui->server->theme;
	const struct theme_box *pad = &t->menu.padding;
	const struct theme_box *ipad = &t->menu.item_padding;
	const struct theme_box *tpad = &t->menu.title_padding;
	const struct theme_box *spad = &t->menu.separator_padding;
	double scale = frame_scale(ui->server);
	int inner_w = l->box.width - pad->left - pad->right;
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		ceil(l->box.width * scale), ceil(l->box.height * scale));
	cairo_t *cr = cairo_create(surface);
	cairo_scale(cr, scale, scale);
	draw_look(cr, t, &t->menu.look, 0, 0, l->box.width, l->box.height);
	if (l->title) {
		const struct theme_color *text = &t->menu.title.text;
		if (l->title_hover) {
			draw_item(cr, t, &t->menu.title_hover, pad->left, pad->top,
				inner_w, l->title_h);
			text = &t->menu.title_hover.text;
		} else {
			draw_look(cr, t, &t->menu.title.look, pad->left, pad->top,
				inner_w, l->title_h);
		}
		int close_w, close_h, max = inner_w - tpad->left - tpad->right;
		text_size(cr, t->menu.title_font, t->menu.close, -1, &close_w,
			&close_h);
		l->close_x = pad->left + inner_w - tpad->right - close_w;
		if (ui->pinned && l == &ui->levels[0]) {
			draw_label(cr, t->menu.title_font, t->menu.close, -1, -1, text,
				l->close_x, pad->top + tpad->top);
			max -= close_w + tpad->right;
		}
		draw_label(cr, t->menu.title_font, l->title, -1, max, text,
			pad->left + tpad->left, pad->top + tpad->top);
	}
	int arrow_w, arrow_h, mark_w, mark_h;
	text_size(cr, t->menu.font, t->menu.arrow, -1, &arrow_w, &arrow_h);
	text_size(cr, t->menu.font, t->menu.mark, -1, &mark_w, &mark_h);
	for (size_t i = 0; i < l->nrows; i++) {
		const struct row *r = &l->rows[i];
		if (r->y < 0) {
			continue;
		}
		if (r->kind == MENU_SEPARATOR && !r->label[0]) {
			draw_look(cr, t, &t->menu.separator.look, pad->left + spad->left,
				r->y + spad->top, inner_w - spad->left - spad->right,
				t->menu.separator_height);
			continue;
		}
		if (r->kind == MENU_SEPARATOR) {
			const struct theme_bar_item *look = r->note ? &t->menu.note :
				&t->menu.heading;
			const struct theme_box *p = &look->padding;
			draw_look(cr, t, &look->look, pad->left, r->y, inner_w, r->h);
			draw_label(cr, r->note ? t->menu.font : t->menu.heading_font,
				r->label, -1, inner_w - p->left - p->right, &look->text,
				pad->left + p->left, r->y + p->top);
			continue;
		}
		const struct theme_item *item = (int)i == l->selected ?
			&t->menu.selected : &t->menu.item;
		draw_look(cr, t, &item->look, pad->left, r->y, inner_w, r->h);
		int content_h = r->h - ipad->top - ipad->bottom;
		int text_y = r->y + ipad->top + (content_h - r->text_h) / 2;
		int text_x = pad->left + ipad->left;
		int max = inner_w - ipad->left - ipad->right;
		if (l->icons) {
			int icon = t->menu.icon_size;
			cairo_surface_t *s = r->icon ? icon_get(ui, r->icon,
				(int)ceil(icon * scale)) : NULL;
			if (s) {
				cairo_save(cr);
				cairo_translate(cr, text_x,
					r->y + ipad->top + (content_h - icon) / 2);
				cairo_scale(cr, (double)icon /
					cairo_image_surface_get_width(s), (double)icon /
					cairo_image_surface_get_height(s));
				cairo_set_source_surface(cr, s, 0, 0);
				cairo_paint(cr);
				cairo_restore(cr);
			}
			text_x += icon + ipad->left;
			max -= icon + ipad->left;
		}
		if (r->kind != MENU_ENTRY) {
			max -= arrow_w + ipad->right;
			draw_label(cr, t->menu.font, t->menu.arrow, -1, -1, &item->text,
				pad->left + inner_w - ipad->right - arrow_w, text_y);
		}
		if (r->current) {
			/* Left of the arrow, if there is one: the way to the choice. */
			int right = r->kind != MENU_ENTRY ? arrow_w + ipad->right : 0;
			max -= mark_w + ipad->right;
			draw_label(cr, t->menu.font, t->menu.mark, -1, -1, &item->text,
				pad->left + inner_w - ipad->right - right - mark_w, text_y);
		}
		draw_label(cr, t->menu.font, r->label,
			t->menu.underline ? r->mnemonic : -1, max, &item->text,
			text_x, text_y);
	}
	cairo_destroy(cr);
	struct wlr_buffer *buffer = buffer_from_cairo(surface);
	cairo_surface_destroy(surface);
	node_show_buffer(l->buffer, buffer, NULL);
	wlr_scene_buffer_set_dest_size(l->buffer, l->box.width, l->box.height);
	wlr_buffer_drop(buffer);
	blur_glass_drawn(l->buffer, NULL);
	shadow_show(&l->shadow, t, scale, l->box.width, l->box.height);
	wlr_scene_node_set_position(&l->tree->node, l->box.x, l->box.y);
}

/* Measure l and place it: at x, y, or beside its parent's line. */
static void place_level(struct menu_ui *ui, int index, int x, int y) {
	struct level *l = &ui->levels[index];
	cairo_surface_t *scratch =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(scratch);
	measure(ui, l, cr);
	cairo_destroy(cr);
	cairo_surface_destroy(scratch);
	const struct wlr_box *a = &ui->area;
	int right = a->x + a->width, bottom = a->y + a->height;
	if (index > 0) {
		const struct level *p = &ui->levels[index - 1];
		int overlap = ui->server->theme->menu.overlap;
		const struct row *r = &p->rows[l->parent_row];
		x = p->box.x + p->box.width - overlap;
		if (x + l->box.width > right) {
			x = p->box.x - l->box.width + overlap; /* the other side */
		}
		y = p->box.y + r->y - ui->server->theme->menu.padding.top;
	} else if (!ui->pinned) {
		/* No room on one side of the pointer: the other. Never under it, or
		 * a double click would choose a line. */
		if (x + l->box.width > right && x - l->box.width >= a->x) {
			x -= l->box.width;
		}
		if (y + l->box.height > bottom && y - l->box.height >= a->y) {
			y -= l->box.height;
		}
	}
	if (x + l->box.width > right) {
		x = right - l->box.width;
	}
	if (y + l->box.height > bottom) {
		y = bottom - l->box.height;
	}
	l->box.x = x > a->x ? x : a->x;
	l->box.y = y > a->y ? y : a->y;
}

static void redraw(struct menu_ui *ui, int index) {
	struct level *l = &ui->levels[index];
	int x = l->box.x, y = l->box.y;
	place_level(ui, index, x, y);
	if (index == 0) {
		/* Kept where it was, though scrolling may change its width. */
		l->box.x = x;
		l->box.y = y;
	}
	draw_level(ui, l);
}

/* ---- Opening and closing ---------------------------------------------- */

static void select_row(struct menu_ui *ui, int index, int row);

/* Stop waiting for the pipe menu's command; kill: and kill what it started,
 * if it may still be running. */
static void pipe_cancel(struct menu_ui *ui, bool kill_it) {
	struct pipe_job *job = ui->pipe;
	if (!job) {
		return;
	}
	if (kill_it) {
		kill(-job->group, SIGKILL);
	}
	wl_event_source_remove(job->readable);
	wl_event_source_remove(job->timer);
	close(job->fd);
	free(job->buf);
	free(job->name);
	free(job);
	ui->pipe = NULL;
}

static void close_from(struct menu_ui *ui, int index) {
	if (ui->pipe && ui->pipe->level >= index) {
		pipe_cancel(ui, true); /* the line that opens it is going */
	}
	while (ui->depth > index) {
		level_finish(&ui->levels[--ui->depth]);
	}
	if (ui->timer) {
		wl_event_source_timer_update(ui->timer, 0);
	}
}

/* A ShowPipeMenu menu whose command is still running: shown when it is
 * done, unless another menu opens first. */
static struct menu_ui *pending_top;

static void open_ui(struct menu_ui *ui);

static struct menu_ui *create_ui(struct visiwm_server *server,
		unsigned view_id) {
	struct menu_ui *ui = calloc(1, sizeof(*ui));
	if (!ui) {
		abort();
	}
	ui->server = server;
	ui->view_id = view_id;
	ui->drag = -1;
	return ui;
}

static void destroy_ui(struct menu_ui *ui) {
	struct visiwm_server *server = ui->server;
	pipe_cancel(ui, true);
	if (pending_top == ui) {
		pending_top = NULL;
	}
	close_from(ui, 0);
	if (ui->pinned) {
		wl_list_remove(&ui->link);
	}
	icons_finish(ui);
	if (ui->timer) {
		wl_event_source_remove(ui->timer);
	}
	free(ui);
	if (server->menu == ui) {
		server->menu = NULL;
	}
}

static void refill(struct menu_ui *ui, bool force);

/* Close the open menu; a pinned one only closes its submenus, and gives the
 * keyboard and the pointer back. */
void menu_close(struct visiwm_server *server) {
	struct menu_ui *ui = server->menu;
	if (!ui) {
		return;
	}
	pointer_refresh_later(server);
	if (!ui->pinned) {
		destroy_ui(ui);
		return;
	}
	pipe_cancel(ui, true);
	close_from(ui, 1);
	ui->drag = -1;
	ui->from_press = false;
	server->menu = NULL;
	struct level *l = &ui->levels[0];
	if (l->selected >= 0 || l->title_hover) {
		l->selected = -1;
		l->title_hover = false;
		redraw(ui, 0);
	}
	refill(ui, false); /* it was left alone while open; it may be gone now */
}

static int first_selectable(const struct level *l, int from, int step) {
	for (int n = 0, i = from; n < (int)l->nrows; n++, i += step) {
		i = (i + (int)l->nrows) % (int)l->nrows;
		if (selectable(&l->rows[i])) {
			return i;
		}
	}
	return -1;
}

/* Show the level just filled after the last, as the submenu of line row in
 * level index. */
static void show_level(struct menu_ui *ui, int index, int row,
		bool keyboard) {
	struct level *p = &ui->levels[index];
	struct level *l = &ui->levels[ui->depth];
	l->parent_row = row;
	if (keyboard) {
		l->selected = first_selectable(l, 0, 1);
	}
	level_create_nodes(l, ui->server->overlay_tree);
	ui->depth++;
	place_level(ui, ui->depth - 1, 0, 0);
	draw_level(ui, l);
	if (p->selected != row) {
		p->selected = row;
		redraw(ui, index);
	}
}

static void pipe_warn(void *data, const char *name, int line,
		const char *msg) {
	int *warnings = data;
	if (*warnings < PIPE_MAX_WARNINGS) {
		wlr_log(WLR_ERROR, "%s", msg);
	} else if (*warnings == PIPE_MAX_WARNINGS) {
		wlr_log(WLR_ERROR, "more mistakes in a pipe menu's output; the rest "
			"are not logged");
	}
	(*warnings)++;
}

/* The pipe menu's command is done, or failed as failure says: open its
 * menu, if its line is still picked. */
static void pipe_finish(struct menu_ui *ui, const char *failure) {
	struct pipe_job *job = ui->pipe;
	int index = job->level, row = job->row;
	bool keyboard = job->keyboard;
	struct menu m = {0};
	int warnings = 0;
	if (!failure && !menu_parse_pipe(&m, job->buf ? job->buf : "", job->len,
			job->name, pipe_warn, &warnings)) {
		failure = "Its output was refused";
	}
	pipe_cancel(ui, false);
	if (index < 0) {
		struct level *l = &ui->levels[0];
		if (failure) {
			add_own(l, MENU_SEPARATOR, failure, true, NULL, NULL, 0);
		} else {
			fill_from_menu(l, &m);
		}
		level_ready(l);
		menu_finish(&m);
		pending_top = NULL;
		open_ui(ui);
		return;
	}
	if (index < ui->depth && ui->levels[index].selected == row &&
			ui->depth < MENU_DEPTH) {
		close_from(ui, index + 1);
		struct level *l = &ui->levels[ui->depth];
		if (failure) {
			add_own(l, MENU_SEPARATOR, failure, true, NULL, NULL, 0);
		} else {
			fill_from_menu(l, &m);
		}
		level_ready(l);
		show_level(ui, index, row, keyboard);
	}
	menu_finish(&m);
}

static int pipe_readable(int fd, uint32_t mask, void *data) {
	struct menu_ui *ui = data;
	struct pipe_job *job = ui->pipe;
	for (;;) {
		if (job->len == job->cap) {
			if (job->cap > MENU_MAX_PIPE_OUTPUT) {
				kill(-job->group, SIGKILL);
				wlr_log(WLR_ERROR, "pipe menu \"%s\" printed more than %d "
					"bytes; killed", job->name, MENU_MAX_PIPE_OUTPUT);
				pipe_finish(ui, "It printed too much");
				return 0;
			}
			/* Up to one byte past the most, to tell it went past. */
			size_t cap = job->cap ? job->cap * 2 : 4096;
			if (cap > MENU_MAX_PIPE_OUTPUT + 1) {
				cap = MENU_MAX_PIPE_OUTPUT + 1;
			}
			char *buf = realloc(job->buf, cap);
			if (!buf) {
				abort();
			}
			job->buf = buf;
			job->cap = cap;
		}
		ssize_t n = read(fd, job->buf + job->len, job->cap - job->len);
		if (n > 0) {
			job->len += n;
		} else if (n == 0) {
			pipe_finish(ui, NULL);
			return 0;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return 0;
		} else if (errno != EINTR) {
			wlr_log_errno(WLR_ERROR, "pipe menu \"%s\"", job->name);
			kill(-job->group, SIGKILL);
			pipe_finish(ui, "It could not be read");
			return 0;
		}
	}
}

static int pipe_timeout(void *data) {
	struct menu_ui *ui = data;
	kill(-ui->pipe->group, SIGKILL);
	wlr_log(WLR_ERROR, "pipe menu \"%s\" ran longer than %d ms; killed",
		ui->pipe->name, PIPE_TIMEOUT);
	pipe_finish(ui, "It took too long");
	return 0;
}

/* Run command, the pipe menu of line row in level index, or with index -1
 * the menu itself (ShowPipeMenu). Its menu opens when it is done. */
static bool pipe_run(struct menu_ui *ui, int index, int row, bool keyboard,
		const char *command, const char *name) {
	pipe_cancel(ui, true);
	int fds[2];
	if (pipe(fds) < 0) {
		wlr_log_errno(WLR_ERROR, "pipe menu \"%s\"", name);
		return false;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	/* As spawn() does, but in a process group of its own, to be killed
	 * whole, and with its output kept. */
	pid_t pid = fork();
	if (pid < 0) {
		wlr_log_errno(WLR_ERROR, "fork failed");
		close(fds[0]);
		close(fds[1]);
		return false;
	}
	if (pid == 0) {
		setsid();
		sigset_t set;
		sigemptyset(&set);
		sigprocmask(SIG_SETMASK, &set, NULL);
		if (fork() == 0) {
			int null = open("/dev/null", O_RDONLY);
			if (null >= 0) {
				dup2(null, STDIN_FILENO);
			}
			dup2(fds[1], STDOUT_FILENO);
			execl("/bin/sh", "/bin/sh", "-c", command, (void *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	close(fds[1]);
	waitpid(pid, NULL, 0);
	struct pipe_job *job = calloc(1, sizeof(*job));
	job->level = index;
	job->row = row;
	job->keyboard = keyboard;
	job->name = strdup(name);
	job->group = pid;
	job->fd = fds[0];
	struct wl_event_loop *loop =
		wl_display_get_event_loop(ui->server->wl_display);
	job->readable = wl_event_loop_add_fd(loop, fds[0], WL_EVENT_READABLE,
		pipe_readable, ui);
	job->timer = wl_event_loop_add_timer(loop, pipe_timeout, ui);
	wl_event_source_timer_update(job->timer, PIPE_TIMEOUT);
	ui->pipe = job;
	return true;
}

static void pipe_start(struct menu_ui *ui, int index, int row,
		bool keyboard) {
	const struct row *r = &ui->levels[index].rows[row];
	pipe_run(ui, index, row, keyboard, r->command, r->label);
}

/* Open the submenu of line row in level index. */
static void open_submenu(struct menu_ui *ui, int index, int row,
		bool keyboard) {
	if (ui->pipe && ui->pipe->level == index && ui->pipe->row == row) {
		return; /* already on its way */
	}
	close_from(ui, index + 1);
	const struct row *r = &ui->levels[index].rows[row];
	if (r->kind != MENU_PIPE && (r->kind != MENU_SUBMENU || !r->submenu)) {
		return;
	}
	if (ui->depth >= MENU_DEPTH) {
		wlr_log(WLR_ERROR, "menus nested more than %d deep; \"%s\" not "
			"opened", MENU_DEPTH, r->label);
		return;
	}
	if (r->kind == MENU_PIPE) {
		if (r->command) {
			pipe_start(ui, index, row, keyboard);
			select_row(ui, index, row);
		}
		return;
	}
	struct level *l = &ui->levels[ui->depth];
	if (!fill_level(ui, l, r->submenu)) {
		wlr_log(WLR_ERROR, "no menu called \"%s\"", r->submenu);
		level_finish(l);
		return;
	}
	show_level(ui, index, row, keyboard);
}

/* Do what line row of level index does. */
/* Whether Ctrl is held: a line chosen with it leaves the menu open. */
static bool ctrl_held(struct visiwm_server *server) {
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	return kb && (wlr_keyboard_get_modifiers(kb) & WLR_MODIFIER_CTRL);
}

/* Run row's line in level index: open its submenu, or run its actions and
 * close the menu, unless keep. */
static void activate(struct menu_ui *ui, int index, int row, bool keep) {
	struct level *l = &ui->levels[index];
	if (row < 0 || (size_t)row >= l->nrows) {
		return;
	}
	const struct row *r = &l->rows[row];
	if (r->kind != MENU_ENTRY) {
		if (r->kind != MENU_SEPARATOR) {
			open_submenu(ui, index, row, true);
		}
		return;
	}
	struct visiwm_server *server = ui->server;
	unsigned id = r->view_id ? r->view_id : ui->view_id;
	struct view *view = !id && ui->pinned ? focused_view(server) :
		view_by_id(server, id);
	struct action_list actions;
	action_list_copy(&actions, &r->actions);
	bool gone = r->view_id && !view; /* its window closed meanwhile */
	if (!keep) {
		menu_close(server);
	}
	/* Kept open, the actions may still close it (ShowMenu, Reload): ui is
	 * not touched after this. */
	if (!gone) {
		run_actions(server, &actions, view, -1);
	}
	action_list_finish(&actions);
}

static int submenu_timeout(void *data) {
	struct menu_ui *ui = data;
	int index = ui->pending_level, row = ui->pending_row;
	if (index >= ui->depth || ui->levels[index].selected != row) {
		return 0;
	}
	if (ui->depth > index + 1 && ui->levels[index + 1].parent_row == row) {
		return 0;
	}
	close_from(ui, index + 1);
	open_submenu(ui, index, row, false);
	return 0;
}

bool menu_show(struct visiwm_server *server, const char *name,
		struct view *view) {
	if (session_locked(server)) {
		return false;
	}
	menu_close(server);
	dialog_close(server);
	overview_close(server);
	menu_pinned_motion(server, NULL);
	if (pending_top) {
		destroy_ui(pending_top);
	}
	struct menu_ui *ui = create_ui(server, view ? view->id : 0);
	struct level *l = &ui->levels[0];
	if (!fill_level(ui, l, name)) {
		wlr_log(WLR_ERROR, "ShowMenu: no menu called \"%s\"", name);
		level_finish(l);
		free(ui);
		return false;
	}
	ui->open_x = server->cursor->x;
	ui->open_y = server->cursor->y;
	open_ui(ui);
	return true;
}

bool menu_show_pipe(struct visiwm_server *server, const char *command) {
	if (session_locked(server)) {
		return false;
	}
	menu_close(server);
	dialog_close(server);
	overview_close(server);
	menu_pinned_motion(server, NULL);
	if (pending_top) {
		destroy_ui(pending_top);
	}
	struct menu_ui *ui = create_ui(server, 0);
	ui->open_x = server->cursor->x;
	ui->open_y = server->cursor->y;
	if (!pipe_run(ui, -1, 0, false, command, "ShowPipeMenu")) {
		free(ui);
		return false;
	}
	pending_top = ui;
	return true;
}

/* Show ui, its first level filled, where it was asked for. */
static void open_ui(struct menu_ui *ui) {
	struct visiwm_server *server = ui->server;
	struct level *l = &ui->levels[0];
	menu_close(server);
	double cx = ui->open_x, cy = ui->open_y;
	struct wlr_output *output =
		wlr_output_layout_output_at(server->output_layout, cx, cy);
	ui->area = output ? output_usable(server, output) :
		active_output_box(server);
	ui->from_press = server->press.active;
	if (server->press.active && !server->press.swallowed) {
		/* The app saw the button go down; it mustn't be left held. */
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		wlr_seat_pointer_notify_button(server->seat,
			now.tv_sec * 1000 + now.tv_nsec / 1000000, server->press.button,
			WL_POINTER_BUTTON_STATE_RELEASED);
		server->press.swallowed = true;
	}
	if (!ui->from_press) {
		l->selected = first_selectable(l, 0, 1);
	}
	ui->timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(server->wl_display), submenu_timeout, ui);
	level_create_nodes(l, server->overlay_tree);
	ui->depth = 1;
	server->menu = ui;
	place_level(ui, 0, (int)cx, (int)cy);
	draw_level(ui, l);
	wlr_seat_pointer_clear_focus(server->seat);
}

void menu_view_gone(struct view *view) {
	struct visiwm_server *server = view->server;
	struct menu_ui *ui = server->menu, *tmp;
	if (ui && ui->view_id == view->id) {
		menu_close(server);
	}
	wl_list_for_each_safe(ui, tmp, &server->pinned_menus, link) {
		if (ui->view_id == view->id) {
			destroy_ui(ui);
			pointer_refresh_later(server);
		}
	}
}

void menu_finish_all(struct visiwm_server *server) {
	if (pending_top) {
		destroy_ui(pending_top);
	}
	if (server->menu) {
		destroy_ui(server->menu);
	}
	struct menu_ui *ui, *tmp;
	wl_list_for_each_safe(ui, tmp, &server->pinned_menus, link) {
		destroy_ui(ui);
	}
	menu_set_finish(&server->menus);
}

/* Whether the pointer is on the title of l; and on its close mark, which
 * only a pinned menu's own title has. */
static bool on_title(const struct menu_ui *ui, const struct level *l) {
	double x = ui->server->cursor->x - l->box.x;
	double y = ui->server->cursor->y - l->box.y;
	int top = ui->server->theme->menu.padding.top;
	return l->title && x >= 0 && x < l->box.width && y >= top &&
		y < top + l->title_h;
}

static bool on_close(const struct menu_ui *ui, const struct level *l) {
	return ui->pinned && l == &ui->levels[0] && on_title(ui, l) &&
		ui->server->cursor->x - l->box.x >=
			l->close_x - ui->server->theme->menu.title_padding.right / 2;
}

/* ---- Pinning ---------------------------------------------------------- */

/* The monitor at x, y becomes the menu's. */
static void set_area(struct menu_ui *ui, double x, double y) {
	struct visiwm_server *server = ui->server;
	struct wlr_output *output =
		wlr_output_layout_output_at(server->output_layout, x, y);
	struct wlr_box area = output ? output_usable(server, output) :
		active_output_box(server);
	if (area.width > 0 && area.height > 0) {
		ui->area = area;
	}
}

/* Pin the menu at level index where it is, closing those after it. A
 * submenu is torn off, and the menus before it close, or stay if pinned
 * themselves. Returns the pinned menu, which is now the open one. */
static struct menu_ui *pin(struct menu_ui *ui, int index) {
	struct visiwm_server *server = ui->server;
	close_from(ui, index + 1);
	pipe_cancel(ui, true);
	if (index > 0) {
		struct menu_ui *own = create_ui(server, ui->view_id);
		own->area = ui->area;
		own->levels[0] = ui->levels[index];
		own->levels[0].parent_row = -1;
		own->depth = 1;
		own->timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(server->wl_display), submenu_timeout,
			own);
		ui->levels[index] = (struct level){0};
		ui->depth = index;
		menu_close(server);
		server->menu = ui = own;
	}
	if (!ui->pinned) {
		ui->pinned = true;
		/* A window's own menu goes with it; any other now acts on the
		 * window that has the focus. */
		const char *name = ui->levels[0].name;
		if (!name || (strcasecmp(name, "Window") != 0 &&
				strcmp(name, "@SendTo") != 0)) {
			ui->view_id = 0;
		}
		wl_list_insert(server->pinned_menus.prev, &ui->link);
		struct level *l = &ui->levels[0];
		wlr_scene_node_reparent(&l->tree->node, server->pinned_tree);
		l->buffer->point_accepts_input = NULL; /* so it covers windows */
	}
	redraw(ui, 0);
	return ui;
}

/* A pinned menu with nothing going on gives the keyboard back. */
static void settle(struct visiwm_server *server) {
	struct menu_ui *ui = server->menu;
	if (ui && ui->pinned && ui->depth == 1 && !ui->pipe && ui->drag < 0) {
		menu_close(server);
	}
}

/* Insert pins the menu at level index, or closes the one of that name
 * already pinned. */
static void pin_key(struct menu_ui *ui, int index) {
	struct visiwm_server *server = ui->server;
	const char *name = ui->levels[index].name;
	struct menu_ui *other;
	wl_list_for_each(other, &server->pinned_menus, link) {
		if (name && other->levels[0].name &&
				(!other->view_id || other->view_id == ui->view_id) &&
				strcasecmp(name, other->levels[0].name) == 0) {
			menu_close(server); /* other may be ui itself */
			break;
		}
	}
	if (&other->link == &server->pinned_menus) {
		pin(ui, index);
		settle(server);
	} else {
		destroy_ui(other);
	}
}

static void press_title(struct menu_ui *ui, int index, uint32_t button) {
	struct visiwm_server *server = ui->server;
	struct level *l = &ui->levels[index];
	if (button == BTN_RIGHT || (button == BTN_LEFT && on_close(ui, l))) {
		if (index > 0) {
			close_from(ui, index);
			settle(server);
		} else {
			destroy_ui(ui);
			pointer_refresh_later(server);
		}
		if (!server->menu) {
			server->menu_swallow_button = button;
		}
	} else if (button == BTN_LEFT) {
		ui->drag = index;
		ui->dragged = false;
		ui->drag_x = server->cursor->x;
		ui->drag_y = server->cursor->y;
		ui->drag_box_x = l->box.x;
		ui->drag_box_y = l->box.y;
	}
}

/* Dropped after a drag. A plain click does nothing: a menu opens with its
 * title under the pointer, where a double click would pin it by accident. */
static void release_title(struct menu_ui *ui) {
	ui->drag = -1;
	if (!ui->dragged) {
		return;
	}
	struct level *l = &ui->levels[0];
	set_area(ui, ui->server->cursor->x, ui->server->cursor->y);
	place_level(ui, 0, l->box.x, l->box.y);
	draw_level(ui, l);
}

/* ---- Keyboard --------------------------------------------------------- */

static void select_row(struct menu_ui *ui, int index, int row) {
	struct level *l = &ui->levels[index];
	if (l->selected != row) {
		l->selected = row;
		redraw(ui, index);
	}
}

/* The next line whose key letter is c, after the selected one. */
static int find_mnemonic(const struct level *l, gunichar c, int *count) {
	int found = -1;
	*count = 0;
	for (size_t n = 0; n < l->nrows; n++) {
		size_t i = (l->selected + 1 + n) % l->nrows;
		const struct row *r = &l->rows[i];
		if (!selectable(r) || r->mnemonic < 0) {
			continue;
		}
		gunichar m = g_utf8_get_char(r->label + r->mnemonic);
		if (g_unichar_tolower(m) == g_unichar_tolower(c)) {
			if (found < 0) {
				found = (int)i;
			}
			(*count)++;
		}
	}
	return found;
}

bool menu_key(struct visiwm_server *server, xkb_keysym_t sym,
		bool ctrl) {
	struct menu_ui *ui = server->menu;
	if (!ui) {
		return false;
	}
	int index = ui->depth - 1;
	struct level *l = &ui->levels[index];
	if (ui->timer) {
		wl_event_source_timer_update(ui->timer, 0);
	}
	switch (sym) {
	case XKB_KEY_Insert:
	case XKB_KEY_KP_Insert:
		pin_key(ui, index);
		return true;
	case XKB_KEY_Escape:
		if (ui->depth > 1) {
			close_from(ui, index);
			settle(server);
		} else {
			menu_close(server);
		}
		return true;
	case XKB_KEY_Left:
	case XKB_KEY_KP_Left:
		if (ui->depth > 1) {
			close_from(ui, index);
			settle(server);
		}
		return true;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
		select_row(ui, index, first_selectable(l,
			l->selected < 0 ? (int)l->nrows - 1 : l->selected - 1, -1));
		return true;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
		select_row(ui, index, first_selectable(l, l->selected + 1, 1));
		return true;
	case XKB_KEY_Home:
	case XKB_KEY_KP_Home:
		select_row(ui, index, first_selectable(l, 0, 1));
		return true;
	case XKB_KEY_End:
	case XKB_KEY_KP_End:
		select_row(ui, index, first_selectable(l, (int)l->nrows - 1, -1));
		return true;
	case XKB_KEY_Right:
	case XKB_KEY_KP_Right:
		if (l->selected >= 0 && l->rows[l->selected].kind != MENU_ENTRY) {
			open_submenu(ui, index, l->selected, true);
		}
		return true;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
	case XKB_KEY_space:
		activate(ui, index, l->selected, ctrl);
		return true;
	}
	gunichar c = xkb_keysym_to_utf32(sym);
	if (c > ' ') {
		int count, row = find_mnemonic(l, c, &count);
		/* With no line keyed to it, a digit picks the line it counts
		 * to, separators left out. */
		if (row < 0 && c >= '1' && c <= '9') {
			int want = (int)(c - '0');
			for (size_t i = 0; i < l->nrows && row < 0; i++) {
				if (selectable(&l->rows[i]) && --want == 0) {
					row = (int)i;
				}
			}
			count = 1;
		}
		if (row >= 0) {
			select_row(ui, index, row);
			if (count == 1) {
				activate(ui, index, row, ctrl);
			}
		}
	}
	return true;
}

/* ---- Pointer ---------------------------------------------------------- */

/* The menu under the pointer, deepest first, and the line in it, or -1. */
static int level_at(struct menu_ui *ui, double x, double y, int *row) {
	*row = -1;
	for (int i = ui->depth - 1; i >= 0; i--) {
		const struct level *l = &ui->levels[i];
		if (!wlr_box_contains_point(&l->box, x, y)) {
			continue;
		}
		double ry = y - l->box.y;
		for (size_t k = 0; k < l->nrows; k++) {
			const struct row *r = &l->rows[k];
			if (r->y >= 0 && ry >= r->y && ry < r->y + r->h) {
				*row = selectable(r) ? (int)k : -1;
				break;
			}
		}
		return i;
	}
	return -1;
}

static void hover_title(struct menu_ui *ui, int index, bool hover) {
	struct level *l = &ui->levels[index];
	if (l->title_hover != hover) {
		l->title_hover = hover;
		redraw(ui, index);
	}
}

/* The title held by the left button is dragged: pin its menu, and move it
 * with the pointer. */
static void drag_title(struct menu_ui *ui) {
	struct visiwm_server *server = ui->server;
	double dx = server->cursor->x - ui->drag_x;
	double dy = server->cursor->y - ui->drag_y;
	double t = server->settings.drag_threshold;
	if (!ui->dragged) {
		if (dx * dx + dy * dy < t * t) {
			return;
		}
		double from_x = ui->drag_x, from_y = ui->drag_y;
		int box_x = ui->drag_box_x, box_y = ui->drag_box_y;
		ui = pin(ui, ui->drag);
		ui->drag = 0;
		ui->dragged = true;
		ui->drag_x = from_x;
		ui->drag_y = from_y;
		ui->drag_box_x = box_x;
		ui->drag_box_y = box_y;
	}
	struct level *l = &ui->levels[0];
	l->box.x = ui->drag_box_x + (int)lround(dx);
	l->box.y = ui->drag_box_y + (int)lround(dy);
	wlr_scene_node_set_position(&l->tree->node, l->box.x, l->box.y);
}

void menu_motion(struct visiwm_server *server) {
	struct menu_ui *ui = server->menu;
	if (ui->drag >= 0) {
		drag_title(ui);
		return;
	}
	int row, index = level_at(ui, server->cursor->x, server->cursor->y, &row);
	for (int i = 0; i < ui->depth; i++) {
		hover_title(ui, i, i == index && on_title(ui, &ui->levels[i]));
	}
	if (index < 0) {
		return;
	}
	/* Each menu before it keeps the line that opened the next. */
	for (int i = 0; i < index; i++) {
		select_row(ui, i, ui->levels[i + 1].parent_row);
	}
	if (row < 0 || ui->levels[index].selected == row) {
		if (row >= 0 && ui->depth > index + 1 &&
				ui->levels[index + 1].parent_row == row) {
			wl_event_source_timer_update(ui->timer, 0);
		}
		return;
	}
	select_row(ui, index, row);
	bool sub = ui->levels[index].rows[row].kind != MENU_ENTRY;
	if (sub || ui->depth > index + 1) {
		ui->pending_level = index;
		ui->pending_row = row;
		wl_event_source_timer_update(ui->timer, SUBMENU_DELAY);
	}
}

bool menu_button(struct visiwm_server *server,
		struct wlr_pointer_button_event *event) {
	struct menu_ui *ui = server->menu;
	if (!ui) {
		if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
				event->button == server->menu_swallow_button) {
			server->menu_swallow_button = 0;
			return true;
		}
		return false;
	}
	int row, index = level_at(ui, server->cursor->x, server->cursor->y, &row);
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		ui->from_press = false;
		if (index < 0) {
			/* A click outside closes it, and goes no further, unless
			 * another menu is pinned there. */
			menu_close(server);
			if (!menu_pinned_press(server, event)) {
				server->menu_swallow_button = event->button;
			}
		} else if (on_title(ui, &ui->levels[index])) {
			press_title(ui, index, event->button);
		}
		return true;
	}
	if (ui->drag >= 0) {
		if (event->button == BTN_LEFT) {
			release_title(ui);
			settle(server);
		}
		return true;
	}
	if (ui->from_press) {
		/* Let go where it was pressed: the menu stays open. Dragged onto a
		 * line: that line. */
		ui->from_press = false;
		double dx = server->cursor->x - ui->open_x;
		double dy = server->cursor->y - ui->open_y;
		double t = server->settings.drag_threshold;
		if (dx * dx + dy * dy < t * t) {
			return true;
		}
	}
	if (index >= 0 && row >= 0) {
		activate(ui, index, row, ctrl_held(ui->server));
	}
	settle(server);
	return true;
}

/* The pinned menu drawn by node, or NULL. */
static struct menu_ui *pinned_of(struct visiwm_server *server,
		const struct wlr_scene_node *node) {
	struct menu_ui *ui;
	wl_list_for_each(ui, &server->pinned_menus, link) {
		if (node && node->parent == ui->levels[0].tree) {
			return ui;
		}
	}
	return NULL;
}

/* The pinned menu under the pointer, unless something covers it. */
static struct menu_ui *pinned_under(struct visiwm_server *server) {
	if (wl_list_empty(&server->pinned_menus)) {
		return NULL;
	}
	struct wlr_scene_node *node = NULL;
	struct wlr_surface *surface;
	double sx, sy;
	view_at(server, server->cursor->x, server->cursor->y, &node, &surface,
		&sx, &sy);
	return pinned_of(server, node);
}

void menu_pinned_motion(struct visiwm_server *server,
		struct wlr_scene_node *node) {
	struct menu_ui *ui, *under = pinned_of(server, node);
	wl_list_for_each(ui, &server->pinned_menus, link) {
		if (ui == server->menu) {
			continue;
		}
		int row = -1;
		if (ui == under) {
			level_at(ui, server->cursor->x, server->cursor->y, &row);
		}
		select_row(ui, 0, row);
		hover_title(ui, 0, ui == under && on_title(ui, &ui->levels[0]));
	}
}

bool menu_pinned_press(struct visiwm_server *server,
		struct wlr_pointer_button_event *event) {
	struct menu_ui *ui = pinned_under(server);
	if (!ui || server->menu) {
		return false;
	}
	server->menu = ui;
	wlr_scene_node_raise_to_top(&ui->levels[0].tree->node);
	wlr_seat_pointer_clear_focus(server->seat);
	return menu_button(server, event);
}

bool menu_takes_scroll(struct visiwm_server *server) {
	return server->menu || pinned_under(server);
}

void menu_scroll(struct visiwm_server *server, int steps) {
	struct menu_ui *ui = server->menu ? server->menu : pinned_under(server);
	int row, index = level_at(ui, server->cursor->x, server->cursor->y, &row);
	if (index < 0) {
		return;
	}
	struct level *l = &ui->levels[index];
	long first = (long)l->first + steps;
	first = first < 0 ? 0 : first >= (long)l->nrows ? (long)l->nrows - 1 :
		first;
	if ((size_t)first == l->first) {
		return;
	}
	l->first = first;
	l->selected = -1;
	close_from(ui, index + 1);
	redraw(ui, index);
}

/* ---- Pinned menus' contents ------------------------------------------- */

static bool same_text(const char *a, const char *b) {
	return a == b || (a && b && strcmp(a, b) == 0);
}

static bool same_lines(const struct level *a, const struct level *b) {
	if (a->nrows != b->nrows || !same_text(a->title, b->title)) {
		return false;
	}
	for (size_t i = 0; i < a->nrows; i++) {
		const struct row *r = &a->rows[i], *s = &b->rows[i];
		if (r->kind != s->kind || r->view_id != s->view_id ||
				r->current != s->current || !same_text(r->label, s->label)) {
			return false;
		}
	}
	return true;
}

/* Bring a pinned menu that isn't open up to date: its lines, and with force
 * its look and place too. One that is no more is closed. */
static void refill(struct menu_ui *ui, bool force) {
	struct level *l = &ui->levels[0], fresh = {0};
	if (l->name) {
		if (!fill_level(ui, &fresh, l->name)) {
			level_finish(&fresh);
			destroy_ui(ui);
			return;
		}
		if (!force && same_lines(l, &fresh)) {
			level_finish(&fresh);
			return;
		}
		fresh.tree = l->tree;
		fresh.shadow = l->shadow;
		fresh.buffer = l->buffer;
		fresh.box = l->box;
		fresh.title_hover = l->title_hover;
		fresh.first = l->first < fresh.nrows ? l->first : 0;
		if (l->selected >= 0 && (size_t)l->selected < fresh.nrows &&
				selectable(&fresh.rows[l->selected])) {
			fresh.selected = l->selected;
		}
		l->tree = NULL;
		level_finish(l);
		*l = fresh;
	} else if (!force) {
		return;
	}
	ui->icons_waited = 0;
	if (force) {
		icons_finish(ui);
		set_area(ui, l->box.x + l->box.width / 2.0,
			l->box.y + l->box.height / 2.0);
		place_level(ui, 0, l->box.x, l->box.y);
		draw_level(ui, l);
	} else {
		redraw(ui, 0);
	}
}

/* Only the menus made from the windows; the others change with a reload. */
void menu_pinned_refresh(struct visiwm_server *server) {
	static const char *const live[] = {"Window", "Windows", "Iconified",
		"@SendTo"};
	struct menu_ui *ui, *tmp;
	wl_list_for_each_safe(ui, tmp, &server->pinned_menus, link) {
		const char *name = ui->levels[0].name;
		for (size_t i = 0; name && ui != server->menu &&
				i < sizeof(live) / sizeof(live[0]); i++) {
			if (strcasecmp(name, live[i]) == 0) {
				refill(ui, false);
				break;
			}
		}
	}
}

void menu_pinned_reload(struct visiwm_server *server) {
	if (server->menu && server->menu->pinned) {
		menu_close(server);
	}
	struct menu_ui *ui, *tmp;
	wl_list_for_each_safe(ui, tmp, &server->pinned_menus, link) {
		refill(ui, true);
	}
}

/* ---- visiwm-ctl ------------------------------------------------------ */

void menu_describe(struct visiwm_server *server, struct ctl_reply *reply) {
	/* Each pinned menu's number, name and box, then its lines. */
	int n = 0;
	struct menu_ui *ui;
	wl_list_for_each(ui, &server->pinned_menus, link) {
		const struct level *l = &ui->levels[0];
		n++;
		ctl_printf(reply, "pinned\t%d\tmenu\t%s\t%dx%d+%d+%d\n", n,
			l->name ? l->name : l->title ? l->title : "", l->box.width,
			l->box.height, l->box.x, l->box.y);
		for (size_t k = 0; k < l->nrows; k++) {
			ctl_printf(reply, "pinned\t%d\tline\t%s\t%s\n", n,
				l->rows[k].label, l->rows[k].current ? "current" : "-");
		}
	}
	ui = server->menu;
	if (!ui) {
		return;
	}
	static const char *const kinds[] = {
		[MENU_ENTRY] = "entry", [MENU_SEPARATOR] = "separator",
		[MENU_SUBMENU] = "submenu", [MENU_PIPE] = "pipe",
	};
	for (int i = 0; i < ui->depth; i++) {
		const struct level *l = &ui->levels[i];
		if (l->title) {
			ctl_printf(reply, "menu\t%d\ttitle\t%s\n", i + 1, l->title);
		}
		ctl_printf(reply, "menu\t%d\tbox\t%dx%d+%d+%d\n", i + 1,
			l->box.width, l->box.height, l->box.x, l->box.y);
		for (size_t k = 0; k < l->nrows; k++) {
			const struct row *r = &l->rows[k];
			/* Then whether its icon was drawn, if it has one. */
			const char *icon = "";
			for (int n = 0; r->icon && n < ui->nicons; n++) {
				if (strcmp(ui->icons[n].path, r->icon) == 0) {
					icon = ui->icons[n].surface ? "\ticon" : "\tno icon";
				}
			}
			ctl_printf(reply, "menu\t%d\t%s\t%s\t%s%s%s\n", i + 1,
				kinds[r->kind],
				(int)k == l->selected ? "*" : r->y < 0 ? "~" : "-",
				r->label, icon, r->current ? "\tcurrent" : "");
		}
	}
}

// SPDX-License-Identifier: GPL-2.0-or-later
/* trinitywm-bar: TrinityWM's systembar.
 *
 * A separate program, so a crash in it never takes the window manager down.
 * It's a layer-shell panel on each monitor holding, in the order bar.conf
 * gives, a start button, the workspaces, a button for each window and a
 * clock, all drawn from the theme's Bar blocks.
 *
 * Windows come from wlr-foreign-toplevel, as any taskbar's would. The
 * workspaces, the theme's name and the start button's action go through
 * TrinityWM's control socket, whose "watch" request tells the bar when to
 * look again. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <cairo.h>
#include <pango/pangocairo.h>
#include <wayland-client.h>
#include <wayland-cursor.h>

#include "conf.h"
#include "draw.h"
#include "start_menu.h"
#include "theme.h"
#include "wlr-foreign-toplevel-client-protocol.h"
#include "wlr-layer-shell-client-protocol.h"

#define MAX_WORKSPACES 64
#define MAX_HITS 256

enum item_kind { ITEM_START, ITEM_WORKSPACES, ITEM_TASKS, ITEM_CLOCK };

struct task {
	struct wl_list link;  /* app.tasks, oldest first */
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char *title, *app_id;
	bool activated, minimized, has_parent;
};

struct hit {
	int x0, x1;
	enum item_kind kind;
	int workspace;        /* ITEM_WORKSPACES: from 0 */
	struct task *task;    /* ITEM_TASKS */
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
};

struct output {
	struct wl_list link;  /* app.outputs */
	struct wl_output *wl;
	uint32_t global;
	char *name;
	int scale;
	bool done;
	struct bar *bar;
};

struct workspace {
	char name[128];
	bool shown;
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
	char monitors[1024];
	char clock[128];
	char start_action[1024];
	enum item_kind items[8];
	int nitems;

	struct start_menu menu;

	struct workspace workspaces[MAX_WORKSPACES];
	int nworkspaces;

	int watch_fd, clock_fd;
	bool redraw, reload, running;
} app;

/* ---- The control socket ------------------------------------------------- */

static bool socket_path(char *path, size_t size) {
	const char *env = getenv("TRINITYWM_SOCK");
	if (env && env[0]) {
		snprintf(path, size, "%s", env);
		return true;
	}
	const char *dir = getenv("XDG_RUNTIME_DIR");
	const char *display = getenv("WAYLAND_DISPLAY");
	if (!dir || !dir[0] || !display || !display[0] || strchr(display, '/')) {
		return false;
	}
	snprintf(path, size, "%s/trinitywm.%s.sock", dir, display);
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
			fprintf(stderr, "trinitywm-bar: %s: %s", request, buf);
		}
		free(buf);
		return NULL;
	}
	return buf;
}

static void run_action(const char *action) {
	char request[1100];
	snprintf(request, sizeof(request), "action %s", action);
	free(ctl(request));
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
		snprintf(w->name, sizeof(w->name), "%s", name + 1);
	}
	free(reply);
	app.redraw = true;
}

/* ---- Settings and theme ------------------------------------------------- */

static void warn(void *data, const char *name, int line, const char *msg) {
	fprintf(stderr, "trinitywm-bar: %s:%d: %s\n", name, line, msg);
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
	fprintf(stderr, "trinitywm-bar: expected yes or no, got \"%s\"\n", v);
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
	}
	m->nbuttons = 0;
	size_t from = 0;
	for (size_t i = system; i < conf->len; i++) {
		if (strcasecmp(conf->entries[i].section, "StartMenu") == 0 &&
				strcasecmp(conf->entries[i].key, "Button") == 0) {
			from = system;
		}
	}
	bool open = false;  /* the last Button has no Actions yet */
	for (size_t i = from; i < conf->len; i++) {
		const struct conf_entry *e = &conf->entries[i];
		if (strcasecmp(e->section, "StartMenu") != 0) {
			continue;
		}
		if (strcasecmp(e->key, "Button") == 0) {
			if (!e->value[0]) {
				open = false;  /* none at all */
			} else if (m->nbuttons == START_MAX_BUTTONS ||
					strlen(e->value) > 64) {
				warn(NULL, e->file, e->line, "StartMenu Button: at most 12, "
					"each of at most 64 bytes; skipped");
				open = false;
			} else {
				m->buttons[m->nbuttons].label = strdup(e->value);
				m->buttons[m->nbuttons++].actions = strdup("");
				open = true;
			}
		} else if (strcasecmp(e->key, "Actions") == 0 && open) {
			free(m->buttons[m->nbuttons - 1].actions);
			m->buttons[m->nbuttons - 1].actions = strdup(e->value);
			open = false;
		}
	}
}

static bool load_settings(void) {
	struct conf conf;
	conf_init(&conf);
	const char *system[] = {TRINITYWM_SOURCE_BAR, TRINITYWM_INSTALLED_BAR};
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
		snprintf(user, sizeof(user), "%s/trinitywm/bar.conf", xdg);
	} else {
		snprintf(user, sizeof(user), "%s/.config/trinitywm/bar.conf",
			home ? home : "");
	}
	size_t system_entries = conf.len;
	if (access(user, R_OK) == 0) {
		conf_add_file(&conf, user, warn, NULL);
	}
	load_buttons(&conf, system_entries);
	bool enabled = yes(conf_get(&conf, "Bar", "Enabled"), true);
	const char *pos = conf_get(&conf, "Bar", "Position");
	app.top = pos && strcasecmp(pos, "Top") == 0;
	if (pos && !app.top && strcasecmp(pos, "Bottom") != 0) {
		fprintf(stderr, "trinitywm-bar: Position: Top or Bottom, not "
			"\"%s\"\n", pos);
	}
	app.reserve = yes(conf_get(&conf, "Bar", "Reserve"), true);
	copy(app.monitors, sizeof(app.monitors),
		conf_get(&conf, "Bar", "Monitors"), "All");
	copy(app.clock, sizeof(app.clock), conf_get(&conf, "Bar", "Clock"),
		"%H:%M");
	copy(app.start_action, sizeof(app.start_action),
		conf_get(&conf, "Bar", "StartAction"), "ShowMenu Root");
	char items[256];
	copy(items, sizeof(items), conf_get(&conf, "Bar", "Items"),
		"Start Workspaces Tasks Clock");
	app.nitems = 0;
	char *save;
	for (char *w = strtok_r(items, " \t,", &save); w && app.nitems < 8;
			w = strtok_r(NULL, " \t,", &save)) {
		static const char *const names[] = {"Start", "Workspaces", "Tasks",
			"Clock"};
		size_t k = 0;
		while (k < 4 && strcasecmp(w, names[k]) != 0) {
			k++;
		}
		if (k == 4) {
			fprintf(stderr, "trinitywm-bar: Items: unknown \"%s\"; use "
				"Start, Workspaces, Tasks or Clock\n", w);
		} else {
			app.items[app.nitems++] = (enum item_kind)k;
		}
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
		snprintf(user, sizeof(user), "%s/trinitywm/themes", xdg);
	} else {
		snprintf(user, sizeof(user), "%s/.config/trinitywm/themes",
			home ? home : "");
	}
	const char *dirs[] = {user, TRINITYWM_SOURCE_THEMES,
		TRINITYWM_INSTALLED_THEMES, NULL};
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
		return app.workspaces[h->workspace].shown ?
			&t->bar.workspace_current : hover ? &t->bar.workspace_hover :
			&t->bar.workspace;
	case ITEM_TASKS:
		return h->task->activated ? &t->bar.task_focused :
			hover ? &t->bar.task_hover : h->task->minimized ?
			&t->bar.task_iconified : &t->bar.task;
	case ITEM_CLOCK:
		return &t->bar.clock;
	}
	return &t->bar.task;
}

static void add_hit(struct bar *bar, int x0, int x1, enum item_kind kind,
		int workspace, struct task *task) {
	if (bar->nhits < MAX_HITS) {
		bar->hits[bar->nhits++] = (struct hit){x0, x1, kind, workspace, task};
	}
}

/* Work out where everything goes: bar->hits, left to right. */
static void layout(struct bar *bar, cairo_t *cr) {
	const struct theme *t = app.theme;
	int x0 = t->bar.padding.left, x1 = bar->width - t->bar.padding.right;
	int gap = t->bar.spacing;
	char clock[256];
	clock_text(clock, sizeof(clock));
	/* The widths of everything but the windows. */
	int fixed = 0, ntasks = 0, nparts = 0;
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
	int ws_w[MAX_WORKSPACES];
	for (int i = 0; i < app.nworkspaces; i++) {
		ws_w[i] = text_width(cr, t->bar.font, app.workspaces[i].name) +
			t->bar.workspace.padding.left + t->bar.workspace.padding.right;
	}
	for (int i = 0; i < app.nitems; i++) {
		switch (app.items[i]) {
		case ITEM_START:
			fixed += start_w;
			nparts++;
			break;
		case ITEM_CLOCK:
			fixed += clock_w;
			nparts++;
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
		}
	}
	int room = x1 - x0 - fixed - gap * max(nparts - 1, 0);
	int task_w = ntasks ? room / ntasks : 0;
	if (task_w > t->bar.task_width) {
		task_w = t->bar.task_width;
	}
	/* What the windows leave over goes after them, so what follows the
	 * Tasks item sits at the right. */
	int spare = tasks ? room - task_w * ntasks : 0;
	bar->nhits = 0;
	int x = x0;
	for (int i = 0; i < app.nitems; i++) {
		switch (app.items[i]) {
		case ITEM_START:
			add_hit(bar, x, x + start_w, ITEM_START, 0, NULL);
			x += start_w + gap;
			break;
		case ITEM_CLOCK:
			add_hit(bar, x, x + clock_w, ITEM_CLOCK, 0, NULL);
			x += clock_w + gap;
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
			x += max(spare, 0);
			break;
		}
	}
}

static void draw_item(cairo_t *cr, const struct theme_bar_item *look,
		const char *font, const char *text, bool centre, double x, double y,
		double w, double h) {
	draw_look(cr, app.theme, &look->look, x, y, w, h);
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

static void buffer_release(void *data, struct wl_buffer *buffer) {
	wl_buffer_destroy(buffer);
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_release,
};

static void paint(struct bar *bar, cairo_surface_t *s, int scale);

static void draw_bar(struct bar *bar) {
	if (!bar->configured || bar->width <= 0 || bar->height <= 0) {
		return;
	}
	int scale = bar->output->scale;
	int pw = bar->width * scale, ph = bar->height * scale;
	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, pw);
	size_t size = (size_t)stride * ph;
	int fd = memfd_create("trinitywm-bar", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) != 0) {
		perror("trinitywm-bar: memfd");
		if (fd >= 0) {
			close(fd);
		}
		return;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(app.shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, pw, ph,
		stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(buffer, &buffer_listener, NULL);

	cairo_surface_t *s = cairo_image_surface_create_for_data(data,
		CAIRO_FORMAT_ARGB32, pw, ph, stride);
	paint(bar, s, scale);
	cairo_surface_destroy(s);
	munmap(data, size);

	wl_surface_set_buffer_scale(bar->surface, scale);
	wl_surface_attach(bar->surface, buffer, 0, 0);
	wl_surface_damage_buffer(bar->surface, 0, 0, pw, ph);
	wl_surface_commit(bar->surface);
}

/* Draw bar into s, scale pixels to a logical pixel. */
static void paint(struct bar *bar, cairo_surface_t *s, int scale) {
	const struct theme *t = app.theme;
	cairo_t *cr = cairo_create(s);
	cairo_scale(cr, scale, scale);
	draw_look(cr, t, &t->bar.look, 0, 0, bar->width, bar->height);
	layout(bar, cr);
	double y = t->bar.padding.top;
	double h = bar->height - t->bar.padding.top - t->bar.padding.bottom;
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
			text = hit->task->title && hit->task->title[0] ?
				hit->task->title : hit->task->app_id;
			centre = false;
			break;
		case ITEM_CLOCK:
			text = clock;
			font = t->bar.clock_font;
			break;
		}
		draw_item(cr, look, font, text, centre, hit->x0, y,
			hit->x1 - hit->x0, h);
	}
	cairo_destroy(cr);
	cairo_surface_flush(s);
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
		bar->surface, o->wl, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "trinitywm-bar");
	zwlr_layer_surface_v1_add_listener(bar->layer, &layer_listener, bar);
	zwlr_layer_surface_v1_set_size(bar->layer, 0, bar->height);
	zwlr_layer_surface_v1_set_anchor(bar->layer,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
		(app.top ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP :
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM));
	int zone = app.theme->bar.reserve >= 0 ? app.theme->bar.reserve :
		bar->height;
	zwlr_layer_surface_v1_set_exclusive_zone(bar->layer,
		app.reserve ? zone : 0);
	wl_surface_commit(bar->surface);
	o->bar = bar;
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
}

static void output_mode(void *data, struct wl_output *wl, uint32_t flags,
		int32_t w, int32_t h, int32_t refresh) {
}

static void output_done(void *data, struct wl_output *wl) {
	struct output *o = data;
	o->done = true;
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
	set_string(&((struct task *)data)->app_id, app_id);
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
	if (app.pointer_bar) {
		set_cursor(serial, app.pointer_bar->output->scale);
		set_hover(app.pointer_bar, hit_at(app.pointer_bar, app.pointer_x));
	}
}

static void pointer_leave(void *data, struct wl_pointer *p, uint32_t serial,
		struct wl_surface *surface) {
	set_hover(app.pointer_bar, -1);
	app.pointer_bar = NULL;
}

static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time,
		wl_fixed_t x, wl_fixed_t y) {
	app.pointer_x = wl_fixed_to_double(x);
	if (app.pointer_bar) {
		set_hover(app.pointer_bar, hit_at(app.pointer_bar, app.pointer_x));
	}
}

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial,
		uint32_t time, uint32_t button, uint32_t state) {
	struct bar *bar = app.pointer_bar;
	if (!bar || state != WL_POINTER_BUTTON_STATE_PRESSED) {
		return;
	}
	int i = hit_at(bar, app.pointer_x);
	if (i < 0) {
		return;
	}
	const struct hit *h = &bar->hits[i];
	char action[64];
	switch (h->kind) {
	case ITEM_START:
		if (button == BTN_LEFT) {
			run_action(app.start_action);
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
	case ITEM_CLOCK:
		break;
	}
}

static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time,
		uint32_t axis, wl_fixed_t value) {
	struct bar *bar = app.pointer_bar;
	int i = bar ? hit_at(bar, app.pointer_x) : -1;
	if (i >= 0 && bar->hits[i].kind == ITEM_WORKSPACES &&
			axis == WL_POINTER_AXIS_VERTICAL_SCROLL && value != 0) {
		run_action(value > 0 ? "GoToDesktop next" : "GoToDesktop previous");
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
		every_second = every_second || strstr(app.clock, seconds[i]);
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

/* Lines from the watch connection. Returns false once TrinityWM has gone. */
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
	cairo_status_t status = cairo_surface_write_to_png(s, file);
	cairo_surface_destroy(s);
	theme_destroy(app.theme);
	start_menu_finish(&app.menu);
	if (status != CAIRO_STATUS_SUCCESS) {
		fprintf(stderr, "trinitywm-bar: %s: %s\n", file,
			cairo_status_to_string(status));
		return 1;
	}
	return 0;
}

/* --preview: the bar with made-up windows, or with --preview-start the start
 * menu with the apps there are, as a PNG, for theme makers. */
static int preview(const char *file, const char *theme_name, bool start) {
	char user[4096];
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	snprintf(user, sizeof(user), xdg && xdg[0] ? "%s/trinitywm/themes" :
		"%s/.config/trinitywm/themes", xdg && xdg[0] ? xdg : home ? home : "");
	const char *dirs[] = {user, TRINITYWM_SOURCE_THEMES,
		TRINITYWM_INSTALLED_THEMES, NULL};
	app.theme = theme_name ? theme_load(theme_name, dirs, warn, NULL) :
		theme_builtin();
	if (start) {
		struct start_menu *m = &app.menu;
		int w = app.theme->start_menu.width, h = app.theme->start_menu.height;
		apps_load(&m->apps);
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
	wl_list_init(&app.tasks);
	static const char *const names[] = {"1", "2", "3", "4"};
	app.nworkspaces = 4;
	for (int i = 0; i < 4; i++) {
		snprintf(app.workspaces[i].name, sizeof(app.workspaces[i].name),
			"%s", names[i]);
		app.workspaces[i].shown = i == 0;
	}
	static const char *const titles[] = {"Terminal", "Files - Home",
		"Notes.txt - Editor"};
	struct task tasks[3] = {0};
	for (int i = 0; i < 3; i++) {
		tasks[i].title = (char *)titles[i];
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

int main(int argc, char *argv[]) {
	bool start = argc > 1 && strcmp(argv[1], "--preview-start") == 0;
	if (argc >= 3 && argc <= 4 &&
			(start || strcmp(argv[1], "--preview") == 0)) {
		load_settings();  /* the Items and Clock; Enabled doesn't matter */
		return preview(argv[2], argc == 4 ? argv[3] : NULL, start);
	}
	if (argc > 1) {
		fprintf(stderr, "Usage: %s [--preview|--preview-start FILE.png [THEME]]\n"
			"Settings: ~/.config/trinitywm/bar.conf; the look: the theme's "
			"Bar and StartMenu blocks.\n", argv[0]);
		return argc == 2 && (strcmp(argv[1], "-h") == 0 ||
			strcmp(argv[1], "--help") == 0) ? 0 : 2;
	}
	if (!load_settings()) {
		return 0;  /* Enabled = "no" */
	}
	wl_list_init(&app.outputs);
	wl_list_init(&app.tasks);
	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "trinitywm-bar: can't connect to the Wayland "
			"display\n");
		return 1;
	}
	if (!watch()) {
		fprintf(stderr, "trinitywm-bar: can't reach TrinityWM's control "
			"socket; is this TrinityWM?\n");
		return 1;
	}
	load_theme();
	read_workspaces();
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, NULL);
	wl_display_roundtrip(app.display);
	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "trinitywm-bar: the compositor lacks layer-shell\n");
		return 1;
	}
	app.clock_fd = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
	arm_clock();
	struct sigaction sa = {.sa_handler = handle_signal};
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	app.running = true;
	while (app.running) {
		if (app.reload) {
			app.reload = false;
			if (!load_settings()) {
				break;
			}
			load_theme();
			read_workspaces();
			arm_clock();
			rebuild();
		}
		if (app.redraw) {
			redraw_all();
		}
		while (wl_display_prepare_read(app.display) != 0) {
			wl_display_dispatch_pending(app.display);
		}
		if (wl_display_flush(app.display) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(app.display);
			break;
		}
		struct pollfd fds[] = {
			{wl_display_get_fd(app.display), POLLIN, 0},
			{app.watch_fd, POLLIN, 0},
			{app.clock_fd, POLLIN, 0},
		};
		if (poll(fds, 3, -1) < 0) {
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
			break;  /* TrinityWM has gone */
		}
		if (fds[2].revents & POLLIN) {
			/* A tick, or the time was set (ECANCELED): either way, show
			 * the time now and wait for the next one. */
			uint64_t ticks;
			ssize_t r = read(app.clock_fd, &ticks, sizeof(ticks));
			(void)r;
			arm_clock();
			app.redraw = true;
		}
	}

	struct output *o, *otmp;
	wl_list_for_each_safe(o, otmp, &app.outputs, link) {
		output_destroy(o);
	}
	struct task *task, *ttmp;
	wl_list_for_each_safe(task, ttmp, &app.tasks, link) {
		zwlr_foreign_toplevel_handle_v1_destroy(task->handle);
		free(task->title);
		free(task->app_id);
		free(task);
	}
	theme_destroy(app.theme);
	if (app.cursor_theme) {
		wl_cursor_theme_destroy(app.cursor_theme);
	}
	wl_display_disconnect(app.display);
	return 0;
}

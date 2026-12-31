// SPDX-License-Identifier: GPL-2.0-or-later
/* The search and command dialogs, drawn with the theme's Dialog look.
 *
 * ShowSearchDialog lists the windows whose title or app_id holds what is
 * typed, capitals ignored; Enter, or a click on a row, focuses and raises
 * the one picked, on whatever workspace it is.
 *
 * ShowCmdDialog runs what is typed: as an action list if it starts with an
 * action's name, else as a command through /bin/sh. Up and Down walk the
 * history, kept in $XDG_STATE_HOME/visiwm/command-history. Tab completes
 * the word before the cursor: the first word from the action names and the
 * programs in $PATH, later ones from file names. With more than one match,
 * Tab again goes through them.
 *
 * ShowWallpaperBrowser looks for a picture anywhere on the disk, and shows it
 * as a monitor's wallpaper: browser.c draws all but the first two lines, and
 * has the keys that don't type.
 *
 * While a dialog is open it has the keyboard; the window that had it keeps
 * it, but gets no keys. A click outside closes the dialog. */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>
#include "server.h"
#include "blur.h"
#include "browser.h"
#include "cairo_buffer.h"
#include "draw.h"

#define DIALOG_MAX_TEXT 1024
#define DIALOG_ROWS 10          /* rows shown at once; the rest scroll */
#define MAX_CANDIDATES 1000
#define MAX_LABEL 256
#define HISTORY_MAX 100
#define HISTORY_FILE_MAX (256 * 1024)

struct dialog {
	struct visiwm_server *server;
	enum dialog_kind kind;
	char text[DIALOG_MAX_TEXT + 1]; /* valid UTF-8, no control characters */
	size_t len, cursor;             /* in bytes; cursor on a character */
	char **rows;
	unsigned *ids;                  /* search: each row's window */
	size_t nrows, cap;
	int selected;                   /* or -1 */
	size_t first;                   /* the first row shown */
	bool message;                   /* the one row says why, not a choice */
	bool completing;                /* rows are Tab's matches */
	size_t word_start;              /* where the word Tab completes starts */
	int history_pos;                /* -1: the line being typed */
	char *draft;                    /* that line, while in the history */
	struct wlr_box area, box;
	int title_h, input_h, row_h;
	struct browser *browser;        /* DIALOG_WALLPAPER's */
	/* DIALOG_DROPDOWN's: the app's name ("" until a new one has its
	 * command), whether it is new, whether a key is awaited rather than a
	 * command, the new one's command, and a key pressed once that does
	 * something else already. */
	char drop[DROPDOWN_NAME_MAX];
	bool drop_new, drop_key;
	char *drop_command, *drop_taken;
	struct wlr_scene_buffer *buffer;
};

static bool never_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	return false;
}

static void redraw(struct dialog *d);
static void drop_start(struct dialog *d, const char *what);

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

/* ---- Rows ------------------------------------------------------------- */

static void clear_rows(struct dialog *d) {
	for (size_t i = 0; i < d->nrows; i++) {
		free(d->rows[i]);
	}
	d->nrows = 0;
	d->selected = -1;
	d->first = 0;
	d->message = false;
	d->completing = false;
}

/* Text fit to draw: valid UTF-8, no control characters, at most
 * MAX_LABEL bytes. */
static char *clean(const char *text) {
	char *s = g_utf8_make_valid(text ? text : "", -1);
	for (char *c = s; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			*c = ' ';
		}
	}
	if (strlen(s) > MAX_LABEL) {
		*g_utf8_find_prev_char(s, s + MAX_LABEL + 1) = '\0';
	}
	char *out = strdup(s);
	g_free(s);
	return out;
}

static bool add_row(struct dialog *d, const char *label, unsigned id) {
	if (d->nrows >= MAX_CANDIDATES) {
		return false;
	}
	if (d->nrows == d->cap) {
		d->cap = d->cap ? d->cap * 2 : 16;
		d->rows = realloc(d->rows, d->cap * sizeof(*d->rows));
		d->ids = realloc(d->ids, d->cap * sizeof(*d->ids));
	}
	d->rows[d->nrows] = clean(label);
	d->ids[d->nrows] = id;
	d->nrows++;
	return true;
}

static void set_message(struct dialog *d, const char *text) {
	clear_rows(d);
	add_row(d, text, 0);
	d->message = true;
}

/* Whether haystack holds needle, already casefolded. */
static bool holds(const char *haystack, const char *needle) {
	if (!haystack) {
		return false;
	}
	char *h = g_utf8_casefold(haystack, -1);
	bool found = strstr(h, needle) != NULL;
	g_free(h);
	return found;
}

/* The search dialog's rows: the windows that match what is typed. */
static void find_windows(struct dialog *d) {
	clear_rows(d);
	char *needle = g_utf8_casefold(d->text, d->len);
	struct view *view;
	wl_list_for_each(view, &d->server->views, link) {
		if (view->dropdown) {
			continue;
		}
		const char *title = view->impl->get_title(view);
		const char *app_id = view->impl->get_app_id(view);
		if (needle[0] && !holds(title, needle) && !holds(app_id, needle)) {
			continue;
		}
		const char *label = title && title[0] ? title :
			app_id && app_id[0] ? app_id : "(untitled)";
		char text[MAX_LABEL + 3];
		snprintf(text, sizeof(text), view->frame->iconified ? "[%s]" : "%s",
			label);
		if (!add_row(d, text, view->id)) {
			break;
		}
	}
	g_free(needle);
	if (d->nrows == 0) {
		set_message(d, d->len ? "No window matches" : "No windows");
	} else {
		d->selected = 0;
	}
}

/* ---- History ---------------------------------------------------------- */

/* $XDG_STATE_HOME/visiwm/command-history, or under ~/.local/state.
 * False if neither is set. mkdirs: make the folders on the way. */
static bool history_path(char *out, size_t size, bool mkdirs) {
	const char *state = getenv("XDG_STATE_HOME");
	const char *home = getenv("HOME");
	char dir[4096];
	int n;
	if (state && state[0] == '/') {
		n = snprintf(dir, sizeof(dir), "%s/visiwm", state);
	} else if (home && home[0] == '/') {
		n = snprintf(dir, sizeof(dir), "%s/.local/state/visiwm", home);
	} else {
		return false;
	}
	if (n < 0 || (size_t)n >= sizeof(dir)) {
		return false;
	}
	if (mkdirs) {
		/* Each folder after the first /, as mkdir -p would. */
		for (char *p = strchr(dir + 1, '/'); ; p = strchr(p + 1, '/')) {
			if (p) {
				*p = '\0';
			}
			if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
				return false;
			}
			if (!p) {
				break;
			}
			*p = '/';
		}
	}
	n = snprintf(out, size, "%s/command-history", dir);
	return n > 0 && (size_t)n < size;
}

/* A line fit for the history: what could have been typed. */
static bool history_line_ok(const char *line, size_t len) {
	if (len == 0 || len > DIALOG_MAX_TEXT || !g_utf8_validate(line, len,
			NULL)) {
		return false;
	}
	for (size_t i = 0; i < len; i++) {
		if ((unsigned char)line[i] < 0x20 || line[i] == 0x7f) {
			return false;
		}
	}
	return true;
}

/* Read the history file once: newest line first, at most HISTORY_MAX. A
 * line that couldn't have been typed is skipped. */
static void history_load(struct visiwm_server *server) {
	if (server->cmd_history_loaded) {
		return;
	}
	server->cmd_history_loaded = true;
	server->cmd_history = calloc(HISTORY_MAX, sizeof(char *));
	char path[4200];
	if (!history_path(path, sizeof(path), false)) {
		return;
	}
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0) {
		return;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
			st.st_size > HISTORY_FILE_MAX) {
		wlr_log(WLR_ERROR, "%s: not a file of at most %d bytes; not read",
			path, HISTORY_FILE_MAX);
		close(fd);
		return;
	}
	char *buf = malloc(st.st_size + 1);
	size_t len = 0;
	while (len < (size_t)st.st_size) {
		ssize_t n = read(fd, buf + len, st.st_size - len);
		if (n <= 0) {
			break;
		}
		len += n;
	}
	close(fd);
	buf[len] = '\0';
	/* The file is oldest first: read it from the end. */
	size_t n = 0;
	char *end = buf + len;
	while (end > buf && n < HISTORY_MAX) {
		if (end[-1] == '\n') {
			end--;
		}
		char *start = end;
		while (start > buf && start[-1] != '\n') {
			start--;
		}
		if (history_line_ok(start, end - start)) {
			server->cmd_history[n++] = strndup(start, end - start);
		}
		end = start;
	}
	free(buf);
	server->ncmd_history = n;
}

static void history_save(struct visiwm_server *server) {
	char path[4200], tmp[4300];
	if (!history_path(path, sizeof(path), true)) {
		return;
	}
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW,
		0600);
	if (fd < 0) {
		wlr_log_errno(WLR_ERROR, "%s", tmp);
		return;
	}
	bool ok = true;
	for (size_t i = server->ncmd_history; i-- > 0 && ok; ) {
		const char *line = server->cmd_history[i];
		ok = write(fd, line, strlen(line)) == (ssize_t)strlen(line) &&
			write(fd, "\n", 1) == 1;
	}
	if (close(fd) != 0 || !ok || rename(tmp, path) != 0) {
		wlr_log_errno(WLR_ERROR, "%s", path);
		unlink(tmp);
	}
}

/* Put line first, taking it out of where it was. */
static void history_add(struct visiwm_server *server, const char *line) {
	char *keep = NULL;
	for (size_t i = 0; i < server->ncmd_history; i++) {
		if (strcmp(server->cmd_history[i], line) == 0) {
			keep = server->cmd_history[i];
			memmove(&server->cmd_history[i], &server->cmd_history[i + 1],
				(server->ncmd_history - i - 1) * sizeof(char *));
			server->ncmd_history--;
			break;
		}
	}
	if (!keep) {
		keep = strdup(line);
	}
	if (server->ncmd_history == HISTORY_MAX) {
		free(server->cmd_history[--server->ncmd_history]);
	}
	memmove(&server->cmd_history[1], &server->cmd_history[0],
		server->ncmd_history * sizeof(char *));
	server->cmd_history[0] = keep;
	server->ncmd_history++;
	history_save(server);
}

/* ---- Drawing ---------------------------------------------------------- */

static int text_height(cairo_t *cr, const char *font) {
	PangoLayout *layout = draw_layout(cr, font, "Ag", -1);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	g_object_unref(layout);
	return logical.height;
}

static void draw_text(cairo_t *cr, const char *font, const char *text,
		int max, const struct theme_colour *colour, double x, double y) {
	PangoLayout *layout = draw_layout(cr, font, text, max > 0 ? max : 1);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	draw_colour(cr, colour);
	cairo_move_to(cr, x - logical.x, y - logical.y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

static const char *title_of(const struct dialog *d) {
	if (d->kind == DIALOG_DROPDOWN) {
		return d->drop_key ? "Press the keys to use" : d->drop_new ?
			"Drop-down app: what should it run?" : "What should it run?";
	}
	return d->browser ? browser_title(d->browser) :
		d->kind == DIALOG_CONFIRM ? "Can you read this?" :
		d->kind == DIALOG_SEARCH ? "Find a window" :
		"Run an action or a command";
}

static size_t rows_shown(const struct dialog *d) {
	return d->nrows < DIALOG_ROWS ? d->nrows : DIALOG_ROWS;
}

/* The box, which the browser has its own of. */
static const struct theme_box *padding_of(const struct dialog *d) {
	const struct theme *t = d->server->theme;
	return d->browser ? &t->browser.padding : &t->dialog.padding;
}

static int spacing_of(const struct dialog *d) {
	const struct theme *t = d->server->theme;
	return d->browser ? t->browser.spacing : t->dialog.spacing;
}

/* The browser fills the size the theme gives it, as far as there's room, in
 * the middle of the screen. */
static void measure_browser(struct dialog *d) {
	const struct theme *t = d->server->theme;
	int w = t->browser.width, h = t->browser.height;
	w = w > d->area.width - 20 ? d->area.width - 20 : w;
	h = h > d->area.height - 20 ? d->area.height - 20 : h;
	d->box.width = w < 100 ? 100 : w;
	d->box.height = h < 100 ? 100 : h;
	d->box.x = d->area.x + (d->area.width - d->box.width) / 2;
	d->box.y = d->area.y + (d->area.height - d->box.height) / 2;
}

static void measure(struct dialog *d) {
	const struct theme *t = d->server->theme;
	cairo_surface_t *scratch =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(scratch);
	d->title_h = text_height(cr, t->dialog.title_font) +
		t->dialog.title_padding.top + t->dialog.title_padding.bottom;
	/* A question has nothing to type. */
	d->input_h = d->kind == DIALOG_CONFIRM || d->drop_key ? 0 :
		text_height(cr, t->dialog.font) +
		t->dialog.input_padding.top + t->dialog.input_padding.bottom;
	d->row_h = text_height(cr, t->dialog.font) +
		t->dialog.item_padding.top + t->dialog.item_padding.bottom;
	cairo_destroy(cr);
	cairo_surface_destroy(scratch);
	if (d->browser) {
		measure_browser(d);
		return;
	}
	const struct theme_box *pad = &t->dialog.padding;
	int w = t->dialog.width;
	if (w > d->area.width - 20) {
		w = d->area.width - 20;
	}
	d->box.width = w > 100 ? w : 100;
	d->box.height = pad->top + d->title_h + pad->bottom +
		(d->input_h ? t->dialog.spacing + d->input_h : 0);
	if (d->nrows) {
		d->box.height += t->dialog.spacing + (int)rows_shown(d) * d->row_h;
	}
	d->box.x = d->area.x + (d->area.width - d->box.width) / 2;
	d->box.y = d->area.y + d->area.height / 5;
	if (d->box.y + d->box.height > d->area.y + d->area.height) {
		d->box.y = d->area.y + d->area.height - d->box.height;
	}
	if (d->box.y < d->area.y) {
		d->box.y = d->area.y;
	}
	/* The selected row among those shown. */
	if (d->selected >= 0 && (size_t)d->selected < d->first) {
		d->first = d->selected;
	} else if (d->selected >= 0 &&
			(size_t)d->selected >= d->first + DIALOG_ROWS) {
		d->first = d->selected - DIALOG_ROWS + 1;
	}
	if (d->first + rows_shown(d) > d->nrows) {
		d->first = d->nrows - rows_shown(d);
	}
}

static int rows_top(const struct dialog *d) {
	const struct theme *t = d->server->theme;
	return t->dialog.padding.top + d->title_h + t->dialog.spacing +
		(d->input_h ? d->input_h + t->dialog.spacing : 0);
}

/* The line typed, scrolled so the cursor shows. */
static void draw_input(struct dialog *d, cairo_t *cr, int left, int y,
		int inner_w) {
	const struct theme *t = d->server->theme;
	const struct theme_box *ipad = &t->dialog.input_padding;
	draw_look(cr, t, &t->dialog.input.look, left, y, inner_w,
		d->input_h);
	int room = inner_w - ipad->left - ipad->right;
	if (d->browser && !d->len) {
		struct theme_colour faint = t->dialog.input.text;
		faint.a /= 2;
		draw_text(cr, t->dialog.font, "Type part of a name, or a path such "
			"as ~/Pictures", room - 4, &faint, left + ipad->left + 4,
			y + ipad->top);
	}
	PangoLayout *layout = draw_layout(cr, t->dialog.font, d->text, -1);
	PangoRectangle logical, at;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	pango_layout_index_to_pos(layout, (int)d->cursor, &at);
	double cursor_x = at.x / (double)PANGO_SCALE;
	double shift = cursor_x + 2 > room ? cursor_x + 2 - room : 0;
	double tx = left + ipad->left, ty = y + ipad->top;
	int line_h = d->input_h - ipad->top - ipad->bottom;
	cairo_save(cr);
	cairo_rectangle(cr, tx, ty, room > 0 ? room : 0, line_h);
	cairo_clip(cr);
	draw_colour(cr, &t->dialog.input.text);
	cairo_move_to(cr, tx - shift - logical.x, ty - logical.y);
	pango_cairo_show_layout(cr, layout);
	draw_colour(cr, &t->dialog.cursor);
	cairo_rectangle(cr, tx - shift + cursor_x, ty, 1, line_h);
	cairo_fill(cr);
	cairo_restore(cr);
	g_object_unref(layout);
}

static void redraw(struct dialog *d) {
	const struct theme *t = d->server->theme;
	const struct theme_box *pad = padding_of(d);
	const int spacing = spacing_of(d);
	const struct theme_box *tpad = &t->dialog.title_padding;
	const struct theme_box *rpad = &t->dialog.item_padding;
	measure(d);
	double scale = frame_scale(d->server);
	int inner_w = d->box.width - pad->left - pad->right;
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		ceil(d->box.width * scale), ceil(d->box.height * scale));
	cairo_t *cr = cairo_create(surface);
	cairo_scale(cr, scale, scale);
	draw_look(cr, t, d->browser ? &t->browser.look : &t->dialog.look, 0, 0, d->box.width, d->box.height);
	int y = pad->top;
	draw_look(cr, t, &t->dialog.title.look, pad->left, y, inner_w,
		d->title_h);
	draw_text(cr, t->dialog.title_font, title_of(d),
		inner_w - tpad->left - tpad->right, &t->dialog.title.text,
		pad->left + tpad->left, y + tpad->top);
	y += d->title_h + spacing;

	if (d->input_h) {
		draw_input(d, cr, pad->left, y, inner_w);
		y += d->input_h + spacing;
	}
	if (d->browser) {
		browser_draw(d->browser, cr, (struct wlr_box){pad->left, y, inner_w,
			d->box.height - y - pad->bottom}, scale);
	}

	for (size_t i = d->first; i < d->first + rows_shown(d); i++) {
		const struct theme_item *item = (int)i == d->selected ?
			&t->dialog.selected : &t->dialog.item;
		draw_look(cr, t, &item->look, pad->left, y, inner_w, d->row_h);
		draw_text(cr, t->dialog.font, d->rows[i],
			inner_w - rpad->left - rpad->right, &item->text,
			pad->left + rpad->left, y + rpad->top);
		y += d->row_h;
	}
	cairo_destroy(cr);
	struct wlr_buffer *buffer = buffer_from_cairo(surface);
	cairo_surface_destroy(surface);
	node_show_buffer(d->buffer, buffer, NULL);
	wlr_scene_buffer_set_dest_size(d->buffer, d->box.width, d->box.height);
	wlr_buffer_drop(buffer);
	blur_glass_drawn(d->buffer, NULL);
	wlr_scene_node_set_position(&d->buffer->node, d->box.x, d->box.y);
}

/* ---- Opening and closing ---------------------------------------------- */

void dialog_close(struct visiwm_server *server) {
	struct dialog *d = server->dialog;
	if (!d) {
		return;
	}
	clear_rows(d);
	free(d->rows);
	free(d->ids);
	free(d->draft);
	free(d->drop_command);
	free(d->drop_taken);
	if (d->browser) {
		browser_destroy(d->browser);
		pointer_refresh_later(server);
	}
	wlr_scene_node_destroy(&d->buffer->node);
	free(d);
	server->dialog = NULL;
}

static bool has_monitor(struct visiwm_server *server, const char *name) {
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		if (strcmp(o->wlr_output->name, name) == 0) {
			return true;
		}
	}
	return false;
}

static void fill_confirm(struct dialog *d) {
	const struct monitor_trial *t = d->server->monitor_trial;
	int selected = d->nrows ? d->selected : 0;
	char text[80];
	clear_rows(d);
	snprintf(text, sizeof(text), "Go back (in %d s)", t->left);
	add_row(d, text, 0);
	add_row(d, strcmp(t->key, "Scale") == 0 ? "Keep this scale" :
		"Keep this resolution", 0);
	d->selected = selected;
}

void dialog_show(struct visiwm_server *server, enum dialog_kind kind,
		const char *monitor) {
	if (session_locked(server)) {
		return;
	}
	struct wlr_output *output = wlr_output_layout_output_at(
		server->output_layout, server->cursor->x, server->cursor->y);
	char name[128] = "";
	if (kind == DIALOG_WALLPAPER) {
		/* Copied: closing a menu frees the action it came from. */
		snprintf(name, sizeof(name), "%s", monitor ? monitor : output ?
			output->name : active_output_name(server));
		if (!has_monitor(server, name)) {
			wlr_log(WLR_ERROR, "ShowWallpaperBrowser: no monitor called "
				"\"%s\"", name);
			return;
		}
	}
	if (kind == DIALOG_DROPDOWN) {
		snprintf(name, sizeof(name), "%s", monitor ? monitor : "");
	}
	menu_close(server);
	dialog_close(server);
	overview_close(server);
	struct dialog *d = calloc(1, sizeof(*d));
	d->server = server;
	d->kind = kind;
	d->selected = -1;
	d->history_pos = -1;
	d->area = output ? output_usable(server, output) :
		active_output_box(server);
	if (kind == DIALOG_SEARCH) {
		find_windows(d);
	} else if (kind == DIALOG_CONFIRM) {
		fill_confirm(d);
	} else if (kind == DIALOG_WALLPAPER) {
		d->browser = browser_create(server, name);
	} else {
		history_load(server);
	}
	d->buffer = wlr_scene_buffer_create(server->overlay_tree, NULL);
	d->buffer->point_accepts_input = never_accepts_input;
	server->dialog = d;
	if (kind == DIALOG_DROPDOWN) {
		drop_start(d, name);
	}
	redraw(d);
}

void dialog_confirm_tick(struct visiwm_server *server) {
	struct dialog *d = server->dialog;
	if (!server->monitor_trial) {
		if (d && d->kind == DIALOG_CONFIRM) {
			dialog_close(server);
			pointer_refresh_later(server);
		}
	} else if (d && d->kind == DIALOG_CONFIRM) {
		fill_confirm(d);
		redraw(d);
	} else if (!d && !server->menu) {
		dialog_show(server, DIALOG_CONFIRM, NULL);
	}
}

void dialog_finish_all(struct visiwm_server *server) {
	dialog_close(server);
	for (size_t i = 0; i < server->ncmd_history; i++) {
		free(server->cmd_history[i]);
	}
	free(server->cmd_history);
	server->cmd_history = NULL;
	server->ncmd_history = 0;
}

/* ---- Running ---------------------------------------------------------- */

static void go_to_window(struct dialog *d) {
	struct visiwm_server *server = d->server;
	if (d->selected < 0 || d->message) {
		return;
	}
	struct view *view = view_by_id(server, d->ids[d->selected]);
	dialog_close(server);
	if (!view) {
		return;
	}
	struct action_list actions;
	char err[200];
	if (action_list_parse(&actions, "Focus; Raise", ACTION_IN_MENU, err,
			sizeof(err))) {
		run_actions(server, &actions, view, -1);
	}
	action_list_finish(&actions);
}

/* ---- Drop-down apps ---------------------------------------------------- */

static void drop_save(struct dialog *d, const char *key, const char *value,
		const char *also_key, const char *also_value) {
	struct pending_choice *c = calloc(1, sizeof(*c));
	char section[DROPDOWN_NAME_MAX + 20];
	snprintf(section, sizeof(section), "DropDowns.%s", d->drop);
	c->section = strdup(section);
	c->key = strdup(key);
	c->value = value ? strdup(value) : NULL;
	c->also_key = also_key ? strdup(also_key) : NULL;
	c->also_value = also_value ? strdup(also_value) : NULL;
	struct visiwm_server *server = d->server;
	dialog_close(server);
	choice_later(server, c);
}

/* What the key stage says: the key it has now, or why the last won't do. */
static void drop_ask_key(struct dialog *d, const char *why) {
	d->drop_key = true;
	clear_rows(d);
	if (why) {
		add_row(d, why, 0);
	} else {
		const struct dropdown_spec *s =
			dropdown_find(&d->server->settings.dropdowns, d->drop);
		char text[200];
		snprintf(text, sizeof(text), "Now: %.100s", s && s->key && s->key[0] ?
			s->key : "none");
		add_row(d, d->drop_new ? "Such as Super and a letter" : text, 0);
	}
	add_row(d, d->drop_new ? "Enter: no key for now" : "Backspace: no key",
		0);
	d->selected = -1;
	d->message = true;
	redraw(d);
}

/* A name for a new one, from its command: "/usr/bin/foot -e top" is foot,
 * then foot2. */
static void drop_name(struct dialog *d, const char *command) {
	size_t end = strcspn(command, " \t;&|<>"), at = end;
	while (at > 0 && command[at - 1] != '/') {
		at--;
	}
	char base[DROPDOWN_NAME_MAX - 4] = "";
	size_t n = 0;
	for (size_t i = at; i < end && n + 1 < sizeof(base); i++) {
		char c = command[i];
		if (isalnum((unsigned char)c) || c == '-' || c == '_') {
			base[n++] = c;
		}
	}
	base[n] = '\0';
	if (!n) {
		strcpy(base, "app");
	}
	snprintf(d->drop, sizeof(d->drop), "%s", base);
	for (int i = 2; i < 1000 && dropdown_find(
			&d->server->settings.dropdowns, d->drop); i++) {
		snprintf(d->drop, sizeof(d->drop), "%s%d", base, i);
	}
}

static void drop_command_typed(struct dialog *d, const char *text) {
	if (!d->drop_new) {
		/* Nothing: what the settings say again. */
		drop_save(d, "Command", text[0] ? text : NULL, NULL, NULL);
	} else if (!text[0]) {
		dialog_close(d->server);
	} else {
		drop_name(d, text);
		d->drop_command = strdup(text);
		drop_ask_key(d, NULL);
	}
}

/* The key stage: any key with a modifier, or one that types nothing. */
static void drop_key_pressed(struct dialog *d, xkb_keysym_t sym,
		uint32_t mods) {
	struct visiwm_server *server = d->server;
	mods &= SETTINGS_MOD_MASK;
	sym = xkb_keysym_to_lower(sym);
	bool enter = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
	if (!mods && sym == XKB_KEY_Escape) {
		dialog_close(server);
		return;
	}
	if (!mods && d->drop_new && enter) {
		drop_save(d, "Command", d->drop_command, NULL, NULL);
		return;
	}
	if (!mods && !d->drop_new && sym == XKB_KEY_BackSpace) {
		drop_save(d, "Key", "", NULL, NULL);
		return;
	}
	bool alone = (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F35) ||
		sym >= 0x10000000 || sym == XKB_KEY_Pause || sym == XKB_KEY_Print ||
		sym == XKB_KEY_Scroll_Lock || sym == XKB_KEY_Menu;
	char key[128], name[64], held[64];
	if (!(mods & ~(uint32_t)SETTINGS_MOD_SHIFT) && !alone) {
		drop_ask_key(d, "Hold Super, Alt or Ctrl with it");
		return;
	}
	if (xkb_keysym_get_name(sym, name, sizeof(name)) <= 0 ||
			xkb_keysym_from_name(name, XKB_KEYSYM_CASE_INSENSITIVE) ==
			XKB_KEY_NoSymbol) {
		drop_ask_key(d, "That key has no name; try another");
		return;
	}
	settings_mods_str(mods, held, sizeof(held));
	snprintf(key, sizeof(key), "%s%s%s", held, held[0] ? "+" : "", name);
	int k = settings_find_key(&server->settings, -1, mods, sym);
	if (k >= 0 && (!d->drop_taken || strcmp(d->drop_taken, key) != 0)) {
		char does[120], own[DROPDOWN_NAME_MAX + 20], why[400];
		action_list_str(&server->settings.keys[k].actions, does,
			sizeof(does));
		snprintf(own, sizeof(own), "ToggleDropDown %s", d->drop);
		if (strcasecmp(does, own) != 0) {
			free(d->drop_taken);
			d->drop_taken = strdup(key);
			snprintf(why, sizeof(why), "%s is taken: %s. Again to use it",
				key, server->settings.keys[k].chain ? "a chain" : does);
			drop_ask_key(d, why);
			return;
		}
	}
	if (d->drop_new) {
		drop_save(d, "Command", d->drop_command, "Key", key);
	} else {
		drop_save(d, "Key", key, NULL, NULL);
	}
}

bool dialog_wants_combo(struct visiwm_server *server) {
	return server->dialog && server->dialog->drop_key;
}

/* what: the app's name, a tab, and Command or Key; or NULL for a new one. */
static void drop_start(struct dialog *d, const char *what) {
	const char *tab = strchr(what, '\t');
	d->drop_new = !tab;
	if (!tab) {
		return;
	}
	snprintf(d->drop, sizeof(d->drop), "%.*s", (int)(tab - what), what);
	if (strcmp(tab + 1, "Key") == 0) {
		drop_ask_key(d, NULL);
		return;
	}
	const struct dropdown_spec *s =
		dropdown_find(&d->server->settings.dropdowns, d->drop);
	const char *command = s && s->command ? s->command :
		strcasecmp(d->drop, DROPDOWN_TERMINAL) == 0 ?
		d->server->settings.terminal : "";
	if (strlen(command) <= DIALOG_MAX_TEXT && g_utf8_validate(command, -1,
			NULL)) {
		strcpy(d->text, command);
		d->len = d->cursor = strlen(command);
	}
}

static void run_command(struct dialog *d) {
	struct visiwm_server *server = d->server;
	bool drop = d->kind == DIALOG_DROPDOWN;
	char text[DIALOG_MAX_TEXT + 1];
	const char *s = d->text;
	while (*s == ' ') {
		s++;
	}
	snprintf(text, sizeof(text), "%s", s);
	size_t len = strlen(text);
	while (len > 0 && text[len - 1] == ' ') {
		text[--len] = '\0';
	}
	if (drop) {
		drop_command_typed(d, text);
		return;
	}
	if (len == 0) {
		dialog_close(server);
		return;
	}
	struct action_list actions = {0};
	size_t word = strcspn(text, " \t;{");
	if (action_is_name(text, word)) {
		char err[200];
		if (!action_list_parse(&actions, text, ACTION_IN_KEY, err,
				sizeof(err))) {
			action_list_finish(&actions);
			set_message(d, err);
			redraw(d);
			return;
		}
	} else {
		/* A command: the whole line, ; and all, goes to the shell. */
		actions.v = calloc(1, sizeof(*actions.v));
		actions.v[0] = (struct action){ .type = ACTION_EXECUTE,
			.arg = strdup(text) };
		actions.len = 1;
	}
	history_add(server, text);
	dialog_close(server);
	run_actions(server, &actions, focused_view(server), -1);
	action_list_finish(&actions);
}

/* What the browser made of a key or a click. */
static void after_browser(struct dialog *d, enum browser_did did) {
	struct visiwm_server *server = d->server;
	if (did == BROWSER_OPENED) {
		d->text[0] = '\0';
		d->len = d->cursor = 0;
	} else if (did == BROWSER_CHOSE) {
		const char *monitor = browser_monitor(d->browser);
		const char *path = browser_chosen(d->browser);
		size_t n = strlen(monitor) + strlen(path) + 2;
		struct action a = { .type = ACTION_SETWALLPAPER, .arg = malloc(n) };
		snprintf(a.arg, n, "%s\t%s", monitor, path);
		struct action_list list = { .v = &a, .len = 1 };
		dialog_close(server);
		run_actions(server, &list, focused_view(server), -1);
		free(a.arg);
		return;
	}
	redraw(d);
}

void dialog_browser_changed(struct visiwm_server *server) {
	if (server->dialog && server->dialog->browser) {
		redraw(server->dialog);
	}
}

/* ---- Completion ------------------------------------------------------- */

static int compare(const void *a, const void *b) {
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static bool starts_with(const char *s, const char *prefix, bool any_case) {
	size_t n = strlen(prefix);
	return any_case ? strncasecmp(s, prefix, n) == 0 :
		strncmp(s, prefix, n) == 0;
}

static void add_candidate(struct dialog *d, const char *text) {
	if (g_utf8_validate(text, -1, NULL) && strlen(text) <= MAX_LABEL) {
		add_row(d, text, 0);
	}
}

/* Programs in $PATH whose name starts with prefix. */
static void find_programs(struct dialog *d, const char *prefix) {
	const char *path = getenv("PATH");
	char *copy = strdup(path ? path : "/usr/bin:/bin"), *save = NULL;
	for (char *dir = strtok_r(copy, ":", &save); dir;
			dir = strtok_r(NULL, ":", &save)) {
		DIR *dp = opendir(dir);
		if (!dp) {
			continue;
		}
		struct dirent *e;
		while ((e = readdir(dp)) && d->nrows < MAX_CANDIDATES) {
			struct stat st;
			if (e->d_name[0] == '.' || !starts_with(e->d_name, prefix,
					false) || fstatat(dirfd(dp), e->d_name, &st, 0) != 0 ||
					!S_ISREG(st.st_mode) ||
					faccessat(dirfd(dp), e->d_name, X_OK, 0) != 0) {
				continue;
			}
			add_candidate(d, e->d_name);
		}
		closedir(dp);
	}
	free(copy);
}

/* Files and folders that word could be the start of; a folder ends in /. */
static void find_files(struct dialog *d, const char *word) {
	const char *slash = strrchr(word, '/');
	size_t dir_len = slash ? (size_t)(slash - word) + 1 : 0;
	const char *base = word + dir_len;
	char dir[4096];
	const char *home = getenv("HOME");
	if (dir_len == 0) {
		snprintf(dir, sizeof(dir), ".");
	} else if (word[0] == '~' && word[1] == '/' && home) {
		snprintf(dir, sizeof(dir), "%s/%.*s", home, (int)(dir_len - 2),
			word + 2);
	} else {
		snprintf(dir, sizeof(dir), "%.*s", (int)dir_len, word);
	}
	DIR *dp = opendir(dir);
	if (!dp) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(dp)) && d->nrows < MAX_CANDIDATES) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
				(e->d_name[0] == '.' && base[0] != '.') ||
				!starts_with(e->d_name, base, false)) {
			continue;
		}
		struct stat st;
		bool folder = fstatat(dirfd(dp), e->d_name, &st, 0) == 0 &&
			S_ISDIR(st.st_mode);
		char text[MAX_LABEL * 2];
		int n = snprintf(text, sizeof(text), "%.*s%s%s", (int)dir_len, word,
			e->d_name, folder ? "/" : "");
		if (n > 0 && (size_t)n < sizeof(text)) {
			add_candidate(d, text);
		}
	}
	closedir(dp);
}

/* Put s where the word being completed is. False if it won't fit. */
static bool replace_word(struct dialog *d, const char *s) {
	size_t n = strlen(s), old = d->cursor - d->word_start;
	if (d->len - old + n > DIALOG_MAX_TEXT) {
		return false;
	}
	memmove(d->text + d->word_start + n, d->text + d->cursor,
		d->len - d->cursor + 1);
	memcpy(d->text + d->word_start, s, n);
	d->len = d->len - old + n;
	d->cursor = d->word_start + n;
	return true;
}

static void complete(struct dialog *d, bool back) {
	if (d->completing && d->nrows > 1) {
		int n = (int)d->nrows;
		d->selected = d->selected < 0 ? (back ? n - 1 : 0) :
			(d->selected + (back ? n - 1 : 1)) % n;
		replace_word(d, d->rows[d->selected]);
		return;
	}
	size_t start = d->cursor;
	while (start > 0 && d->text[start - 1] != ' ') {
		start--;
	}
	bool first_word = true;
	for (size_t i = 0; i < start; i++) {
		first_word = first_word && d->text[i] == ' ';
	}
	char *word = strndup(d->text + start, d->cursor - start);
	clear_rows(d);
	if (first_word) {
		const char *name;
		for (size_t i = 0; (name = action_name_at(i)); i++) {
			if (starts_with(name, word, true)) {
				add_candidate(d, name);
			}
		}
		find_programs(d, word);
	} else {
		find_files(d, word);
	}
	qsort(d->rows, d->nrows, sizeof(*d->rows), compare);
	size_t kept = 0;
	for (size_t i = 0; i < d->nrows; i++) {
		if (kept && strcmp(d->rows[kept - 1], d->rows[i]) == 0) {
			free(d->rows[i]);
		} else {
			d->rows[kept++] = d->rows[i];
		}
	}
	d->nrows = kept;
	d->word_start = start;
	if (d->nrows == 0) {
		set_message(d, "Nothing to complete");
	} else if (d->nrows == 1) {
		char text[MAX_LABEL + 2];
		size_t n = strlen(d->rows[0]);
		snprintf(text, sizeof(text), "%s%s", d->rows[0],
			n && d->rows[0][n - 1] == '/' ? "" : " ");
		replace_word(d, text);
		clear_rows(d);
	} else {
		/* As far as they all agree; a case-blind action name keeps what
		 * was typed. */
		size_t common = strlen(d->rows[0]);
		for (size_t i = 1; i < d->nrows; i++) {
			size_t k = 0;
			while (k < common && d->rows[i][k] == d->rows[0][k]) {
				k++;
			}
			common = k;
		}
		while (common > 0 && (d->rows[0][common] & 0xc0) == 0x80) {
			common--; /* not inside a character */
		}
		if (common > strlen(word)) {
			char *prefix = strndup(d->rows[0], common);
			replace_word(d, prefix);
			free(prefix);
		}
		d->completing = true;
	}
	free(word);
}

/* ---- Keyboard --------------------------------------------------------- */

/* What was typed changed: the rows follow it. */
static void edited(struct dialog *d) {
	d->history_pos = -1;
	if (d->kind == DIALOG_SEARCH) {
		find_windows(d);
	} else if (d->browser) {
		browser_typed(d->browser, d->text);
	} else {
		clear_rows(d);
	}
}

static void insert(struct dialog *d, const char *s) {
	size_t n = strlen(s);
	if (n == 0 || d->len + n > DIALOG_MAX_TEXT) {
		return;
	}
	memmove(d->text + d->cursor + n, d->text + d->cursor,
		d->len - d->cursor + 1);
	memcpy(d->text + d->cursor, s, n);
	d->len += n;
	d->cursor += n;
	edited(d);
}

/* Take out the bytes from a to b. */
static void cut(struct dialog *d, size_t a, size_t b) {
	if (a >= b) {
		return;
	}
	memmove(d->text + a, d->text + b, d->len - b + 1);
	d->len -= b - a;
	d->cursor = a;
	edited(d);
}

static size_t prev_char(const struct dialog *d, size_t i) {
	return i ? (size_t)(g_utf8_find_prev_char(d->text, d->text + i) -
		d->text) : 0;
}

static size_t next_char(const struct dialog *d, size_t i) {
	return i < d->len ? (size_t)(g_utf8_next_char(d->text + i) - d->text) :
		d->len;
}

static void set_text(struct dialog *d, const char *s) {
	snprintf(d->text, sizeof(d->text), "%s", s);
	d->len = d->cursor = strlen(d->text);
	clear_rows(d);
}

/* Up (older > 0) or Down through the history. */
static void walk_history(struct dialog *d, int older) {
	struct visiwm_server *server = d->server;
	int pos = d->history_pos + older;
	if (pos < -1 || pos >= (int)server->ncmd_history) {
		return;
	}
	if (d->history_pos == -1) {
		free(d->draft);
		d->draft = strdup(d->text);
	}
	set_text(d, pos < 0 ? d->draft : server->cmd_history[pos]);
	d->history_pos = pos;
}

static void move_selection(struct dialog *d, int step) {
	if (d->message || d->nrows == 0) {
		return;
	}
	int n = (int)d->nrows;
	d->selected = d->selected < 0 ? (step > 0 ? 0 : n - 1) :
		(d->selected + step + n) % n;
	if (d->completing) {
		replace_word(d, d->rows[d->selected]);
	}
}

bool dialog_key(struct visiwm_server *server, xkb_keysym_t sym,
		uint32_t mods) {
	struct dialog *d = server->dialog;
	if (!d) {
		return false;
	}
	if (d->kind == DIALOG_CONFIRM) {
		switch (sym) {
		case XKB_KEY_Escape:
			monitor_trial_end(server, false);
			break;
		case XKB_KEY_Return:
		case XKB_KEY_KP_Enter:
			monitor_trial_end(server, d->selected == 1);
			break;
		case XKB_KEY_Up:
		case XKB_KEY_KP_Up:
		case XKB_KEY_Down:
		case XKB_KEY_KP_Down:
		case XKB_KEY_Tab:
		case XKB_KEY_ISO_Left_Tab:
			d->selected = !d->selected;
			redraw(d);
			break;
		}
		return true;
	}
	if (d->drop_key) {
		drop_key_pressed(d, sym, mods);
		return true;
	}
	bool ctrl = mods & WLR_MODIFIER_CTRL;
	if (d->browser && sym != XKB_KEY_Escape) {
		enum browser_did did = browser_key(d->browser, sym, mods);
		if (did != BROWSER_IGNORED) {
			after_browser(d, did);
			return true;
		}
	}
	switch (sym) {
	case XKB_KEY_Escape:
		dialog_close(server);
		return true;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		if (d->kind == DIALOG_SEARCH) {
			go_to_window(d);
		} else {
			run_command(d);
		}
		return true;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
		if (d->kind == DIALOG_SEARCH || d->completing) {
			move_selection(d, -1);
		} else {
			walk_history(d, 1);
		}
		break;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
		if (d->kind == DIALOG_SEARCH || d->completing) {
			move_selection(d, 1);
		} else {
			walk_history(d, -1);
		}
		break;
	case XKB_KEY_Tab:
	case XKB_KEY_ISO_Left_Tab: {
		bool back = sym == XKB_KEY_ISO_Left_Tab ||
			(mods & WLR_MODIFIER_SHIFT);
		if (d->kind == DIALOG_SEARCH) {
			move_selection(d, back ? -1 : 1);
		} else {
			complete(d, back);
		}
		break;
	}
	case XKB_KEY_Left:
	case XKB_KEY_KP_Left:
		d->cursor = prev_char(d, d->cursor);
		break;
	case XKB_KEY_Right:
	case XKB_KEY_KP_Right:
		d->cursor = next_char(d, d->cursor);
		break;
	case XKB_KEY_Home:
	case XKB_KEY_KP_Home:
		d->cursor = 0;
		break;
	case XKB_KEY_End:
	case XKB_KEY_KP_End:
		d->cursor = d->len;
		break;
	case XKB_KEY_BackSpace:
		cut(d, prev_char(d, d->cursor), d->cursor);
		break;
	case XKB_KEY_Delete:
	case XKB_KEY_KP_Delete:
		cut(d, d->cursor, next_char(d, d->cursor));
		break;
	default:
		if (ctrl) {
			size_t a = d->cursor;
			switch (xkb_keysym_to_lower(sym)) {
			case XKB_KEY_a:
				d->cursor = 0;
				break;
			case XKB_KEY_e:
				d->cursor = d->len;
				break;
			case XKB_KEY_u:
				cut(d, 0, d->cursor);
				break;
			case XKB_KEY_w:
				while (a > 0 && d->text[a - 1] == ' ') {
					a--;
				}
				while (a > 0 && d->text[a - 1] != ' ') {
					a--;
				}
				cut(d, a, d->cursor);
				break;
			default:
				return true;
			}
			break;
		}
		if (mods & (WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO)) {
			return true;
		}
		char utf8[8];
		int n = xkb_keysym_to_utf8(sym, utf8, sizeof(utf8));
		if (n <= 1 || (unsigned char)utf8[0] < 0x20 || utf8[0] == 0x7f ||
				!g_utf8_validate(utf8, -1, NULL)) {
			return true; /* no text: a key VisiWM has no use for */
		}
		insert(d, utf8);
		break;
	}
	redraw(d);
	return true;
}

/* ---- Pointer ---------------------------------------------------------- */

/* The row under x, y, or -1. */
static int row_at(const struct dialog *d, double x, double y) {
	double top = d->box.y + rows_top(d);
	if (!wlr_box_contains_point(&d->box, x, y) || y < top) {
		return -1;
	}
	size_t i = d->first + (size_t)((y - top) / d->row_h);
	return i < d->first + rows_shown(d) ? (int)i : -1;
}

bool dialog_button(struct visiwm_server *server,
		struct wlr_pointer_button_event *event) {
	struct dialog *d = server->dialog;
	if (!d) {
		return false;
	}
	if (event->state != WL_POINTER_BUTTON_STATE_PRESSED) {
		if (d->browser) {
			browser_release(d->browser);
		}
		return true;
	}
	double x = server->cursor->x, y = server->cursor->y;
	server->menu_swallow_button = event->button;
	if (d->kind == DIALOG_CONFIRM) {
		/* Elsewhere is no answer: a stray click changes nothing. */
		int row = row_at(d, x, y);
		if (row >= 0 && event->button == BTN_LEFT) {
			monitor_trial_end(server, row == 1);
		}
		return true;
	}
	if (!wlr_box_contains_point(&d->box, x, y)) {
		dialog_close(server);
		return true;
	}
	if (d->browser) {
		if (event->button == BTN_LEFT) {
			after_browser(d, browser_press(d->browser, x - d->box.x,
				y - d->box.y));
		}
		return true;
	}
	int top = d->box.y + rows_top(d);
	if (d->nrows && !d->message && y >= top) {
		size_t i = d->first + (size_t)((y - top) / d->row_h);
		if (i < d->first + rows_shown(d)) {
			d->selected = (int)i;
			if (d->kind == DIALOG_SEARCH) {
				go_to_window(d);
				return true;
			}
			if (d->completing) {
				replace_word(d, d->rows[i]);
			}
			redraw(d);
		}
	}
	return true;
}

bool dialog_motion(struct visiwm_server *server) {
	struct dialog *d = server->dialog;
	if (d && d->kind == DIALOG_CONFIRM) {
		int row = row_at(d, server->cursor->x, server->cursor->y);
		if (row >= 0 && row != d->selected) {
			d->selected = row;
			redraw(d);
		}
		return true;
	}
	if (!d || !d->browser) {
		return false;
	}
	if (browser_motion(d->browser, server->cursor->x - d->box.x,
			server->cursor->y - d->box.y)) {
		redraw(d);
	}
	return true;
}

bool dialog_scroll(struct visiwm_server *server,
		struct wlr_pointer_axis_event *event) {
	struct dialog *d = server->dialog;
	if (!d || !d->browser) {
		return false;
	}
	if (event->orientation != WL_POINTER_AXIS_VERTICAL_SCROLL) {
		return true;
	}
	/* A wheel's click is 120; a touchpad only says how far. */
	int by = event->delta_discrete ? event->delta_discrete :
		(int)(event->delta * 3);
	if ((server->scroll_acc < 0) != (by < 0)) {
		server->scroll_acc = 0;
	}
	server->scroll_acc += by;
	int rows = server->scroll_acc / 120;
	server->scroll_acc -= rows * 120;
	if (rows) {
		browser_scroll(d->browser, rows);
		browser_motion(d->browser, server->cursor->x - d->box.x,
			server->cursor->y - d->box.y);
		redraw(d);
	}
	return true;
}

/* ---- visiwm-ctl ------------------------------------------------------ */

void dialog_describe(struct visiwm_server *server,
		struct ctl_reply *reply) {
	struct dialog *d = server->dialog;
	if (!d) {
		return;
	}
	ctl_printf(reply, "dialog\ttitle\t%s\n", title_of(d));
	if (d->kind != DIALOG_CONFIRM && !d->drop_key) {
		ctl_printf(reply, "dialog\tinput\t%s\t%ld\n", d->text,
			g_utf8_pointer_to_offset(d->text, d->text + d->cursor));
	}
	if (d->browser) {
		browser_describe(d->browser, reply, d->box.x, d->box.y);
	}
	for (size_t i = 0; i < d->nrows; i++) {
		const char *mark = d->message ? "!" : (int)i == d->selected ? "*" :
			i < d->first || i >= d->first + rows_shown(d) ? "~" : "-";
		ctl_printf(reply, "dialog\trow\t%s\t%s\n", mark, d->rows[i]);
	}
}

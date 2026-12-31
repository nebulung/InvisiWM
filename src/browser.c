// SPDX-License-Identifier: GPL-2.0-or-later
#define _DEFAULT_SOURCE /* d_type */
#include "browser.h"
#include <dirent.h>
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "decode.h"
#include "draw.h"
#include "listing.h"
#include "parts.h"
#include "server.h"

#define MAX_PLACES 16
#define THUMB_JOBS 3          /* pictures read at once */
#define THUMB_CPU_SECONDS 10
#define THUMB_TIMEOUT 15000   /* ms */
#define THUMBS_KEPT 300       /* those far from what is shown go first */

enum place { ON_NONE, ON_PLACE, ON_TILE, ON_SLIDESHOW, ON_THUMB,
	ON_TRACK };

struct hit {
	enum place part;
	int index;
};

/* One picture of the folder, small. */
struct thumb {
	enum { THUMB_NONE, THUMB_READING, THUMB_READY, THUMB_FAILED } state;
	cairo_surface_t *surface;
	char *err;
	unsigned near;           /* the last draw that had it near */
};

struct thumb_job {
	struct browser *b;
	struct decode_job *job;  /* NULL: free */
	size_t entry;
	struct wl_event_source *readable, *timer;
};

struct browser {
	struct visiwm_server *server;
	char *monitor;
	char *current;            /* the picture or folder in use, or NULL */
	char *chosen;
	char title[600];

	struct { char *label, *path; } places[MAX_PLACES];
	int nplaces;

	char *asked;              /* the path last asked for */
	char *pick;               /* the name to pick out once it's read */
	struct listing_job *job;  /* reading it; NULL: done */
	struct wl_event_source *job_source;
	struct listing *list;     /* what is shown; NULL until the first */
	struct thumb *thumbs;     /* one for each of its entries */
	struct thumb_job jobs[THUMB_JOBS];

	char *filter;             /* casefolded */
	bool typed_path;          /* it is the end of a path: a name's start */
	char *typed;              /* that path, whole, or NULL */
	size_t *shown;            /* the entries that match */
	size_t nshown;
	bool up;                  /* the first tile goes up a folder */

	int selected;             /* a tile, or -1 */
	bool on_places;           /* the keys move in the places instead */
	int place;
	struct hit hover;
	int first_row;
	bool dragging;
	double drag_y;            /* where on the thumb it is held */

	/* As last drawn. */
	struct wlr_box grid, track, slideshow;
	struct wlr_box place_box; /* the first */
	int places_fit;
	int tile_w, tile_h, picture_h, name_h, cols, rows;
	unsigned draws;
};

/* ---- The folder ------------------------------------------------------- */

static int ntiles(const struct browser *b) {
	return (int)b->nshown + b->up;
}

/* The entry tile i shows, or NULL: up a folder. */
static const struct listing_entry *tile_entry(const struct browser *b,
		int i) {
	return i < b->up ? NULL : &b->list->entries[b->shown[i - b->up]];
}

/* name in the folder shown, malloc'd. */
static char *path_of(const struct browser *b, const char *name) {
	const char *dir = b->list->dir;
	size_t n = strlen(dir) + strlen(name) + 2;
	char *path = malloc(n);
	snprintf(path, n, "%s/%s", dir[1] ? dir : "", name);
	return path;
}

static void end_thumb_job(struct thumb_job *j, struct thumb *t) {
	char err[256] = "";
	wl_event_source_remove(j->readable);
	wl_event_source_remove(j->timer);
	cairo_surface_t *s = decode_finish(j->job, err, sizeof(err));
	j->job = NULL;
	if (!t) {
		if (s) {
			cairo_surface_destroy(s);
		}
		return;
	}
	t->surface = s;
	t->state = s ? THUMB_READY : THUMB_FAILED;
	t->err = s ? NULL : strdup(err);
}

static void drop_list(struct browser *b) {
	for (int i = 0; i < THUMB_JOBS; i++) {
		if (b->jobs[i].job) {
			end_thumb_job(&b->jobs[i], NULL);
		}
	}
	for (size_t i = 0; b->list && i < b->list->len; i++) {
		if (b->thumbs[i].surface) {
			cairo_surface_destroy(b->thumbs[i].surface);
		}
		free(b->thumbs[i].err);
	}
	free(b->thumbs);
	b->thumbs = NULL;
	listing_free(b->list);
	b->list = NULL;
	free(b->shown);
	b->shown = NULL;
	b->nshown = 0;
}

static void show_selected(struct browser *b) {
	if (b->selected >= 0 && b->cols > 0) {
		int row = b->selected / b->cols;
		if (row < b->first_row) {
			b->first_row = row;
		} else if (row >= b->first_row + b->rows) {
			b->first_row = row - b->rows + 1;
		}
	}
}

/* Work out which entries match what is typed. pick: the name to pick out,
 * or NULL. */
static void find(struct browser *b, const char *pick) {
	free(b->shown);
	b->shown = NULL;
	b->nshown = 0;
	b->selected = -1;
	b->first_row = 0;
	b->hover = (struct hit){0};
	b->dragging = false;
	const struct listing *l = b->list;
	if (!l) {
		b->up = false;
		return;
	}
	b->up = !b->filter[0] && l->dir[1];
	b->shown = malloc((l->len + 1) * sizeof(*b->shown));
	int exact = -1;
	for (size_t i = 0; i < l->len; i++) {
		const char *name = l->entries[i].name;
		/* Hidden ones only when asked for, or the picture in use. */
		if (name[0] == '.' && b->filter[0] != '.' &&
				!(pick && strcmp(name, pick) == 0)) {
			continue;
		}
		if (b->filter[0]) {
			char *valid = g_utf8_make_valid(name, -1);
			char *folded = g_utf8_casefold(valid, -1);
			const char *at = strstr(folded, b->filter);
			bool match = b->typed_path ? at == folded : at != NULL;
			if (match && exact < 0 && strcmp(folded, b->filter) == 0) {
				exact = (int)b->nshown;
			}
			g_free(folded);
			g_free(valid);
			if (!match) {
				continue;
			}
		}
		if (pick && strcmp(name, pick) == 0) {
			b->selected = (int)b->nshown + b->up;
		}
		b->shown[b->nshown++] = i;
	}
	if (b->selected < 0 && b->filter[0] && b->nshown) {
		b->selected = exact < 0 ? 0 : exact;
	}
	show_selected(b);
}

static void set_filter(struct browser *b, const char *text) {
	free(b->filter);
	char *folded = g_utf8_casefold(text, -1);
	b->filter = strdup(folded);
	g_free(folded);
}

static int folder_read(int fd, uint32_t mask, void *data) {
	struct browser *b = data;
	wl_event_source_remove(b->job_source);
	struct listing *l = listing_finish(b->job);
	b->job = NULL;
	if (!l) {
		return 0;
	}
	drop_list(b);
	b->list = l;
	b->thumbs = calloc(l->len + 1, sizeof(*b->thumbs));
	find(b, l->pick ? l->pick : b->pick);
	free(b->pick);
	b->pick = NULL;
	dialog_browser_changed(b->server);
	return 0;
}

static void stop_reading(struct browser *b) {
	if (b->job) {
		wl_event_source_remove(b->job_source);
		listing_free(listing_finish(b->job));
		b->job = NULL;
	}
}

/* Start reading path; what is shown stays until it is there. */
static void ask(struct browser *b, const char *path, const char *pick,
		bool nearest) {
	char *asked = strdup(path), *name = pick ? strdup(pick) : NULL;
	stop_reading(b);
	free(b->asked);
	free(b->pick);
	b->asked = asked;
	b->pick = name;
	b->job = listing_start(asked, nearest);
	if (!b->job) {
		wlr_log(WLR_ERROR, "Can't start reading the folder \"%s\"", asked);
		return;
	}
	b->job_source = wl_event_loop_add_fd(
		wl_display_get_event_loop(b->server->wl_display),
		listing_fd(b->job), WL_EVENT_READABLE, folder_read, b);
}

static enum browser_did open_folder(struct browser *b, const char *path,
		const char *pick) {
	set_filter(b, "");
	b->typed_path = false;
	free(b->typed);
	b->typed = NULL;
	b->on_places = false;
	ask(b, path, pick, false);
	return BROWSER_OPENED;
}

static enum browser_did go_up(struct browser *b) {
	if (!b->list || !b->list->dir[1]) {
		return BROWSER_USED;
	}
	char *dir = strdup(b->list->dir);
	char *slash = strrchr(dir, '/');
	char *name = strdup(slash + 1);
	slash[slash == dir] = '\0';
	enum browser_did did = open_folder(b, dir, name);
	free(name);
	free(dir);
	return did;
}

static enum browser_did choose(struct browser *b, char *path) {
	free(b->chosen);
	b->chosen = path;
	return BROWSER_CHOSE;
}

static enum browser_did use_tile(struct browser *b, int i) {
	const struct listing_entry *e = tile_entry(b, i);
	if (!e) {
		return go_up(b);
	}
	if (!e->folder && b->thumbs[e - b->list->entries].state ==
			THUMB_FAILED) {
		b->selected = i; /* the line below says why not */
		return BROWSER_USED;
	}
	char *path = path_of(b, e->name);
	if (!e->folder) {
		return choose(b, path);
	}
	enum browser_did did = open_folder(b, path, NULL);
	free(path);
	return did;
}

static bool has_pictures(const struct browser *b) {
	return b->list && b->list->len > b->list->folders;
}

static enum browser_did use_slideshow(struct browser *b) {
	return has_pictures(b) ? choose(b, strdup(b->list->dir)) : BROWSER_USED;
}

void browser_typed(struct browser *b, const char *text) {
	b->on_places = false;
	free(b->typed);
	b->typed = NULL;
	b->typed_path = text[0] == '/' ||
		(text[0] == '~' && (!text[1] || text[1] == '/'));
	if (!b->typed_path) {
		set_filter(b, text);
		find(b, NULL);
		return;
	}
	const char *home = getenv("HOME");
	const char *start = text[0] == '~' ? (home ? home : "") : "";
	const char *rest = text[0] == '~' ? (text[1] ? text + 1 : "/") : text;
	size_t n = strlen(start) + strlen(rest) + 1;
	b->typed = malloc(n);
	snprintf(b->typed, n, "%s%s", start, rest);
	char *slash = strrchr(b->typed, '/');
	set_filter(b, slash + 1);
	char *dir = strndup(b->typed, slash == b->typed ? 1 :
		(size_t)(slash - b->typed));
	if (strcmp(dir, b->asked) != 0) {
		ask(b, dir, NULL, false);
	} else if (!b->job) {
		find(b, NULL);
	}
	free(dir);
}

/* ---- Reading pictures ------------------------------------------------- */

static int thumb_done(void *data) {
	struct thumb_job *j = data;
	struct browser *b = j->b;
	end_thumb_job(j, &b->thumbs[j->entry]);
	dialog_browser_changed(b->server); /* which starts the next */
	return 0;
}

static int thumb_readable(int fd, uint32_t mask, void *data) {
	struct thumb_job *j = data;
	if (decode_read(j->job)) {
		thumb_done(j);
	}
	return 0;
}

static struct thumb_job *free_job(struct browser *b) {
	for (int i = 0; i < THUMB_JOBS; i++) {
		if (!b->jobs[i].job) {
			return &b->jobs[i];
		}
	}
	return NULL;
}

/* Read those on show, then the next screenful, as far as there are free
 * jobs; each that ends draws the browser again, which comes back here. */
static void start_thumbs(struct browser *b, double scale) {
	const struct theme_box *pad = &b->server->theme->browser.item.padding;
	int side = b->tile_w - pad->left - pad->right;
	side = side < b->picture_h ? b->picture_h : side;
	int px = (int)ceil(side * scale);
	int page = b->cols * b->rows, from = b->first_row * b->cols;
	int kept = 0;
	b->draws++;
	for (int i = from; i < from + 2 * page && i < ntiles(b); i++) {
		const struct listing_entry *e = tile_entry(b, i);
		if (!e || e->folder) {
			continue;
		}
		size_t entry = (size_t)(e - b->list->entries);
		struct thumb *thumb = &b->thumbs[entry];
		thumb->near = b->draws;
		struct thumb_job *j;
		if (thumb->state != THUMB_NONE || !(j = free_job(b))) {
			continue;
		}
		char err[256];
		char *path = path_of(b, e->name);
		*j = (struct thumb_job){ .b = b, .entry = entry,
			.job = decode_start_thumb(path, WALLPAPER_MAX_SIDE, px,
				THUMB_CPU_SECONDS, err, sizeof(err)) };
		free(path);
		if (!j->job) {
			thumb->state = THUMB_FAILED;
			thumb->err = strdup(err);
			continue;
		}
		thumb->state = THUMB_READING;
		struct wl_event_loop *loop =
			wl_display_get_event_loop(b->server->wl_display);
		j->readable = wl_event_loop_add_fd(loop, decode_fd(j->job),
			WL_EVENT_READABLE, thumb_readable, j);
		j->timer = wl_event_loop_add_timer(loop, thumb_done, j);
		wl_event_source_timer_update(j->timer, THUMB_TIMEOUT);
	}
	for (size_t i = 0; b->list && i < b->list->len; i++) {
		kept += b->thumbs[i].surface != NULL;
	}
	for (size_t i = 0; kept > THUMBS_KEPT && i < b->list->len; i++) {
		struct thumb *thumb = &b->thumbs[i];
		if (thumb->surface && thumb->near != b->draws) {
			cairo_surface_destroy(thumb->surface);
			*thumb = (struct thumb){0};
			kept--;
		}
	}
}

/* ---- Opening and closing ---------------------------------------------- */

static void add_place(struct browser *b, const char *label,
		const char *path) {
	struct stat st;
	if (!path || path[0] != '/' || b->nplaces == MAX_PLACES ||
			stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
		return;
	}
	for (int i = 0; i < b->nplaces; i++) {
		if (strcmp(b->places[i].path, path) == 0) {
			return;
		}
	}
	char *valid = g_utf8_make_valid(label, -1);
	b->places[b->nplaces].label = strdup(valid);
	b->places[b->nplaces++].path = strdup(path);
	g_free(valid);
}

/* The disks mounted under base for the user. They aren't looked at: one may
 * be asleep. */
static void add_disks(struct browser *b, const char *base) {
	char dir[300], path[600];
	snprintf(dir, sizeof(dir), "%s/%s", base, g_get_user_name());
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d)) && b->nplaces < MAX_PLACES) {
		if (de->d_name[0] == '.' || de->d_type != DT_DIR) {
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
		char *valid = g_utf8_make_valid(de->d_name, -1);
		b->places[b->nplaces].label = strdup(valid);
		b->places[b->nplaces++].path = strdup(path);
		g_free(valid);
	}
	if (d) {
		closedir(d);
	}
}

struct browser *browser_create(struct visiwm_server *server,
		const char *monitor) {
	struct browser *b = calloc(1, sizeof(*b));
	b->server = server;
	b->monitor = strdup(monitor);
	b->filter = strdup("");
	b->selected = -1;
	b->cols = b->rows = 1;
	char user[4096];
	wallpaper_folder(user, sizeof(user));
	const char *home = getenv("HOME");
	const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
	/* Unset, it can be the home folder itself. */
	add_place(b, "Home", home);
	add_place(b, "Pictures", pictures);
	add_place(b, "Wallpapers", user);
	add_place(b, "Backgrounds", "/usr/share/backgrounds");
	add_disks(b, "/run/media");
	add_disks(b, "/media");
	add_place(b, "Computer", "/");

	struct wallpaper_props p = wallpaper_resolve(&server->settings.wallpaper,
		server->theme, monitor, server->workspace);
	b->current = p.image ? strdup(p.image) : NULL;
	/* Where the user's own picture is; the theme's says nothing about where
	 * theirs are. */
	bool own = p.image && !(server->theme->wallpaper.image &&
		strcmp(p.image, server->theme->wallpaper.image) == 0);
	ask(b, own && p.image[0] == '/' ? p.image : pictures ? pictures :
		home && home[0] == '/' ? home : "/", NULL, true);
	return b;
}

void browser_destroy(struct browser *b) {
	stop_reading(b);
	drop_list(b);
	for (int i = 0; i < b->nplaces; i++) {
		free(b->places[i].label);
		free(b->places[i].path);
	}
	free(b->monitor);
	free(b->current);
	free(b->chosen);
	free(b->asked);
	free(b->pick);
	free(b->filter);
	free(b->typed);
	free(b);
}

const char *browser_title(struct browser *b) {
	char dir[500];
	snprintf(b->title, sizeof(b->title), "Wallpaper for %s%s%s", b->monitor,
		b->list ? ": " : "", b->list ? short_path(b->list->dir, dir,
		sizeof(dir)) : "");
	return b->title;
}

const char *browser_monitor(const struct browser *b) {
	return b->monitor;
}

const char *browser_chosen(const struct browser *b) {
	return b->chosen;
}

/* ---- Keyboard --------------------------------------------------------- */

static void move(struct browser *b, int step) {
	int n = b->on_places ? b->nplaces : ntiles(b);
	int *at = b->on_places ? &b->place : &b->selected;
	if (n == 0) {
		return;
	}
	if (*at < 0) {
		*at = step > 0 ? 0 : n - 1;
	} else if (*at + step >= 0 && *at + step < n) {
		*at += step;
	} else if (abs(step) > 1) {
		/* Down from the row before a short last one: to its end. */
		int cols = b->cols, last = n - 1;
		if (step > 0 && (*at / cols < last / cols || step > cols)) {
			*at = last;
		} else if (step < -cols) {
			*at = 0;
		}
	}
	show_selected(b);
}

static enum browser_did enter(struct browser *b) {
	if (b->on_places) {
		return open_folder(b, b->places[b->place].path, NULL);
	}
	if (b->typed && b->job) {
		/* Typed faster than it was read. */
		char *path = strdup(b->typed);
		enum browser_did did = open_folder(b, path, NULL);
		free(path);
		return did;
	}
	if (b->selected >= 0) {
		return use_tile(b, b->selected);
	}
	return b->typed && !b->filter[0] ?
		BROWSER_OPENED : BROWSER_USED; /* already there */
}

enum browser_did browser_key(struct browser *b, xkb_keysym_t sym,
		uint32_t mods) {
	int page = b->cols * b->rows;
	switch (sym) {
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		return mods & WLR_MODIFIER_CTRL ? use_slideshow(b) : enter(b);
	case XKB_KEY_Tab:
	case XKB_KEY_ISO_Left_Tab:
		b->on_places = !b->on_places && b->places_fit > 0;
		break;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
		if (mods & WLR_MODIFIER_ALT) {
			return go_up(b);
		}
		move(b, b->on_places ? -1 : -b->cols);
		break;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
		move(b, b->on_places ? 1 : b->cols);
		break;
	case XKB_KEY_Left:
	case XKB_KEY_KP_Left:
		b->on_places = false;
		move(b, -1);
		break;
	case XKB_KEY_Right:
	case XKB_KEY_KP_Right:
		b->on_places = false;
		move(b, 1);
		break;
	case XKB_KEY_Page_Up:
	case XKB_KEY_KP_Page_Up:
		b->on_places = false;
		move(b, -page);
		break;
	case XKB_KEY_Page_Down:
	case XKB_KEY_KP_Page_Down:
		b->on_places = false;
		move(b, page);
		break;
	case XKB_KEY_Home:
	case XKB_KEY_KP_Home:
	case XKB_KEY_End:
	case XKB_KEY_KP_End:
		b->on_places = false;
		if (ntiles(b)) {
			b->selected = sym == XKB_KEY_Home || sym == XKB_KEY_KP_Home ?
				0 : ntiles(b) - 1;
			show_selected(b);
		}
		break;
	default:
		return BROWSER_IGNORED;
	}
	return BROWSER_USED;
}

/* ---- Drawing ---------------------------------------------------------- */

/* A line of text at x, y, at most w wide; centred in w if centre. */
static void draw_text(cairo_t *cr, const char *font, const char *text,
		const struct theme_colour *colour, double x, double y, int w,
		bool centre) {
	if (w < 1) {
		return;
	}
	PangoLayout *layout = draw_layout(cr, font, text, w);
	/* A name's end says as much as its start. */
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_MIDDLE);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	if (centre) {
		x += (w - logical.width) / 2;
	}
	draw_colour(cr, colour);
	cairo_move_to(cr, x - logical.x, y - logical.y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

static void text_size(cairo_t *cr, const char *font, const char *text, int *w,
		int *h) {
	PangoLayout *layout = draw_layout(cr, font, text, -1);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	g_object_unref(layout);
	*w = logical.width;
	*h = logical.height;
}

static int total_rows(const struct browser *b) {
	return (ntiles(b) + b->cols - 1) / b->cols;
}

static struct wlr_box tile_box(const struct browser *b, int i) {
	int gap = b->server->theme->browser.item_spacing;
	int row = i / b->cols - b->first_row;
	return (struct wlr_box){b->grid.x + i % b->cols * (b->tile_w + gap),
		b->grid.y + row * (b->tile_h + gap), b->tile_w, b->tile_h};
}

static struct wlr_box thumb_box(const struct browser *b) {
	int total = total_rows(b);
	int h = b->track.height * b->rows / total;
	int least = b->track.width * 2 < b->track.height ? b->track.width * 2 :
		b->track.height;
	h = h < least ? least : h;
	int most = total - b->rows;
	return (struct wlr_box){b->track.x, b->track.y +
		(b->track.height - h) * b->first_row / (most > 0 ? most : 1),
		b->track.width, h};
}

static void clamp_scroll(struct browser *b) {
	int most = total_rows(b) - b->rows;
	b->first_row = b->first_row > most ? most : b->first_row;
	b->first_row = b->first_row < 0 ? 0 : b->first_row;
}

/* A folder in x, y, w, h: the theme's, or a plain one in colour. */
static void draw_folder(cairo_t *cr, const struct theme *t, double x,
		double y, double w, double h, const struct theme_colour *colour,
		bool up) {
	double fh = h * 0.6, fw = fh * 1.3;
	if (fw > w * 0.8) {
		fw = w * 0.8;
		fh = fw / 1.3;
	}
	double fx = x + (w - fw) / 2, fy = y + (h - fh) / 2;
	if (t->browser.has_folder) {
		draw_look(cr, t, &t->browser.folder, fx, fy, fw, fh);
	} else {
		struct theme_colour faint = *colour;
		faint.a *= 0.45;
		draw_colour(cr, &faint);
		double r = fh * 0.08;
		parts_round_box(cr, fx, fy, fw * 0.45, fh * 0.4, r);
		parts_round_box(cr, fx, fy + fh * 0.14, fw, fh * 0.86, r);
		cairo_fill(cr);
	}
	if (up) {
		double s = fh * 0.2, cx = fx + fw / 2, cy = fy + fh * 0.57;
		draw_colour(cr, colour);
		cairo_set_line_width(cr, fh * 0.08);
		cairo_move_to(cr, cx - s, cy);
		cairo_line_to(cr, cx, cy - s);
		cairo_line_to(cr, cx + s, cy);
		cairo_move_to(cr, cx, cy - s);
		cairo_line_to(cr, cx, cy + s);
		cairo_stroke(cr);
	}
}

static void draw_tile(struct browser *b, cairo_t *cr, int i) {
	const struct theme *t = b->server->theme;
	bool over = b->hover.part == ON_TILE && b->hover.index == i;
	const struct theme_bar_item *item = i == b->selected && !b->on_places ?
		(over ? &t->browser.item_selected_hover : &t->browser.item_selected) :
		(over ? &t->browser.item_hover : &t->browser.item);
	const struct theme_box *pad = &t->browser.item.padding;
	struct wlr_box r = tile_box(b, i);
	draw_item(cr, t, item, r.x, r.y, r.width, r.height);
	const struct listing_entry *e = tile_entry(b, i);
	double x = r.x + pad->left, y = r.y + pad->top;
	double w = r.width - pad->left - pad->right;
	double h = b->picture_h;
	const struct thumb *thumb = e ? &b->thumbs[e - b->list->entries] : NULL;
	struct theme_colour faint = item->text;
	faint.a *= 0.6;
	if (!e || e->folder) {
		draw_folder(cr, t, x, y, w, h, &item->text, !e);
	} else if (thumb->surface) {
		double sw = cairo_image_surface_get_width(thumb->surface);
		double sh = cairo_image_surface_get_height(thumb->surface);
		double fit = w / sw < h / sh ? w / sw : h / sh;
		double ux = 1, uy = 1;
		cairo_device_to_user_distance(cr, &ux, &uy);
		fit = fit > ux ? ux : fit; /* never larger than it is */
		cairo_save(cr);
		cairo_translate(cr, x + (w - sw * fit) / 2, y + (h - sh * fit) / 2);
		cairo_scale(cr, fit, fit);
		cairo_set_source_surface(cr, thumb->surface, 0, 0);
		cairo_rectangle(cr, 0, 0, sw, sh);
		cairo_fill(cr);
		cairo_restore(cr);
	} else {
		draw_text(cr, t->browser.font, thumb->state == THUMB_FAILED ?
			"Can't be read" : "\u2026", &faint, x,
			y + (h - b->name_h) / 2, (int)w, true);
	}
	char *valid = g_utf8_make_valid(e ? e->name : "Up a folder", -1);
	char *path = e && b->current ? path_of(b, e->name) : NULL;
	bool current = path && strcmp(path, b->current) == 0;
	char *name = g_strdup_printf("%s%s%s", current ? t->menu.mark : "",
		current ? " " : "", valid);
	draw_text(cr, t->browser.font, name, &item->text, x, y + h + 4, (int)w,
		true);
	g_free(name);
	free(path);
	g_free(valid);
}

/* What the line at the bottom says. */
static void note(const struct browser *b, char *out, size_t len) {
	const struct listing *l = b->list;
	char shown[500];
	if (b->job) {
		snprintf(out, len, "Reading %s\u2026", short_path(b->asked, shown,
			sizeof(shown)));
		return;
	}
	if (!l || l->err[0]) {
		snprintf(out, len, "%s", l ? l->err : "It can't be read");
		return;
	}
	int i = b->hover.part == ON_TILE ? b->hover.index : b->selected;
	const struct listing_entry *e = i >= 0 && i < ntiles(b) ?
		tile_entry(b, i) : NULL;
	if (e) {
		const struct thumb *thumb = &b->thumbs[e - l->entries];
		snprintf(out, len, "%s%s%s", e->name, thumb->err ? ": " : "",
			thumb->err ? thumb->err : "");
		return;
	}
	if (b->filter[0] && !b->nshown) {
		snprintf(out, len, "Nothing here by that name");
		return;
	}
	size_t folders = 0;
	for (size_t s = 0; s < b->nshown; s++) {
		folders += l->entries[b->shown[s]].folder;
	}
	size_t pictures = b->nshown - folders;
	snprintf(out, len, "%zu picture%s, %zu folder%s%s", pictures,
		pictures == 1 ? "" : "s", folders, folders == 1 ? "" : "s",
		l->cut ? "; there are more than can be shown" : "");
}

void browser_draw(struct browser *b, cairo_t *cr, struct wlr_box body,
		double scale) {
	const struct theme *t = b->server->theme;
	const char *font = t->browser.font;
	const char *slideshow = "Slideshow of this folder";
	int gap = t->browser.spacing, w, h;
	text_size(cr, font, "Xg", &w, &b->name_h);

	/* The line at the bottom. */
	const struct theme_box *npad = &t->browser.note.padding;
	const struct theme_box *bpad = &t->browser.button.padding;
	int note_h = b->name_h + npad->top + npad->bottom;
	text_size(cr, font, slideshow, &w, &h);
	int button_h = h + bpad->top + bpad->bottom;
	int button_w = w + bpad->left + bpad->right;
	int bottom_h = note_h > button_h ? note_h : button_h;
	int bottom = body.y + body.height - bottom_h;
	bool fits = has_pictures(b) && button_w < body.width / 2;
	b->slideshow = fits ? (struct wlr_box){body.x + body.width - button_w,
		bottom + (bottom_h - button_h) / 2, button_w, button_h} :
		(struct wlr_box){0};
	int main_h = bottom - gap - body.y;

	/* The places, if there's room for them and two tiles. */
	const struct theme_box *ppad = &t->browser.place.padding;
	const struct theme_box *ipad = &t->browser.item.padding;
	int wanted = t->browser.picture_width + ipad->left + ipad->right;
	int places_w = t->browser.places_width;
	if (body.width - places_w < 2 * wanted) {
		places_w = 0;
	}
	b->place_box = (struct wlr_box){body.x, body.y, places_w,
		b->name_h + ppad->top + ppad->bottom};
	b->places_fit = places_w ? main_h / b->place_box.height : 0;
	if (b->places_fit > b->nplaces) {
		b->places_fit = b->nplaces;
	}

	/* The tiles, stretched to fill the grid. */
	int left = places_w ? places_w + gap : 0;
	int bar_w = t->browser.scrollbar_width;
	int bar_room = bar_w ? bar_w + 4 : 0;
	b->grid = (struct wlr_box){body.x + left, body.y,
		body.width - left - bar_room, main_h};
	int between = t->browser.item_spacing;
	b->cols = (b->grid.width + between) / (wanted + between);
	b->cols = b->cols < 1 ? 1 : b->cols;
	b->tile_w = (b->grid.width - between * (b->cols - 1)) / b->cols;
	b->tile_h = t->browser.picture_height + 4 + b->name_h + ipad->top +
		ipad->bottom;
	int rows = (main_h + between) / (b->tile_h + between);
	rows = rows < 1 ? 1 : rows;
	int spare = (main_h + between) / rows - between - b->tile_h;
	spare = spare < 0 ? 0 : spare;
	b->picture_h = t->browser.picture_height + spare;
	b->tile_h += spare;
	bool moved = rows != b->rows;
	b->rows = rows;
	if (b->draws == 0 || moved) {
		show_selected(b);
	}
	clamp_scroll(b);
	bool scrolls = bar_w && total_rows(b) > b->rows;
	b->track = scrolls ? (struct wlr_box){body.x + body.width - bar_w,
		body.y, bar_w, main_h} : (struct wlr_box){0};
	start_thumbs(b, scale);

	for (int i = 0; i < b->places_fit; i++) {
		bool here = b->on_places ? b->place == i : b->list && !b->job &&
			strcmp(b->list->dir, b->places[i].path) == 0;
		bool over = b->hover.part == ON_PLACE && b->hover.index == i;
		const struct theme_bar_item *item = here ? (over ?
			&t->browser.place_selected_hover : &t->browser.place_selected) :
			(over ? &t->browser.place_hover : &t->browser.place);
		int y = b->place_box.y + i * b->place_box.height;
		draw_item(cr, t, item, b->place_box.x, y, places_w,
			b->place_box.height);
		draw_text(cr, font, b->places[i].label, &item->text,
			b->place_box.x + ppad->left, y + ppad->top,
			places_w - ppad->left - ppad->right, false);
	}

	cairo_save(cr);
	cairo_rectangle(cr, b->grid.x, b->grid.y, b->grid.width, b->grid.height);
	cairo_clip(cr);
	int first = b->first_row * b->cols;
	for (int i = first; i < ntiles(b) && i < first + b->cols * b->rows; i++) {
		draw_tile(b, cr, i);
	}
	cairo_restore(cr);

	if (scrolls) {
		struct wlr_box r = thumb_box(b);
		bool over = b->dragging || b->hover.part == ON_THUMB;
		draw_look(cr, t, &t->browser.scrollbar, b->track.x, b->track.y,
			b->track.width, b->track.height);
		const struct theme_bar_item *thumb = over ?
			&t->browser.thumb_hover : &t->browser.thumb;
		if (t->browser.thumb_round) {
			struct theme_colour c = thumb->look.background;
			c.a = over ? fmin(c.a * 1.5, 1) : c.a;
			draw_colour(cr, &c);
			parts_round_box(cr, r.x, r.y, r.width, r.height, r.width / 2.0);
			cairo_fill(cr);
		} else {
			draw_item(cr, t, thumb, r.x, r.y, r.width, r.height);
		}
	}

	char text[800];
	note(b, text, sizeof(text));
	char *valid = g_utf8_make_valid(text, -1);
	int note_w = body.width - (fits ? button_w + gap : 0);
	int y = bottom + (bottom_h - note_h) / 2;
	draw_look(cr, t, &t->browser.note.look, body.x, y, note_w, note_h);
	draw_text(cr, font, valid, &t->browser.note.text, body.x + npad->left,
		y + npad->top, note_w - npad->left - npad->right, false);
	g_free(valid);
	if (fits) {
		const struct theme_bar_item *item =
			b->hover.part == ON_SLIDESHOW ? &t->browser.button_hover :
			&t->browser.button;
		draw_item(cr, t, item, b->slideshow.x, b->slideshow.y, button_w,
			button_h);
		draw_text(cr, font, slideshow, &item->text,
			b->slideshow.x + bpad->left, b->slideshow.y + bpad->top, w + 1,
			false);
	}
}

/* ---- Pointer ---------------------------------------------------------- */

static bool in_box(const struct wlr_box *box, double x, double y) {
	return x >= box->x && y >= box->y && x < box->x + box->width &&
		y < box->y + box->height;
}

static struct hit hit_at(const struct browser *b, double x, double y) {
	struct wlr_box places = b->place_box;
	places.height *= b->places_fit;
	if (in_box(&places, x, y)) {
		return (struct hit){ON_PLACE,
			(int)(y - places.y) / b->place_box.height};
	}
	if (in_box(&b->slideshow, x, y)) {
		return (struct hit){ON_SLIDESHOW, 0};
	}
	if (in_box(&b->track, x, y)) {
		struct wlr_box thumb = thumb_box(b);
		return (struct hit){in_box(&thumb, x, y) ? ON_THUMB : ON_TRACK,
			y < thumb.y ? -1 : 1};
	}
	int first = b->first_row * b->cols;
	for (int i = first; in_box(&b->grid, x, y) && i < ntiles(b) &&
			i < first + b->cols * b->rows; i++) {
		struct wlr_box r = tile_box(b, i);
		if (in_box(&r, x, y)) {
			return (struct hit){ON_TILE, i};
		}
	}
	return (struct hit){0};
}

bool browser_motion(struct browser *b, double x, double y) {
	if (b->dragging) {
		int before = b->first_row, most = total_rows(b) - b->rows;
		int room = b->track.height - thumb_box(b).height;
		b->first_row = room > 0 ?
			(int)lround((y - b->drag_y - b->track.y) * most / room) : 0;
		clamp_scroll(b);
		return b->first_row != before;
	}
	struct hit hit = hit_at(b, x, y);
	bool changed = hit.part != b->hover.part || hit.index != b->hover.index;
	b->hover = hit;
	return changed;
}

enum browser_did browser_press(struct browser *b, double x, double y) {
	struct hit hit = hit_at(b, x, y);
	b->hover = hit;
	switch (hit.part) {
	case ON_PLACE:
		return open_folder(b, b->places[hit.index].path, NULL);
	case ON_TILE:
		b->on_places = false;
		return use_tile(b, hit.index);
	case ON_SLIDESHOW:
		return use_slideshow(b);
	case ON_THUMB:
		b->dragging = true;
		b->drag_y = y - thumb_box(b).y;
		break;
	case ON_TRACK:
		browser_scroll(b, hit.index * b->rows);
		break;
	case ON_NONE:
		break;
	}
	return BROWSER_USED;
}

void browser_release(struct browser *b) {
	b->dragging = false;
}

void browser_scroll(struct browser *b, int rows) {
	b->first_row += rows;
	clamp_scroll(b);
}

/* ---- visiwm-ctl ------------------------------------------------------- */

void browser_describe(const struct browser *b, struct ctl_reply *reply,
		int dx, int dy) {
	static const char *const states[] = {"waiting", "reading", "ready",
		"failed"};
	char text[800];
	ctl_printf(reply, "dialog\tfolder\t%s\t%s\n", b->list ? b->list->dir : "",
		b->job ? "reading" : "ready");
	note(b, text, sizeof(text));
	ctl_printf(reply, "dialog\tnote\t%s\n", text);
	for (int i = 0; i < b->places_fit; i++) {
		ctl_printf(reply, "dialog\tplace\t%s\t%s\t%d,%d %dx%d\n",
			b->on_places && b->place == i ? "*" : "-", b->places[i].label,
			b->place_box.x + dx, b->place_box.y + i * b->place_box.height +
			dy, b->place_box.width, b->place_box.height);
	}
	int first = b->first_row * b->cols;
	for (int i = first; i < ntiles(b) && i < first + b->cols * b->rows; i++) {
		const struct listing_entry *e = tile_entry(b, i);
		struct wlr_box r = tile_box(b, i);
		char *path = e && b->current ? path_of(b, e->name) : NULL;
		ctl_printf(reply, "dialog\ttile\t%s\t%s\t%s\t%s\t%d,%d %dx%d%s\n",
			i == b->selected && !b->on_places ? "*" : "-",
			!e ? "up" : e->folder ? "folder" : "picture", e ? e->name : "",
			e && !e->folder ? states[b->thumbs[e - b->list->entries].state] :
			"-", r.x + dx, r.y + dy, r.width, r.height,
			path && strcmp(path, b->current) == 0 ? "\tcurrent" : "");
		free(path);
	}
	if (b->slideshow.width) {
		ctl_printf(reply, "dialog\tslideshow\t%d,%d %dx%d\n",
			b->slideshow.x + dx, b->slideshow.y + dy, b->slideshow.width,
			b->slideshow.height);
	}
	if (b->track.width) {
		struct wlr_box r = thumb_box(b);
		ctl_printf(reply, "dialog\tscroll\t%d of %d\t%d,%d %dx%d\n",
			b->first_row, total_rows(b) - b->rows, r.x + dx, r.y + dy,
			r.width, r.height);
	}
}

// SPDX-License-Identifier: GPL-2.0-or-later
/* Wallpapers on screen: one buffer per monitor, in a tree under layer-shell's
 * background layer, so a wallpaper program such as swaybg covers it. Each
 * monitor keeps the last few it drew, so switching workspaces doesn't redraw
 * them. A picture is decoded only to draw, and let go after, so a big one
 * doesn't stay in memory; one that can't be read is remembered until the
 * next reload, to log it once.
 *
 * Pictures are decoded by a helper program (decode.h), in the background:
 * until one is ready the monitor keeps what it shows, or the color if that
 * is nothing yet.
 *
 * A folder as the Image is a slideshow: one timer per folder and timing,
 * so monitors showing the same one change together. A change from the
 * timer crossfades: the old buffer stays in a node under the new one while
 * the new one's opacity rises. A workspace switch never fades. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>
#include "blur_math.h"
#include "cairo_buffer.h"
#include "decode.h"
#include "server.h"
#include "wallpaper.h"

struct wallpaper_image {
	char *path;
	cairo_surface_t *surface; /* NULL: it couldn't be read */
};

/* A picture being decoded. */
struct wallpaper_load {
	struct visiwm_server *server;
	char *path;
	struct decode_job *job;
	struct wl_event_source *readable, *timer;
	bool wanted;  /* a monitor waits for it */
};

/* What a drawn buffer shows, to find it again. */
struct wallpaper_drawn {
	char key[4200];  /* "": from before a reload, kept while it's shown */
	struct wlr_buffer *buffer;
	uint64_t used;
	struct wlr_buffer *blurred;  /* a small blurred copy; NULL: none yet */
	int blur_radius;             /* what it was blurred for */
};

struct wallpaper_output {
	struct wlr_scene_buffer *node;
	struct wlr_scene_buffer *old;  /* under node while a crossfade runs */
	int64_t fade_start, fade_ms;   /* fade_ms 0: no crossfade running */
	bool waiting;                  /* for its picture to be decoded */
	double waiting_fade;           /* how to show it then */
	struct wallpaper_drawn drawn[WALLPAPER_KEEP];
};

struct wallpaper_show {
	struct visiwm_server *server;
	char *dir;
	double interval, fade;
	enum wallpaper_order order;
	char *current;  /* a full path; NULL: nothing readable in the folder */
	int tries;      /* unreadable pictures passed over since the last change */
	struct wl_event_source *timer;
};

/* A folder holds at most this many pictures for a slideshow. */
#define SHOW_MAX_FILES 10000
/* At each change, at most this many unreadable ones are passed over. */
#define SHOW_MAX_TRIES 8
#define FADE_TICK_MS 16
/* How long the helper program may take over a picture: its CPU time in
 * seconds, and in all in ms. */
#define LOAD_CPU_SECONDS 20
#define LOAD_TIMEOUT 30000
/* For arrange: a picture came in; show it to those waiting for it. */
#define FADE_AS_ASKED -1

static uint64_t use_count;

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* For Order = Random: xorshift, seeded from the clock. */
static uint64_t pick_number(void) {
	static uint64_t x;
	if (!x) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		x = ((uint64_t)ts.tv_sec * 1000000007u) ^ (uint64_t)ts.tv_nsec ^ 1;
	}
	x ^= x << 13;
	x ^= x >> 7;
	x ^= x << 17;
	return x;
}

static bool is_folder(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void arrange(struct visiwm_server *server, double fade);

/* The entry for a picture decoded or found unreadable, or NULL. */
static struct wallpaper_image *find_image(struct visiwm_server *server,
		const char *path) {
	for (size_t i = 0; i < server->nwallpaper_images; i++) {
		if (strcmp(server->wallpaper_images[i].path, path) == 0) {
			return &server->wallpaper_images[i];
		}
	}
	return NULL;
}

/* Keep what came of a picture: s, or NULL and why. */
static void add_image(struct visiwm_server *server, const char *path,
		cairo_surface_t *s, const char *err) {
	if (!s) {
		wlr_log(WLR_ERROR, "Wallpaper \"%s\": %s; showing the color "
			"instead", path, err);
	}
	server->wallpaper_images = realloc(server->wallpaper_images,
		(server->nwallpaper_images + 1) * sizeof(*server->wallpaper_images));
	server->wallpaper_images[server->nwallpaper_images++] =
		(struct wallpaper_image){ strdup(path), s };
}

static struct wallpaper_load *find_load(struct visiwm_server *server,
		const char *path) {
	for (size_t i = 0; i < server->nwallpaper_loads; i++) {
		if (strcmp(server->wallpaper_loads[i]->path, path) == 0) {
			return server->wallpaper_loads[i];
		}
	}
	return NULL;
}

/* End ld. The picture, if it was ready. */
static cairo_surface_t *load_end(struct wallpaper_load *ld, char *err,
		size_t err_len) {
	struct visiwm_server *server = ld->server;
	for (size_t i = 0; i < server->nwallpaper_loads; i++) {
		if (server->wallpaper_loads[i] == ld) {
			server->wallpaper_loads[i] =
				server->wallpaper_loads[--server->nwallpaper_loads];
			break;
		}
	}
	if (server->nwallpaper_loads == 0) {
		free(server->wallpaper_loads);
		server->wallpaper_loads = NULL;
	}
	wl_event_source_remove(ld->readable);
	wl_event_source_remove(ld->timer);
	cairo_surface_t *s = decode_finish(ld->job, err, err_len);
	free(ld->path);
	free(ld);
	return s;
}

static void load_done(struct wallpaper_load *ld) {
	struct visiwm_server *server = ld->server;
	char *path = strdup(ld->path), err[256];
	cairo_surface_t *s = load_end(ld, err, sizeof(err));
	add_image(server, path, s, err);
	free(path);
	arrange(server, FADE_AS_ASKED);
}

static int load_readable(int fd, uint32_t mask, void *data) {
	struct wallpaper_load *ld = data;
	if (decode_read(ld->job)) {
		load_done(ld);
	}
	return 0;
}

static int load_timeout(void *data) {
	load_done(data);
	return 0;
}

/* Have a picture decoded, if it isn't being already. False if that can't
 * start: the picture then counts as unreadable. */
static bool load_image(struct visiwm_server *server, const char *path) {
	struct wallpaper_load *ld = find_load(server, path);
	if (ld) {
		ld->wanted = true;
		return true;
	}
	char err[256];
	struct decode_job *job = decode_start(path, DECODE_ANY,
		WALLPAPER_MAX_SIDE, LOAD_CPU_SECONDS, err, sizeof(err));
	if (!job) {
		add_image(server, path, NULL, err);
		return false;
	}
	ld = calloc(1, sizeof(*ld));
	*ld = (struct wallpaper_load){ .server = server, .path = strdup(path),
		.job = job, .wanted = true };
	struct wl_event_loop *loop = wl_display_get_event_loop(server->wl_display);
	ld->readable = wl_event_loop_add_fd(loop, decode_fd(job),
		WL_EVENT_READABLE, load_readable, ld);
	ld->timer = wl_event_loop_add_timer(loop, load_timeout, ld);
	wl_event_source_timer_update(ld->timer, LOAD_TIMEOUT);
	server->wallpaper_loads = realloc(server->wallpaper_loads,
		(server->nwallpaper_loads + 1) * sizeof(*server->wallpaper_loads));
	server->wallpaper_loads[server->nwallpaper_loads++] = ld;
	return true;
}

/* Stop decoding what no monitor waits for any more, or everything. */
static void drop_loads(struct visiwm_server *server, bool wanted_too) {
	for (size_t i = server->nwallpaper_loads; i-- > 0;) {
		struct wallpaper_load *ld = server->wallpaper_loads[i];
		if (wanted_too || !ld->wanted) {
			char err[256];
			cairo_surface_t *s = load_end(ld, err, sizeof(err));
			if (s) {
				cairo_surface_destroy(s);
			}
		}
	}
}

/* Let go of the pictures decoded, keeping the ones that failed. */
static void drop_images(struct visiwm_server *server, bool failed_too) {
	size_t kept = 0;
	for (size_t i = 0; i < server->nwallpaper_images; i++) {
		struct wallpaper_image *im = &server->wallpaper_images[i];
		if (im->surface || failed_too) {
			if (im->surface) {
				cairo_surface_destroy(im->surface);
			}
			free(im->path);
		} else {
			server->wallpaper_images[kept++] = *im;
		}
	}
	server->nwallpaper_images = kept;
	if (kept == 0) {
		free(server->wallpaper_images);
		server->wallpaper_images = NULL;
	}
}

static bool failed(struct visiwm_server *server, const char *path) {
	struct wallpaper_image *im = find_image(server, path);
	return im && !im->surface;
}

static int by_name(const void *a, const void *b) {
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The folder's pictures by name: regular files, hidden ones left out.
 * Whether each is a picture is found when it's read. */
static size_t list_folder(const char *dir, char ***out) {
	*out = NULL;
	DIR *d = opendir(dir);
	if (!d) {
		return 0;
	}
	size_t n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(d)) && n < SHOW_MAX_FILES) {
		if (de->d_name[0] == '.') {
			continue;
		}
		size_t len = strlen(dir) + strlen(de->d_name) + 2;
		char *path = malloc(len);
		snprintf(path, len, "%s/%s", dir, de->d_name);
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
			free(path);
			continue;
		}
		if (n == cap) {
			cap = cap ? cap * 2 : 16;
			*out = realloc(*out, cap * sizeof(**out));
		}
		(*out)[n++] = path;
	}
	closedir(d);
	if (n) {
		qsort(*out, n, sizeof(**out), by_name);
	}
	return n;
}

/* Move a slideshow on: the next picture by name, or another at random,
 * passing over those known to fail. */
static void show_advance(struct wallpaper_show *sh) {
	char **files;
	size_t n = list_folder(sh->dir, &files);
	size_t ok = 0;
	for (size_t i = 0; i < n; i++) {
		if (!failed(sh->server, files[i])) {
			files[ok++] = files[i];
		} else {
			free(files[i]);
		}
	}
	char *pick = NULL;
	if (ok && sh->order == WALLPAPER_RANDOM) {
		size_t i = (size_t)pick_number() % ok;
		if (ok > 1 && sh->current && strcmp(files[i], sh->current) == 0) {
			i = (i + 1 + (size_t)pick_number() % (ok - 1)) % ok;
		}
		pick = files[i];
	} else if (ok) {
		pick = files[0];
		for (size_t i = 0; sh->current && i < ok; i++) {
			if (strcmp(files[i], sh->current) > 0) {
				pick = files[i];
				break;
			}
		}
	}
	free(sh->current);
	sh->current = pick ? strdup(pick) : NULL;
	for (size_t i = 0; i < ok; i++) {
		free(files[i]);
	}
	free(files);
}

static int show_tick(void *data) {
	struct wallpaper_show *sh = data;
	sh->tries = 0;
	show_advance(sh);
	wl_event_source_timer_update(sh->timer, (int)(sh->interval * 1000));
	arrange(sh->server, sh->fade);
	return 0;
}

/* The slideshow for a folder and its timing, started if it isn't. */
static struct wallpaper_show *get_show(struct visiwm_server *server,
		const struct wallpaper_props *p) {
	for (size_t i = 0; i < server->nwallpaper_shows; i++) {
		struct wallpaper_show *sh = server->wallpaper_shows[i];
		if (strcmp(sh->dir, p->image) == 0 && sh->interval == p->interval &&
				sh->fade == p->fade && sh->order == p->order) {
			return sh;
		}
	}
	struct wallpaper_show *sh = calloc(1, sizeof(*sh));
	*sh = (struct wallpaper_show){ .server = server, .dir = strdup(p->image),
		.interval = p->interval, .fade = p->fade, .order = p->order };
	show_advance(sh);
	sh->timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(server->wl_display), show_tick, sh);
	wl_event_source_timer_update(sh->timer, (int)(sh->interval * 1000));
	server->wallpaper_shows = realloc(server->wallpaper_shows,
		(server->nwallpaper_shows + 1) * sizeof(*server->wallpaper_shows));
	server->wallpaper_shows[server->nwallpaper_shows++] = sh;
	return sh;
}

static void drop_shows(struct visiwm_server *server) {
	for (size_t i = 0; i < server->nwallpaper_shows; i++) {
		struct wallpaper_show *sh = server->wallpaper_shows[i];
		wl_event_source_remove(sh->timer);
		free(sh->dir);
		free(sh->current);
		free(sh);
	}
	free(server->wallpaper_shows);
	server->wallpaper_shows = NULL;
	server->nwallpaper_shows = 0;
}

/* Paint the picture over w x h by mode, keeping the focus point in view
 * where it doesn't fit. */
static void paint_image(cairo_t *cr, cairo_surface_t *img, int w, int h,
		const struct wallpaper_props *p) {
	double iw = cairo_image_surface_get_width(img);
	double ih = cairo_image_surface_get_height(img);
	double sx = 1, sy = 1;
	switch (p->mode) {
	case THEME_WALLPAPER_FILL:
		sx = sy = fmax(w / iw, h / ih);
		break;
	case THEME_WALLPAPER_FIT:
		sx = sy = fmin(w / iw, h / ih);
		break;
	case THEME_WALLPAPER_STRETCH:
		sx = w / iw;
		sy = h / ih;
		break;
	case THEME_WALLPAPER_TILE:
	case THEME_WALLPAPER_CENTER:
	case THEME_WALLPAPER_MODES:
		break;
	}
	/* Spare room, or the part cut off, shared out by the focus point. */
	double x = round((w - iw * sx) * p->focus[0]);
	double y = round((h - ih * sy) * p->focus[1]);
	cairo_pattern_t *pat = cairo_pattern_create_for_surface(img);
	cairo_matrix_t m;
	if (p->mode == THEME_WALLPAPER_TILE) {
		cairo_pattern_set_extend(pat, CAIRO_EXTEND_REPEAT);
		cairo_matrix_init_identity(&m);
	} else {
		/* PAD, so a scaled edge doesn't fade into the color. */
		cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
		cairo_matrix_init_scale(&m, 1 / sx, 1 / sy);
		cairo_matrix_translate(&m, -x, -y);
		cairo_rectangle(cr, x, y, iw * sx, ih * sy);
		cairo_clip(cr);
	}
	cairo_pattern_set_matrix(pat, &m);
	cairo_pattern_set_filter(pat, sx == 1 && sy == 1 ?
		CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
	cairo_set_source(cr, pat);
	cairo_paint(cr);
	cairo_pattern_destroy(pat);
}

static struct wlr_buffer *draw(struct visiwm_server *server, int w, int h,
		const struct wallpaper_props *p) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		w, h);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, p->color.r, p->color.g, p->color.b);
	cairo_paint(cr);
	struct wallpaper_image *im = p->image ? find_image(server, p->image) :
		NULL;
	if (im && im->surface) {
		paint_image(cr, im->surface, w, h, p);
	}
	cairo_destroy(cr);
	struct wlr_buffer *b = buffer_from_cairo(s);
	cairo_surface_destroy(s);
	return b;
}

static void drop_drawn(struct wallpaper_drawn *d) {
	if (d->buffer) {
		wlr_buffer_drop(d->buffer);
	}
	if (d->blurred) {
		wlr_buffer_drop(d->blurred);
	}
	*d = (struct wallpaper_drawn){0};
}

/* Forget what was drawn. The buffer on screen stays, for the glass over it
 * to blur, but is never taken for a new one. */
static void forget_drawn(struct wallpaper_output *wo) {
	for (int i = 0; i < WALLPAPER_KEEP; i++) {
		struct wallpaper_drawn *d = &wo->drawn[i];
		if (d->buffer && d->buffer == wo->node->buffer) {
			d->key[0] = '\0';
			d->used = 0;
		} else {
			drop_drawn(d);
		}
	}
}

/* The buffer drawn earlier for these, or a new one. draw_it false: NULL
 * instead of a new one. */
static struct wlr_buffer *find_or_draw(struct visiwm_server *server,
		struct wallpaper_output *wo, int w, int h,
		const struct wallpaper_props *p, bool draw_it) {
	char key[sizeof(wo->drawn[0].key)];
	snprintf(key, sizeof(key), "%dx%d %d %.4f %.4f %.4f %.4f %.4f %s", w, h,
		(int)p->mode, p->focus[0], p->focus[1], p->color.r, p->color.g,
		p->color.b, p->image ? p->image : "");
	struct wallpaper_drawn *slot = &wo->drawn[0];
	for (int i = 0; i < WALLPAPER_KEEP; i++) {
		struct wallpaper_drawn *d = &wo->drawn[i];
		if (d->buffer && strcmp(d->key, key) == 0) {
			d->used = ++use_count;
			return d->buffer;
		}
		if (slot->buffer && (!d->buffer || d->used < slot->used)) {
			slot = d;
		}
	}
	if (!draw_it) {
		return NULL;
	}
	drop_drawn(slot);
	slot->buffer = draw(server, w, h, p);
	snprintf(slot->key, sizeof(slot->key), "%s", key);
	slot->used = ++use_count;
	return slot->buffer;
}

/* What monitor wo is to show, or NULL if its picture is still being
 * decoded. A slideshow's picture that can't be read is passed over. */
static struct wlr_buffer *get_buffer(struct visiwm_server *server,
		struct wallpaper_output *wo, int w, int h,
		struct wallpaper_props *p, struct wallpaper_show *show) {
	while (true) {
		if (show && p->image && failed(server, p->image) &&
				show->tries < SHOW_MAX_TRIES) {
			show->tries++;
			show_advance(show);
			p->image = show->current;
			continue;
		}
		bool ready = !p->image || find_image(server, p->image);
		struct wlr_buffer *b = find_or_draw(server, wo, w, h, p, ready);
		if (b || load_image(server, p->image)) {
			return b;
		}
	}
}

static void end_fade(struct wallpaper_output *wo) {
	wo->fade_ms = 0;
	wlr_scene_buffer_set_opacity(wo->node, 1);
	if (wo->old) {
		node_show_buffer(wo->old, NULL, NULL);
		wlr_scene_node_set_enabled(&wo->old->node, false);
	}
}

static int fade_tick(void *data) {
	struct visiwm_server *server = data;
	int64_t now = now_ms();
	bool running = false;
	struct visiwm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		struct wallpaper_output *wo = output->wallpaper;
		if (!wo || !wo->fade_ms) {
			continue;
		}
		double t = (double)(now - wo->fade_start) / (double)wo->fade_ms;
		if (t >= 1) {
			end_fade(wo);
		} else {
			/* Smoothstep: no jolt at either end. */
			wlr_scene_buffer_set_opacity(wo->node,
				(float)(t * t * (3 - 2 * t)));
			running = true;
		}
	}
	if (running) {
		wl_event_source_timer_update(server->wallpaper_fade_timer,
			FADE_TICK_MS);
	}
	return 0;
}

/* Show b, crossfading from what's shown over fade seconds. */
static void show_buffer(struct visiwm_server *server,
		struct wallpaper_output *wo, struct wlr_buffer *b, double fade,
		const struct wlr_box *box) {
	struct wlr_buffer *was = wo->node->buffer;
	if (fade <= 0 || !was || was == b || !wo->node->node.enabled) {
		if (was != b || wo->fade_ms) {
			end_fade(wo);
		}
		node_show_buffer(wo->node, b, NULL);
		return;
	}
	if (!wo->old) {
		wo->old = wlr_scene_buffer_create(server->wallpaper_tree, NULL);
		wlr_scene_node_place_below(&wo->old->node, &wo->node->node);
	}
	node_show_buffer(wo->old, was, NULL);
	wlr_scene_buffer_set_dest_size(wo->old, box->width, box->height);
	wlr_scene_node_set_position(&wo->old->node, box->x, box->y);
	wlr_scene_node_set_enabled(&wo->old->node, true);
	node_show_buffer(wo->node, b, NULL);
	wlr_scene_buffer_set_opacity(wo->node, 0);
	wo->fade_start = now_ms();
	wo->fade_ms = (int64_t)(fade * 1000);
	if (!server->wallpaper_fade_timer) {
		server->wallpaper_fade_timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(server->wl_display), fade_tick,
			server);
	}
	wl_event_source_timer_update(server->wallpaper_fade_timer, FADE_TICK_MS);
}

/* The picture to draw: the Image, or a slideshow's current one. */
static const char *picture(struct visiwm_server *server,
		const struct wallpaper_props *p, struct wallpaper_show **show) {
	*show = NULL;
	if (!p->image || !is_folder(p->image)) {
		return p->image;
	}
	*show = get_show(server, p);
	return (*show)->current;
}

static void arrange(struct visiwm_server *server, double fade) {
	for (size_t i = 0; i < server->nwallpaper_loads; i++) {
		server->wallpaper_loads[i]->wanted = false;
	}
	struct visiwm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		struct wlr_box box;
		wlr_output_layout_get_box(server->output_layout, output->wlr_output,
			&box);
		struct wallpaper_output *wo = output->wallpaper;
		if (wlr_box_empty(&box) || !output->wlr_output->enabled) {
			if (wo) {
				end_fade(wo);
				wlr_scene_node_set_enabled(&wo->node->node, false);
				wo->waiting = false;
			}
			continue;
		}
		if (fade == FADE_AS_ASKED && (!wo || !wo->waiting)) {
			continue; /* has what it wants; let a crossfade run on */
		}
		if (!wo) {
			wo = output->wallpaper = calloc(1, sizeof(*wo));
			wo->node = wlr_scene_buffer_create(server->wallpaper_tree, NULL);
		}
		int w, h;
		wlr_output_transformed_resolution(output->wlr_output, &w, &h);
		struct wallpaper_props p = wallpaper_resolve(
			&server->settings.wallpaper, server->theme,
			output->wlr_output->name, server->workspace);
		struct wallpaper_show *show;
		p.image = picture(server, &p, &show);
		struct wlr_buffer *b = get_buffer(server, wo, w, h, &p, show);
		double how = fade == FADE_AS_ASKED ? wo->waiting_fade : fade;
		wo->waiting = !b;
		wo->waiting_fade = how;
		if (!b && !wo->node->buffer) {
			p.image = NULL;
			b = find_or_draw(server, wo, w, h, &p, true);
		}
		wlr_scene_buffer_set_dest_size(wo->node, box.width, box.height);
		wlr_scene_node_set_position(&wo->node->node, box.x, box.y);
		if (b) {
			show_buffer(server, wo, b, how, &box);
			for (int i = 0; i < WALLPAPER_KEEP; i++) {
				if (!wo->drawn[i].key[0] && wo->drawn[i].buffer != b) {
					drop_drawn(&wo->drawn[i]); /* from before a reload */
				}
			}
		}
		wlr_scene_node_set_enabled(&wo->node->node, true);
	}
	drop_images(server, false);
	drop_loads(server, false);
	lock_draw_covers(server);
}

/* A copy of src shrunk by a whole factor and blurred, radius in src's
 * pixels. Shrinking first keeps it cheap: the scene scales it back up,
 * and a blur hides the lost detail. */
static struct wlr_buffer *blur_copy(cairo_surface_t *src, int radius) {
	int w = cairo_image_surface_get_width(src);
	int h = cairo_image_surface_get_height(src);
	int f = radius / 4 > 1 ? radius / 4 : 1;
	if (f > 16) {
		f = 16;
	}
	int sw = (w + f - 1) / f, sh = (h + f - 1) / f;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		sw, sh);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(s);
		return NULL;
	}
	cairo_t *cr = cairo_create(s);
	cairo_scale(cr, (double)sw / w, (double)sh / h);
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_flush(s);
	int r = (radius + f / 2) / f;
	blur_pixels((uint32_t *)cairo_image_surface_get_data(s), sw, sh,
		cairo_image_surface_get_stride(s), r < 1 ? 1 : r);
	cairo_surface_mark_dirty(s);
	struct wlr_buffer *b = buffer_from_cairo(s);
	cairo_surface_destroy(s);
	return b;
}

struct wlr_buffer *wallpaper_blurred(struct visiwm_output *output,
		int radius) {
	struct wallpaper_output *wo = output->wallpaper;
	if (!wo || radius < 1 || !wo->node->node.enabled || !wo->node->buffer) {
		return NULL;
	}
	for (int i = 0; i < WALLPAPER_KEEP; i++) {
		struct wallpaper_drawn *d = &wo->drawn[i];
		if (d->buffer != wo->node->buffer) {
			continue;
		}
		if (d->blurred && d->blur_radius == radius) {
			return d->blurred;
		}
		if (d->blurred) {
			wlr_buffer_drop(d->blurred);
		}
		cairo_surface_t *src = cairo_from_buffer(d->buffer);
		/* The radius is in logical pixels; the picture is drawn in the
		 * monitor's own. */
		double scale = output->wlr_output->scale > 0 ?
			output->wlr_output->scale : 1;
		d->blurred = src ? blur_copy(src, (int)lround(radius * scale)) : NULL;
		d->blur_radius = radius;
		return d->blurred;
	}
	return NULL;
}

struct wlr_buffer *wallpaper_shown(struct visiwm_output *output) {
	struct wallpaper_output *wo = output->wallpaper;
	return wo && wo->node->node.enabled ? wo->node->buffer : NULL;
}

void wallpaper_arrange(struct visiwm_server *server) {
	arrange(server, 0);
}

void wallpaper_reload(struct visiwm_server *server) {
	drop_loads(server, true);
	drop_images(server, true);
	drop_shows(server);
	struct visiwm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wallpaper) {
			forget_drawn(output->wallpaper);
		}
	}
	wallpaper_arrange(server);
}

void wallpaper_finish(struct visiwm_server *server) {
	struct visiwm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		wallpaper_output_gone(output);
	}
	drop_loads(server, true);
	drop_images(server, true);
	drop_shows(server);
	if (server->wallpaper_fade_timer) {
		wl_event_source_remove(server->wallpaper_fade_timer);
		server->wallpaper_fade_timer = NULL;
	}
}

void wallpaper_output_gone(struct visiwm_output *output) {
	struct wallpaper_output *wo = output->wallpaper;
	if (!wo) {
		return;
	}
	wlr_scene_node_destroy(&wo->node->node);
	if (wo->old) {
		wlr_scene_node_destroy(&wo->old->node);
	}
	for (int i = 0; i < WALLPAPER_KEEP; i++) {
		drop_drawn(&wo->drawn[i]);
	}
	free(wo);
	output->wallpaper = NULL;
}

size_t wallpaper_describe(struct visiwm_server *server,
		struct visiwm_output *output, char *out, size_t len) {
	struct wallpaper_props p = wallpaper_resolve(&server->settings.wallpaper,
		server->theme, output->wlr_output->name, server->workspace);
	struct wallpaper_show *show;
	const char *dir = p.image;
	p.image = picture(server, &p, &show);
	bool shown = p.image && !failed(server, p.image);
	char extra[4200] = "";
	if (show) {
		snprintf(extra, sizeof(extra), " slideshow=%s", dir);
	}
	return (size_t)snprintf(out, len, "%s mode=%s color=#%02x%02x%02x "
		"image=%s%s%s", output->wlr_output->name,
		wallpaper_mode_names[p.mode], (int)lround(p.color.r * 255),
		(int)lround(p.color.g * 255), (int)lround(p.color.b * 255),
		p.image ? p.image : "none", p.image && !shown ? " (unreadable)" :
		p.image && find_load(server, p.image) ? " (loading)" : "",
		extra);
}

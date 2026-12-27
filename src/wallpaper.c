// SPDX-License-Identifier: GPL-2.0-or-later
/* Wallpapers on screen: one buffer per monitor, in a tree under layer-shell's
 * background layer, so a wallpaper program such as swaybg covers it. Each
 * monitor keeps the last few it drew, so switching workspaces doesn't redraw
 * them. A picture is decoded only to draw, and let go after, so a big one
 * doesn't stay in memory; one that can't be read is remembered until the
 * next reload, to log it once. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>
#include "cairo_buffer.h"
#include "image.h"
#include "server.h"
#include "wallpaper.h"

struct wallpaper_image {
	char *path;
	cairo_surface_t *surface; /* NULL: it couldn't be read */
};

/* What a drawn buffer shows, to find it again. */
struct wallpaper_drawn {
	char key[4200];
	struct wlr_buffer *buffer;
	uint64_t used;
};

struct wallpaper_output {
	struct wlr_scene_buffer *node;
	struct wallpaper_drawn drawn[WALLPAPER_KEEP];
};

static uint64_t use_count;

static cairo_surface_t *get_image(struct trinitywm_server *server,
		const char *path) {
	for (size_t i = 0; i < server->nwallpaper_images; i++) {
		if (strcmp(server->wallpaper_images[i].path, path) == 0) {
			return server->wallpaper_images[i].surface;
		}
	}
	char err[256];
	cairo_surface_t *s = image_load(path, WALLPAPER_MAX_SIDE, err,
		sizeof(err));
	if (!s) {
		wlr_log(WLR_ERROR, "Wallpaper \"%s\": %s; showing the colour "
			"instead", path, err);
	}
	server->wallpaper_images = realloc(server->wallpaper_images,
		(server->nwallpaper_images + 1) * sizeof(*server->wallpaper_images));
	server->wallpaper_images[server->nwallpaper_images++] =
		(struct wallpaper_image){ strdup(path), s };
	return s;
}

/* Let go of the pictures decoded, keeping the ones that failed. */
static void drop_images(struct trinitywm_server *server, bool failed_too) {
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

static bool failed(struct trinitywm_server *server, const char *path) {
	for (size_t i = 0; i < server->nwallpaper_images; i++) {
		if (strcmp(server->wallpaper_images[i].path, path) == 0) {
			return !server->wallpaper_images[i].surface;
		}
	}
	return false;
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
		/* PAD, so a scaled edge doesn't fade into the colour. */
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

static struct wlr_buffer *draw(struct trinitywm_server *server, int w, int h,
		const struct wallpaper_props *p) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		w, h);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, p->colour.r, p->colour.g, p->colour.b);
	cairo_paint(cr);
	cairo_surface_t *img = p->image ? get_image(server, p->image) : NULL;
	if (img) {
		paint_image(cr, img, w, h, p);
	}
	cairo_destroy(cr);
	struct wlr_buffer *b = buffer_from_cairo(s);
	cairo_surface_destroy(s);
	return b;
}

static void forget_drawn(struct wallpaper_output *wo) {
	for (int i = 0; i < WALLPAPER_KEEP; i++) {
		if (wo->drawn[i].buffer) {
			wlr_buffer_drop(wo->drawn[i].buffer);
		}
		wo->drawn[i] = (struct wallpaper_drawn){0};
	}
}

static struct wlr_buffer *find_or_draw(struct trinitywm_server *server,
		struct wallpaper_output *wo, int w, int h,
		const struct wallpaper_props *p) {
	char key[sizeof(wo->drawn[0].key)];
	snprintf(key, sizeof(key), "%dx%d %d %.4f %.4f %.4f %.4f %.4f %s", w, h,
		(int)p->mode, p->focus[0], p->focus[1], p->colour.r, p->colour.g,
		p->colour.b, p->image ? p->image : "");
	struct wallpaper_drawn *slot = &wo->drawn[0];
	for (int i = 0; i < WALLPAPER_KEEP; i++) {
		struct wallpaper_drawn *d = &wo->drawn[i];
		if (d->buffer && strcmp(d->key, key) == 0) {
			d->used = ++use_count;
			return d->buffer;
		}
		if (!d->buffer || d->used < slot->used) {
			slot = d;
		}
		if (!slot->buffer) {
			break;
		}
	}
	if (slot->buffer) {
		wlr_buffer_drop(slot->buffer);
	}
	slot->buffer = draw(server, w, h, p);
	snprintf(slot->key, sizeof(slot->key), "%s", key);
	slot->used = ++use_count;
	return slot->buffer;
}

void wallpaper_arrange(struct trinitywm_server *server) {
	struct trinitywm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		struct wlr_box box;
		wlr_output_layout_get_box(server->output_layout, output->wlr_output,
			&box);
		struct wallpaper_output *wo = output->wallpaper;
		if (wlr_box_empty(&box) || !output->wlr_output->enabled) {
			if (wo) {
				wlr_scene_node_set_enabled(&wo->node->node, false);
			}
			continue;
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
		wlr_scene_buffer_set_buffer(wo->node,
			find_or_draw(server, wo, w, h, &p));
		wlr_scene_buffer_set_dest_size(wo->node, box.width, box.height);
		wlr_scene_node_set_position(&wo->node->node, box.x, box.y);
		wlr_scene_node_set_enabled(&wo->node->node, true);
	}
	drop_images(server, false);
}

void wallpaper_reload(struct trinitywm_server *server) {
	drop_images(server, true);
	struct trinitywm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wallpaper) {
			forget_drawn(output->wallpaper);
		}
	}
	wallpaper_arrange(server);
}

void wallpaper_finish(struct trinitywm_server *server) {
	struct trinitywm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		wallpaper_output_gone(output);
	}
	drop_images(server, true);
}

void wallpaper_output_gone(struct trinitywm_output *output) {
	struct wallpaper_output *wo = output->wallpaper;
	if (!wo) {
		return;
	}
	wlr_scene_node_destroy(&wo->node->node);
	forget_drawn(wo);
	free(wo);
	output->wallpaper = NULL;
}

size_t wallpaper_describe(struct trinitywm_server *server,
		struct trinitywm_output *output, char *out, size_t len) {
	struct wallpaper_props p = wallpaper_resolve(&server->settings.wallpaper,
		server->theme, output->wlr_output->name, server->workspace);
	bool shown = p.image && !failed(server, p.image);
	return (size_t)snprintf(out, len, "%s mode=%s colour=#%02x%02x%02x "
		"image=%s%s", output->wlr_output->name,
		wallpaper_mode_names[p.mode], (int)lround(p.colour.r * 255),
		(int)lround(p.colour.g * 255), (int)lround(p.colour.b * 255),
		p.image ? p.image : "none", p.image && !shown ? " (unreadable)" : "");
}

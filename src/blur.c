// SPDX-License-Identifier: GPL-2.0-or-later
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <cairo.h>
#include <pixman.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include "blur.h"
#include "blur_math.h"
#include "cairo_buffer.h"
#include "ctl.h"
#include "frame.h"
#include "server.h"

/* Past this many rectangles a picture's glass is worked in coarser blocks:
 * each is a scene node. */
#define MAX_RECTS 96

struct glass {
	struct wl_list link;            /* glasses */
	struct wlr_scene_buffer *node;
	struct wl_listener destroy;
	pixman_region32_t region;       /* logical, from the node's corner */
	struct wlr_scene_tree *backdrop; /* just under node; NULL until needed */
	struct wl_listener backdrop_destroy;
	struct wlr_scene_buffer **pieces;
	size_t npieces, cap;
	bool seen;
};

static struct wl_list glasses = {&glasses, &glasses};
static struct trinitywm_server *the_server;

/* The frost's one pixel, and the colour it was made for. */
static struct wlr_buffer *frost_buffer;
static struct theme_colour frost_colour;

static bool backdrop_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	(void)buffer, (void)sx, (void)sy;
	return false;
}

static void handle_backdrop_destroy(struct wl_listener *listener,
		void *data) {
	(void)data;
	struct glass *g = wl_container_of(listener, g, backdrop_destroy);
	wl_list_remove(&g->backdrop_destroy.link);
	g->backdrop = NULL;
	free(g->pieces);
	g->pieces = NULL;
	g->npieces = g->cap = 0;
}

static void glass_free(struct glass *g) {
	wl_list_remove(&g->link);
	wl_list_remove(&g->destroy.link);
	if (g->backdrop) {
		/* Its own listener tidies up after it. */
		wlr_scene_node_destroy(&g->backdrop->node);
	}
	pixman_region32_fini(&g->region);
	free(g);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct glass *g = wl_container_of(listener, g, destroy);
	glass_free(g);
}

static struct glass *find(const struct wlr_scene_buffer *node) {
	struct glass *g;
	wl_list_for_each(g, &glasses, link) {
		if (g->node == node) {
			return g;
		}
	}
	return NULL;
}

/* Whether the theme asks for blur, and whether the user lets it. */
static bool wanted(const struct trinitywm_server *server) {
	return server && server->theme && server->theme->blur.radius > 0;
}

static bool active(const struct trinitywm_server *server) {
	return wanted(server) && server->settings.blur;
}

void blur_init(struct trinitywm_server *server) {
	the_server = server;
}

void blur_glass_drawn(struct wlr_scene_buffer *node,
		const struct wlr_box *hole) {
	struct trinitywm_server *server = the_server;
	struct glass *g = find(node);
	if (!g) {
		g = calloc(1, sizeof(*g));
		g->node = node;
		pixman_region32_init(&g->region);
		g->destroy.notify = handle_destroy;
		wl_signal_add(&node->node.events.destroy, &g->destroy);
		wl_list_insert(&glasses, &g->link);
	}
	pixman_region32_clear(&g->region);
	cairo_surface_t *s = cairo_from_buffer(node->buffer);
	/* Found even with the user's setting off, so turning it on in a
	 * reload needs no redraw. */
	if (!s || !wanted(server)) {
		return;
	}
	int w = cairo_image_surface_get_width(s);
	int h = cairo_image_surface_get_height(s);
	int lw = node->dst_width > 0 ? node->dst_width : w;
	int lh = node->dst_height > 0 ? node->dst_height : h;
	if (w < 1 || h < 1) {
		return;
	}
	cairo_surface_flush(s);
	pixman_region32_t px;
	blur_glass_region_max(&px, cairo_image_surface_get_data(s), w, h,
		cairo_image_surface_get_stride(s),
		(server->theme->blur.glass * 255 + 50) / 100, MAX_RECTS);
	/* Into logical pixels, rounding outwards. */
	int n;
	const pixman_box32_t *b = pixman_region32_rectangles(&px, &n);
	for (int i = 0; i < n; i++) {
		int x1 = (int)floor((double)b[i].x1 * lw / w);
		int y1 = (int)floor((double)b[i].y1 * lh / h);
		int x2 = (int)ceil((double)b[i].x2 * lw / w);
		int y2 = (int)ceil((double)b[i].y2 * lh / h);
		pixman_region32_union_rect(&g->region, &g->region, x1, y1,
			(unsigned)(x2 - x1), (unsigned)(y2 - y1));
	}
	pixman_region32_fini(&px);
	/* What a window shows is the window's own business: blur touches
	 * only what TrinityWM draws. */
	if (hole && hole->width > 0 && hole->height > 0) {
		pixman_region32_t cut;
		pixman_region32_init_rect(&cut, hole->x, hole->y,
			(unsigned)hole->width, (unsigned)hole->height);
		pixman_region32_subtract(&g->region, &g->region, &cut);
		pixman_region32_fini(&cut);
	}
}

/* ---- Laying the pieces out ---------------------------------------------- */

static struct wlr_buffer *get_frost(const struct theme_colour *c) {
	if (frost_buffer && frost_colour.r == c->r && frost_colour.g == c->g &&
			frost_colour.b == c->b && frost_colour.a == c->a) {
		return frost_buffer;
	}
	if (frost_buffer) {
		wlr_buffer_drop(frost_buffer);
	}
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, c->r, c->g, c->b, c->a);
	cairo_paint(cr);
	cairo_destroy(cr);
	frost_buffer = buffer_from_cairo(s);
	cairo_surface_destroy(s);
	frost_colour = *c;
	return frost_buffer;
}

/* Piece i of g, made if need be, showing buffer over box (from g's
 * corner), src from it (NULL: all of it). */
static void piece(struct glass *g, size_t i, struct wlr_buffer *buffer,
		const pixman_box32_t *box, const struct wlr_fbox *src) {
	if (!g->backdrop) {
		g->backdrop = wlr_scene_tree_create(g->node->node.parent);
		g->backdrop_destroy.notify = handle_backdrop_destroy;
		wl_signal_add(&g->backdrop->node.events.destroy,
			&g->backdrop_destroy);
	}
	if (i == g->cap) {
		size_t cap = g->cap ? g->cap * 2 : 8;
		struct wlr_scene_buffer **p = realloc(g->pieces, sizeof(*p) * cap);
		if (!p) {
			return;
		}
		g->pieces = p;
		g->cap = cap;
	}
	if (i == g->npieces) {
		struct wlr_scene_buffer *b = wlr_scene_buffer_create(g->backdrop,
			NULL);
		b->point_accepts_input = backdrop_accepts_input;
		g->pieces[g->npieces++] = b;
	}
	struct wlr_scene_buffer *b = g->pieces[i];
	if (b->buffer != buffer) {
		wlr_scene_buffer_set_buffer(b, buffer);
	}
	wlr_scene_buffer_set_source_box(b, src);
	wlr_scene_buffer_set_dest_size(b, box->x2 - box->x1, box->y2 - box->y1);
	wlr_scene_node_set_position(&b->node, box->x1, box->y1);
	wlr_scene_node_set_enabled(&b->node, true);
}

static void hide_from(struct glass *g, size_t n) {
	for (size_t i = n; i < g->npieces; i++) {
		wlr_scene_node_set_enabled(&g->pieces[i]->node, false);
	}
}

struct walk {
	struct trinitywm_server *server;
	bool active;
	pixman_region32_t covered;  /* anything but the desktop, so far */
};

/* g's picture is at x, y in the layout, over what's covered so far. */
static void lay_out(struct walk *w, struct glass *g, int x, int y) {
	g->seen = true;
	size_t n = 0;
	if (!w->active || !pixman_region32_not_empty(&g->region)) {
		hide_from(g, 0);
		return;
	}
	const struct theme *theme = w->server->theme;
	pixman_region32_t glass, clear, frosted;
	pixman_region32_init(&glass);
	pixman_region32_copy(&glass, &g->region);
	pixman_region32_translate(&glass, x, y);
	pixman_region32_init(&clear);
	pixman_region32_subtract(&clear, &glass, &w->covered);

	struct trinitywm_output *output;
	wl_list_for_each(output, &w->server->outputs, link) {
		struct wlr_buffer *blurred = wallpaper_blurred(output,
			theme->blur.radius);
		struct wlr_box box;
		wlr_output_layout_get_box(w->server->output_layout,
			output->wlr_output, &box);
		if (!blurred || wlr_box_empty(&box)) {
			continue;
		}
		pixman_region32_t part;
		pixman_region32_init(&part);
		pixman_region32_intersect_rect(&part, &clear, box.x, box.y,
			(unsigned)box.width, (unsigned)box.height);
		double fx = (double)blurred->width / box.width;
		double fy = (double)blurred->height / box.height;
		int nr;
		const pixman_box32_t *r = pixman_region32_rectangles(&part, &nr);
		for (int i = 0; i < nr; i++) {
			struct wlr_fbox src = {
				(r[i].x1 - box.x) * fx, (r[i].y1 - box.y) * fy,
				(r[i].x2 - r[i].x1) * fx, (r[i].y2 - r[i].y1) * fy,
			};
			pixman_box32_t at = {r[i].x1 - x, r[i].y1 - y, r[i].x2 - x,
				r[i].y2 - y};
			piece(g, n++, blurred, &at, &src);
		}
		pixman_region32_fini(&part);
	}

	if (theme->blur.frost.a > 0) {
		struct wlr_buffer *frost = get_frost(&theme->blur.frost);
		pixman_region32_init(&frosted);
		pixman_region32_intersect(&frosted, &glass, &w->covered);
		int nr;
		const pixman_box32_t *r = pixman_region32_rectangles(&frosted, &nr);
		for (int i = 0; i < nr; i++) {
			pixman_box32_t at = {r[i].x1 - x, r[i].y1 - y, r[i].x2 - x,
				r[i].y2 - y};
			piece(g, n++, frost, &at, NULL);
		}
		pixman_region32_fini(&frosted);
	}
	pixman_region32_fini(&clear);
	pixman_region32_fini(&glass);
	hide_from(g, n);

	if (g->backdrop) {
		struct wlr_scene_node *bn = &g->backdrop->node;
		struct wlr_scene_node *gn = &g->node->node;
		if (bn->parent != gn->parent) {
			wlr_scene_node_reparent(bn, gn->parent);
		}
		if (bn->link.next != &gn->link) {
			wlr_scene_node_place_below(bn, gn);
		}
		wlr_scene_node_set_position(bn, gn->x, gn->y);
		wlr_scene_node_set_enabled(bn, true);
	}
}

static void cover(struct walk *w, int x, int y, int width, int height) {
	if (width > 0 && height > 0) {
		pixman_region32_union_rect(&w->covered, &w->covered, x, y,
			(unsigned)width, (unsigned)height);
	}
}

/* Each node in the order it is drawn, bottom first. */
static void walk_node(struct walk *w, struct wlr_scene_node *node, int x,
		int y) {
	if (!node->enabled) {
		return;
	}
	x += node->x;
	y += node->y;
	switch (node->type) {
	case WLR_SCENE_NODE_TREE: {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		/* Our own wallpaper is the desktop: the one thing glass may
		 * show blurred. */
		if (tree == w->server->wallpaper_tree) {
			return;
		}
		struct wlr_scene_node *child;
		wl_list_for_each(child, &tree->children, link) {
			walk_node(w, child, x, y);
		}
		break;
	}
	case WLR_SCENE_NODE_RECT: {
		struct wlr_scene_rect *rect = wlr_scene_rect_from_node(node);
		if (rect->color[3] > 0) {
			cover(w, x, y, rect->width, rect->height);
		}
		break;
	}
	case WLR_SCENE_NODE_BUFFER: {
		struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(node);
		/* Backdrops and soft shadows hide nothing behind them. */
		if (b->point_accepts_input == backdrop_accepts_input ||
				frame_buffer_is_shadow(b)) {
			return;
		}
		struct glass *g = find(b);
		if (g) {
			lay_out(w, g, x, y);
		}
		int width = b->dst_width, height = b->dst_height;
		if (width <= 0 && b->buffer) {
			width = b->buffer->width;
			height = b->buffer->height;
		}
		if (b->buffer) {
			cover(w, x, y, width, height);
		}
		break;
	}
	}
}

void blur_update(struct trinitywm_server *server) {
	struct glass *g;
	wl_list_for_each(g, &glasses, link) {
		g->seen = false;
	}
	struct walk w = {.server = server, .active = active(server)};
	pixman_region32_init(&w.covered);
	walk_node(&w, &server->scene->tree.node, 0, 0);
	pixman_region32_fini(&w.covered);
	/* Hidden ones, under a tree that's off: their backdrop goes too. */
	wl_list_for_each(g, &glasses, link) {
		if (!g->seen && g->backdrop) {
			wlr_scene_node_set_enabled(&g->backdrop->node, false);
		}
	}
}

void blur_describe(struct trinitywm_server *server, struct ctl_reply *reply) {
	blur_update(server);
	ctl_printf(reply, "blur %s radius=%d\n", active(server) ? "on" : "off",
		wanted(server) ? server->theme->blur.radius : 0);
	struct glass *g;
	wl_list_for_each_reverse(g, &glasses, link) {
		if (!g->seen || !pixman_region32_not_empty(&g->region)) {
			continue;
		}
		int lx, ly;
		wlr_scene_node_coords(&g->node->node, &lx, &ly);
		size_t wall = 0, frost = 0;
		for (size_t i = 0; g->backdrop && g->backdrop->node.enabled &&
				i < g->npieces; i++) {
			struct wlr_scene_buffer *b = g->pieces[i];
			if (b->node.enabled) {
				b->buffer == frost_buffer ? frost++ : wall++;
			}
		}
		ctl_printf(reply, "%d,%d %dx%d wallpaper=%zu frost=%zu\n", lx, ly,
			g->node->dst_width, g->node->dst_height, wall, frost);
	}
}

void blur_finish(void) {
	struct glass *g, *tmp;
	wl_list_for_each_safe(g, tmp, &glasses, link) {
		glass_free(g);
	}
	if (frost_buffer) {
		wlr_buffer_drop(frost_buffer);
		frost_buffer = NULL;
	}
}

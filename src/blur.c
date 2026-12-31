// SPDX-License-Identifier: GPL-2.0-or-later
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <cairo.h>
#include <pixman.h>
#include <wayland-server-core.h>
#include <drm_fourcc.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/interface.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>
#include "blur.h"
#include "blur_math.h"
#include "cairo_buffer.h"
#include "ctl.h"
#include "frame.h"
#include "server.h"

/* Past this many rectangles a picture's glass is worked in coarser blocks:
 * each is a scene node. */
#define MAX_RECTS BLUR_MAX_RECTS

/* Live blur works at 1/LIVE_DOWN of logical size, then halves that up to
 * LIVE_LEVELS times and doubles it back: each halving and doubling is a
 * bilinear draw, which blurs. */
#define LIVE_DOWN 2
#define LIVE_LEVELS 5
#define LIVE_MAX_SIDE 2048

/* What live blur keeps for one glass picture. */
struct live {
	struct wlr_buffer *level[LIVE_LEVELS + 1]; /* [0]: what is shown */
	int w[LIVE_LEVELS + 1], h[LIVE_LEVELS + 1];
	int levels;                     /* how many halvings */
	struct wlr_box area;            /* layout: what level[0] covers */
	int radius;                     /* what it was blurred for */
	bool ok;                        /* level[0] holds a blurred picture */
};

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

	/* Found by the walk, each update: where the picture is in the layout,
	 * where its glass has only the desktop behind it (clear) and where
	 * anything else (covered), and how much was drawn before it. */
	int lx, ly, width, height;
	pixman_region32_t clear, covered;
	size_t drawn_before;
	struct live live;
};

static struct wl_list glasses = {&glasses, &glasses};
static struct visiwm_server *the_server;
static unsigned long captures;  /* live blurs drawn, for visiwm-ctl */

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
	pixman_region32_fini(&g->clear);
	pixman_region32_fini(&g->covered);
	for (int i = 0; i <= LIVE_LEVELS; i++) {
		if (g->live.level[i]) {
			wlr_buffer_drop(g->live.level[i]);
		}
	}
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
static bool wanted(const struct visiwm_server *server) {
	return server && server->theme && server->theme->blur.radius > 0;
}

static bool active(const struct visiwm_server *server) {
	return wanted(server) && server->settings.blur;
}

/* The format live blur draws in, which the renderer can both draw into and
 * read back as a texture; NULL if there's none, and live blur stays off. */
static struct wlr_drm_format_set live_formats;
static const struct wlr_drm_format *live_format;

static void find_live_format(struct wlr_renderer *renderer) {
	/* wlroots has no public way to ask what it can draw into. The private
	 * part is stable within wlroots 0.19, which meson pins. */
	const struct wlr_renderer_impl *impl = renderer->WLR_PRIVATE.impl;
	const struct wlr_drm_format_set *render = impl->get_render_formats ?
		impl->get_render_formats(renderer) : NULL;
	if (!render) {
		return;
	}
	const struct wlr_drm_format_set *tex =
		wlr_renderer_get_texture_formats(renderer, WLR_BUFFER_CAP_DMABUF);
	if (tex && tex->len > 0) {
		if (!wlr_drm_format_set_intersect(&live_formats, render, tex)) {
			return;
		}
	} else {
		/* No dmabufs (pixman): what it draws into, it reads. */
		struct wlr_drm_format_set none = {0};
		if (!wlr_drm_format_set_union(&live_formats, render, &none)) {
			return;
		}
	}
	live_format = wlr_drm_format_set_get(&live_formats, DRM_FORMAT_ARGB8888);
	if (!live_format) {
		live_format = wlr_drm_format_set_get(&live_formats,
			DRM_FORMAT_XRGB8888);
	}
}

/* Set once live blur has failed: from then on, step 1. */
static bool live_broken;

static void live_failed(const char *what) {
	if (!live_broken) {
		wlr_log(WLR_ERROR, "Live blur: %s; blurring only the wallpaper "
			"from now on", what);
	}
	live_broken = true;
}

static bool live_wanted(const struct visiwm_server *server) {
	return active(server) && server->settings.live_blur && live_format &&
		!live_broken && server->renderer && server->allocator;
}

void blur_init(struct visiwm_server *server) {
	the_server = server;
	if (server->renderer) {
		find_live_format(server->renderer);
	}
	if (!live_format) {
		wlr_log(WLR_INFO, "Live blur: this renderer can't read back what "
			"it draws; glass blurs only the wallpaper");
	}
}

const struct wlr_drm_format *blur_draw_format(void) {
	return live_format;
}

/* node's glass, followed from now on if it wasn't yet. */
static struct glass *follow(struct wlr_scene_buffer *node) {
	struct glass *g = find(node);
	if (!g) {
		g = calloc(1, sizeof(*g));
		g->node = node;
		pixman_region32_init(&g->region);
		pixman_region32_init(&g->clear);
		pixman_region32_init(&g->covered);
		g->destroy.notify = handle_destroy;
		wl_signal_add(&node->node.events.destroy, &g->destroy);
		wl_list_insert(&glasses, &g->link);
	}
	return g;
}

void blur_glass_set(struct wlr_scene_buffer *node,
		const pixman_region32_t *region) {
	struct glass *g = follow(node);
	pixman_region32_copy(&g->region, region);
	if (pixman_region32_n_rects(&g->region) > MAX_RECTS) {
		/* Not ours to work out in coarser blocks: all of it. */
		pixman_box32_t e = *pixman_region32_extents(&g->region);
		pixman_region32_fini(&g->region);
		pixman_region32_init_rect(&g->region, e.x1, e.y1,
			(unsigned)(e.x2 - e.x1), (unsigned)(e.y2 - e.y1));
	}
}

void blur_glass_drawn(struct wlr_scene_buffer *node,
		const struct wlr_box *hole) {
	struct visiwm_server *server = the_server;
	struct glass *g = follow(node);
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
	 * only what VisiWM draws. */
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
 * corner), src from it (NULL: all of it). fresh: what buffer holds has
 * just been drawn again. */
static void piece(struct glass *g, size_t i, struct wlr_buffer *buffer,
		const pixman_box32_t *box, const struct wlr_fbox *src, bool fresh) {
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
		node_show_buffer(b, buffer, NULL);
	} else if (fresh) {
		pixman_region32_t all;
		pixman_region32_init_rect(&all, 0, 0, (unsigned)buffer->width,
			(unsigned)buffer->height);
		node_show_buffer(b, buffer, &all);
		pixman_region32_fini(&all);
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

/* ---- The walk ------------------------------------------------------------ */

/* One thing drawn, in drawing order: a node, or every piece of a glass
 * picture's backdrop. */
struct drawn {
	struct wlr_scene_node *node;  /* NULL: backdrop's pieces */
	struct glass *backdrop;
	int x, y;                     /* the node's place in the layout */
};

struct walk {
	struct visiwm_server *server;
	bool active;
	pixman_region32_t covered;  /* anything but the desktop, so far */
	struct drawn *drawn;
	size_t ndrawn, cap;
	struct glass **seen;
	size_t nseen, seen_cap;
};

static void add_drawn(struct walk *w, struct drawn d) {
	if (w->ndrawn == w->cap) {
		size_t cap = w->cap ? w->cap * 2 : 64;
		struct drawn *p = realloc(w->drawn, sizeof(*p) * cap);
		if (!p) {
			return;
		}
		w->drawn = p;
		w->cap = cap;
	}
	w->drawn[w->ndrawn++] = d;
}

static void cover(struct walk *w, int x, int y, int width, int height) {
	if (width > 0 && height > 0) {
		pixman_region32_union_rect(&w->covered, &w->covered, x, y,
			(unsigned)width, (unsigned)height);
	}
}

static void buffer_size(const struct wlr_scene_buffer *b, int *width,
		int *height) {
	*width = b->dst_width;
	*height = b->dst_height;
	if (*width <= 0 && b->buffer) {
		*width = b->buffer->width;
		*height = b->buffer->height;
	}
}

/* g's picture is at x, y in the layout, over what's covered so far. */
static void found(struct walk *w, struct glass *g, int x, int y) {
	g->seen = true;
	g->lx = x;
	g->ly = y;
	buffer_size(g->node, &g->width, &g->height);
	g->drawn_before = w->ndrawn;
	pixman_region32_copy(&g->clear, &g->region);
	pixman_region32_translate(&g->clear, x, y);
	pixman_region32_intersect(&g->covered, &g->clear, &w->covered);
	pixman_region32_subtract(&g->clear, &g->clear, &w->covered);
	if (w->nseen == w->seen_cap) {
		size_t cap = w->seen_cap ? w->seen_cap * 2 : 16;
		struct glass **p = realloc(w->seen, sizeof(*p) * cap);
		if (!p) {
			return;
		}
		w->seen = p;
		w->seen_cap = cap;
	}
	w->seen[w->nseen++] = g;
	/* Its backdrop is drawn just before it, whatever pieces it ends up
	 * with. */
	add_drawn(w, (struct drawn){.backdrop = g});
}

/* Each node in the order it is drawn, bottom first. desktop: under our
 * own wallpaper's tree, the one thing glass may show blurred. */
static void walk_node(struct walk *w, struct wlr_scene_node *node, int x,
		int y, bool desktop) {
	if (!node->enabled) {
		return;
	}
	x += node->x;
	y += node->y;
	switch (node->type) {
	case WLR_SCENE_NODE_TREE: {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		desktop = desktop || tree == w->server->wallpaper_tree;
		struct wlr_scene_node *child;
		wl_list_for_each(child, &tree->children, link) {
			walk_node(w, child, x, y, desktop);
		}
		break;
	}
	case WLR_SCENE_NODE_RECT: {
		struct wlr_scene_rect *rect = wlr_scene_rect_from_node(node);
		add_drawn(w, (struct drawn){.node = node, .x = x, .y = y});
		if (rect->color[3] > 0 && !desktop) {
			cover(w, x, y, rect->width, rect->height);
		}
		break;
	}
	case WLR_SCENE_NODE_BUFFER: {
		struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(node);
		/* Backdrops are drawn with their glass. */
		if (b->point_accepts_input == backdrop_accepts_input) {
			return;
		}
		struct glass *g = find(b);
		if (g) {
			found(w, g, x, y);
		}
		add_drawn(w, (struct drawn){.node = node, .x = x, .y = y});
		/* Soft shadows hide nothing behind them, nor does the start
		 * menu's shield. */
		if (desktop || !b->buffer || buffer_is_shadow(b) ||
				layer_buffer_is_clear(b)) {
			return;
		}
		int width, height;
		buffer_size(b, &width, &height);
		cover(w, x, y, width, height);
		break;
	}
	}
}

/* ---- Live blur ----------------------------------------------------------- */

/* Textures made just for one capture, destroyed once it's drawn. */
struct temps {
	struct wlr_texture *t[64];
	size_t n;
};

static void temps_free(struct temps *tt) {
	for (size_t i = 0; i < tt->n; i++) {
		wlr_texture_destroy(tt->t[i]);
	}
	tt->n = 0;
}

/* The texture the scene draws b with, or one made for the moment. */
static struct wlr_texture *texture_of(struct wlr_renderer *renderer,
		struct wlr_scene_buffer *b, struct temps *tt) {
	struct wlr_client_buffer *cb = wlr_client_buffer_get(b->buffer);
	if (cb && cb->texture) {
		return cb->texture;
	}
	/* The scene keeps one for each buffer node it has drawn. It's in the
	 * struct's private part, stable within wlroots 0.19, which meson
	 * pins. */
	if (b->WLR_PRIVATE.texture) {
		return b->WLR_PRIVATE.texture;
	}
	if (tt->n == sizeof(tt->t) / sizeof(tt->t[0])) {
		return NULL;
	}
	struct wlr_texture *t = wlr_texture_from_buffer(renderer, b->buffer);
	if (t) {
		tt->t[tt->n++] = t;
	}
	return t;
}

struct capture {
	struct wlr_renderer *renderer;
	struct wlr_render_pass *pass;
	struct wlr_box area;  /* layout */
	double scale;         /* capture pixels per logical pixel */
	int width, height;    /* capture pixels */
	struct temps temps;
};

/* A layout box into capture pixels; false if it's outside. */
static bool to_capture(const struct capture *c, double x, double y,
		double width, double height, struct wlr_box *out) {
	int x1 = (int)lround((x - c->area.x) * c->scale);
	int y1 = (int)lround((y - c->area.y) * c->scale);
	int x2 = (int)lround((x + width - c->area.x) * c->scale);
	int y2 = (int)lround((y + height - c->area.y) * c->scale);
	if (x2 <= 0 || y2 <= 0 || x1 >= c->width || y1 >= c->height ||
			x2 <= x1 || y2 <= y1) {
		return false;
	}
	*out = (struct wlr_box){x1, y1, x2 - x1, y2 - y1};
	return true;
}

static void draw_buffer(struct capture *c, struct wlr_scene_buffer *b,
		int x, int y) {
	if (!b->buffer || b->opacity <= 0) {
		return;
	}
	int width, height;
	buffer_size(b, &width, &height);
	struct wlr_box dst;
	if (!to_capture(c, x, y, width, height, &dst)) {
		return;
	}
	struct wlr_texture *t = texture_of(c->renderer, b, &c->temps);
	if (!t) {
		return;
	}
	float alpha = b->opacity;
	wlr_render_pass_add_texture(c->pass, &(struct wlr_render_texture_options){
		.texture = t,
		.src_box = b->src_box,
		.dst_box = dst,
		.alpha = &alpha,
		.transform = b->transform,
		.filter_mode = WLR_SCALE_FILTER_BILINEAR,
		.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
	});
}

static void draw_one(struct capture *c, const struct drawn *d) {
	if (d->backdrop) {
		struct glass *o = d->backdrop;
		if (!o->backdrop || !o->backdrop->node.enabled) {
			return;
		}
		for (size_t i = 0; i < o->npieces; i++) {
			struct wlr_scene_buffer *p = o->pieces[i];
			int x, y;
			if (p->node.enabled && wlr_scene_node_coords(&p->node, &x, &y)) {
				draw_buffer(c, p, x, y);
			}
		}
		return;
	}
	if (d->node->type == WLR_SCENE_NODE_RECT) {
		struct wlr_scene_rect *r = wlr_scene_rect_from_node(d->node);
		struct wlr_box dst;
		if (r->color[3] > 0 &&
				to_capture(c, d->x, d->y, r->width, r->height, &dst)) {
			wlr_render_pass_add_rect(c->pass, &(struct wlr_render_rect_options){
				.box = dst,
				.color = {r->color[0], r->color[1], r->color[2], r->color[3]},
			});
		}
		return;
	}
	draw_buffer(c, wlr_scene_buffer_from_node(d->node), d->x, d->y);
}

static void live_drop(struct live *l) {
	for (int i = 0; i <= LIVE_LEVELS; i++) {
		if (l->level[i]) {
			wlr_buffer_drop(l->level[i]);
			l->level[i] = NULL;
		}
	}
	l->ok = false;
}

/* Buffers for every level at these sizes, kept if they already are. */
static bool live_buffers(struct visiwm_server *server, struct live *l,
		int width, int height, int levels) {
	int w = width, h = height;
	for (int i = 0; i <= levels; i++) {
		if (l->level[i] && (l->w[i] != w || l->h[i] != h)) {
			wlr_buffer_drop(l->level[i]);
			l->level[i] = NULL;
		}
		if (!l->level[i]) {
			l->level[i] = wlr_allocator_create_buffer(server->allocator, w, h,
				live_format);
			if (!l->level[i]) {
				return false;
			}
			l->w[i] = w;
			l->h[i] = h;
		}
		w = (w + 1) / 2;
		h = (h + 1) / 2;
	}
	l->levels = levels;
	return true;
}

/* Draw level from into level to, scaled to fit. */
static bool live_scale(struct wlr_renderer *renderer, struct live *l,
		int from, int to) {
	struct wlr_texture *t = wlr_texture_from_buffer(renderer, l->level[from]);
	if (!t) {
		return false;
	}
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(renderer,
		l->level[to], NULL);
	if (!pass) {
		wlr_texture_destroy(t);
		return false;
	}
	wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
		.texture = t,
		.dst_box = {0, 0, l->w[to], l->h[to]},
		.filter_mode = WLR_SCALE_FILTER_BILINEAR,
		.blend_mode = WLR_RENDER_BLEND_MODE_NONE,
	});
	bool ok = wlr_render_pass_submit(pass);
	wlr_texture_destroy(t);
	return ok;
}

/* The area a glass picture's live blur covers: the picture, and as far
 * round it as the blur reaches. */
static struct wlr_box live_area(const struct glass *g, int radius) {
	return (struct wlr_box){g->lx - radius, g->ly - radius,
		g->width + 2 * radius, g->height + 2 * radius};
}

/* Whether damage (layout) touches what g's glass would blur. */
static bool damaged(const struct glass *g, const pixman_region32_t *damage,
		int radius) {
	if (!damage || !pixman_region32_not_empty(damage)) {
		return false;
	}
	int n;
	const pixman_box32_t *r = pixman_region32_rectangles(&g->region, &n);
	for (int i = 0; i < n; i++) {
		pixman_box32_t reach = {g->lx + r[i].x1 - radius,
			g->ly + r[i].y1 - radius, g->lx + r[i].x2 + radius,
			g->ly + r[i].y2 + radius};
		if (pixman_region32_contains_rectangle(
				(pixman_region32_t *)damage, &reach) != PIXMAN_REGION_OUT) {
			return true;
		}
	}
	return false;
}

/* Draw what is behind g into its live buffers, and blur it. */
static bool live_capture(struct walk *w, struct glass *g, int radius) {
	struct visiwm_server *server = w->server;
	struct live *l = &g->live;
	struct capture c = {.renderer = server->renderer,
		.area = live_area(g, radius), .scale = 1.0 / LIVE_DOWN};
	int big = c.area.width > c.area.height ? c.area.width : c.area.height;
	if (big * c.scale > LIVE_MAX_SIDE) {
		c.scale = (double)LIVE_MAX_SIDE / big;
	}
	c.width = (int)ceil(c.area.width * c.scale);
	c.height = (int)ceil(c.area.height * c.scale);
	if (c.width < 1 || c.height < 1) {
		return false;
	}
	/* Each halving and doubling spreads the picture about twice as far. */
	double reach = radius * c.scale;
	int levels = reach > 1 ? (int)lround(log2(reach)) : 0;
	if (levels > LIVE_LEVELS) {
		levels = LIVE_LEVELS;
	}
	while (levels > 0 && ((c.width >> levels) < 1 ||
			(c.height >> levels) < 1)) {
		levels--;
	}
	if (!live_buffers(server, l, c.width, c.height, levels)) {
		live_drop(l);
		live_failed("no buffer to draw in");
		return false;
	}
	l->ok = false;
	c.pass = wlr_renderer_begin_buffer_pass(c.renderer, l->level[0], NULL);
	if (!c.pass) {
		live_failed("the renderer won't draw into its buffer");
		return false;
	}
	wlr_render_pass_add_rect(c.pass, &(struct wlr_render_rect_options){
		.box = {0, 0, c.width, c.height},
		.color = {0, 0, 0, 1},
		.blend_mode = WLR_RENDER_BLEND_MODE_NONE,
	});
	for (size_t i = 0; i < g->drawn_before; i++) {
		draw_one(&c, &w->drawn[i]);
	}
	bool ok = wlr_render_pass_submit(c.pass);
	temps_free(&c.temps);
	for (int i = 1; ok && i <= levels; i++) {
		ok = live_scale(c.renderer, l, i - 1, i);
	}
	for (int i = levels; ok && i >= 1; i--) {
		ok = live_scale(c.renderer, l, i, i - 1);
	}
	if (!ok) {
		live_failed("the renderer won't read its buffer back");
		return false;
	}
	l->area = c.area;
	l->radius = radius;
	l->ok = true;
	captures++;
	return true;
}

/* ---- Laying the pieces out ---------------------------------------------- */

/* Pieces over all of g's glass, showing its live blur. */
static size_t lay_out_live(struct glass *g, bool fresh) {
	struct live *l = &g->live;
	double fx = (double)l->w[0] / l->area.width;
	double fy = (double)l->h[0] / l->area.height;
	size_t n = 0;
	int nr;
	const pixman_box32_t *r = pixman_region32_rectangles(&g->region, &nr);
	for (int i = 0; i < nr; i++) {
		double x = g->lx + r[i].x1 - l->area.x;
		double y = g->ly + r[i].y1 - l->area.y;
		struct wlr_fbox src = {x * fx, y * fy, (r[i].x2 - r[i].x1) * fx,
			(r[i].y2 - r[i].y1) * fy};
		piece(g, n++, l->level[0], &r[i], &src, fresh);
	}
	return n;
}

/* Step 1: over the desktop, the blurred wallpaper; elsewhere the frost. */
static size_t lay_out_wallpaper(struct walk *w, struct glass *g) {
	const struct theme *theme = w->server->theme;
	size_t n = 0;
	struct visiwm_output *output;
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
		pixman_region32_intersect_rect(&part, &g->clear, box.x, box.y,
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
			pixman_box32_t at = {r[i].x1 - g->lx, r[i].y1 - g->ly,
				r[i].x2 - g->lx, r[i].y2 - g->ly};
			piece(g, n++, blurred, &at, &src, false);
		}
		pixman_region32_fini(&part);
	}
	if (theme->blur.frost.a > 0) {
		struct wlr_buffer *frost = get_frost(&theme->blur.frost);
		int nr;
		const pixman_box32_t *r = pixman_region32_rectangles(&g->covered,
			&nr);
		for (int i = 0; i < nr; i++) {
			pixman_box32_t at = {r[i].x1 - g->lx, r[i].y1 - g->ly,
				r[i].x2 - g->lx, r[i].y2 - g->ly};
			piece(g, n++, frost, &at, NULL, false);
		}
	}
	return n;
}

static void place_backdrop(struct glass *g) {
	if (!g->backdrop) {
		return;
	}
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

/* The output's damage since it last drew, in layout coordinates; empty if
 * none or no output. */
static void layout_damage(struct visiwm_server *server,
		struct visiwm_output *output, pixman_region32_t *out) {
	pixman_region32_init(out);
	if (!output) {
		return;
	}
	struct wlr_scene_output *so = wlr_scene_get_scene_output(server->scene,
		output->wlr_output);
	struct wlr_box box;
	wlr_output_layout_get_box(server->output_layout, output->wlr_output,
		&box);
	if (!so || wlr_box_empty(&box) ||
			!pixman_region32_not_empty(&so->damage_ring.current)) {
		return;
	}
	if (output->wlr_output->transform != WL_OUTPUT_TRANSFORM_NORMAL) {
		/* Turned: the whole monitor, rather than work out where. */
		pixman_region32_init_rect(out, box.x, box.y, (unsigned)box.width,
			(unsigned)box.height);
		return;
	}
	double s = output->wlr_output->scale > 0 ? output->wlr_output->scale : 1;
	/* Damage can run past the monitor (all of it, after a change): only
	 * the monitor's own pixels count. */
	int pw, ph;
	wlr_output_transformed_resolution(output->wlr_output, &pw, &ph);
	pixman_region32_t clipped;
	pixman_region32_init(&clipped);
	pixman_region32_intersect_rect(&clipped, &so->damage_ring.current, 0, 0,
		(unsigned)(pw > 0 ? pw : 0), (unsigned)(ph > 0 ? ph : 0));
	int n;
	const pixman_box32_t *r = pixman_region32_rectangles(&clipped, &n);
	for (int i = 0; i < n; i++) {
		int x1 = box.x + (int)floor(r[i].x1 / s);
		int y1 = box.y + (int)floor(r[i].y1 / s);
		int x2 = box.x + (int)ceil(r[i].x2 / s);
		int y2 = box.y + (int)ceil(r[i].y2 / s);
		pixman_region32_union_rect(out, out, x1, y1, (unsigned)(x2 - x1),
			(unsigned)(y2 - y1));
	}
	pixman_region32_fini(&clipped);
}

static int by_depth(const void *a, const void *b) {
	const struct glass *ga = *(struct glass *const *)a;
	const struct glass *gb = *(struct glass *const *)b;
	return (ga->drawn_before > gb->drawn_before) -
		(ga->drawn_before < gb->drawn_before);
}

void blur_update(struct visiwm_server *server,
		struct visiwm_output *output) {
	struct glass *g;
	wl_list_for_each(g, &glasses, link) {
		g->seen = false;
	}
	struct walk w = {.server = server, .active = active(server)};
	pixman_region32_init(&w.covered);
	walk_node(&w, &server->scene->tree.node, 0, 0, false);
	pixman_region32_fini(&w.covered);

	bool live = w.active && live_wanted(server) && !session_locked(server);
	int radius = w.active ? server->theme->blur.radius : 0;
	pixman_region32_t damage;
	layout_damage(server, output, &damage);
	/* Bottom first: a capture draws the backdrops below it as they are
	 * now. */
	if (w.nseen > 1) {
		qsort(w.seen, w.nseen, sizeof(*w.seen), by_depth);
	}
	for (size_t i = 0; i < w.nseen; i++) {
		g = w.seen[i];
		size_t n = 0;
		if (w.active && pixman_region32_not_empty(&g->region)) {
			bool fresh = false;
			if (live) {
				struct wlr_box area = live_area(g, radius);
				if (!g->live.ok || g->live.radius != radius ||
						!wlr_box_equal(&area, &g->live.area) ||
						damaged(g, &damage, radius)) {
					fresh = live_capture(&w, g, radius);
				}
			}
			n = live && g->live.ok ? lay_out_live(g, fresh) :
				lay_out_wallpaper(&w, g);
		}
		hide_from(g, n);
		place_backdrop(g);
	}
	pixman_region32_fini(&damage);
	free(w.drawn);
	free(w.seen);
	/* Hidden ones, under a tree that's off: their backdrop goes too. And
	 * live blur turned off lets its buffers go. */
	wl_list_for_each(g, &glasses, link) {
		if (!g->seen && g->backdrop) {
			wlr_scene_node_set_enabled(&g->backdrop->node, false);
		}
		if (!live && g->live.level[0] && !session_locked(server)) {
			live_drop(&g->live);
		}
	}
}

void blur_describe(struct visiwm_server *server, struct ctl_reply *reply) {
	blur_update(server, NULL);
	ctl_printf(reply, "blur %s radius=%d live=%s captures=%lu\n",
		active(server) ? "on" : "off",
		wanted(server) ? server->theme->blur.radius : 0,
		live_wanted(server) ? "yes" : live_broken ? "failed" :
		live_format ? "off" : "unavailable",
		captures);
	struct glass *g;
	wl_list_for_each_reverse(g, &glasses, link) {
		if (!g->seen || !pixman_region32_not_empty(&g->region)) {
			continue;
		}
		int lx, ly;
		wlr_scene_node_coords(&g->node->node, &lx, &ly);
		size_t wall = 0, frost = 0, live = 0;
		for (size_t i = 0; g->backdrop && g->backdrop->node.enabled &&
				i < g->npieces; i++) {
			struct wlr_scene_buffer *b = g->pieces[i];
			if (!b->node.enabled) {
				continue;
			}
			if (b->buffer == frost_buffer) {
				frost++;
			} else if (b->buffer && b->buffer == g->live.level[0]) {
				live++;
			} else {
				wall++;
			}
		}
		ctl_printf(reply, "%d,%d %dx%d wallpaper=%zu frost=%zu live=%zu\n",
			lx, ly, g->node->dst_width, g->node->dst_height, wall, frost,
			live);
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
	wlr_drm_format_set_finish(&live_formats);
	live_format = NULL;
}

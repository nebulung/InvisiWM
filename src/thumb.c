// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <time.h>
#include "server.h"
#include "blur.h"
#include "cairo_buffer.h"
#include "shadow.h"
#include "thumb.h"

/* What the walk over a window's nodes does with each one it draws. */
typedef void (*part_fn)(struct wlr_scene_buffer *b, int x, int y, void *data);

static void walk(struct wlr_scene_node *node, int x, int y, part_fn fn,
		void *data) {
	if (node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(node);
		if (!buffer_is_shadow(b)) {
			fn(b, x, y, data);
		}
	} else if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_node *child;
		wl_list_for_each(child,
				&wlr_scene_tree_from_node(node)->children, link) {
			/* The window itself may be hidden, but not its parts. */
			if (child->enabled) {
				walk(child, x + child->x, y + child->y, fn, data);
			}
		}
	}
}

void thumb_size(const struct frame *frame, int *width, int *height) {
	struct wlr_box g;
	frame->view->impl->get_geometry(frame->view, &g);
	struct theme_box b = frame_border(frame);
	*width = g.width + b.left + b.right;
	*height = (frame->shaded ? 0 : g.height) + b.top + b.bottom;
	*width = *width < 1 ? 1 : *width;
	*height = *height < 1 ? 1 : *height;
}

static void mix(uint64_t *h, uint64_t v) {
	*h = (*h ^ v) * 0x100000001b3u;
}

static void sum_part(struct wlr_scene_buffer *b, int x, int y, void *data) {
	uint64_t *h = data;
	struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);
	mix(h, (uintptr_t)b);
	mix(h, s ? s->surface->current.seq : (uintptr_t)b->buffer);
	mix(h, (uint32_t)x);
	mix(h, (uint32_t)y);
	mix(h, (uint32_t)b->dst_width);
	mix(h, (uint32_t)b->dst_height);
	mix(h, (uint32_t)(b->opacity * 255));
}

struct drawing {
	struct wlr_renderer *renderer;
	struct wlr_render_pass *pass;
	double sx, sy;
	struct wlr_texture *made[32]; /* only for this, dropped after */
	int nmade;
};

static void draw_part(struct wlr_scene_buffer *b, int x, int y, void *data) {
	struct drawing *d = data;
	struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);
	struct wlr_texture *t = s ? wlr_surface_get_texture(s->surface) : NULL;
	int w = b->dst_width, h = b->dst_height;
	if (!t) {
		/* The scene's own, private but stable within wlroots 0.19. */
		t = b->WLR_PRIVATE.texture;
	}
	if (!t && b->buffer && d->nmade < 32) {
		t = wlr_texture_from_buffer(d->renderer, b->buffer);
		if (t) {
			d->made[d->nmade++] = t;
		}
	}
	if (!t) {
		return;
	}
	w = w > 0 ? w : (int)t->width;
	h = h > 0 ? h : (int)t->height;
	int x1 = (int)lround(x * d->sx), y1 = (int)lround(y * d->sy);
	int x2 = (int)lround((x + w) * d->sx), y2 = (int)lround((y + h) * d->sy);
	if (x2 <= x1 || y2 <= y1) {
		return;
	}
	float alpha = b->opacity;
	wlr_render_pass_add_texture(d->pass, &(struct wlr_render_texture_options){
		.texture = t,
		.src_box = b->src_box,
		.dst_box = {x1, y1, x2 - x1, y2 - y1},
		.alpha = &alpha,
		.transform = b->transform,
		.filter_mode = WLR_SCALE_FILTER_BILINEAR,
		.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
	});
}

static struct wlr_render_pass *begin(struct visiwm_server *server,
		struct wlr_buffer *buffer) {
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(
		server->renderer, buffer, NULL);
	if (pass) {
		wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
			.box = {0, 0, buffer->width, buffer->height},
			.color = {0, 0, 0, 0},
			.blend_mode = WLR_RENDER_BLEND_MODE_NONE,
		});
	}
	return pass;
}

static bool buffer_for(struct visiwm_server *server, struct wlr_buffer **b,
		int width, int height) {
	if (*b && ((*b)->width != width || (*b)->height != height)) {
		wlr_buffer_drop(*b);
		*b = NULL;
	}
	if (!*b) {
		*b = wlr_allocator_create_buffer(server->allocator, width, height,
			blur_draw_format());
	}
	return *b != NULL;
}

static bool halve(struct visiwm_server *server, struct thumb *t) {
	struct wlr_texture *tex = wlr_texture_from_buffer(server->renderer,
		t->big);
	struct wlr_render_pass *pass = tex ? begin(server, t->small) : NULL;
	if (pass) {
		wlr_render_pass_add_texture(pass,
			&(struct wlr_render_texture_options){
			.texture = tex,
			.dst_box = {0, 0, t->small->width, t->small->height},
			.filter_mode = WLR_SCALE_FILTER_BILINEAR,
			.blend_mode = WLR_RENDER_BLEND_MODE_NONE,
		});
	}
	bool ok = pass && wlr_render_pass_submit(pass);
	if (tex) {
		wlr_texture_destroy(tex);
	}
	return ok;
}

bool thumb_draw(struct visiwm_server *server, struct thumb *t,
		struct frame *frame, int width, int height,
		struct wlr_scene_buffer *node) {
	if (!blur_draw_format() || width < 1 || height < 1) {
		return false;
	}
	uint64_t sum = 0xcbf29ce484222325u;
	mix(&sum, (uint32_t)width);
	mix(&sum, (uint32_t)height);
	walk(&frame->tree->node, 0, 0, sum_part, &sum);
	if (t->ok && sum == t->drawn) {
		return true;
	}
	int w, h;
	thumb_size(frame, &w, &h);
	/* Close to its real size, once is enough. */
	bool twice = width * 3 < w * 2;
	struct wlr_buffer *was = t->small;
	t->ok = buffer_for(server, &t->small, width, height) &&
		(!twice || buffer_for(server, &t->big, width * 2, height * 2));
	struct wlr_buffer *to = twice ? t->big : t->small;
	struct drawing d = {.renderer = server->renderer,
		.pass = t->ok ? begin(server, to) : NULL};
	if (!d.pass) {
		t->ok = false;
		return false;
	}
	d.sx = (double)to->width / w;
	d.sy = (double)to->height / h;
	walk(&frame->tree->node, 0, 0, draw_part, &d);
	t->ok = wlr_render_pass_submit(d.pass);
	for (int i = 0; i < d.nmade; i++) {
		wlr_texture_destroy(d.made[i]);
	}
	t->ok = t->ok && (!twice || halve(server, t));
	if (!t->ok) {
		return false;
	}
	t->drawn = sum;
	pixman_region32_t all;
	pixman_region32_init_rect(&all, 0, 0, (unsigned)width, (unsigned)height);
	node_show_buffer(node, t->small, was == t->small ? &all : NULL);
	pixman_region32_fini(&all);
	return true;
}

static void done_part(struct wlr_scene_buffer *b, int x, int y, void *data) {
	(void)x, (void)y;
	struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);
	if (s) {
		wlr_surface_send_frame_done(s->surface, data);
	}
}

void thumb_frame_done(struct frame *frame) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	walk(&frame->tree->node, 0, 0, done_part, &now);
}

void thumb_finish(struct thumb *t) {
	if (t->big) {
		wlr_buffer_drop(t->big);
	}
	if (t->small) {
		wlr_buffer_drop(t->small);
	}
	*t = (struct thumb){0};
}

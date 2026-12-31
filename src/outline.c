// SPDX-License-Identifier: GPL-2.0-or-later
#include "outline.h"

#include <math.h>
#include <stdlib.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include "cairo_buffer.h"
#include "draw.h"

struct outline {
	struct wlr_scene_tree *tree;
	struct wlr_scene_buffer *sides[4];
	/* What it was last drawn for. */
	const struct theme *theme;
	int width, height;
	double scale;
};

static bool never_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	return false;
}

struct outline *outline_create(struct wlr_scene_tree *parent) {
	struct outline *o = calloc(1, sizeof(*o));
	o->tree = wlr_scene_tree_create(parent);
	for (int i = 0; i < 4; i++) {
		o->sides[i] = wlr_scene_buffer_create(o->tree, NULL);
		o->sides[i]->point_accepts_input = never_accepts_input;
	}
	wlr_scene_node_set_enabled(&o->tree->node, false);
	return o;
}

void outline_destroy(struct outline *o) {
	if (o) {
		wlr_scene_node_destroy(&o->tree->node);
		free(o);
	}
}

static int at_most(int v, int most) {
	return v < most ? v : most;
}

void outline_show(struct outline *o, const struct theme *theme,
		struct wlr_box box, double scale) {
	const struct theme_look *look = &theme->outline;
	int w = box.width, h = box.height;
	/* How far in each side reaches: past the corners of a drawn box. */
	struct theme_box in = look->slice;
	if (!look->picture) {
		int edge = look->border_width +
			(look->bevel != THEME_BEVEL_NONE ? look->bevel_width : 0);
		edge = edge > 0 && look->radius > edge ? look->radius : edge;
		in = (struct theme_box){edge, edge, edge, edge};
	}
	in.top = at_most(in.top, h / 2);
	in.bottom = at_most(in.bottom, h / 2);
	in.left = at_most(in.left, w / 2);
	in.right = at_most(in.right, w / 2);
	if (w <= 0 || h <= 0 ||
			(!in.left && !in.top && !in.right && !in.bottom)) {
		outline_hide(o);
		return;
	}
	wlr_scene_node_set_position(&o->tree->node, box.x, box.y);
	wlr_scene_node_set_enabled(&o->tree->node, true);
	if (o->theme == theme && o->width == w && o->height == h &&
			o->scale == scale) {
		return;
	}
	o->theme = theme;
	o->width = w;
	o->height = h;
	o->scale = scale;
	int middle = h - in.top - in.bottom;
	const struct wlr_box sides[4] = {
		{0, 0, w, in.top},
		{0, h - in.bottom, w, in.bottom},
		{0, in.top, in.left, middle},
		{w - in.right, in.top, in.right, middle},
	};
	for (int i = 0; i < 4; i++) {
		const struct wlr_box *s = &sides[i];
		bool any = s->width > 0 && s->height > 0;
		wlr_scene_node_set_enabled(&o->sides[i]->node, any);
		if (!any) {
			continue;
		}
		/* The whole box, of which the surface holds this side. */
		cairo_surface_t *surface = cairo_image_surface_create(
			CAIRO_FORMAT_ARGB32, ceil(s->width * scale),
			ceil(s->height * scale));
		cairo_t *cr = cairo_create(surface);
		cairo_scale(cr, scale, scale);
		cairo_translate(cr, -s->x, -s->y);
		draw_look(cr, theme, look, 0, 0, w, h);
		cairo_destroy(cr);
		struct wlr_buffer *buffer = buffer_from_cairo(surface);
		cairo_surface_destroy(surface);
		node_show_buffer(o->sides[i], buffer, NULL);
		wlr_buffer_drop(buffer);
		wlr_scene_buffer_set_dest_size(o->sides[i], s->width, s->height);
		wlr_scene_node_set_position(&o->sides[i]->node, s->x, s->y);
	}
}

void outline_hide(struct outline *o) {
	o->theme = NULL; /* a reload may put another at the same address */
	wlr_scene_node_set_enabled(&o->tree->node, false);
}

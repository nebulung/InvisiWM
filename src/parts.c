// SPDX-License-Identifier: GPL-2.0-or-later
#include "parts.h"

#define SQRT2 1.4142135623730951
#include <stdbool.h>

static void draw_stretched(cairo_t *cr, const struct part *p) {
	/* Drawing from a sub-surface with EXTEND_PAD keeps the stretched pixels
	 * from bleeding in from the neighboring piece. */
	cairo_surface_t *piece = cairo_surface_create_for_rectangle(p->image,
		p->sx, p->sy, p->sw, p->sh);
	cairo_save(cr);
	cairo_rectangle(cr, p->dx, p->dy, p->dw, p->dh);
	cairo_clip(cr);
	cairo_translate(cr, p->dx, p->dy);
	cairo_scale(cr, p->dw / p->sw, p->dh / p->sh);
	cairo_set_source_surface(cr, piece, 0, 0);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_restore(cr);
	cairo_surface_destroy(piece);
}

static void draw_tiled(cairo_t *cr, const struct part *p, double scale) {
	/* Tiles start at the destination's top left and repeat at the source's
	 * logical size. */
	cairo_surface_t *piece = cairo_surface_create_for_rectangle(p->image,
		p->sx, p->sy, p->sw, p->sh);
	cairo_save(cr);
	cairo_rectangle(cr, p->dx, p->dy, p->dw, p->dh);
	cairo_clip(cr);
	cairo_translate(cr, p->dx, p->dy);
	cairo_scale(cr, 1 / scale, 1 / scale);
	cairo_set_source_surface(cr, piece, 0, 0);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_restore(cr);
	cairo_surface_destroy(piece);
}

static void draw_centered(cairo_t *cr, const struct part *p, double scale) {
	bool across = p->fill == PART_CENTER_ACROSS || p->fill == PART_GROW_ACROSS;
	bool grow = p->fill == PART_GROW_ACROSS || p->fill == PART_GROW_DOWN;
	double len = across ? p->sw : p->sh;
	double room = across ? p->dw : p->dh;
	double spare = room - len / scale;
	if (spare <= 0) {
		draw_stretched(cr, p);   /* no room around it: squeeze it */
		return;
	}
	/* Whole pixels, so the piece stays sharp. Growing shares the spare room
	 * between the two sides and the middle. */
	double before = (int)(spare / (grow ? 3 : 2));
	double between = grow ? spare - 2 * before : 0;
	double half = grow ? (int)(len / 2) : len;
	const struct { double from, len, room; } runs[] = {
		{0, 1, before},
		{0, half, half / scale},
		{half, 1, between},
		{half, len - half, (len - half) / scale},
		{len - 1, 1, spare - before - between},
	};
	double at = 0;
	for (size_t i = 0; i < sizeof(runs) / sizeof(runs[0]); i++) {
		if (runs[i].room <= 0) {
			continue;
		}
		struct part q = *p;
		if (across) {
			q.sx += runs[i].from;
			q.sw = runs[i].len;
			q.dx += at;
			q.dw = runs[i].room;
		} else {
			q.sy += runs[i].from;
			q.sh = runs[i].len;
			q.dy += at;
			q.dh = runs[i].room;
		}
		draw_stretched(cr, &q);
		at += runs[i].room;
	}
}

static void set_color(cairo_t *cr, const struct theme_color *c) {
	cairo_set_source_rgba(cr, c->r, c->g, c->b, c->a);
}

static void add_stop(cairo_pattern_t *pat, double at,
		const struct theme_color *c) {
	cairo_pattern_add_color_stop_rgba(pat, at, c->r, c->g, c->b, c->a);
}

/* A Rectangle gradient: four triangles from the edges to the middle, each
 * blended straight from its edge. The colors match along the diagonals,
 * so the triangles are drawn without antialiasing and meet with no seam. */
static void rectangle_gradient(cairo_t *cr, const struct theme_look *look,
		double x, double y, double w, double h) {
	double mx = x + w / 2, my = y + h / 2;
	/* Each side: its two corners, and where its blend starts. */
	double c[5][2] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}, {x, y}};
	double from[4][2] = {{mx, y}, {x + w, my}, {mx, y + h}, {x, my}};
	cairo_save(cr);
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
	for (int i = 0; i < 4; i++) {
		cairo_pattern_t *pat = cairo_pattern_create_linear(from[i][0],
			from[i][1], mx, my);
		add_stop(pat, 0, &look->background);
		add_stop(pat, 1, &look->background_to);
		cairo_set_source(cr, pat);
		cairo_pattern_destroy(pat);
		cairo_move_to(cr, c[i][0], c[i][1]);
		cairo_line_to(cr, c[i + 1][0], c[i + 1][1]);
		cairo_line_to(cr, mx, my);
		cairo_close_path(cr);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

/* The pattern that fills x, y, w, h for look's gradient, or NULL for
 * plain Background. */
static cairo_pattern_t *gradient(const struct theme_look *look, double x,
		double y, double w, double h) {
	const struct theme_color *from = &look->background,
		*to = &look->background_to;
	double mx = x + w / 2, my = y + h / 2;
	cairo_pattern_t *pat;
	switch (look->gradient) {
	case THEME_GRADIENT_HORIZONTAL:
	case THEME_GRADIENT_MIRROR_HORIZONTAL:
		pat = cairo_pattern_create_linear(x, 0, x + w, 0);
		break;
	case THEME_GRADIENT_VERTICAL:
	case THEME_GRADIENT_MIRROR_VERTICAL:
		pat = cairo_pattern_create_linear(0, y, 0, y + h);
		break;
	case THEME_GRADIENT_DIAGONAL:
	case THEME_GRADIENT_CROSS_DIAGONAL: {
		/* Along the diagonal's normal, so the far corner is reached
		 * exactly and the lines of one color run corner to corner. */
		double d = w * w + h * h;
		double ex = w * h * h / d, ey = h * w * w / d;
		if (look->gradient == THEME_GRADIENT_DIAGONAL) {
			pat = cairo_pattern_create_linear(mx - ex, my - ey, mx + ex,
				my + ey);
		} else {
			pat = cairo_pattern_create_linear(mx + ex, my - ey, mx - ex,
				my + ey);
		}
		break;
	}
	case THEME_GRADIENT_RADIAL: {
		/* A circle of radius 1 around the middle, stretched to an
		 * ellipse through the corners. */
		pat = cairo_pattern_create_radial(0, 0, 0, 0, 0, 1);
		add_stop(pat, 0, to);
		add_stop(pat, 1, from);
		cairo_matrix_t m;
		cairo_matrix_init_scale(&m, SQRT2 / w, SQRT2 / h);
		cairo_matrix_translate(&m, -mx, -my);
		cairo_pattern_set_matrix(pat, &m);
		return pat;
	}
	default:   /* None, and Rectangle, drawn by rectangle_gradient */
		return NULL;
	}
	if (look->gradient == THEME_GRADIENT_MIRROR_HORIZONTAL ||
			look->gradient == THEME_GRADIENT_MIRROR_VERTICAL) {
		add_stop(pat, 0, from);
		add_stop(pat, 0.5, to);
		add_stop(pat, 1, from);
	} else {
		add_stop(pat, 0, from);
		add_stop(pat, 1, to);
	}
	return pat;
}

/* A bevel b wide inside x, y, w, h: the top and left edges in one color,
 * the bottom and right in the other, meeting at the corners on a slant. */
static void bevel(cairo_t *cr, const struct theme_look *look, double x,
		double y, double w, double h) {
	double b = look->bevel_width;
	if (2 * b > w) {
		b = w / 2;
	}
	if (2 * b > h) {
		b = h / 2;
	}
	bool raised = look->bevel == THEME_BEVEL_RAISED;
	set_color(cr, raised ? &look->bevel_light : &look->bevel_dark);
	cairo_move_to(cr, x, y + h);
	cairo_line_to(cr, x, y);
	cairo_line_to(cr, x + w, y);
	cairo_line_to(cr, x + w - b, y + b);
	cairo_line_to(cr, x + b, y + b);
	cairo_line_to(cr, x + b, y + h - b);
	cairo_close_path(cr);
	cairo_fill(cr);
	set_color(cr, raised ? &look->bevel_dark : &look->bevel_light);
	cairo_move_to(cr, x + w, y);
	cairo_line_to(cr, x + w, y + h);
	cairo_line_to(cr, x, y + h);
	cairo_line_to(cr, x + b, y + h - b);
	cairo_line_to(cr, x + w - b, y + h - b);
	cairo_line_to(cr, x + w - b, y + b);
	cairo_close_path(cr);
	cairo_fill(cr);
}

void parts_round_box(cairo_t *cr, double x, double y, double w, double h,
		double radius) {
	double r = radius < w / 2 ? radius : w / 2;
	r = r < h / 2 ? r : h / 2;
	if (r <= 0) {
		cairo_rectangle(cr, x, y, w, h);
		return;
	}
	const double pi = 3.14159265358979323846;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -pi / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, pi / 2);
	cairo_arc(cr, x + r, y + h - r, r, pi / 2, pi);
	cairo_arc(cr, x + r, y + r, r, pi, 1.5 * pi);
	cairo_close_path(cr);
}

void parts_texture(cairo_t *cr, const struct theme_look *look, double x,
		double y, double w, double h) {
	if (w <= 0 || h <= 0) {
		return;
	}
	cairo_save(cr);
	double bw = look->border_width;
	if (look->radius > 0) {
		/* The same box, cut to shape: the border as a ring, then the rest
		 * inside it, drawn a border's width in. */
		double r = look->radius, in = r > bw ? r - bw : 0;
		bool ring = bw > 0 && 2 * bw < w && 2 * bw < h;
		if (ring) {
			set_color(cr, &look->border_color);
			cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
			parts_round_box(cr, x, y, w, h, r);
			parts_round_box(cr, x + bw, y + bw, w - 2 * bw, h - 2 * bw, in);
			cairo_fill(cr);
			cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
			x += bw;
			y += bw;
			w -= 2 * bw;
			h -= 2 * bw;
		}
		struct theme_look square = *look;
		square.radius = 0;
		square.border_width = ring ? 0 : look->border_width;
		parts_round_box(cr, x, y, w, h, ring ? in : r);
		cairo_clip(cr);
		parts_texture(cr, &square, x, y, w, h);
		cairo_restore(cr);
		return;
	}
	if (2 * bw >= w || 2 * bw >= h) {
		set_color(cr, &look->border_color);
		cairo_rectangle(cr, x, y, w, h);
		cairo_fill(cr);
		cairo_restore(cr);
		return;
	}
	if (bw > 0) {
		set_color(cr, &look->border_color);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
		cairo_rectangle(cr, x, y, w, h);
		cairo_rectangle(cr, x + bw, y + bw, w - 2 * bw, h - 2 * bw);
		cairo_fill(cr);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
	}
	x += bw;
	y += bw;
	w -= 2 * bw;
	h -= 2 * bw;
	cairo_pattern_t *pat = gradient(look, x, y, w, h);
	if (look->gradient == THEME_GRADIENT_RECTANGLE) {
		rectangle_gradient(cr, look, x, y, w, h);
	} else if (pat) {
		cairo_set_source(cr, pat);
		cairo_pattern_destroy(pat);
	} else {
		set_color(cr, &look->background);
	}
	if (look->gradient != THEME_GRADIENT_RECTANGLE) {
		cairo_rectangle(cr, x, y, w, h);
		cairo_fill(cr);
	}
	if (look->bevel != THEME_BEVEL_NONE && look->bevel_width > 0) {
		bevel(cr, look, x, y, w, h);
	}
	cairo_restore(cr);
}

void parts_draw(cairo_t *cr, const struct part *parts, size_t count,
		double scale) {
	for (size_t i = 0; i < count; i++) {
		const struct part *p = &parts[i];
		if (p->look && !p->image) {
			parts_texture(cr, p->look, p->dx, p->dy, p->dw, p->dh);
			continue;
		}
		if (!p->image || p->sw <= 0 || p->sh <= 0 || p->dw <= 0 ||
				p->dh <= 0) {
			continue;
		}
		if (p->fill == PART_TILE && scale > 0) {
			draw_tiled(cr, p, scale);
		} else if (p->fill != PART_STRETCH && scale > 0) {
			draw_centered(cr, p, scale);
		} else {
			draw_stretched(cr, p);
		}
	}
}

size_t parts_nine_slice(struct part out[9], cairo_surface_t *image,
		double scale, struct theme_box slice, const enum theme_fill fill[4],
		double x, double y, double w, double h) {
	double iw = cairo_image_surface_get_width(image);
	double ih = cairo_image_surface_get_height(image);
	/* Logical sizes of the left/right and top/bottom pieces. If the area is
	 * smaller than the corners, shrink them evenly rather than overlap. */
	double l = slice.left, r = slice.right, t = slice.top, b = slice.bottom;
	if (l + r > w && l + r > 0) {
		double k = w / (l + r);
		l *= k;
		r *= k;
	}
	if (t + b > h && t + b > 0) {
		double k = h / (t + b);
		t *= k;
		b *= k;
	}
	double sxs[3] = {0, slice.left * scale, iw - slice.right * scale};
	double sws[3] = {slice.left * scale, iw - (slice.left + slice.right) * scale,
		slice.right * scale};
	double sys[3] = {0, slice.top * scale, ih - slice.bottom * scale};
	double shs[3] = {slice.top * scale, ih - (slice.top + slice.bottom) * scale,
		slice.bottom * scale};
	double dxs[3] = {x, x + l, x + w - r};
	double dws[3] = {l, w - l - r, r};
	double dys[3] = {y, y + t, y + h - b};
	double dhs[3] = {t, h - t - b, b};
	/* Which fill[] entry each strip uses; -1 for corners and center. */
	static const int strip[3][3] = {{-1, 1, -1}, {0, -1, 2}, {-1, 3, -1}};
	size_t n = 0;
	for (int row = 0; row < 3; row++) {
		for (int col = 0; col < 3; col++) {
			int k = strip[row][col];
			enum theme_fill how = fill && k >= 0 ? fill[k] :
				THEME_FILL_STRETCH;
			out[n++] = (struct part){
				.image = image,
				.sx = sxs[col], .sy = sys[row], .sw = sws[col], .sh = shs[row],
				.dx = dxs[col], .dy = dys[row], .dw = dws[col], .dh = dhs[row],
				.fill = how == THEME_FILL_TILE ? PART_TILE :
					how == THEME_FILL_CENTER ?
					(k % 2 ? PART_CENTER_ACROSS : PART_CENTER_DOWN) :
					how == THEME_FILL_GROW ?
					(k % 2 ? PART_GROW_ACROSS : PART_GROW_DOWN) :
					PART_STRETCH,
			};
		}
	}
	return n;
}

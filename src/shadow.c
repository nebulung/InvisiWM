// SPDX-License-Identifier: GPL-2.0-or-later
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "cairo_buffer.h"
#include "shadow.h"

/* A shadow's eight pictures, made once for each look and shared by every
 * box: a square of side 2R blurred R wide, cut into its four corners
 * (2R square) and four one-pixel strips through the middle of its sides,
 * which are stretched along the frame's edges. */
struct shadow_art {
	int radius;
	int x, y;                         /* the theme's offset */
	struct theme_colour colour;
	double scale;
	unsigned id;
	struct wlr_buffer *parts[8];
};

static struct shadow_art *shadow_cache[16];

/* Three box blurs in a row, each 1/3 of the radius: close to a Gaussian,
 * reaching no further than the radius. */
static void blur_line(float *v, float *tmp, int n, int stride, int r) {
	for (int pass = 0; pass < 3; pass++) {
		float sum = 0;
		int w = 2 * r + 1;
		for (int i = -r; i <= r; i++) {
			sum += i >= 0 && i < n ? v[i * stride] : 0;
		}
		for (int i = 0; i < n; i++) {
			tmp[i] = sum / w;
			int out = i - r, in = i + r + 1;
			sum -= out >= 0 ? v[out * stride] : 0;
			sum += in < n ? v[in * stride] : 0;
		}
		for (int i = 0; i < n; i++) {
			v[i * stride] = tmp[i];
		}
	}
}

static double overlap(double a0, double a1, double b0, double b1) {
	double o = fmin(a1, b1) - fmax(a0, b0);
	return o > 0 ? o : 0;
}

static struct shadow_art *make_shadow_art(int radius, int ox, int oy,
		const struct theme_colour *colour, double scale) {
	int r = (int)ceil(radius * scale);
	int side = 4 * r;
	float *a = calloc((size_t)side * side, sizeof(float));
	float *tmp = calloc((size_t)side, sizeof(float));
	struct shadow_art *art = calloc(1, sizeof(*art));
	if (!a || !tmp || !art) {
		free(a);
		free(tmp);
		free(art);
		return NULL;
	}
	for (int y = r; y < 3 * r; y++) {
		for (int x = r; x < 3 * r; x++) {
			a[y * side + x] = 1;
		}
	}
	int br = r / 3 > 0 ? r / 3 : 1;
	for (int y = 0; y < side; y++) {
		blur_line(a + y * side, tmp, side, 1, br);
	}
	for (int x = 0; x < side; x++) {
		blur_line(a + x, tmp, side, side, br);
	}
	/* None under the box itself: it would show through a see-through
	 * titlebar or border. The frame sits where the shadow's square is,
	 * less the offset. */
	double fx0 = r - ox * scale, fx1 = 3 * r - ox * scale;
	double fy0 = r - oy * scale, fy1 = 3 * r - oy * scale;
	for (int y = 0; y < side; y++) {
		double cy = overlap(y, y + 1, fy0, fy1);
		for (int x = 0; cy > 0 && x < side; x++) {
			a[y * side + x] *= 1 - cy * overlap(x, x + 1, fx0, fx1);
		}
	}
	/* Where each piece is cut from: x, y, width, height. */
	const int cut[8][4] = {
		{0, 0, 2 * r, 2 * r}, {2 * r, 0, 2 * r, 2 * r},
		{0, 2 * r, 2 * r, 2 * r}, {2 * r, 2 * r, 2 * r, 2 * r},
		{2 * r, 0, 1, 2 * r}, {2 * r, 2 * r, 1, 2 * r},
		{0, 2 * r, 2 * r, 1}, {2 * r, 2 * r, 2 * r, 1},
	};
	for (int p = 0; p < 8; p++) {
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
			cut[p][2], cut[p][3]);
		cairo_surface_flush(s);
		unsigned char *data = cairo_image_surface_get_data(s);
		int stride = cairo_image_surface_get_stride(s);
		for (int y = 0; data && y < cut[p][3]; y++) {
			uint32_t *row = (uint32_t *)(data + y * stride);
			for (int x = 0; x < cut[p][2]; x++) {
				double k = a[(cut[p][1] + y) * side + cut[p][0] + x] *
					colour->a;
				/* Premultiplied ARGB. */
				row[x] = (uint32_t)lround(k * 255) << 24 |
					(uint32_t)lround(colour->r * k * 255) << 16 |
					(uint32_t)lround(colour->g * k * 255) << 8 |
					(uint32_t)lround(colour->b * k * 255);
			}
		}
		cairo_surface_mark_dirty(s);
		art->parts[p] = buffer_from_cairo(s);
		cairo_surface_destroy(s);
	}
	free(a);
	free(tmp);
	art->radius = radius;
	art->x = ox;
	art->y = oy;
	art->colour = *colour;
	art->scale = scale;
	static unsigned last_id;
	art->id = ++last_id;
	return art;
}

/* The pictures for this look, made the first time it is asked for. A
 * look pushed out of the cache stays alive in the boxes showing it. */
static struct shadow_art *shadow_art_for(int radius, int ox, int oy,
		const struct theme_colour *c, double scale) {
	size_t n = sizeof(shadow_cache) / sizeof(shadow_cache[0]);
	for (size_t i = 0; i < n && shadow_cache[i]; i++) {
		struct shadow_art *art = shadow_cache[i];
		if (art->radius == radius && art->scale == scale &&
				art->x == ox && art->y == oy &&
				memcmp(&art->colour, c, sizeof(*c)) == 0) {
			return art;
		}
	}
	struct shadow_art *art = make_shadow_art(radius, ox, oy, c, scale);
	if (!art) {
		return NULL;
	}
	/* In at the front; the oldest goes. */
	struct shadow_art *last = shadow_cache[n - 1];
	if (last) {
		for (int p = 0; p < 8; p++) {
			wlr_buffer_drop(last->parts[p]);
		}
		free(last);
	}
	memmove(shadow_cache + 1, shadow_cache, (n - 1) * sizeof(*shadow_cache));
	shadow_cache[0] = art;
	return art;
}

/* The shadow is only a picture: clicks go through it. */
static bool shadow_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	return false;
}

bool buffer_is_shadow(const struct wlr_scene_buffer *buffer) {
	return buffer->point_accepts_input == shadow_accepts_input;
}

void shadow_create(struct shadow *shadow, struct wlr_scene_tree *parent) {
	shadow->art = 0;
	for (int p = 0; p < 8; p++) {
		shadow->parts[p] = wlr_scene_buffer_create(parent, NULL);
		shadow->parts[p]->point_accepts_input = shadow_accepts_input;
		wlr_scene_node_set_enabled(&shadow->parts[p]->node, false);
	}
}

void shadow_hide(struct shadow *shadow) {
	for (int p = 0; p < 8; p++) {
		wlr_scene_node_set_enabled(&shadow->parts[p]->node, false);
	}
}

void shadow_show(struct shadow *shadow, const struct theme *theme,
		double scale, int width, int height) {
	int r = theme->shadow.radius;
	struct shadow_art *art = r > 0 && theme->shadow.colour.a > 0 ?
		shadow_art_for(r, theme->shadow.x, theme->shadow.y,
			&theme->shadow.colour, scale) : NULL;
	if (!art) {
		shadow_hide(shadow);
		return;
	}
	if (shadow->art != art->id) {
		for (int p = 0; p < 8; p++) {
			node_show_buffer(shadow->parts[p], art->parts[p], NULL);
		}
		shadow->art = art->id;
	}
	int x0 = theme->shadow.x - r, y0 = theme->shadow.y - r;
	int x1 = theme->shadow.x + width - r, y1 = theme->shadow.y + height - r;
	int ew = width - 2 * r, eh = height - 2 * r;
	const int place[8][4] = {
		{x0, y0, 2 * r, 2 * r}, {x1, y0, 2 * r, 2 * r},
		{x0, y1, 2 * r, 2 * r}, {x1, y1, 2 * r, 2 * r},
		{x0 + 2 * r, y0, ew, 2 * r}, {x0 + 2 * r, y1, ew, 2 * r},
		{x0, y0 + 2 * r, 2 * r, eh}, {x1, y0 + 2 * r, 2 * r, eh},
	};
	for (int p = 0; p < 8; p++) {
		struct wlr_scene_buffer *b = shadow->parts[p];
		bool shown = place[p][2] > 0 && place[p][3] > 0;
		wlr_scene_node_set_enabled(&b->node, shown);
		if (shown) {
			wlr_scene_node_set_position(&b->node, place[p][0], place[p][1]);
			wlr_scene_buffer_set_dest_size(b, place[p][2], place[p][3]);
		}
	}
}

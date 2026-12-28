// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pango/pangocairo.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/edges.h>
#include "cairo_buffer.h"
#include "blur.h"
#include "frame.h"
#include "parts.h"

/* ---- Title text ---------------------------------------------------------- */

/* Draw the title between left and right, normally the theme's Title Left
 * and Right, shortened with "..." if it doesn't fit. Returns where the text
 * ends, so a titlebar with Width = "Title" can hug it. With draw false, only
 * measures. */
static double draw_title(cairo_t *cr, const struct theme *theme,
		const char *title, double left, double right,
		const struct theme_colour *colour, bool draw) {
	double room = right - left;
	if (room <= 0 || !title || !title[0]) {
		return left;
	}
	PangoLayout *layout = pango_cairo_create_layout(cr);
	/* Font sizes in points mean the same as on a normal 96 dpi desktop. */
	pango_cairo_context_set_resolution(pango_layout_get_context(layout), 96);
	PangoFontDescription *font =
		pango_font_description_from_string(theme->title.font);
	pango_layout_set_font_description(layout, font);
	pango_font_description_free(font);
	pango_layout_set_text(layout, title, -1);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_width(layout, room * PANGO_SCALE);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);

	PangoRectangle ink, logical;
	pango_layout_get_pixel_extents(layout, &ink, &logical);
	double x = left;
	if (theme->title.align == THEME_ALIGN_CENTER) {
		x = left + (room - logical.width) / 2;
	} else if (theme->title.align == THEME_ALIGN_RIGHT) {
		x = left + room - logical.width;
	}
	if (draw && theme->title.shadow.a > 0) {
		const struct theme_colour *c = &theme->title.shadow;
		cairo_set_source_rgba(cr, c->r, c->g, c->b, c->a);
		cairo_move_to(cr, x - logical.x + theme->title.shadow_x,
			theme->title.middle - logical.height / 2.0 +
			theme->title.shadow_y);
		pango_cairo_show_layout(cr, layout);
	}
	if (draw) {
		cairo_set_source_rgba(cr, colour->r, colour->g, colour->b, colour->a);
		/* Middle is where the middle of the text goes. */
		cairo_move_to(cr, x - logical.x,
			theme->title.middle - logical.height / 2.0);
		pango_cairo_show_layout(cr, layout);
	}
	g_object_unref(layout);
	return x + logical.width;
}

/* ---- The shadow ---------------------------------------------------------- */

/* A shadow's eight pictures, made once for each look and shared by every
 * frame: a square of side 2R blurred R wide, cut into its four corners
 * (2R square) and four one-pixel strips through the middle of its sides,
 * which are stretched along the frame's edges. */
struct shadow_art {
	int radius;
	int x, y;                         /* the theme's offset */
	struct theme_colour colour;
	double scale;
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
	/* None under the frame itself: it would show through a see-through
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
	return art;
}

/* The pictures for this look, made the first time it is asked for. A
 * look pushed out of the cache stays alive in the frames showing it. */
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

static void hide_shadow(struct frame *frame) {
	for (int p = 0; p < 8; p++) {
		wlr_scene_node_set_enabled(&frame->shadow[p]->node, false);
	}
}

/* Lay the shadow around a frame of this size. Not under a fullscreen or
 * fully maximised window, nor a window without TrinityWM's frame. */
static void update_shadow(struct frame *frame, int width, int height) {
	const struct theme *theme = frame->theme;
	int r = theme->shadow.radius;
	if (r <= 0 || theme->shadow.colour.a <= 0 || !frame->decorated ||
			frame->fullscreen ||
			frame->maximized == (FRAME_MAX_HORIZONTAL | FRAME_MAX_VERTICAL)) {
		hide_shadow(frame);
		return;
	}
	struct shadow_art *art = shadow_art_for(r, theme->shadow.x,
		theme->shadow.y, &theme->shadow.colour, frame->scale);
	if (!art) {
		hide_shadow(frame);
		return;
	}
	if (frame->shadow_art != art) {
		for (int p = 0; p < 8; p++) {
			wlr_scene_buffer_set_buffer(frame->shadow[p], art->parts[p]);
		}
		frame->shadow_art = art;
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
		struct wlr_scene_buffer *b = frame->shadow[p];
		bool shown = place[p][2] > 0 && place[p][3] > 0;
		wlr_scene_node_set_enabled(&b->node, shown);
		if (shown) {
			wlr_scene_node_set_position(&b->node, place[p][0], place[p][1]);
			wlr_scene_buffer_set_dest_size(b, place[p][2], place[p][3]);
		}
	}
}

/* The shadow is only a picture: clicks go through it. */
static bool shadow_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	return false;
}

bool frame_buffer_is_shadow(const struct wlr_scene_buffer *buffer) {
	return buffer->point_accepts_input == shadow_accepts_input;
}

/* ---- The frame ----------------------------------------------------------- */

struct theme_box frame_border(const struct frame *frame) {
	if (!frame->decorated || frame->fullscreen) {
		return (struct theme_box){0, 0, 0, 0};
	}
	return frame->theme->border;
}

static void frame_set_decorated(struct frame *frame, bool decorated);

/* ---- Tabs ---------------------------------------------------------------- */

int frame_count_views(const struct frame *frame) {
	return wl_list_length(&frame->views);
}

struct view *frame_view_rel(const struct frame *frame, struct view *view,
		int n) {
	int count = frame_count_views(frame);
	if (count == 0) {
		return NULL;
	}
	n %= count;
	if (n < 0) {
		n += count;
	}
	struct wl_list *link = &view->tab_link;
	while (n-- > 0) {
		link = link->next;
		if (link == &frame->views) {
			link = link->next;
		}
	}
	return wl_container_of(link, view, tab_link);
}

/* Where tab i of n starts, along the titlebar. The tabs split the room
 * between Title Left and Right evenly; the first and last stretch out to
 * the titlebar's own ends. */
static double tab_edge(const struct frame *frame, int i, int n, int width,
		int bar_w) {
	const struct theme *t = frame->theme;
	if (i <= 0) {
		return t->titlebar.left;
	}
	if (i >= n) {
		return t->titlebar.left + bar_w;
	}
	double left = t->title.left, right = width - t->title.right;
	return left + (right - left) * i / n;
}

/* The tab at x along the titlebar. */
static struct view *tab_at(const struct frame *frame, double x) {
	int n = frame_count_views(frame), i = 0;
	struct view *view;
	wl_list_for_each(view, &frame->views, tab_link) {
		if (x < tab_edge(frame, i + 1, n, frame->drawn_width,
				frame->titlebar_width)) {
			return view;
		}
		i++;
	}
	return frame->view;
}

/* The whole frame's size for the view's current size. */
static void outer_size(struct frame *frame, int *width, int *height) {
	struct wlr_box geo;
	frame->view->impl->get_geometry(frame->view, &geo);
	struct theme_box b = frame_border(frame);
	*width = geo.width + b.left + b.right;
	*height = (frame->shaded ? 0 : geo.height) + b.top + b.bottom;
}

/* A button's box inside a frame of this width. */
static struct wlr_box button_box(const struct frame *frame,
		enum theme_button_kind kind, int width) {
	const struct theme_button *b = &frame->theme->buttons[kind];
	int x = b->from_right ? width - b->x - b->width : b->x;
	return (struct wlr_box){x, b->y, b->width, b->height};
}

/* Whether a button shows its toggled look. */
static bool button_toggled(const struct frame *frame,
		enum theme_button_kind kind) {
	switch (kind) {
	case THEME_BUTTON_MAXIMIZE: return frame->maximized != 0;
	case THEME_BUTTON_SHADE:    return frame->shaded;
	case THEME_BUTTON_STICKY:   return frame->sticky;
	case THEME_BUTTON_ABOVE:    return frame->layer == FRAME_LAYER_ABOVE;
	default:                    return false;
	}
}

/* Show each button's picture for its state. */
void frame_update_buttons(struct frame *frame) {
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		struct frame_button *fb = &frame->buttons[i];
		if (!fb->node) {
			continue;
		}
		enum theme_button_state state = theme_button_state(frame->focused,
			fb->hover, fb->pressed, button_toggled(frame, i));
		wlr_scene_buffer_set_buffer(fb->node, fb->states[state]);
		wlr_scene_buffer_set_dest_size(fb->node,
			frame->theme->buttons[i].width, frame->theme->buttons[i].height);
	}
}

static void set_drawn_parts_enabled(struct frame *frame, bool enabled) {
	wlr_scene_node_set_enabled(&frame->image->node, enabled);
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		if (frame->buttons[i].node) {
			wlr_scene_node_set_enabled(&frame->buttons[i].node->node, enabled);
		}
	}
}

/* Whether pic has anything to draw: a picture or a texture. */
static bool has_picture(const struct theme_picture *pic) {
	return pic->focused || pic->textured;
}

/* pic's parts for state (0 focused, 1 unfocused, 2 attention) filling
 * x, y, w, h: nine from its picture, or one texture part. Returns how many
 * it wrote to out, which has room for nine. */
static size_t picture_parts(struct part *out, const struct theme_picture *pic,
		int state, double scale, double x, double y, double w, double h) {
	if (pic->textured) {
		out[0] = parts_texture_part(&pic->texture[state], x, y, w, h);
		return 1;
	}
	cairo_surface_t *image = state == 2 ? pic->attention :
		state == 1 ? pic->unfocused : pic->focused;
	return parts_nine_slice(out, image, scale, pic->slice, pic->fill, x, y,
		w, h);
}

static int frame_state(const struct frame *frame) {
	return frame->attention ? 2 : frame->focused ? 0 : 1;
}

static void redraw(struct frame *frame) {
	if (!frame->view) {
		return;
	}
	int width, height;
	outer_size(frame, &width, &height);
	if (!frame->decorated || frame->fullscreen || width <= 0 ||
			height <= 0) {
		set_drawn_parts_enabled(frame, false);
		hide_shadow(frame);
		return;
	}
	update_shadow(frame, width, height);
	frame_update_buttons(frame);
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		if (frame->buttons[i].node) {
			struct wlr_box box = button_box(frame, i, width);
			wlr_scene_node_set_position(&frame->buttons[i].node->node,
				box.x, box.y);
		}
	}
	const char *title = view_title(frame->view);
	if (!title) {
		title = "";
	}
	/* Every tab's title and which tab is shown, to tell when to redraw. */
	int ntabs = frame_count_views(frame);
	char *key = NULL;
	size_t key_len = 0;
	FILE *f = open_memstream(&key, &key_len);
	struct view *v;
	wl_list_for_each(v, &frame->views, tab_link) {
		const char *t = view_title(v);
		fprintf(f, "%s%s\x1f", v == frame->view ? "\x01" : "", t ? t : "");
	}
	fclose(f);
	if (frame->drawn && width == frame->drawn_width &&
			height == frame->drawn_height &&
			frame->focused == frame->drawn_focused &&
			frame->attention == frame->drawn_attention &&
			strcmp(key, frame->drawn_title) == 0) {
		free(key);
		set_drawn_parts_enabled(frame, true);
		return;
	}

	const struct theme *theme = frame->theme;
	double s = frame->scale;
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		ceil(width * s), ceil(height * s));
	cairo_t *cr = cairo_create(surface);
	cairo_scale(cr, s, s);

	/* The look is a list of parts: the frame picture's nine, then the
	 * titlebar picture's nine laid over it. */
	struct part parts[18];
	size_t n = 0;
	const struct theme_picture *pic = &theme->frame;
	const struct theme_colour *colour = frame->attention ?
		&theme->title.attention : frame->focused ? &theme->title.focused :
		&theme->title.unfocused;
	n += picture_parts(parts + n, pic, frame_state(frame),
		theme->image_scale, 0, 0, width, height);

	/* The titlebar runs from Left to Right, or with Width = "Title" ends
	 * just past the text (plus the room the picture's end piece gives). */
	const struct theme_picture *tp = &theme->titlebar.picture;
	int bar_x = theme->titlebar.left;
	int bar_w = width - theme->titlebar.left - theme->titlebar.right;
	double text_left = theme->title.left;
	double text_right = width - theme->title.right;
	if (theme->titlebar.fit_title && ntabs == 1) {
		double end = draw_title(cr, theme, title, text_left, text_right,
			colour, false);
		int fitted = ceil(end + (tp->focused ? tp->slice.right : 6)) - bar_x;
		if (fitted < bar_w) {
			bar_w = fitted;
		}
	}
	frame->titlebar_width = bar_w > 0 ? bar_w : 0;
	/* Optional titlebar pictures, laid over the frame. */
	if (ntabs == 1 && has_picture(tp) && bar_w > 0) {
		n += picture_parts(parts + n, tp, frame_state(frame),
			theme->image_scale, bar_x, theme->titlebar.top, bar_w,
			theme->titlebar.height);
	}
	parts_draw(cr, parts, n, theme->image_scale);
	if (ntabs == 1) {
		draw_title(cr, theme, title, text_left, text_right, colour, true);
	} else if (bar_w > 0) {
		/* Each tab is a titlebar of its own. The shown one looks as the
		 * frame does; the others look unfocused. */
		int i = 0;
		wl_list_for_each(v, &frame->views, tab_link) {
			bool shown = v == frame->view;
			double x0 = tab_edge(frame, i, ntabs, width, bar_w);
			double x1 = tab_edge(frame, i + 1, ntabs, width, bar_w);
			if (has_picture(tp)) {
				struct part tab[9];
				size_t k = picture_parts(tab, tp, shown ? frame_state(frame)
					: 1, theme->image_scale, round(x0), theme->titlebar.top,
					round(x1) - round(x0), theme->titlebar.height);
				parts_draw(cr, tab, k, theme->image_scale);
			} else if (i > 0) {
				/* No picture: a thin line between tabs. */
				const struct theme_colour *c = &theme->title.unfocused;
				cairo_set_source_rgba(cr, c->r, c->g, c->b, c->a * 0.5);
				cairo_rectangle(cr, round(x0), theme->titlebar.top + 3, 1,
					theme->titlebar.height - 6);
				cairo_fill(cr);
			}
			const char *t = view_title(v);
			draw_title(cr, theme, t ? t : "",
				i == 0 ? text_left : x0 + 6,
				i == ntabs - 1 ? text_right : x1 - 6,
				shown ? colour : &theme->title.unfocused, true);
			i++;
		}
	}
	cairo_destroy(cr);

	struct wlr_buffer *buffer = buffer_from_cairo(surface);
	wlr_scene_buffer_set_buffer(frame->image, buffer);
	wlr_scene_buffer_set_dest_size(frame->image, width, height);
	wlr_buffer_drop(buffer);
	struct theme_box bd = frame_border(frame);
	struct wlr_box hole = {bd.left, bd.top, width - bd.left - bd.right,
		height - bd.top - bd.bottom};
	blur_glass_drawn(frame->image, frame->shaded ? NULL : &hole);
	set_drawn_parts_enabled(frame, true);

	if (frame->drawn) {
		cairo_surface_destroy(frame->drawn);
	}
	frame->drawn = surface;
	frame->drawn_width = width;
	frame->drawn_height = height;
	frame->drawn_focused = frame->focused;
	frame->drawn_attention = frame->attention;
	free(frame->drawn_title);
	frame->drawn_title = key;
}

/* ---- Hit testing --------------------------------------------------------- */

/* How opaque the drawn frame is at x, y (frame coordinates), in percent. */
static int opacity_at(const struct frame *frame, double x, double y) {
	if (!frame->drawn) {
		return 0;
	}
	int px = x * frame->scale, py = y * frame->scale;
	int w = cairo_image_surface_get_width(frame->drawn);
	int h = cairo_image_surface_get_height(frame->drawn);
	if (px < 0 || py < 0 || px >= w || py >= h) {
		return 0;
	}
	const unsigned char *row = cairo_image_surface_get_data(frame->drawn) +
		py * cairo_image_surface_get_stride(frame->drawn);
	uint32_t pixel = ((const uint32_t *)row)[px];
	return (pixel >> 24) * 100 / 255;
}

/* The resize edges at x, y, or 0. Each side has a straight line (Sides,
 * measured in from the frame's outer edge) with a zone Outside and Inside
 * it. Near a corner, within Corner of it, both edges resize. */
static uint32_t resize_edges_at(const struct frame *frame, double x, double y) {
	const struct theme *t = frame->theme;
	double left = t->resize.sides.left;
	double top = t->resize.sides.top;
	double right = frame->drawn_width - t->resize.sides.right;
	double bottom = frame->drawn_height - t->resize.sides.bottom;
	const struct theme_box *out = &t->resize.outside, *in = &t->resize.inside;
	if (x < left - out->left || x >= right + out->right ||
			y < top - out->top || y >= bottom + out->bottom) {
		return 0;
	}
	uint32_t edges = 0;
	if (x < left + in->left) {
		edges |= WLR_EDGE_LEFT;
	} else if (x >= right - in->right) {
		edges |= WLR_EDGE_RIGHT;
	}
	if (y < top + in->top) {
		edges |= WLR_EDGE_TOP;
	} else if (y >= bottom - in->bottom) {
		edges |= WLR_EDGE_BOTTOM;
	}
	int corner = t->resize.corner;
	if (edges == WLR_EDGE_LEFT || edges == WLR_EDGE_RIGHT) {
		if (y < top + corner) {
			edges |= WLR_EDGE_TOP;
		} else if (y >= bottom - corner) {
			edges |= WLR_EDGE_BOTTOM;
		}
	} else if (edges == WLR_EDGE_TOP || edges == WLR_EDGE_BOTTOM) {
		if (x < left + corner) {
			edges |= WLR_EDGE_LEFT;
		} else if (x >= right - corner) {
			edges |= WLR_EDGE_RIGHT;
		}
	}
	return edges;
}

static struct frame_hit hit_local(const struct frame *frame, double x, double y) {
	struct frame_hit hit = {FRAME_PART_NONE, 0, 0, NULL};
	const struct theme *t = frame->theme;
	if (!frame->decorated || frame->fullscreen || !frame->drawn ||
			x < 0 || y < 0 ||
			x >= frame->drawn_width || y >= frame->drawn_height) {
		return hit;
	}
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		if (!frame->buttons[i].node) {
			continue;
		}
		struct wlr_box box = button_box(frame, i, frame->drawn_width);
		if (wlr_box_contains_point(&box, x, y)) {
			hit.part = FRAME_PART_BUTTON;
			hit.button = i;
			return hit;
		}
	}
	hit.edges = resize_edges_at(frame, x, y);
	if (hit.edges) {
		hit.part = FRAME_PART_RESIZE;
		return hit;
	}
	struct wlr_box bar = {t->titlebar.left, t->titlebar.top,
		frame->titlebar_width, t->titlebar.height};
	if (wlr_box_contains_point(&bar, x, y)) {
		hit.part = FRAME_PART_TITLEBAR;
		hit.tab = tab_at(frame, x);
		return hit;
	}
	int opacity = opacity_at(frame, x, y);
	if (opacity > 0 && opacity >= t->click_through) {
		hit.part = FRAME_PART_BORDER;
	}
	return hit;
}

struct frame_hit frame_hit_at(const struct frame *frame, double x, double y) {
	return hit_local(frame, x - frame->tree->node.x, y - frame->tree->node.y);
}

/* Asked by the scene graph whether a point on the frame's picture takes
 * input. Where it doesn't, the pointer reaches whatever is below. */
static bool image_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	const struct frame *frame = buffer->node.data;
	return hit_local(frame, *sx, *sy).part != FRAME_PART_NONE;
}

/* Each button's scene node and one buffer per state, sharing the theme's
 * pictures. */
static void create_buttons(struct frame *frame) {
	for (int k = 0; k < THEME_BUTTON_KINDS; k++) {
		const struct theme_button *tb = &frame->theme->buttons[k];
		struct frame_button *fb = &frame->buttons[k];
		if (!tb->shown) {
			continue;
		}
		for (int i = 0; i < THEME_BUTTON_STATES; i++) {
			fb->states[i] = buffer_from_cairo(tb->image[i]);
		}
		fb->node = wlr_scene_buffer_create(frame->tree, NULL);
		wlr_scene_node_set_enabled(&fb->node->node, false);
	}
}

static void destroy_buttons(struct frame *frame) {
	for (int k = 0; k < THEME_BUTTON_KINDS; k++) {
		struct frame_button *fb = &frame->buttons[k];
		for (int i = 0; i < THEME_BUTTON_STATES; i++) {
			if (fb->states[i]) {
				wlr_buffer_drop(fb->states[i]);
			}
		}
		if (fb->node) {
			wlr_scene_node_destroy(&fb->node->node);
		}
		*fb = (struct frame_button){0};
	}
}

struct frame *frame_create(struct wlr_scene_tree *parent, struct view *view,
		const struct theme *theme) {
	struct frame *frame = calloc(1, sizeof(*frame));
	frame->view = view;
	frame->opacity_focused = frame->opacity_unfocused = 1;
	frame->base = frame->theme = theme;
	frame->scale = 1;
	frame->layer = FRAME_LAYER_NORMAL;
	wl_list_init(&frame->views);
	frame->tree = wlr_scene_tree_create(parent);
	frame->tree->node.data = frame;
	for (int p = 0; p < 8; p++) {
		frame->shadow[p] = wlr_scene_buffer_create(frame->tree, NULL);
		frame->shadow[p]->point_accepts_input = shadow_accepts_input;
		wlr_scene_node_set_enabled(&frame->shadow[p]->node, false);
	}
	frame->image = wlr_scene_buffer_create(frame->tree, NULL);
	frame->image->node.data = frame;
	frame->image->point_accepts_input = image_accepts_input;
	wlr_scene_node_set_enabled(&frame->image->node, false);
	create_buttons(frame);
	if (view) {
		frame_add_view(frame, view, NULL);
	}
	return frame;
}

void frame_add_view(struct frame *frame, struct view *view,
		struct view *after) {
	view->frame = frame;
	wl_list_insert(after ? &after->tab_link : frame->views.prev,
		&view->tab_link);
	if (view->content) {
		wlr_scene_node_reparent(&view->content->node, frame->tree);
		/* Below the buttons, which may overlap it. */
		wlr_scene_node_place_above(&view->content->node, &frame->image->node);
	}
	/* Among other tabs it stays hidden until it is shown or focused. */
	frame_show_view(frame, frame->view ? frame->view : view);
	frame_update_decorated(frame);
}

void frame_remove_view(struct frame *frame, struct view *view) {
	if (frame->view == view) {
		struct view *next = frame_view_rel(frame, view, 1);
		frame->view = next != view ? next : NULL;
	}
	wl_list_remove(&view->tab_link);
	wl_list_init(&view->tab_link);
	if (frame->view) {
		frame_show_view(frame, frame->view);
		frame_update_decorated(frame);
	}
}

void frame_move_view(struct frame *frame, struct view *view,
		struct view *target) {
	if (view == target) {
		return;
	}
	bool before = false;
	struct view *v;
	wl_list_for_each(v, &frame->views, tab_link) {
		if (v == view || v == target) {
			before = v == view;
			break;
		}
	}
	wl_list_remove(&view->tab_link);
	wl_list_insert(before ? &target->tab_link : target->tab_link.prev,
		&view->tab_link);
	frame_update(frame);
}

void frame_show_view(struct frame *frame, struct view *view) {
	frame->view = view;
	frame_update(frame);
}

void frame_update_decorated(struct frame *frame) {
	if (frame->view) {
		frame_set_decorated(frame, frame->view->decorated ||
			frame_count_views(frame) > 1);
	}
}

static void use_theme(struct frame *frame, const struct theme *theme) {
	if (theme == frame->theme) {
		return;
	}
	/* Keep the window itself where it is, as the border may change. */
	struct theme_box old = frame_border(frame);
	destroy_buttons(frame);
	frame->theme = theme;
	create_buttons(frame);
	struct theme_box b = frame_border(frame);
	wlr_scene_node_set_position(&frame->tree->node,
		frame->tree->node.x + old.left - b.left,
		frame->tree->node.y + old.top - b.top);
	frame->drawn_width = 0; /* force a redraw */
	frame_update(frame);
}

static unsigned variant_kinds(const struct frame *frame) {
	return (frame->attention ? 1u << THEME_VARIANT_URGENT : 0) |
		(frame->shaded ? 1u << THEME_VARIANT_SHADED : 0) |
		(frame->maximized ? 1u << THEME_VARIANT_MAXIMIZED : 0) |
		(frame->dialog ? 1u << THEME_VARIANT_DIALOG : 0) |
		frame->rule_variants;
}

void frame_update_variant(struct frame *frame) {
	use_theme(frame, theme_pick(frame->base, variant_kinds(frame)));
}

void frame_set_theme(struct frame *frame, const struct theme *theme) {
	frame->base = theme;
	frame_update_variant(frame);
}

void frame_destroy(struct frame *frame) {
	destroy_buttons(frame);
	if (frame->drawn) {
		cairo_surface_destroy(frame->drawn);
	}
	free(frame->drawn_title);
	wlr_scene_node_destroy(&frame->tree->node);
	free(frame);
}

static void set_buffer_opacity(struct wlr_scene_buffer *buffer, int sx,
		int sy, void *data) {
	(void)sx, (void)sy;
	float opacity = *(float *)data;
	if (buffer->opacity != opacity) {
		wlr_scene_buffer_set_opacity(buffer, opacity);
	}
}

/* Every part of the frame and its window at the rule's Opacity. Run after
 * each commit, so surfaces the app adds later get it too. */
static void apply_opacity(struct frame *frame) {
	float opacity = frame->focused ? frame->opacity_focused :
		frame->opacity_unfocused;
	wlr_scene_node_for_each_buffer(&frame->tree->node, set_buffer_opacity,
		&opacity);
}

/* Tell windows that must know where they are on screen (X11's do). */
static void notify_moved(struct frame *frame) {
	struct view *view;
	wl_list_for_each(view, &frame->views, tab_link) {
		if (view->impl->moved) {
			view->impl->moved(view);
		}
	}
}

void frame_update(struct frame *frame) {
	if (!frame->view) {
		return;
	}
	struct theme_box b = frame_border(frame);
	struct view *view;
	wl_list_for_each(view, &frame->views, tab_link) {
		if (!view->content) {
			continue;
		}
		struct wlr_box geo;
		view->impl->get_geometry(view, &geo);
		wlr_scene_node_set_position(&view->content->node,
			b.left - geo.x, b.top - geo.y);
		wlr_scene_node_set_enabled(&view->content->node,
			view == frame->view && !frame->shaded);
	}
	redraw(frame);
	apply_opacity(frame);	notify_moved(frame);
}

static void frame_set_decorated(struct frame *frame, bool decorated) {
	if (frame->decorated == decorated) {
		return;
	}
	/* Keep the window itself where it is; the frame grows around it. */
	struct theme_box old = frame_border(frame);
	frame->decorated = decorated;
	struct theme_box b = frame_border(frame);
	wlr_scene_node_set_position(&frame->tree->node,
		frame->tree->node.x + old.left - b.left,
		frame->tree->node.y + old.top - b.top);
	frame_update(frame);
}

void frame_set_focused(struct frame *frame, bool focused) {
	frame->focused = focused;
	redraw(frame);
	apply_opacity(frame);
}

void frame_set_attention(struct frame *frame, bool attention) {
	if (attention == frame->attention) {
		return;
	}
	frame->attention = attention;
	frame_update_variant(frame);
	redraw(frame);
}

void frame_set_scale(struct frame *frame, double scale) {
	if (scale <= 0 || scale == frame->scale) {
		return;
	}
	frame->scale = scale;
	frame->drawn_width = 0;  /* force a redraw */
	redraw(frame);
}

void frame_set_shaded(struct frame *frame, bool shaded) {
	frame->shaded = shaded;
	frame_update_variant(frame);
	frame_update(frame);
}

void frame_set_fullscreen(struct frame *frame, bool fullscreen) {
	frame->fullscreen = fullscreen;
	frame_update(frame);
}

void frame_set_button_state(struct frame *frame, enum theme_button_kind kind,
		bool hover, bool pressed) {
	frame->buttons[kind].hover = hover;
	frame->buttons[kind].pressed = pressed;
	frame_update_buttons(frame);
}

void frame_get_position(const struct frame *frame, int *x, int *y) {
	*x = frame->tree->node.x;
	*y = frame->tree->node.y;
}

void frame_set_position(struct frame *frame, int x, int y) {
	wlr_scene_node_set_position(&frame->tree->node, x, y);
	notify_moved(frame);
}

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

/* Not under a fullscreen or fully maximised window, nor a window without
 * VisiWM's frame. */
static void update_shadow(struct frame *frame, int width, int height) {
	if (!frame->decorated || frame->fullscreen ||
			frame->maximized == (FRAME_MAX_HORIZONTAL | FRAME_MAX_VERTICAL)) {
		shadow_hide(&frame->shadow);
		return;
	}
	shadow_show(&frame->shadow, frame->theme, frame->scale, width, height);
}

/* ---- The frame ----------------------------------------------------------- */

struct theme_box frame_border(const struct frame *frame) {
	if (!frame->decorated || frame->fullscreen) {
		return (struct theme_box){0, 0, 0, 0};
	}
	struct theme_box b = frame->theme->border;
	switch (frame->turn) {
	case FRAME_ATTACH_BOTTOM:
		return (struct theme_box){ .left = b.left, .top = b.bottom,
			.right = b.right, .bottom = b.top };
	case FRAME_ATTACH_LEFT:
		return (struct theme_box){ .left = b.top, .top = b.left,
			.right = b.bottom, .bottom = b.right };
	case FRAME_ATTACH_RIGHT:
		return (struct theme_box){ .left = b.bottom, .top = b.left,
			.right = b.top, .bottom = b.right };
	case FRAME_ATTACH_FLOAT:
		b.top = b.bottom;
		return b;
	default:
		return b;
	}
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

static bool looks_focused(const struct frame *frame) {
	return frame->cycle_look ? frame->cycle_look > 0 : frame->focused;
}

/* Show each button's picture for its state. */
void frame_update_buttons(struct frame *frame) {
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		struct frame_button *fb = &frame->buttons[i];
		if (!fb->node) {
			continue;
		}
		enum theme_button_state state = theme_button_state(looks_focused(frame),
			fb->hover, fb->pressed, button_toggled(frame, i));
		node_show_buffer(fb->node, fb->states[state], NULL);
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
	return frame->attention ? 2 : looks_focused(frame) ? 0 : 1;
}

/* A drop-down's frame away from the top edge: the picture alone, turned so
 * that its top faces the edge it hangs from. */
static void draw_turned(cairo_t *cr, const struct frame *frame, int width,
		int height) {
	const struct theme *t = frame->theme;
	bool side = frame->turn == FRAME_ATTACH_LEFT ||
		frame->turn == FRAME_ATTACH_RIGHT;
	struct part parts[9];
	size_t n = picture_parts(parts, &t->frame, frame_state(frame),
		t->image_scale, 0, 0, side ? height : width, side ? width : height);
	cairo_matrix_t m;
	if (frame->turn == FRAME_ATTACH_LEFT) {
		cairo_matrix_init(&m, 0, 1, 1, 0, 0, 0);
	} else if (frame->turn == FRAME_ATTACH_RIGHT) {
		cairo_matrix_init(&m, 0, 1, -1, 0, width, 0);
	} else {
		cairo_matrix_init(&m, 1, 0, 0, -1, 0, height);
	}
	if (frame->turn == FRAME_ATTACH_FLOAT) {
		/* The bottom half, and its mirror image above it. */
		int half = height / 2;
		cairo_save(cr);
		cairo_rectangle(cr, 0, half, width, height - half);
		cairo_clip(cr);
		parts_draw(cr, parts, n, t->image_scale);
		cairo_restore(cr);
		cairo_rectangle(cr, 0, 0, width, half);
		cairo_clip(cr);
	}
	cairo_transform(cr, &m);
	parts_draw(cr, parts, n, t->image_scale);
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
		shadow_hide(&frame->shadow);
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
			looks_focused(frame) == frame->drawn_focused &&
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

	if (frame->turn > FRAME_ATTACH_TOP) {
		draw_turned(cr, frame, width, height);
		frame->titlebar_width = 0;
		goto drawn;
	}
	/* The look is a list of parts: the frame picture's nine, then the
	 * titlebar picture's nine laid over it. */
	struct part parts[18];
	size_t n = 0;
	const struct theme_picture *pic = &theme->frame;
	const struct theme_colour *colour = frame->attention ?
		&theme->title.attention : looks_focused(frame) ? &theme->title.focused :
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
drawn:
	cairo_destroy(cr);

	struct wlr_buffer *buffer = buffer_from_cairo(surface);
	node_show_buffer(frame->image, buffer, NULL);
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
	frame->drawn_focused = looks_focused(frame);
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
	/* A drop-down stays where its settings put it. */
	hit.edges = frame->attach ? 0 : resize_edges_at(frame, x, y);
	if (hit.edges) {
		hit.part = FRAME_PART_RESIZE;
		return hit;
	}
	struct wlr_box bar = {t->titlebar.left, t->titlebar.top,
		frame->titlebar_width, t->titlebar.height};
	if (!frame->turn && wlr_box_contains_point(&bar, x, y)) {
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
	if (frame->turn) {
		return;
	}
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
	shadow_create(&frame->shadow, frame->tree);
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

static void use_theme(struct frame *frame, const struct theme *theme,
		enum frame_attach turn) {
	if (theme == frame->theme && turn == frame->turn) {
		return;
	}
	/* Keep the window itself where it is, as the border may change. */
	struct theme_box old = frame_border(frame);
	destroy_buttons(frame);
	frame->theme = theme;
	frame->turn = turn;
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
	if (!frame->attach) {
		use_theme(frame, theme_pick(frame->base, variant_kinds(frame)),
			FRAME_ATTACH_NONE);
		return;
	}
	const struct theme *t = frame->base->variants[THEME_VARIANT_DROPDOWN];
	t = t ? t : frame->base->variants[THEME_VARIANT_BORDERLESS];
	use_theme(frame, t ? t : frame->base,
		t ? frame->attach : FRAME_ATTACH_NONE);
}

void frame_set_attach(struct frame *frame, enum frame_attach attach) {
	if (attach != frame->attach) {
		frame->attach = attach;
		frame_update_variant(frame);
	}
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
	float opacity = looks_focused(frame) ? frame->opacity_focused :
		frame->opacity_unfocused;
	opacity *= frame->theme->opacity[!looks_focused(frame)] / 100.0f;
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
		/* wlroots has already moved the surface inside it, by the shadow
		 * an app draws around itself. */
		wlr_scene_node_set_position(&view->content->node, b.left, b.top);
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

void frame_set_cycle_look(struct frame *frame, int look) {
	if (frame->cycle_look != look) {
		frame->cycle_look = look;
		redraw(frame);
		apply_opacity(frame);
	}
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

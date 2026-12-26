// SPDX-License-Identifier: GPL-2.0-or-later
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pango/pangocairo.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include "cairo_buffer.h"
#include "parts.h"
#include "popup.h"

struct popup {
	struct wlr_scene_buffer *buffer;
	char *text;  /* see popup_text */
	size_t len, size;
};

static bool never_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	return false;
}

struct popup *popup_create(struct wlr_scene_tree *parent) {
	struct popup *popup = calloc(1, sizeof(*popup));
	popup->buffer = wlr_scene_buffer_create(parent, NULL);
	popup->buffer->point_accepts_input = never_accepts_input;
	wlr_scene_node_set_enabled(&popup->buffer->node, false);
	return popup;
}

void popup_destroy(struct popup *popup) {
	if (popup) {
		wlr_scene_node_destroy(&popup->buffer->node);
		free(popup->text);
		free(popup);
	}
}

static void set_colour(cairo_t *cr, const struct theme_colour *c) {
	cairo_set_source_rgba(cr, c->r, c->g, c->b, c->a);
}

/* A box in look at x, y, w, h. */
static void draw_look(cairo_t *cr, const struct theme *theme,
		const struct theme_look *look, double x, double y, double w,
		double h) {
	if (w <= 0 || h <= 0) {
		return;
	}
	if (look->picture) {
		struct part parts[9];
		size_t n = parts_nine_slice(parts, look->picture, theme->image_scale,
			look->slice, look->fill, x, y, w, h);
		parts_draw(cr, parts, n, theme->image_scale);
		return;
	}
	double bw = look->border_width;
	if (2 * bw >= w || 2 * bw >= h) {
		set_colour(cr, &look->border_colour);
		cairo_rectangle(cr, x, y, w, h);
		cairo_fill(cr);
		return;
	}
	if (bw > 0) {
		set_colour(cr, &look->border_colour);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
		cairo_rectangle(cr, x, y, w, h);
		cairo_rectangle(cr, x + bw, y + bw, w - 2 * bw, h - 2 * bw);
		cairo_fill(cr);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
	}
	set_colour(cr, &look->background);
	cairo_rectangle(cr, x + bw, y + bw, w - 2 * bw, h - 2 * bw);
	cairo_fill(cr);
}

/* A line of text, cut short with an ellipsis past width (-1: never). */
static PangoLayout *make_layout(cairo_t *cr, const struct theme *theme,
		const char *text, int width) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	pango_cairo_context_set_resolution(pango_layout_get_context(layout), 96);
	PangoFontDescription *font =
		pango_font_description_from_string(theme->popup.font);
	pango_layout_set_font_description(layout, font);
	pango_font_description_free(font);
	pango_layout_set_single_paragraph_mode(layout, true);
	if (width > 0) {
		pango_layout_set_width(layout, width * PANGO_SCALE);
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	}
	pango_layout_set_text(layout, text ? text : "", -1);
	return layout;
}

static void text_size(cairo_t *cr, const struct theme *theme,
		const char *text, int max, int *w, int *h) {
	PangoLayout *layout = make_layout(cr, theme, text, max);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	g_object_unref(layout);
	*w = logical.width;
	*h = logical.height;
}

/* Draw text with its logical box's top left at x, y; centred in width if
 * centre. */
static void draw_text(cairo_t *cr, const struct theme *theme,
		const char *text, int max, const struct theme_colour *colour,
		double x, double y, int width, bool centre) {
	PangoLayout *layout = make_layout(cr, theme, text, max);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	if (centre && logical.width < width) {
		x += (width - logical.width) / 2;
	}
	set_colour(cr, colour);
	cairo_move_to(cr, x - logical.x, y - logical.y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

/* The sizes of each part, worked out before drawing. */
struct measure {
	int width, height;          /* the whole box */
	int title_h, row_h;
	int grid_rows, grid_w, grid_h;
};

static void measure(cairo_t *cr, const struct theme *theme,
		const struct popup_content *c, int max, struct measure *m) {
	const struct theme_box *pad = &theme->popup.padding;
	const struct theme_box *ipad = &theme->popup.item_padding;
	int inner_w = 0, inner_h = 0, parts = 0, w, h;
	*m = (struct measure){0};
	if (c->title) {
		text_size(cr, theme, c->title, max, &w, &m->title_h);
		inner_w = w;
		inner_h += m->title_h;
		parts++;
	}
	if (c->nrows > 0) {
		int row_max = max > 0 ? max - ipad->left - ipad->right : -1;
		if (row_max == 0) {
			row_max = 1;
		}
		for (int i = 0; i < c->nrows; i++) {
			text_size(cr, theme, c->rows[i], row_max, &w, &h);
			w += ipad->left + ipad->right;
			inner_w = w > inner_w ? w : inner_w;
			h += ipad->top + ipad->bottom;
			m->row_h = h > m->row_h ? h : m->row_h;
		}
		inner_h += (parts ? theme->popup.spacing : 0) + c->nrows * m->row_h;
		parts++;
	}
	if (c->cells > 0 && c->cols > 0) {
		int cols = c->cols < c->cells ? c->cols : c->cells;
		int gap = theme->popup.cell_gap;
		m->grid_rows = (c->cells + cols - 1) / cols;
		m->grid_w = cols * theme->popup.cell_width + (cols - 1) * gap;
		m->grid_h = m->grid_rows * theme->popup.cell_height +
			(m->grid_rows - 1) * gap;
		inner_w = m->grid_w > inner_w ? m->grid_w : inner_w;
		inner_h += (parts ? theme->popup.spacing : 0) + m->grid_h;
	}
	m->width = inner_w + pad->left + pad->right;
	m->height = inner_h + pad->top + pad->bottom;
	if (m->width < 1) {
		m->width = 1;
	}
	if (m->height < 1) {
		m->height = 1;
	}
}

static void draw(cairo_t *cr, const struct theme *theme,
		const struct popup_content *c, int max, const struct measure *m) {
	const struct theme_box *pad = &theme->popup.padding;
	const struct theme_box *ipad = &theme->popup.item_padding;
	int inner_w = m->width - pad->left - pad->right;
	double y = pad->top;
	bool first = true;
	draw_look(cr, theme, &theme->popup.look, 0, 0, m->width, m->height);
	if (c->title) {
		draw_text(cr, theme, c->title, max, &theme->popup.text, pad->left,
			y, inner_w, true);
		y += m->title_h;
		first = false;
	}
	if (c->nrows > 0) {
		y += first ? 0 : theme->popup.spacing;
		int row_max = max > 0 ? max - ipad->left - ipad->right : -1;
		for (int i = 0; i < c->nrows; i++) {
			const struct theme_item *item = i == c->selected ?
				&theme->popup.selected : &theme->popup.item;
			draw_look(cr, theme, &item->look, pad->left, y, inner_w,
				m->row_h);
			draw_text(cr, theme, c->rows[i], row_max > 0 ? row_max : 1,
				&item->text, pad->left + ipad->left, y + ipad->top,
				inner_w - ipad->left - ipad->right, false);
			y += m->row_h;
		}
		first = false;
	}
	if (m->grid_rows > 0) {
		y += first ? 0 : theme->popup.spacing;
		int cols = c->cols < c->cells ? c->cols : c->cells;
		int cw = theme->popup.cell_width, ch = theme->popup.cell_height;
		int gap = theme->popup.cell_gap;
		double x0 = pad->left + (inner_w - m->grid_w) / 2;
		for (int i = 0; i < c->cells; i++) {
			draw_look(cr, theme, i == c->current ?
				&theme->popup.current_cell : &theme->popup.cell,
				x0 + (i % cols) * (cw + gap), y + (i / cols) * (ch + gap),
				cw, ch);
		}
	}
}

/* Add to popup->text, with tabs and line breaks in s made spaces. */
static void add_text(struct popup *popup, const char *s, bool clean) {
	size_t n = strlen(s);
	if (popup->len + n + 1 > popup->size) {
		popup->size = (popup->len + n + 1) * 2;
		popup->text = realloc(popup->text, popup->size);
	}
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		popup->text[popup->len++] =
			clean && (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
	}
	popup->text[popup->len] = '\0';
}

static void describe(struct popup *popup, const struct popup_content *c) {
	popup->len = 0;
	add_text(popup, "", false);
	if (c->title) {
		add_text(popup, "title\t", false);
		add_text(popup, c->title, true);
		add_text(popup, "\n", false);
	}
	for (int i = 0; i < c->nrows; i++) {
		add_text(popup, i == c->selected ? "row\t*\t" : "row\t-\t", false);
		add_text(popup, c->rows[i] ? c->rows[i] : "", true);
		add_text(popup, "\n", false);
	}
	if (c->cells > 0) {
		char buf[64];
		snprintf(buf, sizeof(buf), "cells\t%d\t%d\n", c->cells,
			c->current >= 0 && c->current < c->cells ? c->current + 1 : 0);
		add_text(popup, buf, false);
	}
}

static void show(struct popup *popup, const struct theme *theme,
		const struct popup_content *c, double scale, int max, bool centred,
		struct wlr_box area, int x, int y) {
	describe(popup, c);
	/* Measure first, on a scratch surface. */
	cairo_surface_t *scratch =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(scratch);
	struct measure m;
	measure(cr, theme, c, max, &m);
	cairo_destroy(cr);
	cairo_surface_destroy(scratch);

	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		ceil(m.width * scale), ceil(m.height * scale));
	cr = cairo_create(surface);
	cairo_scale(cr, scale, scale);
	draw(cr, theme, c, max, &m);
	cairo_destroy(cr);

	struct wlr_buffer *buffer = buffer_from_cairo(surface);
	cairo_surface_destroy(surface);
	wlr_scene_buffer_set_buffer(popup->buffer, buffer);
	wlr_scene_buffer_set_dest_size(popup->buffer, m.width, m.height);
	wlr_buffer_drop(buffer);
	if (centred) {
		x = area.x + (area.width - m.width) / 2;
		y = area.y + (area.height - m.height) / 2;
	}
	wlr_scene_node_set_position(&popup->buffer->node, x, y);
	wlr_scene_node_set_enabled(&popup->buffer->node, true);
}

void popup_show_centred(struct popup *popup, const struct theme *theme,
		const struct popup_content *content, double scale,
		struct wlr_box area) {
	const struct theme_box *pad = &theme->popup.padding;
	int max = area.width * 2 / 3 - pad->left - pad->right;
	show(popup, theme, content, scale, max > 1 ? max : 1, true, area, 0, 0);
}

void popup_show(struct popup *popup, const struct theme *theme,
		const char *text, double scale, int x, int y) {
	struct popup_content c = { .title = text, .selected = -1, .current = -1 };
	show(popup, theme, &c, scale, -1, false, (struct wlr_box){0}, x, y);
}

void popup_hide(struct popup *popup) {
	wlr_scene_node_set_enabled(&popup->buffer->node, false);
}

bool popup_shown(const struct popup *popup) {
	return popup->buffer->node.enabled;
}

const char *popup_text(const struct popup *popup) {
	return popup_shown(popup) ? popup->text : NULL;
}

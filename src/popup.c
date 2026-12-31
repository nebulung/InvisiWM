// SPDX-License-Identifier: GPL-2.0-or-later
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pango/pangocairo.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include "blur.h"
#include "cairo_buffer.h"
#include "draw.h"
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

static void text_size(cairo_t *cr, const struct theme *theme,
		const char *text, int max, int *w, int *h) {
	PangoLayout *layout = draw_layout(cr, theme->popup.font, text, max);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	g_object_unref(layout);
	*w = logical.width;
	*h = logical.height;
}

/* Draw text with its logical box's top left at x, y; centered in width if
 * center. */
static void draw_text(cairo_t *cr, const struct theme *theme,
		const char *text, int max, const struct theme_color *color,
		double x, double y, int width, bool center) {
	PangoLayout *layout = draw_layout(cr, theme->popup.font, text, max);
	PangoRectangle logical;
	pango_layout_get_pixel_extents(layout, NULL, &logical);
	if (center && logical.width < width) {
		x += (width - logical.width) / 2;
	}
	draw_color(cr, color);
	cairo_move_to(cr, x - logical.x, y - logical.y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

/* What a row's icon and the gap after it take. */
static int icon_room(const struct theme *theme,
		const struct popup_content *c) {
	return c->icons ? theme->popup.icon_size +
		theme->popup.item_padding.left : 0;
}

static void more_text(char *buf, size_t size, int n) {
	snprintf(buf, size, "%d more", n);
}

/* How many rows there are past an end of those shown, if any. */
static void draw_more(cairo_t *cr, const struct theme *theme, int n,
		double x, double y, int width) {
	if (n > 0) {
		char more[32];
		more_text(more, sizeof(more), n);
		draw_text(cr, theme, more, width, &theme->popup.text, x, y, width,
			true);
	}
}

static void draw_icon(cairo_t *cr, cairo_surface_t *s, double x, double y,
		int size) {
	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_scale(cr, (double)size / cairo_image_surface_get_width(s),
		(double)size / cairo_image_surface_get_height(s));
	cairo_set_source_surface(cr, s, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* The sizes of each part, worked out before drawing. */
struct measure {
	int width, height;          /* the whole box */
	int title_h, row_h;
	int first, shown;           /* the rows there is room for */
	int more_h;                 /* a line for the others, over and under */
	int grid_rows, grid_w, grid_h;
};

static void measure(cairo_t *cr, const struct theme *theme,
		const struct popup_content *c, int max, int max_h,
		struct measure *m) {
	const struct theme_box *pad = &theme->popup.padding;
	const struct theme_box *ipad = &theme->popup.item_padding;
	int icon = icon_room(theme, c);
	int inner_w = 0, inner_h = 0, parts = 0, w, h;
	*m = (struct measure){0};
	if (c->title) {
		text_size(cr, theme, c->title, max, &w, &m->title_h);
		inner_w = w;
		inner_h += m->title_h;
		parts++;
	}
	if (c->nrows > 0) {
		int row_max = max > 0 ? max - ipad->left - ipad->right - icon : -1;
		if (max > 0 && row_max < 1) {
			row_max = 1;
		}
		for (int i = 0; i < c->nrows; i++) {
			text_size(cr, theme, c->rows[i], row_max, &w, &h);
			w += ipad->left + ipad->right + icon;
			h = icon && theme->popup.icon_size > h ?
				theme->popup.icon_size : h;
			inner_w = w > inner_w ? w : inner_w;
			h += ipad->top + ipad->bottom;
			m->row_h = h > m->row_h ? h : m->row_h;
		}
		inner_h += parts ? theme->popup.spacing : 0;
		m->shown = c->nrows;
		if (max_h > 0 && inner_h + c->nrows * m->row_h > max_h) {
			char more[32];
			more_text(more, sizeof(more), c->nrows);
			text_size(cr, theme, more, max, &w, &m->more_h);
			inner_w = w > inner_w ? w : inner_w;
			m->shown = (max_h - inner_h - 2 * m->more_h) / m->row_h;
			m->shown = m->shown < 1 ? 1 : m->shown;
			m->first = c->selected - m->shown / 2;
			if (m->first > c->nrows - m->shown) {
				m->first = c->nrows - m->shown;
			}
			m->first = m->first < 0 ? 0 : m->first;
		}
		inner_h += m->shown * m->row_h + 2 * m->more_h;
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
		int icon = icon_room(theme, c), size = theme->popup.icon_size;
		int row_max = max > 0 ? max - ipad->left - ipad->right - icon : -1;
		if (m->more_h) {
			draw_more(cr, theme, m->first, pad->left, y, inner_w);
			y += m->more_h;
		}
		int content = m->row_h - ipad->top - ipad->bottom;
		for (int i = m->first; i < m->first + m->shown; i++) {
			const struct theme_item *item = i == c->selected ?
				&theme->popup.selected : &theme->popup.item;
			draw_look(cr, theme, &item->look, pad->left, y, inner_w,
				m->row_h);
			if (icon && c->icons[i]) {
				draw_icon(cr, c->icons[i], pad->left + ipad->left,
					y + ipad->top + (content - size) / 2, size);
			}
			int w, h;
			text_size(cr, theme, c->rows[i], row_max > 0 ? row_max : 1, &w,
				&h);
			draw_text(cr, theme, c->rows[i], row_max > 0 ? row_max : 1,
				&item->text, pad->left + ipad->left + icon,
				y + ipad->top + (icon ? (content - h) / 2 : 0),
				inner_w - ipad->left - ipad->right - icon, false);
			y += m->row_h;
		}
		if (m->more_h) {
			draw_more(cr, theme, c->nrows - m->first - m->shown, pad->left,
				y, inner_w);
			y += m->more_h;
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
		add_text(popup, c->icons && c->icons[i] ? "\ticon" : "", false);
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
		const struct popup_content *c, double scale, int max, int max_h, bool centered,
		struct wlr_box area, int x, int y) {
	describe(popup, c);
	/* Measure first, on a scratch surface. */
	cairo_surface_t *scratch =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(scratch);
	struct measure m;
	measure(cr, theme, c, max, max_h, &m);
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
	node_show_buffer(popup->buffer, buffer, NULL);
	wlr_scene_buffer_set_dest_size(popup->buffer, m.width, m.height);
	wlr_buffer_drop(buffer);
	blur_glass_drawn(popup->buffer, NULL);
	if (centered) {
		x = area.x + (area.width - m.width) / 2;
		y = area.y + (area.height - m.height) / 2;
	}
	wlr_scene_node_set_position(&popup->buffer->node, x, y);
	wlr_scene_node_set_enabled(&popup->buffer->node, true);
}

void popup_show_centered(struct popup *popup, const struct theme *theme,
		const struct popup_content *content, double scale,
		struct wlr_box area) {
	const struct theme_box *pad = &theme->popup.padding;
	int max = area.width * 2 / 3 - pad->left - pad->right;
	int max_h = area.height * 9 / 10 - pad->top - pad->bottom;
	show(popup, theme, content, scale, max > 1 ? max : 1,
		max_h > 1 ? max_h : 1, true, area, 0, 0);
}

void popup_show(struct popup *popup, const struct theme *theme,
		const char *text, double scale, int x, int y) {
	struct popup_content c = { .title = text, .selected = -1, .current = -1 };
	show(popup, theme, &c, scale, -1, -1, false, (struct wlr_box){0}, x, y);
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

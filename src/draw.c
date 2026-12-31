// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdint.h>
#include <pango/pangocairo.h>
#include "draw.h"
#include "parts.h"

void draw_colour(cairo_t *cr, const struct theme_colour *c) {
	cairo_set_source_rgba(cr, c->r, c->g, c->b, c->a);
}

/* A box in look at x, y, w, h. */
void draw_look(cairo_t *cr, const struct theme *theme,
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
	parts_texture(cr, look, x, y, w, h);
}

/* Whether nothing is drawn in the middle of look: no box to tint. */
static bool look_is_open(const struct theme_look *look) {
	cairo_surface_t *s = look->picture;
	if (!s) {
		return look->background.a <= 0 && look->background_to.a <= 0;
	}
	if (cairo_image_surface_get_format(s) != CAIRO_FORMAT_ARGB32) {
		return false;
	}
	cairo_surface_flush(s);
	const unsigned char *row = cairo_image_surface_get_data(s) +
		cairo_image_surface_get_height(s) / 2 *
		cairo_image_surface_get_stride(s);
	uint32_t middle = ((const uint32_t *)row)[
		cairo_image_surface_get_width(s) / 2];
	return middle >> 24 < 16;
}

/* The corners of a tint over nothing, where the theme doesn't say. */
#define TINT_RADIUS 6

bool draw_is_open_tint(const struct theme_bar_item *item) {
	return item->tint && look_is_open(&item->look);
}

void draw_tint(cairo_t *cr, const struct theme_bar_item *item, double x,
		double y, double w, double h) {
	const struct theme_look *look = &item->look;
	cairo_set_source_rgba(cr, item->text.r, item->text.g, item->text.b,
		0.14 * item->text.a);
	parts_round_box(cr, x, y, w, h, look->radius_set || look->radius ?
		look->radius : TINT_RADIUS);
	cairo_fill(cr);
}

void draw_item(cairo_t *cr, const struct theme *theme,
		const struct theme_bar_item *item, double x, double y, double w,
		double h) {
	const struct theme_look *look = &item->look;
	if (!item->tint) {
		draw_look(cr, theme, look, x, y, w, h);
		return;
	}
	if (w <= 0 || h <= 0) {
		return;
	}
	/* A faint box would hardly take the tint, so it goes on top of that. */
	bool faint = !look->picture && look->background.a < 0.25 &&
		look->background_to.a < 0.25;
	if (faint || look_is_open(look)) {
		draw_look(cr, theme, look, x, y, w, h);
		draw_tint(cr, item, x, y, w, h);
		return;
	}
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h);
	cairo_clip(cr);
	cairo_push_group(cr);
	draw_look(cr, theme, look, x, y, w, h);
	/* Only where the look is, so round corners stay. */
	cairo_set_operator(cr, CAIRO_OPERATOR_ATOP);
	cairo_set_source_rgba(cr, item->text.r, item->text.g, item->text.b,
		0.14 * item->text.a);
	cairo_paint(cr);
	cairo_pop_group_to_source(cr);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* A line of text, cut short with an ellipsis past width (-1: never). */
PangoLayout *draw_layout(cairo_t *cr, const char *font_name,
		const char *text, int width) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	pango_cairo_context_set_resolution(pango_layout_get_context(layout), 96);
	PangoFontDescription *font =
		pango_font_description_from_string(font_name);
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

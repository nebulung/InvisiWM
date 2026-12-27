// SPDX-License-Identifier: GPL-2.0-or-later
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
	double bw = look->border_width;
	if (2 * bw >= w || 2 * bw >= h) {
		draw_colour(cr, &look->border_colour);
		cairo_rectangle(cr, x, y, w, h);
		cairo_fill(cr);
		return;
	}
	if (bw > 0) {
		draw_colour(cr, &look->border_colour);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
		cairo_rectangle(cr, x, y, w, h);
		cairo_rectangle(cr, x + bw, y + bw, w - 2 * bw, h - 2 * bw);
		cairo_fill(cr);
		cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
	}
	draw_colour(cr, &look->background);
	cairo_rectangle(cr, x + bw, y + bw, w - 2 * bw, h - 2 * bw);
	cairo_fill(cr);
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

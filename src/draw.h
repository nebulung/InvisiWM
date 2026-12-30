// SPDX-License-Identifier: GPL-2.0-or-later
/* Drawing shared by popups and menus: theme boxes and lines of text. */
#ifndef INVISIWM_DRAW_H
#define INVISIWM_DRAW_H

#include <cairo.h>
#include <pango/pangocairo.h>
#include "theme.h"

void draw_colour(cairo_t *cr, const struct theme_colour *c);

/* A box in look at x, y, w, h: its picture nine-sliced, or its colours. */
void draw_look(cairo_t *cr, const struct theme *theme,
	const struct theme_look *look, double x, double y, double w, double h);

/* The box of a part of the systembar or its menus; one that is a Hover the
 * theme left out is tinted with its text's colour. */
void draw_item(cairo_t *cr, const struct theme *theme,
	const struct theme_bar_item *item, double x, double y, double w,
	double h);

/* Whether item is such a Hover with nothing drawn in its middle, so that its
 * tint is a box of its own; and that box alone. */
bool draw_is_open_tint(const struct theme_bar_item *item);
void draw_tint(cairo_t *cr, const struct theme_bar_item *item, double x,
	double y, double w, double h);

/* A separator across x, y, w, h, or upright if it is higher than wide: its
 * picture or colours; or, with only a bevel, a groove cut in what is behind it
 * (a ridge if Raised), 2 px thick at most, that fades out at its ends. */
void draw_separator(cairo_t *cr, const struct theme *theme,
	const struct theme_look *look, double x, double y, double w, double h);

/* A line of text in font, cut short with an ellipsis past width (-1:
 * never). Release it with g_object_unref. */
PangoLayout *draw_layout(cairo_t *cr, const char *font, const char *text,
	int width);

#endif

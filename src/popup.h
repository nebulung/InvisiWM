// SPDX-License-Identifier: GPL-2.0-or-later
/* A popup: a box drawn with the theme's Popup look. It can hold a title
 * line, a list of rows with one picked out, and a grid of workspace cells
 * with the current one picked out, in that order. The key chain, the
 * workspace popup and the NextWindow list all use it. It never takes
 * clicks. */
#ifndef VISIWM_POPUP_H
#define VISIWM_POPUP_H

#include <stdbool.h>
#include <wlr/util/box.h>
#include "theme.h"

struct wlr_scene_tree;
struct popup;

struct popup_content {
	const char *title;          /* NULL: no title line */
	const char *const *rows;    /* nrows rows of text */
	/* An icon before each row, any size, or NULL; one may be NULL, which
	 * leaves its room empty. */
	cairo_surface_t *const *icons;
	int nrows;
	int selected;               /* the row picked out, or -1 */
	int cells, cols;            /* a grid of cells, cols wide; 0: none */
	int current;                /* the cell picked out, or -1 */
};

struct popup *popup_create(struct wlr_scene_tree *parent);
void popup_destroy(struct popup *popup);

/* Show content centered in area (layout coordinates), drawn at scale pixels
 * per logical pixel. Text too long for two thirds of area's width is cut
 * short with an ellipsis, and a list too tall for area shows the rows round
 * the one picked out, and how many more there are. */
void popup_show_centered(struct popup *popup, const struct theme *theme,
	const struct popup_content *content, double scale,
	struct wlr_box area);

/* Show one line of text with its top left corner at x, y. */
void popup_show(struct popup *popup, const struct theme *theme,
	const char *text, double scale, int x, int y);
void popup_hide(struct popup *popup);
bool popup_shown(const struct popup *popup);

/* What the popup shows, for visiwm-ctl and tests, or NULL if hidden.
 * One line per part, fields split by tabs: "title\tTEXT", "row\t*\tTEXT"
 * for the row picked out or "row\t-\tTEXT" for the others, with "\ticon"
 * after it if it has one, and
 * "cells\tCOUNT\tCURRENT" counted from 1 (0: none). */
const char *popup_text(const struct popup *popup);

#endif

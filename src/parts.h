// SPDX-License-Identifier: GPL-2.0-or-later
/* Parts: the pieces a frame is drawn from.
 *
 * A part is a rectangle cut from a picture, drawn into a rectangle of the
 * frame, stretched, tiled or centered to fill it. A frame's look is a list of
 * parts drawn in order. Nine-slice is one way of making that list; theme
 * format 2 and Emerald themes make it in other ways. */
#ifndef VISIWM_PARTS_H
#define VISIWM_PARTS_H

#include <stddef.h>
#include <cairo.h>
#include "theme.h"

enum part_fill {
	PART_STRETCH,   /* scale the source to the destination */
	PART_TILE,      /* repeat the source at its own size */
	/* The source at its own size in the middle, its first and last line of
	 * pixels stretched over the rest; for strips that run across or down. */
	PART_CENTER_ACROSS,
	PART_CENTER_DOWN,
	/* The same, but its two halves move apart as the room grows, and its
	 * middle line of pixels stretches between them. */
	PART_GROW_ACROSS,
	PART_GROW_DOWN,
};

struct part {
	cairo_surface_t *image;        /* not owned */
	double sx, sy, sw, sh;         /* source, in the picture's pixels */
	double dx, dy, dw, dh;         /* destination, in logical pixels */
	enum part_fill fill;
	/* A texture part has look set and no image: the look's texture is
	 * drawn in code into the destination. */
	const struct theme_look *look; /* not owned */
};

/* Draw the parts in order. scale is the pictures' pixels per logical pixel,
 * which sets a tile's or a centered piece's logical size. Parts with no area are skipped. */
void parts_draw(cairo_t *cr, const struct part *parts, size_t count,
	double scale);

/* A path around a box with round corners, or as round as it has room for. */
void parts_round_box(cairo_t *cr, double x, double y, double w, double h,
	double radius);

/* Draw look's texture (everything but its picture) into x, y, w, h. */
void parts_texture(cairo_t *cr, const struct theme_look *look, double x,
	double y, double w, double h);

/* A texture part for look at x, y, w, h. */
static inline struct part parts_texture_part(const struct theme_look *look,
		double x, double y, double w, double h) {
	return (struct part){.look = look, .dx = x, .dy = y, .dw = w, .dh = h};
}

/* Cut image into nine parts at slice (logical pixels) to fill x, y, w, h.
 * Corners keep their size, shrunk evenly if the area is smaller than they
 * are. fill gives the left, top, right and bottom strips' fill, or NULL for
 * all stretched; the center always stretches. Writes nine parts to out;
 * returns 9. */
size_t parts_nine_slice(struct part out[9], cairo_surface_t *image,
	double scale, struct theme_box slice, const enum theme_fill fill[4],
	double x, double y, double w, double h);

#endif

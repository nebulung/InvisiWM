// SPDX-License-Identifier: GPL-2.0-or-later
/* A wlroots buffer that shows a Cairo image surface without copying it. */
#ifndef TRINITYWM_CAIRO_BUFFER_H
#define TRINITYWM_CAIRO_BUFFER_H

#include <cairo.h>

struct wlr_buffer;
struct wlr_scene_buffer;
struct pixman_region32;

/* Wrap surface, taking a reference. Release with wlr_buffer_drop. */
struct wlr_buffer *buffer_from_cairo(cairo_surface_t *surface);

/* The surface a buffer from buffer_from_cairo shows, or NULL for any other
 * buffer. No reference is taken. */
cairo_surface_t *cairo_from_buffer(struct wlr_buffer *buffer);

/* Show buffer (NULL: nothing) in node, and keep it for as long as it is
 * shown. wlroots lets go of a buffer once it has made a texture of it, and
 * node->buffer is NULL from then on; blur and the wallpaper look at that.
 * damage: what changed in the buffer, or NULL for all of it. Every buffer of
 * TrinityWM's own goes through here. */
void node_show_buffer(struct wlr_scene_buffer *node, struct wlr_buffer *buffer,
	const struct pixman_region32 *damage);

#endif

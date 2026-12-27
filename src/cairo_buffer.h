// SPDX-License-Identifier: GPL-2.0-or-later
/* A wlroots buffer that shows a Cairo image surface without copying it. */
#ifndef TRINITYWM_CAIRO_BUFFER_H
#define TRINITYWM_CAIRO_BUFFER_H

#include <cairo.h>

struct wlr_buffer;

/* Wrap surface, taking a reference. Release with wlr_buffer_drop. */
struct wlr_buffer *buffer_from_cairo(cairo_surface_t *surface);

/* The surface a buffer from buffer_from_cairo shows, or NULL for any other
 * buffer. No reference is taken. */
cairo_surface_t *cairo_from_buffer(struct wlr_buffer *buffer);

#endif

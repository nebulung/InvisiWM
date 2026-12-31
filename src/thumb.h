// SPDX-License-Identifier: GPL-2.0-or-later
/* A small live picture of a window with its frame. It is drawn from the
 * window's own buffers, shown or not, so windows on other workspaces and
 * hidden ones have one too. */
#ifndef VISIWM_THUMB_H
#define VISIWM_THUMB_H

#include <stdbool.h>
#include <stdint.h>

struct visiwm_server;
struct frame;
struct wlr_scene_buffer;
struct wlr_buffer;

struct thumb {
	struct wlr_buffer *big, *small; /* drawn at twice the size first, so
	                                 * thin lines and text stay smooth */
	uint64_t drawn;                 /* what was drawn last */
	bool ok;
};

/* The window's size with its frame, in logical pixels. */
void thumb_size(const struct frame *frame, int *width, int *height);

/* Draw frame width x height (pixels) if it changed since, and show it in
 * node. False if the renderer can't. */
bool thumb_draw(struct visiwm_server *server, struct thumb *t,
	struct frame *frame, int width, int height, struct wlr_scene_buffer *node);

/* Let an app that isn't on screen draw its next frame. */
void thumb_frame_done(struct frame *frame);

void thumb_finish(struct thumb *t);

#endif

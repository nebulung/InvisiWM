// SPDX-License-Identifier: GPL-2.0-or-later
/* A stand-in for wlroots' shared memory allocator. Before 0.19.3 that one
 * frees its buffers without telling the renderer, and the pixman renderer
 * then writes to the freed memory. Goes once 0.19.3 is the oldest wlroots
 * TrinityWM builds with. */
#ifndef TRINITYWM_SHM_ALLOCATOR_H
#define TRINITYWM_SHM_ALLOCATOR_H

struct wlr_allocator;
struct wlr_backend;
struct wlr_renderer;

/* wlr_allocator_autocreate, but never wlroots' faulty allocator. */
struct wlr_allocator *allocator_create(struct wlr_backend *backend,
	struct wlr_renderer *renderer);

#endif

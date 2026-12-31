// SPDX-License-Identifier: GPL-2.0-or-later
/* The theme's Outline round the window Alt-Tab has picked. Only its edges
 * are drawn, just inside the window's own, and it never takes clicks. */
#ifndef VISIWM_OUTLINE_H
#define VISIWM_OUTLINE_H

#include <wlr/util/box.h>
#include "theme.h"

struct wlr_scene_tree;
struct outline;

struct outline *outline_create(struct wlr_scene_tree *parent);
void outline_destroy(struct outline *outline);

/* Round box, in layout coordinates, drawn at scale pixels per logical
 * pixel. Nothing if the theme's Outline is empty. */
void outline_show(struct outline *outline, const struct theme *theme,
	struct wlr_box box, double scale);
void outline_hide(struct outline *outline);

#endif

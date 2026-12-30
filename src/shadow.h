// SPDX-License-Identifier: GPL-2.0-or-later
/* The theme's soft shadow (its Shadow section), under windows and menus. */
#ifndef INVISIWM_SHADOW_H
#define INVISIWM_SHADOW_H

#include <stdbool.h>
#include <wlr/types/wlr_scene.h>
#include "theme.h"

struct shadow {
	struct wlr_scene_buffer *parts[8]; /* corners, then sides */
	unsigned art;                      /* the pictures they show; 0: none */
};

/* A shadow in parent, hidden, for a box at parent's 0, 0. Create it before
 * the box, so it lies under it. It goes when parent is destroyed. */
void shadow_create(struct shadow *shadow, struct wlr_scene_tree *parent);
/* Lay it around a box of this size, if the theme has a shadow. */
void shadow_show(struct shadow *shadow, const struct theme *theme,
	double scale, int width, int height);
void shadow_hide(struct shadow *shadow);

/* Whether buffer is a piece of a shadow. */
bool buffer_is_shadow(const struct wlr_scene_buffer *buffer);

#endif

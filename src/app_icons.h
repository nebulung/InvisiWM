// SPDX-License-Identifier: GPL-2.0-or-later
/* The icons of windows' apps, for Alt-Tab. Finding one means reading icon
 * themes and .desktop files, so visiwm-icon does it, one run each, as
 * decode.h says: the compositor only gets the pixels. */
#ifndef VISIWM_APP_ICONS_H
#define VISIWM_APP_ICONS_H

#include <cairo.h>

struct visiwm_server;

/* The icon of the app whose windows call themselves app_id, for size logical
 * pixels at scale. NULL while it's being found, after which cycle_update is
 * called, and for one that can't be. Kept until app_icons_clear. */
cairo_surface_t *app_icon(struct visiwm_server *server, const char *app_id,
	int size, double scale);

/* Forget them all, as after a reload: icons may have changed. */
void app_icons_clear(struct visiwm_server *server);

#endif

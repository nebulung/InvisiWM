// SPDX-License-Identifier: GPL-2.0-or-later
/* Apps' icons, found by name in the installed icon themes as the
 * freedesktop icon theme specification says. PNG always; SVG if TrinityWM
 * was built with librsvg. */
#ifndef TRINITYWM_ICONS_H
#define TRINITYWM_ICONS_H

#include <cairo.h>
#include <stdbool.h>
#include <stddef.h>

#define ICONS_MAX_INDEX (512 * 1024)  /* bytes in one index.theme */

/* One folder of an icon theme, from its index.theme. */
struct icon_dir {
	char *path;
	int size, min, max;  /* in real pixels, so times its Scale */
};

struct icon_index {
	struct icon_dir *dirs;
	size_t len;
	char *inherits;      /* names split by commas, or NULL */
};

void icon_index_parse(struct icon_index *index, const char *text,
	size_t size);
void icon_index_finish(struct icon_index *index);

struct icons;

/* theme: the icon theme's folder name; NULL or "" for the one GTK's
 * settings.ini names. hicolor and Adwaita are always looked in last. */
struct icons *icons_create(const char *theme);
void icons_destroy(struct icons *icons);
/* The icon called name, or at that full path, px pixels square; NULL if
 * there is none. Kept until icons_destroy. */
cairo_surface_t *icons_get(struct icons *icons, const char *name, int px);
/* Look again for those not found, as an app may have been installed. */
void icons_retry(struct icons *icons);

#endif

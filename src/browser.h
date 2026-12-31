// SPDX-License-Identifier: GPL-2.0-or-later
/* The wallpaper browser: what ShowWallpaperBrowser's dialog holds under its
 * line to type in. Places to start from down the side, a folder's folders
 * and pictures as tiles, and a line that says what is there, with a button.
 * dialog.c owns the box, the title and the line typed; this file, the rest.
 *
 * Folders are read in a thread (listing.h) and pictures by visiwm-decode, so
 * neither a slow disk nor a broken file holds the compositor up. Only the
 * pictures on show, and the next few, are read. */
#ifndef VISIWM_BROWSER_H
#define VISIWM_BROWSER_H

#include <stdbool.h>
#include <stdint.h>
#include <cairo.h>
#include <wlr/util/box.h>
#include <xkbcommon/xkbcommon.h>

struct browser;
struct ctl_reply;
struct visiwm_server;

enum browser_did {
	BROWSER_IGNORED,   /* a key it has no use for: it is typed */
	BROWSER_USED,
	BROWSER_OPENED,    /* a folder: what was typed is done with */
	BROWSER_CHOSE,     /* a picture or folder, now browser_chosen */
};

/* For monitor's wallpaper, open where its picture is now. Calls
 * dialog_browser_changed when there is more to show. */
struct browser *browser_create(struct visiwm_server *server,
	const char *monitor);
void browser_destroy(struct browser *b);

/* Good until the next call. */
const char *browser_title(struct browser *b);
const char *browser_monitor(const struct browser *b);
const char *browser_chosen(const struct browser *b);

/* What is typed changed: part of a name, or a path from / or ~. */
void browser_typed(struct browser *b, const char *text);
enum browser_did browser_key(struct browser *b, xkb_keysym_t sym,
	uint32_t mods);

/* Draw it in body; everything below is in the same coordinates. */
void browser_draw(struct browser *b, cairo_t *cr, struct wlr_box body,
	double scale);
/* Whether it looks different now. */
bool browser_motion(struct browser *b, double x, double y);
enum browser_did browser_press(struct browser *b, double x, double y);
void browser_release(struct browser *b);
void browser_scroll(struct browser *b, int rows);

/* For visiwm-ctl, with places on the screen: dx, dy is where 0, 0 is. */
void browser_describe(const struct browser *b, struct ctl_reply *reply,
	int dx, int dy);

#endif

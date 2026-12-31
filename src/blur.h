// SPDX-License-Identifier: GPL-2.0-or-later
/* Blur behind glass (milestone B, step 1).
 *
 * Glass is any part of a picture VisiWM draws (frames, menus, popups,
 * dialogs, and the systembar and its start menu, which say where theirs is
 * through protocols/visiwm-glass-v1.xml) that is neither clear nor opaque. Beneath each such picture sits
 * a tree of backdrop pieces, cut to its glass. Where only the desktop is
 * behind the glass, a piece shows a blurred copy of VisiWM's wallpaper;
 * where anything else is (a window, a panel, another program's wallpaper),
 * it shows the theme's frost instead, never the wallpaper: glass must not
 * show what isn't behind it. The theme's Blur section turns it on; the
 * user's Blur setting can turn it off. Off, or with nothing to blur, the
 * glass is drawn plain.
 *
 * Live blur (step 2), where the renderer can draw into a buffer and read
 * it back: what lies behind each glass picture, windows included, is
 * drawn again small into buffers of our own through wlroots' render
 * passes, then halved and doubled a few times, which blurs, and shown in
 * place of the wallpaper and frost. It is drawn again only when the
 * output's damage reaches it. Where it can't run, step 1 stays.
 *
 * Nothing in the scene is replaced: the pieces are ordinary scene buffers
 * of our own, so screencopy and the lock screen see them like any other
 * node. They take no input. */
#ifndef VISIWM_BLUR_H
#define VISIWM_BLUR_H

#include <pixman.h>

struct visiwm_server;
struct wlr_scene_buffer;

/* Once, at startup. */
void blur_init(struct visiwm_server *server);

/* What to draw into with the renderer, and show; NULL if it can't. */
struct wlr_drm_format;
const struct wlr_drm_format *blur_draw_format(void);

/* node has just been given a picture from buffer_from_cairo, and its
 * destination size: find its glass again, leaving out hole (from node's
 * corner; NULL or empty for none), where a window shows. The first call
 * starts following node, until it is destroyed. */
struct wlr_box;
void blur_glass_drawn(struct wlr_scene_buffer *node,
	const struct wlr_box *hole);

/* The same for a picture another of VisiWM's programs drew, the systembar:
 * its glass is region, in logical pixels from node's corner, copied. */
void blur_glass_set(struct wlr_scene_buffer *node,
	const pixman_region32_t *region);

/* Lay the backdrops out for the scene as it is: run before output draws
 * (NULL: no output's damage known). Live blur draws again what output's
 * damage touches behind glass. Cheap when nothing moved, and then it
 * changes nothing, so an idle desktop stays idle. */
struct visiwm_output;
void blur_update(struct visiwm_server *server,
	struct visiwm_output *output);

/* For visiwm-ctl glass: on or off, then each glass picture shown, its
 * place and size, and how many backdrop pieces show the wallpaper and how
 * many the frost. */
struct ctl_reply;
void blur_describe(struct visiwm_server *server, struct ctl_reply *reply);

/* Every glass forgotten and its backdrop removed, at shutdown. */
void blur_finish(void);

#endif

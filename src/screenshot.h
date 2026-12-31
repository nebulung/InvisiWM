// SPDX-License-Identifier: GPL-2.0-or-later
/* Screenshots: the Screenshot action. The picture is taken here, from the
 * scene, and written as a PNG by visiwm-shot, a program of its own, so a big
 * one or a slow disk never holds up the desktop. */
#ifndef VISIWM_SCREENSHOT_H
#define VISIWM_SCREENSHOT_H

#include <stdbool.h>
#include <xkbcommon/xkbcommon.h>

struct visiwm_server;
struct view;
struct wlr_pointer_button_event;

void screenshot_init(struct visiwm_server *server);
void screenshot_finish(struct visiwm_server *server);

/* what: enum action_shot, or'ed together. view is for ACTION_SHOT_WINDOW. */
void screenshot_take(struct visiwm_server *server, int what,
	struct view *view);

/* While an area is being picked, these take the keys (but modifiers), the
 * buttons and the pointer, and return true. */
bool screenshot_picking(struct visiwm_server *server);
bool screenshot_key(struct visiwm_server *server, xkb_keysym_t sym);
bool screenshot_button(struct visiwm_server *server,
	const struct wlr_pointer_button_event *event);
bool screenshot_motion(struct visiwm_server *server);
/* What the picker's popup says, or NULL while none is open. */
const char *screenshot_text(struct visiwm_server *server);
void screenshot_cancel(struct visiwm_server *server);

#endif

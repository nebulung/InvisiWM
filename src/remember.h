// SPDX-License-Identifier: GPL-2.0-or-later
/* Where each app's window was when it closed, for RememberWindows. Kept in
 * $XDG_STATE_HOME/invisiwm/windows, or under ~/.local/state: one line per
 * app, the last closed first, the fields split by tabs:
 *
 *   WIDTH HEIGHT X Y MONITOR APP_ID
 *
 * The file is read afresh each time, so it can be edited or deleted while
 * InvisiWM runs. No wlroots here, so it can be tested on its own. */
#ifndef INVISIWM_REMEMBER_H
#define INVISIWM_REMEMBER_H

#include <stdbool.h>
#include <stddef.h>

#define REMEMBER_MAX_APPS 200

struct remembered {
	int width, height;  /* the window's own, without its frame */
	int x, y;           /* the same, from the monitor's top left corner */
	char monitor[64];
};

/* The file's path. A nested run has a file of its own: its monitors aren't
 * the session's. False if there is no folder for it. */
bool remember_path(char *out, size_t size, bool nested);

/* What is kept for app. False if nothing is. */
bool remember_find(const char *path, const char *app, struct remembered *out);

/* Keep r for app, in place of what was there. The apps closed longest ago
 * are dropped past REMEMBER_MAX_APPS. False if it couldn't be written, or
 * if app or r can't be kept: no name, or one that would break the line. */
bool remember_put(const char *path, const char *app,
	const struct remembered *r);

#endif

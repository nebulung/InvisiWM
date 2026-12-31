// SPDX-License-Identifier: GPL-2.0-or-later
/* What is in the systembar's volume, network and battery panels, and in the
 * menus a right click on their icons opens: between status.h and network.h,
 * which know, and status_panel.h, which shows. */
#ifndef VISIWM_STATUS_VIEW_H
#define VISIWM_STATUS_VIEW_H

#include <stdbool.h>
#include <glib.h>
#include "status.h"
#include "status_panel.h"

/* settings: the actions of the last line, "" for no such line; kept by the
 * caller. changed: something to show; call status_view_fill. */
void status_view_open(struct status_panel *p, enum status_kind kind,
	const char *settings, void (*changed)(void));
void status_view_close(struct status_panel *p);
/* The rows, as things are now. */
void status_view_fill(struct status_panel *p);
/* Do what the panel says. Returns true if the settings were asked for: close
 * it and run them. */
bool status_view_do(struct status_panel *p, struct status_event event);
/* Made-up rows, for a theme maker's preview. */
void status_view_sample(struct status_panel *p, enum status_kind kind);

/* "volume", "network", "battery" or "notifications"; STATUS_KINDS if it is none. */
enum status_kind status_kind_of(const char *name);
const char *status_kind_name(enum status_kind kind);

/* For printing pipe menus: a line that does action; and a label with its _ as
 * they are, as in a menu one marks a key. */
void menu_line(GString *s, const char *label, const char *action, bool mark);
void menu_plain(char *out, size_t size, const char *before, const char *text);

/* visiwm-bar --status-menu KIND: print its menu. */
int status_menu_main(enum status_kind kind, const char *settings);
/* visiwm-bar --status-do WHAT ARG: what a line of it does. */
int status_do_main(const char *what, const char *arg);

#endif

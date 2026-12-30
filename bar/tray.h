// SPDX-License-Identifier: GPL-2.0-or-later
/* The systembar's tray: apps' status icons, by the StatusNotifierItem
 * protocol over the D-Bus session bus.
 *
 * The bar is its own watcher (org.kde.StatusNotifierWatcher), so no other
 * program is needed: apps register their icons with it, and it shows them.
 * If another watcher already holds the name, the bar shows that one's icons
 * instead, and takes the name over once it goes.
 *
 * An app's menu (com.canonical.dbusmenu) opens as an InvisiWM menu: the bar
 * asks InvisiWM to show a pipe menu that the bar itself prints, run as
 * "invisiwm-bar --tray-menu", and a chosen line runs "invisiwm-bar
 * --tray-event", so the menu is drawn by the theme like every other. */
#ifndef INVISIWM_TRAY_H
#define INVISIWM_TRAY_H

#include <cairo.h>
#include <glib.h>
#include <stdbool.h>

struct icons;

struct tray_callbacks {
	void (*changed)(void);  /* an icon came, went or changed */
	/* Show the menu at bus, path: the bar runs ShowPipeMenu. */
	void (*show_menu)(const char *bus, const char *path);
};

/* Connect to the session bus and be the watcher and a host. False if there
 * is no session bus, and then the tray stays empty. */
bool tray_start(const struct tray_callbacks *callbacks);
void tray_stop(void);

/* The icon theme is being thrown away: let go of icons taken from it. */
void tray_forget_icons(void);

/* The icons to show, left to right: those not Passive. */
int tray_count(void);
/* Changes each time the icons do, so a click on an old layout is let go. */
unsigned tray_generation(void);
/* Icon i, about px real pixels square (scale it to fit), or NULL. */
cairo_surface_t *tray_icon(int i, int px, struct icons *icons);
const char *tray_title(int i);
/* Whether icon i, as tray_icon last gave it, is a symbolic one, to be drawn
 * in the theme's colour. */
bool tray_symbolic(int i);

/* button: 1 left, 2 middle, 3 right. */
void tray_click(int i, int button);
void tray_scroll(int i, int delta, bool horizontal);

/* For tests and the helpers. */

/* The best of pixmaps, a(iiay) ARGB32 in network byte order, for px: the
 * smallest at least px wide, else the largest. NULL if none is good. */
cairo_surface_t *tray_pixmap(GVariant *pixmaps, int px);
/* Whether bus and path are safe to put in a shell command. */
bool tray_safe_bus(const char *bus);
bool tray_safe_path(const char *path);
/* The pipe menu for layout, a dbusmenu (ia{sv}av), whose submenus and lines
 * run self (already quoted for the shell) with bus and path. Free it. */
char *tray_menu_text(GVariant *layout, const char *self, const char *bus,
	const char *path);

/* invisiwm-bar --tray-menu BUS PATH [ID] and --tray-event BUS PATH ID. */
int tray_menu_main(const char *bus, const char *path, int id);
int tray_event_main(const char *bus, const char *path, int id);
/* text as a quoted word of a pipe menu. */
void tray_quote(GString *s, const char *text);
/* This program's path, quoted for the shell, into out; false if it can't
 * be. */
bool tray_self(char *out, size_t size);

#endif

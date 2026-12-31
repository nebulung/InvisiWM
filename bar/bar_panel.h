// SPDX-License-Identifier: GPL-2.0-or-later
/* The systembar's own settings: a panel listing what is on the bar, to be
 * dragged into order, taken off or put on, how the window buttons look and
 * where the bar is. No Wayland here, as in start_menu.h. All lengths are in logical pixels. */
#ifndef VISIWM_BAR_PANEL_H
#define VISIWM_BAR_PANEL_H

#include <cairo.h>
#include <stdbool.h>
#include <stddef.h>
#include "theme.h"

/* What the bar can hold. A spacer takes the room the others leave, so there
 * can be several; of the others one is enough. The tray holds the apps'
 * icons and the network, volume, battery and bell icons; those four come after
 * ITEM_KINDS as they are parts of it, not items of their own. */
enum item_kind {
	ITEM_START, ITEM_WORKSPACES, ITEM_TASKS, ITEM_CLOCK, ITEM_TRAY,
	ITEM_SHORTCUTS, ITEM_SPACER,
	ITEM_KINDS,
	ITEM_NETWORK, ITEM_VOLUME, ITEM_BATTERY, ITEM_BELL,
};
#define BAR_MAX_ITEMS 16

struct bar_items {
	enum item_kind kind[BAR_MAX_ITEMS];  /* left to right */
	int n;
};

/* The names used in bar.conf. */
extern const char *const item_names[ITEM_KINDS];

/* Read an Items setting. Returns false if some of it was no item or too
 * many, with the first such word in bad. */
bool bar_items_parse(struct bar_items *items, const char *text, char *bad,
	size_t bad_len);
/* Put the shortcuts on, after the start button, if they aren't there. True if
 * that changed anything. */
bool bar_items_add_shortcuts(struct bar_items *items);
void bar_items_print(const struct bar_items *items, char *out, size_t len);

/* What a window's button shows. */
enum window_buttons {
	BUTTONS_TEXT, BUTTONS_ICONS, BUTTONS_BOTH,
	BUTTONS_KINDS,
};
/* The names used in bar.conf. */
extern const char *const window_button_names[BUTTONS_KINDS];

/* Where notifications pop up. */
enum notice_place {
	PLACE_TOP_RIGHT, PLACE_TOP, PLACE_TOP_LEFT,
	PLACE_BOTTOM_LEFT, PLACE_BOTTOM, PLACE_BOTTOM_RIGHT,
	PLACE_KINDS,
};
/* The names used in bar.conf. */
extern const char *const notice_place_names[PLACE_KINDS];

enum panel_kind {
	PANEL_NONE,
	PANEL_ITEM,     /* a line of something on the bar; index: into items */
	PANEL_EARLIER, PANEL_LATER, PANEL_REMOVE, /* the buttons on it */
	PANEL_ADD,      /* a line of something that can be put on; index: a kind */
	PANEL_BUTTONS,  /* what the window buttons show */
	PANEL_POSITION, /* the bar at the top or the bottom */
	PANEL_NOTICES,  /* where notifications pop up */
	PANEL_DEFAULT,  /* back to bar.conf */
};

struct panel_hit {
	enum panel_kind kind;
	int index;
};

struct bar_panel {
	struct bar_items items;
	bool top;        /* the bar is at the top of the monitor */
	enum window_buttons buttons;
	enum notice_place place;
	struct panel_hit hover;
	int selected;    /* the line the keys act on: items, those to add,
	                  * the window buttons, the position, the notifications,
	                  * then back to bar.conf */
	int dragged;     /* the item being dragged, or -1 */
	const struct theme *theme;
	int width, height, line_h, button_w, title_h, heading_h;
};

void bar_panel_open(struct bar_panel *p, const struct bar_items *items,
	enum window_buttons buttons, bool top, enum notice_place place);
/* Measure it. Its height follows from what it holds. */
void bar_panel_layout(struct bar_panel *p, const struct theme *theme);
/* After bar_panel_layout. */
void bar_panel_paint(struct bar_panel *p, cairo_t *cr);

struct panel_hit bar_panel_hit(const struct bar_panel *p, double x, double y);

/* What came of a press, a move or a key: nothing, something to draw, a
 * change in items, buttons, top or place, or back to what bar.conf says. */
enum panel_result { PANEL_SAME, PANEL_DRAW, PANEL_CHANGED, PANEL_RESET };

enum panel_result bar_panel_press(struct bar_panel *p, double x, double y);
void bar_panel_release(struct bar_panel *p);
enum panel_result bar_panel_motion(struct bar_panel *p, double x, double y);
enum panel_result bar_panel_leave(struct bar_panel *p);

enum panel_key {
	PANEL_KEY_UP, PANEL_KEY_DOWN, PANEL_KEY_EARLIER, PANEL_KEY_LATER,
	PANEL_KEY_ENTER, PANEL_KEY_DELETE,
};
enum panel_result bar_panel_key(struct bar_panel *p, enum panel_key key);

#endif

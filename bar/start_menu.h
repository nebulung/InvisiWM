// SPDX-License-Identifier: GPL-2.0-or-later
/* The start menu: what it holds, where each part is, how it is drawn and
 * what keys do in it. No Wayland here, so it can be tested and previewed
 * without a display; visiwm-bar.c gives it a window. All lengths are in
 * logical pixels. */
#ifndef VISIWM_START_MENU_H
#define VISIWM_START_MENU_H

#include <cairo.h>
#include <stdbool.h>
#include "apps.h"
#include "theme.h"

#define START_MAX_BUTTONS 12
#define START_MAX_PINNED 256
#define START_PINNED (-2)  /* categories that aren't an app_category */
#define START_ALL (-1)

enum start_kind {
	START_NONE, START_CATEGORY, START_APP, START_BUTTON, START_SCROLLBAR,
	START_CHOICE,  /* a line of what a right click on an app offers */
};

/* What can be done with an app. */
enum start_choice {
	START_OPEN, START_PIN, START_SHORTCUT,
	START_CHOICES,
};

/* A place in the menu. index: into categories, shown or buttons, or a
 * start_choice. */
struct start_hit {
	enum start_kind kind;
	int index;
};

struct start_rect {
	int x, y, w, h;
};

struct start_menu {
	struct app_list apps;
	char *pinned[START_MAX_PINNED];  /* ids, in the order pinned */
	int npinned;
	struct {
		char *label, *actions, *icon;  /* icon: a name, or "" */
	} buttons[START_MAX_BUTTONS];
	int nbuttons;

	/* START_PINNED, START_ALL, then each app_category with an app. */
	int categories[APP_CATEGORIES + 2];
	int ncategories;
	int category;      /* index into categories */
	char query[256];   /* searches every app while it isn't empty */
	int *shown;        /* the apps listed: indices into apps */
	int nshown;

	/* What the arrows move in: START_CATEGORY, START_APP or START_BUTTON,
	 * and which app and button are selected. */
	enum start_kind focus;
	int selected, button;
	struct start_hit hover;

	/* A right click on an app: what to do with it, over all the rest. */
	bool asking;
	int asked;         /* the app: into shown */
	enum start_choice answer;  /* the line selected */
	struct start_rect ask_box;
	int ask_h;         /* a line's height */

	/* Whether it is one of the systembar's shortcuts; NULL: there are none
	 * to be had, and it isn't offered. */
	bool (*is_shortcut)(void *data, const struct app *app);
	/* An app's icon, px pixels square, or NULL; borrowed. */
	cairo_surface_t *(*icon)(void *data, const struct app *app, int px);
	/* The first there is of the icons called names (NULL at the end), or
	 * NULL; borrowed. *tint: it is a shape, to be filled with the text's
	 * colour. */
	cairo_surface_t *(*named_icon)(void *data, const char *const *names,
		int px, bool *tint);
	void *icon_data;

	/* From start_menu_layout. */
	const struct theme *theme;
	int width, height;
	struct start_rect header, search, categories_box, categories_in,
		apps_box, apps_in, separator, footer, bar;
	bool category_icons;   /* there are some, so the names make room */
	struct start_rect button_at[START_MAX_BUTTONS];
	struct theme_box button_padding;  /* the theme's, or less to fit */
	bool button_labels;    /* false: no room, so only the icons */
	int category_h, cell_w, cell_h, text_h;
	int scroll, categories_scroll;
};

/* Reads nothing itself: fill apps, pinned and buttons, then open. */
void start_menu_finish(struct start_menu *m);
/* Back to how it opens: no search, Pinned if anything is, the first app. */
void start_menu_open(struct start_menu *m);

void start_menu_layout(struct start_menu *m, const struct theme *theme,
	int width, int height);
/* After start_menu_layout; cr is already scaled by scale. */
void start_menu_paint(struct start_menu *m, cairo_t *cr, int scale);

struct start_hit start_menu_hit(const struct start_menu *m, double x,
	double y);
/* True if it changed, so the menu needs drawing. */
bool start_menu_set_hover(struct start_menu *m, struct start_hit hit);
/* The wheel, over what is at x, y. */
void start_menu_wheel(struct start_menu *m, double x, double y, int pixels);
/* The scroll bar pressed or dragged to y. */
void start_menu_drag(struct start_menu *m, double y);
void start_menu_choose_category(struct start_menu *m, int index);

/* Ask what to do with an app, at x, y; or beside it, if x is below 0. Until
 * that is answered the rest doesn't answer to the pointer. */
void start_menu_ask(struct start_menu *m, int shown, int x, int y);

enum start_key {
	START_KEY_UP, START_KEY_DOWN, START_KEY_LEFT, START_KEY_RIGHT,
	START_KEY_PAGE_UP, START_KEY_PAGE_DOWN, START_KEY_HOME, START_KEY_END,
	START_KEY_TAB, START_KEY_BACK_TAB, START_KEY_BACKSPACE, START_KEY_CLEAR,
};
void start_menu_key(struct start_menu *m, enum start_key key);
/* UTF-8 typed into the search. */
void start_menu_type(struct start_menu *m, const char *text);
/* What Enter chooses: an app, a button, a choice, or nothing. */
struct start_hit start_menu_chosen(const struct start_menu *m);

const struct app *start_menu_app(const struct start_menu *m, int shown);
bool start_menu_is_pinned(const struct start_menu *m, const struct app *app);
/* False if there are too many. */
bool start_menu_toggle_pin(struct start_menu *m, const struct app *app);

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
/* How notifications look: one as a card, popped up by itself or in the list
 * that the bell on the systembar opens (the history, with Do not disturb and
 * Clear all). notify.h has what they say. No Wayland here, as in
 * start_menu.h. All lengths are in logical pixels. */
#ifndef VISIWM_NOTIFY_VIEW_H
#define VISIWM_NOTIFY_VIEW_H

#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>
#include "notify.h"
#include "theme.h"

enum notice_part {
	NOTICE_NONE,
	NOTICE_CARD,             /* a notification itself */
	NOTICE_CLOSE,            /* its button to dismiss it */
	NOTICE_ACTION,           /* a button of its own; index: which */
	/* Only in the list. */
	NOTICE_QUIET,            /* the Do not disturb switch */
	NOTICE_CLEAR,            /* Clear all */
	NOTICE_SCROLLBAR,
};

struct notice_hit {
	enum notice_part part;
	uint32_t id;             /* the notification's */
	int index;
};

struct notice_rect {
	int x, y, w, h;
};

/* The picture of n, about px real pixels square, or NULL for none; *tint: a
 * shape to fill with the text's colour. */
typedef cairo_surface_t *(*notice_picture_fn)(const struct notice *n, int px,
	bool *tint);

struct notice_card {
	uint32_t id;
	struct notice_rect box, picture, app, title, body, close;
	struct notice_rect action[NOTIFY_ACTIONS];
	int nactions;
};

/* Lay out n as a card as wide as width at x, y. popup: by itself, else in the
 * list. */
void notice_card_layout(struct notice_card *c, const struct notice *n,
	const struct theme *theme, bool popup, int x, int y, int width,
	notice_picture_fn picture);
void notice_card_paint(const struct notice_card *c, const struct notice *n,
	const struct theme *theme, bool popup, struct notice_hit hover,
	cairo_t *cr, int scale, notice_picture_fn picture);
struct notice_hit notice_card_hit(const struct notice_card *c, double x,
	double y);

struct notice_list {
	struct notice_hit hover; /* under the pointer, or the keys' choice */
	int scroll;
	bool dragging;           /* the scrollbar */
	notice_picture_fn picture;

	/* From notice_list_layout. */
	const struct theme *theme;
	int width, height;
	struct notice_rect title, clear, quiet, list, bar;
	int content;             /* how high all the cards are */
	struct notice_card cards[NOTIFY_MAX];
	int ncards;
};

void notice_list_open(struct notice_list *l);
/* most: the room there is for its height, or 0 for any. */
void notice_list_layout(struct notice_list *l, const struct theme *theme,
	int most);
void notice_list_paint(const struct notice_list *l, cairo_t *cr, int scale);

struct notice_hit notice_list_hit(const struct notice_list *l, double x,
	double y);
/* These return true if it needs drawing. */
bool notice_list_motion(struct notice_list *l, double x, double y);
bool notice_list_leave(struct notice_list *l);
bool notice_list_wheel(struct notice_list *l, int by);

enum notice_key {
	NOTICE_KEY_UP, NOTICE_KEY_DOWN, NOTICE_KEY_LEFT, NOTICE_KEY_RIGHT,
	NOTICE_KEY_PAGE_UP, NOTICE_KEY_PAGE_DOWN, NOTICE_KEY_HOME, NOTICE_KEY_END,
};
void notice_list_key(struct notice_list *l, enum notice_key key);
/* The card id is about to go: have the keys choose the one after it. */
void notice_list_going(struct notice_list *l, uint32_t id);

#endif

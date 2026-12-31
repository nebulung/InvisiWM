// SPDX-License-Identifier: GPL-2.0-or-later
/* What a click on the systembar's volume, network or battery icon opens: a
 * column of rows. It knows nothing of sound or networks: status_view.c says
 * what the rows are and does what they say. No Wayland here, as in
 * start_menu.h. All lengths are in logical pixels. */
#ifndef VISIWM_STATUS_PANEL_H
#define VISIWM_STATUS_PANEL_H

#include <cairo.h>
#include <stdbool.h>
#include "theme.h"

#define STATUS_ROWS 48
#define STATUS_ROW_ICONS 4
#define STATUS_INPUT 128
#define STATUS_PLAYER_BUTTONS 3

enum status_row_kind {
	STATUS_ROW_TITLE,
	STATUS_ROW_HEADING,
	STATUS_ROW_NOTE,      /* only says something; as many lines as it takes */
	STATUS_ROW_SLIDER,    /* a button, the slider, and its percent */
	STATUS_ROW_GAUGE,     /* a slider only to look at */
	STATUS_ROW_ITEM,      /* a line to choose */
	STATUS_ROW_PLAYER,    /* back, play or pause, and on; then the label */
	STATUS_ROW_INPUT,     /* a password; label: the hint */
	STATUS_ROW_GAP,
};

struct status_row {
	enum status_row_kind kind;
	int id;                  /* whoever added it knows what it means */
	char label[160], detail[64];  /* detail: at the right */
	char icon[STATUS_ROW_ICONS][64];  /* names, best first; "" for none */
	bool current;            /* the one in use */
	bool muted;
	int value;               /* percent; a player's: a bit for each button
	                          * that works, from the left */
	bool playing;            /* a player's: the middle button pauses */
	int y, h;                /* from status_panel_layout */
};

enum status_part {
	STATUS_PART_NONE, STATUS_PART_ROW, STATUS_PART_BUTTON,
	STATUS_PART_SLIDER,
};

struct status_hit {
	enum status_part part;
	int row;
	int button;              /* a player's, from the left */
};

enum status_what {
	STATUS_SAME,
	STATUS_DRAW,             /* it looks different, and no more */
	STATUS_CHOSEN,           /* the row called id */
	STATUS_BUTTON,           /* the button beside a slider; or a player's
	                          * button number value */
	STATUS_SLID,             /* a slider, to value */
	STATUS_TYPED,            /* Enter in the input: text is in p->input */
	STATUS_CANCELLED,        /* Esc in it */
};

struct status_event {
	enum status_what what;
	int id, value;
};

struct status_panel {
	struct status_row rows[STATUS_ROWS];
	int nrows;
	struct status_hit hover; /* under the pointer, or the keys' choice */
	int dragged;             /* the row whose slider is held, or -1 */
	double scrolled;         /* the wheel, not yet a step */
	char input[STATUS_INPUT];

	/* The first there is of the icons called names, px real pixels square,
	 * or NULL; *tint: a shape to fill with the text's colour. */
	cairo_surface_t *(*named_icon)(void *data, const char *const *names,
		int px, bool *tint);
	void *icon_data;

	/* From status_panel_layout. */
	const struct theme *theme;
	int width, height;
	int button_w, percent_w;
};

/* Closed to open: nothing in it, nothing typed. */
void status_panel_open(struct status_panel *p);
/* Away with the rows, to add them afresh; the pointer and what is typed
 * stay. */
void status_panel_clear(struct status_panel *p);
/* Add a row; NULL once there are STATUS_ROWS. */
struct status_row *status_panel_add(struct status_panel *p,
	enum status_row_kind kind, int id, const char *label, const char *detail);
void status_panel_layout(struct status_panel *p, const struct theme *theme);
void status_panel_paint(const struct status_panel *p, cairo_t *cr, int scale);

struct status_hit status_panel_hit(const struct status_panel *p, double x,
	double y);
struct status_event status_panel_motion(struct status_panel *p, double x,
	double y);
struct status_event status_panel_press(struct status_panel *p, double x,
	double y);
void status_panel_release(struct status_panel *p);
struct status_event status_panel_leave(struct status_panel *p);
/* The wheel, anywhere on it; a notch is 10. */
struct status_event status_panel_wheel(struct status_panel *p, double amount);

enum status_key {
	STATUS_KEY_UP, STATUS_KEY_DOWN, STATUS_KEY_LEFT, STATUS_KEY_RIGHT,
	STATUS_KEY_ENTER, STATUS_KEY_BACKSPACE, STATUS_KEY_ESCAPE,
};
/* Esc with no input to leave is STATUS_SAME: close the panel. */
struct status_event status_panel_key(struct status_panel *p,
	enum status_key key);
/* Text typed: into the input, if there is one; else m is the slider's
 * button, and a space the player's middle one. */
struct status_event status_panel_type(struct status_panel *p,
	const char *text);

#endif

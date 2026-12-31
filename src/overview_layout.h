// SPDX-License-Identifier: GPL-2.0-or-later
/* Where everything in the overview goes: a panel for each workspace with
 * windows on it, as large as fits, and a strip of small ones for the empty
 * workspaces along the bottom. Each window keeps its shape and is never
 * shown larger than it is. */
#ifndef VISIWM_OVERVIEW_LAYOUT_H
#define VISIWM_OVERVIEW_LAYOUT_H

#include <stdbool.h>

struct ov_box { int x, y, width, height; };

struct ov_window {
	int width, height, workspace;  /* in */
	struct ov_box item;            /* all of it: room, picture and title */
	struct ov_box thumb;           /* the picture */
};

struct ov_workspace {
	struct ov_box box, title;
	bool small;                    /* in the strip */
};

struct ov_metrics {
	struct ov_box area;            /* inside the overview's padding */
	int spacing;                   /* between panels, and between windows */
	int left, top, right, bottom;  /* a panel's padding */
	int title;                     /* a workspace's title's height */
	int item_left, item_top, item_right, item_bottom; /* a window's padding */
	int label;                     /* a window's title's height, with the
	                                * room above it */
};

/* Lay out n windows and count workspaces, current being the one shown. */
void overview_layout(const struct ov_metrics *m, struct ov_window *w, int n,
	struct ov_workspace *ws, int count, int current);

#endif

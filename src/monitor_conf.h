// SPDX-License-Identifier: GPL-2.0-or-later
/* Monitors: each one's resolution, scale and place.
 *
 * In visiwm.conf, by name (as in VISIWM_MONITORS):
 *
 *   Monitors {
 *       eDP-1    { Scale = "1.5" }
 *       HDMI-A-1 { Mode = "1920x1080@60"  Position = "RightOf eDP-1" }
 *   }
 *
 * What is left out is the monitor's own choice: its preferred mode, scale 1,
 * and a place to the right of the others. */
#ifndef VISIWM_MONITOR_CONF_H
#define VISIWM_MONITOR_CONF_H

#include <stdbool.h>
#include <stddef.h>
#include "conf.h"

#define MONITOR_MIN_SIDE 320
#define MONITOR_MAX_SIDE 16384
#define MONITOR_MIN_SCALE 0.5
#define MONITOR_MAX_SCALE 4

enum monitor_place {
	MONITOR_AUTO,      /* to the right of the others */
	MONITOR_AT,        /* x,y */
	MONITOR_LEFT_OF,   /* another monitor; the tops line up */
	MONITOR_RIGHT_OF,
	MONITOR_ABOVE,     /* the left sides line up */
	MONITOR_BELOW,
};

struct monitor_spec {
	char *name;
	int width, height;   /* 0: the preferred mode */
	int refresh;         /* mHz; 0: the best at that size */
	double scale;        /* 0: not set, so 1 */
	enum monitor_place place;
	int x, y;            /* MONITOR_AT */
	char *other;         /* the monitor it is placed by */
	size_t order;        /* a later Position has a higher one */
};

struct monitor_config {
	struct monitor_spec *specs;
	size_t len;
};

/* "1920x1080", or with "@60" or "@59.94" Hz. */
bool monitor_parse_mode(const char *v, int *width, int *height, int *refresh);
bool monitor_parse_scale(const char *v, double *scale);
/* "X,Y", or "LeftOf", "RightOf", "Above" or "Below" and a monitor's name.
 * other is malloc'd, or NULL. */
bool monitor_parse_place(const char *v, enum monitor_place *place, int *x,
	int *y, char **other);

/* Read the Monitors sections, warning about mistakes; each is skipped. */
void monitor_config_load(struct monitor_config *mc, const struct conf *conf,
	conf_warn_fn warn, void *data);
void monitor_config_finish(struct monitor_config *mc);
/* NULL if there is nothing about the monitor called name. */
const struct monitor_spec *monitor_find(const struct monitor_config *mc,
	const char *name);

/* A monitor to place: its name and size in, x and y out. */
struct monitor_box {
	const char *name;
	int width, height;
	int x, y;
	bool placed;
};

/* Place n monitors, given in the order they were connected. They never
 * overlap unless their X,Y say so, and none is left of or above 0,0, which
 * X11 apps can't take. Two placed by each other: the later Position wins. */
void monitor_arrange(const struct monitor_config *mc, struct monitor_box *b,
	size_t n);

#endif

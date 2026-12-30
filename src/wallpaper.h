// SPDX-License-Identifier: GPL-2.0-or-later
/* Wallpapers: InvisiWM's own, one per monitor and workspace.
 *
 * In invisiwm.conf:
 *
 *   Wallpaper {                  # every monitor, every workspace
 *       Image  = "~/Pictures/hull.jpg"
 *       Mode   = "Fill"          # Fill, Fit, Stretch, Tile or Center
 *       Focus  = "50% 30%"       # the point Fill keeps in view
 *       Colour = "#10201a"       # under the picture, and in its place
 *       eDP-1 { Image = "laptop.png" }     # one monitor
 *       3     { Image = "three.png" }      # workspace 3, every monitor
 *       HDMI-A-1 { 2 { Mode = "Fit" } }    # workspace 2 on one monitor
 *   }
 *
 * Image may name a folder: a slideshow of the pictures in it, changing
 * every Interval ("300", "30s", "5m", "1h"; at least 1 second) with a
 * crossfade of Fade seconds (0 to 10, 0 cuts), in Order "Name" or
 * "Random". The folder is read again at each change, so pictures added
 * show up; unreadable ones are skipped.
 *
 * The most specific section wins, key by key. Image = "" means no picture,
 * just the colour. A theme may suggest a wallpaper in its own Wallpaper
 * section; the user's settings win over it. A picture that can't be read
 * leaves the colour, never black and never a crash. Pictures are decoded in
 * the background; the monitor keeps what it shows until one is ready. */
#ifndef INVISIWM_WALLPAPER_H
#define INVISIWM_WALLPAPER_H

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "conf.h"
#include "theme.h"

/* The widest or tallest picture read, in pixels: 8K is 7680x4320. At
 * most 256 MiB once decoded. */
#define WALLPAPER_MAX_SIDE 8192

static const char *const wallpaper_mode_names[THEME_WALLPAPER_MODES] = {
	"Fill", "Fit", "Stretch", "Tile", "Center",
};

/* A mode's number, or -1. "Centre" and "Crop" are taken too. */
static inline int wallpaper_parse_mode(const char *v) {
	for (int i = 0; i < THEME_WALLPAPER_MODES; i++) {
		if (strcasecmp(v, wallpaper_mode_names[i]) == 0) {
			return i;
		}
	}
	if (strcasecmp(v, "Centre") == 0) {
		return THEME_WALLPAPER_CENTER;
	}
	if (strcasecmp(v, "Crop") == 0) {
		return THEME_WALLPAPER_FILL;
	}
	return -1;
}

/* "X% Y%", each 0 to 100, the % optional, into 0..1. */
static inline bool wallpaper_parse_focus(const char *v, double out[2]) {
	for (int i = 0; i < 2; i++) {
		char *end;
		double d = strtod(v, &end);
		if (end == v || d < 0 || d > 100) {
			return false;
		}
		v = end + (*end == '%');
		if (i == 0 && *v != ' ' && *v != ',') {
			return false;
		}
		while (*v == ' ' || *v == ',') {
			v++;
		}
		out[i] = d / 100;
	}
	return *v == '\0';
}

/* "#rrggbb" or "#rrggbbaa". */
static inline bool wallpaper_parse_colour(const char *v,
		struct theme_colour *out) {
	size_t len = strlen(v);
	if (v[0] != '#' || (len != 7 && len != 9) ||
			strspn(v + 1, "0123456789abcdefABCDEF") != len - 1) {
		return false;
	}
	unsigned c[4] = {0, 0, 0, 255};
	for (size_t i = 0; i < (len - 1) / 2; i++) {
		char hex[3] = {v[1 + 2 * i], v[2 + 2 * i], 0};
		c[i] = (unsigned)strtoul(hex, NULL, 16);
	}
	*out = (struct theme_colour){c[0] / 255.0, c[1] / 255.0, c[2] / 255.0,
		c[3] / 255.0};
	return true;
}

enum wallpaper_order { WALLPAPER_BY_NAME, WALLPAPER_RANDOM };

/* "300", "30s", "5m" or "1h" into seconds, from lo to hi. */
static inline bool wallpaper_parse_seconds(const char *v, double lo,
		double hi, double *out) {
	char *end;
	double d = strtod(v, &end);
	if (end == v) {
		return false;
	}
	if (*end == 'm') {
		d *= 60;
		end++;
	} else if (*end == 'h') {
		d *= 3600;
		end++;
	} else if (*end == 's') {
		end++;
	}
	if (*end != '\0' || !(d >= lo && d <= hi)) {
		return false;
	}
	*out = d;
	return true;
}

/* One Wallpaper section, with only the keys it sets. */
struct wallpaper_spec {
	char *monitor;   /* NULL: every monitor */
	int workspace;   /* from 0; -1: every workspace */
	char *image;     /* a full path, or "" for none; NULL: not set */
	int mode;        /* -1: not set */
	double focus[2];
	bool has_focus;
	struct theme_colour colour;
	bool has_colour;
	double interval;  /* seconds; < 0: not set */
	double fade;      /* seconds; < 0: not set */
	int order;        /* enum wallpaper_order; -1: not set */
};

struct wallpaper_config {
	struct wallpaper_spec *specs;
	size_t len;
};

/* What one monitor shows on one workspace. */
struct wallpaper_props {
	const char *image;  /* a full path, or NULL for the colour alone */
	enum theme_wallpaper_mode mode;
	double focus[2];
	struct theme_colour colour;
	double interval, fade;  /* for a folder: a slideshow */
	enum wallpaper_order order;
};

/* Read the Wallpaper sections, warning about mistakes; each is skipped. */
void wallpaper_config_load(struct wallpaper_config *wc,
	const struct conf *conf, conf_warn_fn warn, void *data);
void wallpaper_config_finish(struct wallpaper_config *wc);

/* The user's sections over the theme's suggestion, for one monitor (by its
 * name) on workspace ws. theme may be NULL. Strings stay owned by wc and
 * theme. */
struct wallpaper_props wallpaper_resolve(const struct wallpaper_config *wc,
	const struct theme *theme, const char *monitor, int ws);

#endif

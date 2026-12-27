// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "wallpaper.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>

struct loader {
	conf_warn_fn warn;
	void *data;
};

__attribute__((format(printf, 3, 4)))
static void warnf(struct loader *l, const struct conf_entry *at,
		const char *fmt, ...) {
	if (!l->warn) {
		return;
	}
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	l->warn(l->data, at->file, at->line, msg);
}

static bool all_digits(const char *s, size_t n) {
	if (n == 0) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (!isdigit((unsigned char)s[i])) {
			return false;
		}
	}
	return true;
}

/* ~/ is the home folder; a relative path starts from the folder of the
 * file it was written in. */
static char *full_path(const char *value, const char *file) {
	char *out;
	if (value[0] == '\0' || value[0] == '/') {
		return strdup(value);
	}
	if (value[0] == '~' && value[1] == '/') {
		const char *home = getenv("HOME");
		home = home ? home : "";
		size_t n = strlen(home) + strlen(value);
		out = malloc(n);
		snprintf(out, n, "%s%s", home, value + 1);
		return out;
	}
	const char *slash = file ? strrchr(file, '/') : NULL;
	int dir = slash ? (int)(slash - file) : 1;
	size_t n = dir + strlen(value) + 2;
	out = malloc(n);
	snprintf(out, n, "%.*s/%s", dir, slash ? file : ".", value);
	return out;
}

/* The spec for a section path after "Wallpaper", such as "", ".eDP-1",
 * ".3" or ".eDP-1.3"; NULL and a warning if it names nothing. */
static struct wallpaper_spec *find_spec(struct loader *l,
		struct wallpaper_config *wc, const struct conf_entry *e,
		const char *path) {
	char *monitor = NULL;
	int ws = -1;
	while (*path == '.') {
		path++;
		const char *dot = strchr(path, '.');
		size_t n = dot ? (size_t)(dot - path) : strlen(path);
		if (all_digits(path, n) && ws < 0) {
			long v = strtol(path, NULL, 10);
			if (v < 1 || v > 64) {
				warnf(l, e, "%s: workspace %.*s doesn't exist; use 1 "
					"to 64; skipped", e->section, (int)n, path);
				free(monitor);
				return NULL;
			}
			ws = (int)v - 1;
		} else if (!all_digits(path, n) && !monitor && ws < 0) {
			monitor = strndup(path, n);
		} else {
			warnf(l, e, "%s: write a monitor, a workspace, or a "
				"workspace inside a monitor, such as Wallpaper.eDP-1.2; "
				"skipped", e->section);
			free(monitor);
			return NULL;
		}
		path += n;
	}
	for (size_t i = 0; i < wc->len; i++) {
		struct wallpaper_spec *s = &wc->specs[i];
		if (s->workspace == ws && ((!s->monitor && !monitor) ||
				(s->monitor && monitor &&
				strcasecmp(s->monitor, monitor) == 0))) {
			free(monitor);
			return s;
		}
	}
	wc->specs = realloc(wc->specs, (wc->len + 1) * sizeof(*wc->specs));
	struct wallpaper_spec *s = &wc->specs[wc->len++];
	*s = (struct wallpaper_spec){ .monitor = monitor, .workspace = ws,
		.mode = -1, .interval = -1, .fade = -1, .order = -1 };
	return s;
}

void wallpaper_config_load(struct wallpaper_config *wc,
		const struct conf *conf, conf_warn_fn warn, void *data) {
	*wc = (struct wallpaper_config){0};
	struct loader l = {warn, data};
	for (size_t i = 0; i < conf->len; i++) {
		const struct conf_entry *e = &conf->entries[i];
		if (strncasecmp(e->section, "Wallpaper", 9) != 0 ||
				(e->section[9] != '\0' && e->section[9] != '.')) {
			continue;
		}
		struct wallpaper_spec *s = find_spec(&l, wc, e, e->section + 9);
		if (!s) {
			continue;
		}
		if (strcasecmp(e->key, "Image") == 0) {
			free(s->image);
			s->image = full_path(e->value, e->file);
		} else if (strcasecmp(e->key, "Mode") == 0) {
			int m = wallpaper_parse_mode(e->value);
			if (m < 0) {
				warnf(&l, e, "Mode = \"%s\": use Fill, Fit, Stretch, Tile "
					"or Center; skipped", e->value);
			} else {
				s->mode = m;
			}
		} else if (strcasecmp(e->key, "Focus") == 0) {
			if (wallpaper_parse_focus(e->value, s->focus)) {
				s->has_focus = true;
			} else {
				warnf(&l, e, "Focus = \"%s\": use \"X%% Y%%\", each 0 to "
					"100, such as \"50%% 30%%\"; skipped", e->value);
			}
		} else if (strcasecmp(e->key, "Colour") == 0 ||
				strcasecmp(e->key, "Color") == 0) {
			if (wallpaper_parse_colour(e->value, &s->colour)) {
				s->has_colour = true;
			} else {
				warnf(&l, e, "%s = \"%s\": use a colour like \"#rrggbb\"; "
					"skipped", e->key, e->value);
			}
		} else if (strcasecmp(e->key, "Interval") == 0) {
			if (!wallpaper_parse_seconds(e->value, 1, 7 * 86400,
					&s->interval)) {
				warnf(&l, e, "Interval = \"%s\": use seconds, at least 1, "
					"such as \"300\", \"30s\", \"5m\" or \"1h\"; skipped",
					e->value);
			}
		} else if (strcasecmp(e->key, "Fade") == 0) {
			if (!wallpaper_parse_seconds(e->value, 0, 10, &s->fade)) {
				warnf(&l, e, "Fade = \"%s\": use seconds from 0 to 10, "
					"such as \"1\" or \"0.5s\"; skipped", e->value);
			}
		} else if (strcasecmp(e->key, "Order") == 0) {
			if (strcasecmp(e->value, "Name") == 0) {
				s->order = WALLPAPER_BY_NAME;
			} else if (strcasecmp(e->value, "Random") == 0 ||
					strcasecmp(e->value, "Shuffle") == 0) {
				s->order = WALLPAPER_RANDOM;
			} else {
				warnf(&l, e, "Order = \"%s\": use Name or Random; skipped",
					e->value);
			}
		} else {
			warnf(&l, e, "unknown setting \"%s\" in %s; use Image, Mode, "
				"Focus, Colour, Interval, Fade or Order", e->key,
				e->section);
		}
	}
}

void wallpaper_config_finish(struct wallpaper_config *wc) {
	for (size_t i = 0; i < wc->len; i++) {
		free(wc->specs[i].monitor);
		free(wc->specs[i].image);
	}
	free(wc->specs);
	*wc = (struct wallpaper_config){0};
}

struct wallpaper_props wallpaper_resolve(const struct wallpaper_config *wc,
		const struct theme *theme, const char *monitor, int ws) {
	struct wallpaper_props p = {
		.image = theme ? theme->wallpaper.image : NULL,
		.mode = theme ? theme->wallpaper.mode : THEME_WALLPAPER_FILL,
		.focus = {0.5, 0.5},
		.colour = theme ? theme->wallpaper.colour :
			(struct theme_colour){0x2b / 255.0, 0x30 / 255.0, 0x36 / 255.0, 1},
		.interval = 300,
		.fade = 1,
		.order = WALLPAPER_BY_NAME,
	};
	if (theme) {
		p.focus[0] = theme->wallpaper.focus[0];
		p.focus[1] = theme->wallpaper.focus[1];
	}
	/* Least specific first, so the more specific overwrite: everywhere,
	 * a workspace, a monitor, a workspace on a monitor. */
	for (int rank = 0; rank < 4; rank++) {
		for (size_t i = 0; wc && i < wc->len; i++) {
			const struct wallpaper_spec *s = &wc->specs[i];
			int r = (s->monitor ? 2 : 0) + (s->workspace >= 0 ? 1 : 0);
			if (r != rank || (s->workspace >= 0 && s->workspace != ws) ||
					(s->monitor && (!monitor ||
					strcasecmp(s->monitor, monitor) != 0))) {
				continue;
			}
			if (s->image) {
				p.image = s->image[0] ? s->image : NULL;
			}
			if (s->mode >= 0) {
				p.mode = s->mode;
			}
			if (s->has_focus) {
				p.focus[0] = s->focus[0];
				p.focus[1] = s->focus[1];
			}
			if (s->has_colour) {
				p.colour = s->colour;
			}
			if (s->interval >= 0) {
				p.interval = s->interval;
			}
			if (s->fade >= 0) {
				p.fade = s->fade;
			}
			if (s->order >= 0) {
				p.order = s->order;
			}
		}
	}
	/* Nothing may show through from under the wallpaper. */
	p.colour.a = 1;
	return p;
}

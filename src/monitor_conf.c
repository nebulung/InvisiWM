// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "monitor_conf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---- Values ----------------------------------------------------------- */

/* Digits only, from 0 to max; *v moves past them. */
static bool take_int(const char **v, int max, int *out) {
	long n = 0;
	const char *c = *v;
	for (; *c >= '0' && *c <= '9'; c++) {
		n = n * 10 + (*c - '0');
		if (n > max) {
			return false;
		}
	}
	if (c == *v) {
		return false;
	}
	*v = c;
	*out = (int)n;
	return true;
}

/* A plain number such as "59.94", all of v. strtod also takes "inf", hex and
 * exponents. */
static bool take_number(const char *v, double lo, double hi, double *out) {
	if (!v[0] || strlen(v) > 16 || strspn(v, "0123456789.") != strlen(v)) {
		return false;
	}
	char *end;
	double d = strtod(v, &end);
	if (*end || !(d >= lo && d <= hi)) {
		return false;
	}
	*out = d;
	return true;
}

bool monitor_parse_mode(const char *v, int *width, int *height,
		int *refresh) {
	int w, h;
	double hz = 0;
	if (!take_int(&v, MONITOR_MAX_SIDE, &w) || (*v != 'x' && *v != 'X')) {
		return false;
	}
	v++;
	if (!take_int(&v, MONITOR_MAX_SIDE, &h) || w < MONITOR_MIN_SIDE ||
			h < MONITOR_MIN_SIDE / 2) {
		return false;
	}
	if (*v == '@') {
		if (!take_number(v + 1, 1, 1000, &hz)) {
			return false;
		}
	} else if (*v) {
		return false;
	}
	*width = w;
	*height = h;
	*refresh = (int)(hz * 1000 + 0.5);
	return true;
}

bool monitor_parse_scale(const char *v, double *scale) {
	return take_number(v, MONITOR_MIN_SCALE, MONITOR_MAX_SCALE, scale);
}

bool monitor_parse_place(const char *v, enum monitor_place *place, int *x,
		int *y, char **other) {
	static const struct {
		const char *word;
		enum monitor_place place;
	} words[] = {
		{"LeftOf", MONITOR_LEFT_OF}, {"RightOf", MONITOR_RIGHT_OF},
		{"Above", MONITOR_ABOVE}, {"Below", MONITOR_BELOW},
	};
	*other = NULL;
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		size_t n = strlen(words[i].word);
		if (strncasecmp(v, words[i].word, n) != 0 || v[n] != ' ') {
			continue;
		}
		v += n;
		v += strspn(v, " ");
		if (!v[0] || strchr(v, ' ')) {
			return false;
		}
		*place = words[i].place;
		*other = strdup(v);
		return true;
	}
	int at[2];
	for (int i = 0; i < 2; i++) {
		bool minus = *v == '-';
		v += minus;
		if (!take_int(&v, 65536, &at[i])) {
			return false;
		}
		at[i] = minus ? -at[i] : at[i];
		if (i == 0) {
			if (*v != ',') {
				return false;
			}
			v++;
			v += strspn(v, " ");
		}
	}
	if (*v) {
		return false;
	}
	*place = MONITOR_AT;
	*x = at[0];
	*y = at[1];
	return true;
}

/* ---- The settings ----------------------------------------------------- */

const struct monitor_spec *monitor_find(const struct monitor_config *mc,
		const char *name) {
	for (size_t i = 0; i < mc->len; i++) {
		if (strcasecmp(mc->specs[i].name, name) == 0) {
			return &mc->specs[i];
		}
	}
	return NULL;
}

static void warn_at(conf_warn_fn warn, void *data,
		const struct conf_entry *e, const char *what) {
	if (warn) {
		char msg[400];
		snprintf(msg, sizeof(msg), "%.60s = \"%.80s\": %s; skipped", e->key,
			e->value, what);
		warn(data, e->file, e->line, msg);
	}
}

void monitor_config_load(struct monitor_config *mc, const struct conf *conf,
		conf_warn_fn warn, void *data) {
	*mc = (struct monitor_config){0};
	for (size_t i = 0; i < conf->len; i++) {
		const struct conf_entry *e = &conf->entries[i];
		if (strncasecmp(e->section, "Monitors", 8) != 0 ||
				(e->section[8] && e->section[8] != '.')) {
			continue;
		}
		const char *name = e->section[8] ? e->section + 9 : "";
		if (!name[0] || strchr(name, '.')) {
			warn_at(warn, data, e, "write it inside a monitor's name, such "
				"as Monitors { eDP-1 { Scale = \"1.5\" } }");
			continue;
		}
		struct monitor_spec *s =
			(struct monitor_spec *)monitor_find(mc, name);
		if (!s) {
			struct monitor_spec *specs = realloc(mc->specs,
				(mc->len + 1) * sizeof(*specs));
			if (!specs) {
				abort();
			}
			mc->specs = specs;
			s = &specs[mc->len++];
			*s = (struct monitor_spec){ .name = strdup(name) };
		}
		if (strcasecmp(e->key, "Mode") == 0) {
			if (strcasecmp(e->value, "Preferred") == 0) {
				s->width = s->height = s->refresh = 0;
			} else if (!monitor_parse_mode(e->value, &s->width, &s->height,
					&s->refresh)) {
				warn_at(warn, data, e, "use Preferred or a size such as "
					"\"1920x1080\" or \"1920x1080@60\"");
			}
		} else if (strcasecmp(e->key, "Scale") == 0) {
			if (!monitor_parse_scale(e->value, &s->scale)) {
				warn_at(warn, data, e, "use a number from 0.5 to 4, such as "
					"\"1.5\"");
			}
		} else if (strcasecmp(e->key, "Position") == 0) {
			char *other = NULL;
			if (strcasecmp(e->value, "Auto") == 0) {
				free(s->other);
				s->other = NULL;
				s->place = MONITOR_AUTO;
			} else if (!monitor_parse_place(e->value, &s->place, &s->x,
					&s->y, &other)) {
				warn_at(warn, data, e, "use Auto, \"X,Y\", or LeftOf, "
					"RightOf, Above or Below and a monitor's name, such as "
					"\"RightOf eDP-1\"");
			} else {
				free(s->other);
				s->other = other;
				s->order = i;
			}
		} else {
			warn_at(warn, data, e, "unknown setting in Monitors; use Mode, "
				"Scale or Position");
		}
	}
}

void monitor_config_finish(struct monitor_config *mc) {
	for (size_t i = 0; i < mc->len; i++) {
		free(mc->specs[i].name);
		free(mc->specs[i].other);
	}
	free(mc->specs);
	*mc = (struct monitor_config){0};
}

/* ---- Placing ---------------------------------------------------------- */

static bool overlap(const struct monitor_box *a,
		const struct monitor_box *b) {
	return a->x < b->x + b->width && b->x < a->x + a->width &&
		a->y < b->y + b->height && b->y < a->y + a->height;
}

/* b in place by at, and further that way while it covers another. */
static void put_by(struct monitor_box *all, size_t n, struct monitor_box *b,
		const struct monitor_box *at, enum monitor_place place) {
	b->x = at->x;
	b->y = at->y;
	for (size_t tries = 0; at && tries <= n; tries++) {
		switch (place) {
		case MONITOR_LEFT_OF:
			b->x = at->x - b->width;
			break;
		case MONITOR_ABOVE:
			b->y = at->y - b->height;
			break;
		case MONITOR_BELOW:
			b->y = at->y + at->height;
			break;
		default:
			b->x = at->x + at->width;
			break;
		}
		at = NULL;
		for (size_t i = 0; i < n && !at; i++) {
			if (all[i].placed && overlap(&all[i], b)) {
				at = &all[i];
			}
		}
	}
	b->placed = true;
}

static void put_right(struct monitor_box *all, size_t n,
		struct monitor_box *b) {
	const struct monitor_box *last = NULL;
	for (size_t i = 0; i < n; i++) {
		if (all[i].placed && (!last ||
				all[i].x + all[i].width > last->x + last->width)) {
			last = &all[i];
		}
	}
	b->x = last ? last->x + last->width : 0;
	b->y = 0;
	b->placed = true;
}

void monitor_arrange(const struct monitor_config *mc, struct monitor_box *b,
		size_t n) {
	for (size_t i = 0; i < n; i++) {
		const struct monitor_spec *s = monitor_find(mc, b[i].name);
		b[i].placed = s && s->place == MONITOR_AT;
		b[i].x = b[i].placed ? s->x : 0;
		b[i].y = b[i].placed ? s->y : 0;
	}
	for (;;) {
		/* Those whose neighbour is in place; then one more on its own, and
		 * its neighbours again. */
		bool again = false;
		struct monitor_box *alone = NULL, *stuck = NULL;
		size_t order = 0;
		for (size_t i = 0; i < n; i++) {
			if (b[i].placed) {
				continue;
			}
			const struct monitor_spec *s = monitor_find(mc, b[i].name);
			struct monitor_box *at = NULL;
			for (size_t j = 0; j < n && s && s->other; j++) {
				if (j != i && strcasecmp(b[j].name, s->other) == 0) {
					at = &b[j];
				}
			}
			if (at && at->placed) {
				put_by(b, n, &b[i], at, s->place);
				again = true;
			} else if (!at) {
				alone = alone ? alone : &b[i];
			} else if (!stuck || s->order < order) {
				stuck = &b[i];
				order = s->order;
			}
		}
		if (again) {
			continue;
		}
		if (!alone && !stuck) {
			break;
		}
		put_right(b, n, alone ? alone : stuck);
	}
	int left = 0, top = 0;
	for (size_t i = 0; i < n; i++) {
		left = b[i].x < left ? b[i].x : left;
		top = b[i].y < top ? b[i].y : top;
	}
	for (size_t i = 0; i < n; i++) {
		b[i].x -= left;
		b[i].y -= top;
	}
}

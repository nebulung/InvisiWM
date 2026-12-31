// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "dropdown_conf.h"

/* ---- Values ----------------------------------------------------------- */

bool dropdown_name_ok(const char *name) {
	size_t n = strspn(name, "abcdefghijklmnopqrstuvwxyz"
		"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
	return n > 0 && n < DROPDOWN_NAME_MAX && !name[n];
}

static bool take_int(const char *v, int max, int *out, const char **end) {
	long n = 0;
	const char *c = v;
	while (*c >= '0' && *c <= '9' && n <= max) {
		n = n * 10 + (*c++ - '0');
	}
	*out = (int)n;
	*end = c;
	return c != v && n <= max;
}

static bool parse_length(const char *v, struct dropdown_length *out) {
	const char *end;
	int n;
	if (!take_int(v, DROPDOWN_MAX_PIXELS, &n, &end)) {
		return false;
	}
	bool percent = *end == '%';
	if (end[percent] || (percent ? n < DROPDOWN_MIN_PERCENT || n > 100 :
			n < DROPDOWN_MIN_PIXELS)) {
		return false;
	}
	*out = (struct dropdown_length){n, percent};
	return true;
}

static bool parse_edge(const char *v, enum dropdown_edge *out) {
	static const char *const names[] = {"Top", "Bottom", "Left", "Right"};
	for (int i = 0; i < 4; i++) {
		if (strcasecmp(v, names[i]) == 0) {
			*out = i;
			return true;
		}
	}
	return false;
}

static bool parse_align(const char *v, enum dropdown_align *out) {
	static const struct { const char *name; enum dropdown_align align; }
	names[] = {{"Left", DROPDOWN_START}, {"Top", DROPDOWN_START},
		{"Centre", DROPDOWN_CENTRE}, {"Center", DROPDOWN_CENTRE},
		{"Right", DROPDOWN_END}, {"Bottom", DROPDOWN_END}};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strcasecmp(v, names[i].name) == 0) {
			*out = names[i].align;
			return true;
		}
	}
	return false;
}

static bool one_line(const char *v) {
	for (; *v; v++) {
		if ((unsigned char)*v < 0x20 || *v == 0x7f) {
			return false;
		}
	}
	return true;
}

enum { KEY_COMMAND, KEY_KEY, KEY_APP_ID, KEY_MONITOR, KEY_WIDTH, KEY_HEIGHT,
	KEY_EDGE, KEY_ALIGN, KEY_GAP, KEYS };
static const struct { const char *name, *takes; } keys[KEYS] = {
	[KEY_COMMAND] = {"Command", "a command, on one line"},
	[KEY_KEY] = {"Key", "a key, such as Mod+M, or \"\" for none"},
	[KEY_APP_ID] = {"AppId", "an app's name, as \"visiwm-ctl windows\" shows"},
	[KEY_MONITOR] = {"Monitor", "Mouse, Active, or a monitor's name or number"},
	[KEY_WIDTH] = {"Width", "10% to 100%, or pixels from 80"},
	[KEY_HEIGHT] = {"Height", "10% to 100%, or pixels from 80"},
	[KEY_EDGE] = {"Edge", "Top, Bottom, Left or Right"},
	[KEY_ALIGN] = {"Align", "Left, Centre or Right (Top or Bottom on a side)"},
	[KEY_GAP] = {"Gap", "pixels, 0 to 1000"},
};

static int find_key(const char *name) {
	for (int k = 0; k < KEYS; k++) {
		if (strcasecmp(keys[k].name, name) == 0) {
			return k;
		}
	}
	return -1;
}

static void put_string(char **to, const char *v) {
	free(*to);
	*to = strdup(v);
}

static bool set_value(struct dropdown_spec *s, int key, const char *v) {
	const char *end;
	int n;
	switch (key) {
	case KEY_COMMAND:
		if (!one_line(v) || !v[strspn(v, " ")]) {
			return false;
		}
		put_string(&s->command, v);
		return true;
	case KEY_KEY:
		if (!one_line(v)) {
			return false;
		}
		put_string(&s->key, v);
		return true;
	case KEY_APP_ID:
		if (!one_line(v)) {
			return false;
		}
		free(s->app_id);
		s->app_id = v[0] ? strdup(v) : NULL;
		return true;
	case KEY_MONITOR:
		if (!one_line(v) || !v[0]) {
			return false;
		}
		put_string(&s->monitor, v);
		return true;
	case KEY_WIDTH:
		return parse_length(v, &s->width);
	case KEY_HEIGHT:
		return parse_length(v, &s->height);
	case KEY_EDGE:
		return parse_edge(v, &s->edge);
	case KEY_ALIGN:
		return parse_align(v, &s->align);
	default:
		if (!take_int(v, DROPDOWN_MAX_GAP, &n, &end) || *end) {
			return false;
		}
		s->gap = n;
		return true;
	}
}

static void spec_finish(struct dropdown_spec *s) {
	free(s->name);
	free(s->command);
	free(s->key);
	free(s->app_id);
	free(s->monitor);
}

bool dropdown_value_ok(const char **key, const char *value) {
	int k = find_key(*key);
	if (k < 0) {
		return false;
	}
	*key = keys[k].name;
	struct dropdown_spec s = {0};
	bool ok = set_value(&s, k, value);
	spec_finish(&s);
	return ok;
}

/* ---- The settings ----------------------------------------------------- */

const struct dropdown_spec *dropdown_find(const struct dropdown_config *dc,
		const char *name) {
	for (size_t i = 0; i < dc->len; i++) {
		if (strcasecmp(dc->specs[i].name, name) == 0) {
			return &dc->specs[i];
		}
	}
	return NULL;
}

static struct dropdown_spec *spec_for(struct dropdown_config *dc,
		const char *name) {
	struct dropdown_spec *s = (struct dropdown_spec *)dropdown_find(dc, name);
	if (s || dc->len == DROPDOWN_MAX) {
		return s;
	}
	struct dropdown_spec *grown = realloc(dc->specs,
		(dc->len + 1) * sizeof(*grown));
	if (!grown) {
		return NULL;
	}
	dc->specs = grown;
	s = &grown[dc->len++];
	*s = (struct dropdown_spec){ .name = strdup(name),
		.align = DROPDOWN_CENTRE };
	return s;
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

void dropdown_config_load(struct dropdown_config *dc, const struct conf *conf,
		conf_warn_fn warn, void *data) {
	*dc = (struct dropdown_config){0};
	struct dropdown_spec *t = spec_for(dc, DROPDOWN_TERMINAL);
	if (t) {
		t->key = strdup(DROPDOWN_TERMINAL_KEY);
		t->settled = true;
	}
	for (size_t i = 0; i < conf->len; i++) {
		const struct conf_entry *e = &conf->entries[i];
		if (strncasecmp(e->section, "DropDowns", 9) != 0 ||
				(e->section[9] && e->section[9] != '.')) {
			continue;
		}
		const char *name = e->section[9] ? e->section + 10 : "";
		if (!dropdown_name_ok(name)) {
			warn_at(warn, data, e, "put it in a section by a name of letters, "
				"digits, - and _, such as DropDowns { music { ... } }");
			continue;
		}
		int k = find_key(e->key);
		if (k < 0) {
			warn_at(warn, data, e, "a drop-down app has Command, Key, AppId, "
				"Monitor, Width, Height, Edge, Align and Gap");
			continue;
		}
		struct dropdown_spec *s = spec_for(dc, name);
		if (!s) {
			warn_at(warn, data, e, "too many drop-down apps");
			continue;
		}
		if (!set_value(s, k, e->value)) {
			char what[160];
			snprintf(what, sizeof(what), "it takes %s", keys[k].takes);
			warn_at(warn, data, e, what);
		}
		size_t n = e->file ? strlen(e->file) : 0;
		s->settled = s->settled || n < 13 ||
			strcmp(e->file + n - 13, "/choices.conf") != 0;
		if (k == KEY_KEY) {
			s->key_file = e->file;
			s->key_line = e->line;
		}
	}
}

void dropdown_config_finish(struct dropdown_config *dc) {
	for (size_t i = 0; i < dc->len; i++) {
		spec_finish(&dc->specs[i]);
	}
	free(dc->specs);
	*dc = (struct dropdown_config){0};
}

/* ---- Where it goes ---------------------------------------------------- */

static int length_in(struct dropdown_length l, int percent, int room) {
	int n = l.value && !l.percent ? l.value :
		(int)lround(room * (l.value ? l.value : percent) / 100.0);
	return n > room ? room : n < 1 ? 1 : n;
}

void dropdown_size(const struct dropdown_spec *s, struct dropdown_box area,
		int *width, int *height) {
	bool side = s->edge == DROPDOWN_LEFT || s->edge == DROPDOWN_RIGHT;
	int w = area.width - (side ? s->gap : 0);
	int h = area.height - (side ? 0 : s->gap);
	/* A percentage is of all the room; the gap only takes what is over. */
	*width = length_in(s->width, side ? 35 : 70, area.width);
	*height = length_in(s->height, side ? 80 : 45, area.height);
	*width = *width > w ? (w < 1 ? 1 : w) : *width;
	*height = *height > h ? (h < 1 ? 1 : h) : *height;
}

void dropdown_place(const struct dropdown_spec *s, struct dropdown_box area,
		int width, int height, double out, int *x, int *y) {
	bool side = s->edge == DROPDOWN_LEFT || s->edge == DROPDOWN_RIGHT;
	int spare = side ? area.height - height : area.width - width;
	int along = s->align == DROPDOWN_START ? 0 :
		s->align == DROPDOWN_END ? spare : spare / 2;
	int slid = (int)lround(out * ((side ? width : height) + s->gap));
	int in = s->gap - slid;
	*x = area.x + (!side ? along : s->edge == DROPDOWN_LEFT ? in :
		area.width - width - in);
	*y = area.y + (side ? along : s->edge == DROPDOWN_TOP ? in :
		area.height - height - in);
}

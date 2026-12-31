// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "menu.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *const builtin[] = {"Window", "Windows", "Iconified",
	"Themes", "Wallpapers", "Settings", "Monitors",
	"DropDowns"};

bool menu_is_builtin(const char *name) {
	for (size_t i = 0; i < sizeof(builtin) / sizeof(builtin[0]); i++) {
		if (strcasecmp(name, builtin[i]) == 0) {
			return true;
		}
	}
	return false;
}

struct loader {
	conf_warn_fn warn;
	void *data;
	bool pipe;        /* reading a pipe menu's output */
};

static void warnf(struct loader *ld, const struct conf_entry *e,
		const char *fmt, ...) {
	if (!ld->warn) {
		return;
	}
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	ld->warn(ld->data, e ? e->file : "menu", e ? e->line : 0, msg);
}

static void item_finish(struct menu_item *item) {
	free(item->label);
	action_list_finish(&item->actions);
	free(item->menu);
	free(item->command);
	free(item->icon);
}

void menu_finish(struct menu *menu) {
	for (size_t i = 0; i < menu->len; i++) {
		item_finish(&menu->items[i]);
	}
	free(menu->items);
	free(menu->name);
	free(menu->title);
	*menu = (struct menu){0};
}

void menu_set_finish(struct menu_set *set) {
	for (size_t i = 0; i < set->len; i++) {
		menu_finish(&set->menus[i]);
	}
	free(set->menus);
	*set = (struct menu_set){0};
}

const struct menu *menu_find(const struct menu_set *set, const char *name) {
	for (size_t i = 0; i < set->len; i++) {
		if (strcasecmp(set->menus[i].name, name) == 0) {
			return &set->menus[i];
		}
	}
	return NULL;
}

char *menu_label(const char *text, int *mnemonic) {
	size_t n = strlen(text);
	if (n > MENU_MAX_LABEL) {
		n = MENU_MAX_LABEL;
	}
	char *out = malloc(n + 1);
	if (!out) {
		return NULL;
	}
	size_t o = 0;
	*mnemonic = -1;
	for (size_t i = 0; i < n; i++) {
		if (text[i] == '_' && i + 1 < n) {
			i++;
			if (text[i] != '_' && *mnemonic < 0 &&
					(unsigned char)text[i] > ' ') {
				*mnemonic = (int)o;
			}
		}
		out[o++] = text[i];
	}
	out[o] = '\0';
	return out;
}

static const struct {
	const char *key;
	enum menu_item_kind kind;
} starts[] = {
	{"Entry", MENU_ENTRY},
	{"Separator", MENU_SEPARATOR},
	{"Submenu", MENU_SUBMENU},
	{"Pipe", MENU_PIPE},
};

/* Whether the last item is complete; if not, warn and drop it. */
static void close_item(struct loader *ld, struct menu *m,
		const struct conf_entry *start) {
	if (m->len == 0 || !start) {
		return;
	}
	struct menu_item *it = &m->items[m->len - 1];
	const char *missing = NULL;
	if (it->kind == MENU_ENTRY && it->actions.len == 0) {
		missing = "Actions";
	} else if (it->kind == MENU_SUBMENU && !it->menu) {
		missing = "Menu";
	} else if (it->kind == MENU_PIPE && !it->command) {
		missing = "Command";
	}
	if (missing) {
		warnf(ld, start, "%s \"%s\" has no %s; skipped", start->key,
			start->value, missing);
		item_finish(it);
		m->len--;
	}
}

static char *dup_or_warn(struct loader *ld, const struct conf_entry *e,
		char **slot) {
	if (*slot) {
		warnf(ld, e, "%s given twice for one item; the last is used",
			e->key);
		free(*slot);
	}
	*slot = strdup(e->value);
	return *slot;
}

/* Add the entries of one block (or, with block 0, every entry whose
 * section is section) to m as items. */
/* Icon's file as a full path: ~/ is the home folder, and any other path
 * that doesn't start with / is in the folder of the file that names it. A
 * pipe menu has no folder, so its icons need a full path. NULL, with a
 * warning, if it has none. */
static char *icon_path(struct loader *ld, const struct conf_entry *e) {
	const char *v = e->value;
	char path[4096];
	int n;
	if (v[0] == '/') {
		n = snprintf(path, sizeof(path), "%s", v);
	} else if (strncmp(v, "~/", 2) == 0) {
		const char *home = getenv("HOME");
		if (!home || !home[0]) {
			warnf(ld, e, "Icon \"%s\": HOME isn't set; skipped", v);
			return NULL;
		}
		n = snprintf(path, sizeof(path), "%s/%s", home, v + 2);
	} else if (ld->pipe) {
		warnf(ld, e, "Icon \"%s\": a pipe menu's icons need a full path; "
			"skipped", v);
		return NULL;
	} else {
		const char *slash = strrchr(e->file, '/');
		int dir = slash ? (int)(slash - e->file) : 1;
		n = snprintf(path, sizeof(path), "%.*s/%s", dir,
			slash ? e->file : ".", v);
	}
	if (!v[0] || n < 0 || (size_t)n >= sizeof(path)) {
		warnf(ld, e, "Icon \"%.64s\": not a usable path; skipped", v);
		return NULL;
	}
	return strdup(path);
}

static void read_items(struct loader *ld, struct menu *m,
		const struct conf *conf, const char *section, unsigned block) {
	const struct conf_entry *start = NULL;
	bool full = false;
	for (size_t i = 0; i < conf->len; i++) {
		const struct conf_entry *e = &conf->entries[i];
		if (block ? e->block != block : strcasecmp(e->section, section)) {
			continue;
		}
		if (strcasecmp(e->key, "Title") == 0) {
			free(m->title);
			int unused;
			m->title = menu_label(e->value, &unused);
			continue;
		}
		size_t k;
		for (k = 0; k < sizeof(starts) / sizeof(starts[0]); k++) {
			if (strcasecmp(e->key, starts[k].key) == 0) {
				break;
			}
		}
		if (k < sizeof(starts) / sizeof(starts[0])) {
			close_item(ld, m, start);
			start = NULL;
			if (m->len >= MENU_MAX_ITEMS) {
				if (!full) {
					warnf(ld, e, "menu \"%s\" has more than %d items; the "
						"rest are skipped", m->name, MENU_MAX_ITEMS);
				}
				full = true;
				continue;
			}
			struct menu_item *grown = realloc(m->items,
				(m->len + 1) * sizeof(*grown));
			if (!grown) {
				continue;
			}
			m->items = grown;
			struct menu_item *it = &m->items[m->len];
			*it = (struct menu_item){.kind = starts[k].kind};
			it->label = menu_label(e->value, &it->mnemonic);
			if (!it->label) {
				continue;
			}
			m->len++;
			start = e;
			continue;
		}
		if (!start) {
			if (!full) {
				warnf(ld, e, "%s comes before any Entry, Separator, Submenu "
					"or Pipe; skipped", e->key);
			}
			continue;
		}
		struct menu_item *it = &m->items[m->len - 1];
		if (strcasecmp(e->key, "Actions") == 0 && it->kind == MENU_ENTRY) {
			action_list_finish(&it->actions);
			char err[256];
			if (!action_list_parse(&it->actions, e->value, ACTION_IN_MENU,
					err, sizeof(err))) {
				warnf(ld, e, "Actions \"%s\": %s", e->value, err);
			}
		} else if (strcasecmp(e->key, "Menu") == 0 &&
				it->kind == MENU_SUBMENU) {
			dup_or_warn(ld, e, &it->menu);
		} else if (strcasecmp(e->key, "Command") == 0 &&
				it->kind == MENU_PIPE) {
			dup_or_warn(ld, e, &it->command);
		} else if (strcasecmp(e->key, "Mark") == 0 &&
				it->kind != MENU_SEPARATOR) {
			it->mark = strcasecmp(e->value, "yes") == 0 ||
				strcasecmp(e->value, "true") == 0;
		} else if (strcasecmp(e->key, "Icon") == 0 &&
				it->kind != MENU_SEPARATOR) {
			free(it->icon);
			it->icon = icon_path(ld, e);
		} else {
			warnf(ld, e, "%s doesn't belong to %s \"%s\"; skipped", e->key,
				start->key, start->value);
		}
	}
	close_item(ld, m, start);
}

void menu_set_load(struct menu_set *out, const struct conf *conf,
		conf_warn_fn warn, void *data) {
	struct loader ld = {warn, data, false};
	*out = (struct menu_set){0};
	/* Each menu is read from the last block that names it, so a later file
	 * replaces it whole. */
	for (size_t i = 0; i < conf->len; i++) {
		const struct conf_entry *e = &conf->entries[i];
		if (strchr(e->section, '.')) {
			const char *dot = strchr(e->section, '.');
			warnf(&ld, e, "a menu can't hold a section (\"%s\"); skipped",
				dot + 1);
			continue;
		}
		if (menu_find(out, e->section)) {
			continue;
		}
		if (menu_is_builtin(e->section)) {
			bool first = true;
			for (size_t j = 0; j < i; j++) {
				if (strcasecmp(conf->entries[j].section, e->section) == 0) {
					first = false;
					break;
				}
			}
			if (first) {
				warnf(&ld, e, "%s is a built-in menu and can't be "
					"defined; skipped", e->section);
			}
			continue;
		}
		if (out->len >= MENU_MAX_MENUS) {
			warnf(&ld, e, "more than %d menus; \"%s\" skipped",
				MENU_MAX_MENUS, e->section);
			continue;
		}
		unsigned last = 0;
		for (size_t j = i; j < conf->len; j++) {
			if (strcasecmp(conf->entries[j].section, e->section) == 0 &&
					conf->entries[j].block > last) {
				last = conf->entries[j].block;
			}
		}
		struct menu *grown = realloc(out->menus,
			(out->len + 1) * sizeof(*grown));
		if (!grown) {
			continue;
		}
		out->menus = grown;
		struct menu *m = &out->menus[out->len++];
		*m = (struct menu){.name = strdup(e->section)};
		read_items(&ld, m, conf, e->section, last);
	}
	/* A Submenu naming a menu that isn't there is dropped. */
	for (size_t i = 0; i < out->len; i++) {
		struct menu *m = &out->menus[i];
		for (size_t j = 0; j < m->len;) {
			struct menu_item *it = &m->items[j];
			if (it->kind == MENU_SUBMENU && !menu_is_builtin(it->menu) &&
					!menu_find(out, it->menu)) {
				warnf(&ld, NULL, "menu \"%s\": Submenu \"%s\" opens \"%s\", "
					"which isn't defined; skipped", m->name, it->label,
					it->menu);
				item_finish(it);
				memmove(it, it + 1, (m->len - j - 1) * sizeof(*it));
				m->len--;
				continue;
			}
			j++;
		}
	}
}

bool menu_parse_pipe(struct menu *out, const char *text, size_t len,
		const char *name, conf_warn_fn warn, void *data) {
	struct loader ld = {warn, data, true};
	*out = (struct menu){.name = strdup(name)};
	if (len > MENU_MAX_PIPE_OUTPUT) {
		warnf(&ld, NULL, "pipe menu \"%s\" printed more than %d bytes; "
			"refused", name, MENU_MAX_PIPE_OUTPUT);
		return false;
	}
	if (memchr(text, '\0', len)) {
		warnf(&ld, NULL, "pipe menu \"%s\" printed a NUL byte; refused",
			name);
		return false;
	}
	/* Its items need a section: wrap them in one that a printed } can
	 * close early but never rename. */
	static const char head[] = "\"@pipe\" {\n", tail[] = "\n}\n";
	char *wrapped = malloc(sizeof(head) + len + sizeof(tail));
	if (!wrapped) {
		return false;
	}
	memcpy(wrapped, head, sizeof(head) - 1);
	memcpy(wrapped + sizeof(head) - 1, text, len);
	memcpy(wrapped + sizeof(head) - 1 + len, tail, sizeof(tail));
	struct conf conf;
	conf_init(&conf);
	conf.untrusted = true;
	conf_add_string(&conf, wrapped, name, warn, data);
	free(wrapped);
	read_items(&ld, out, &conf, "@pipe", 0);
	for (size_t i = 0; i < conf.len; i++) {
		if (strcasecmp(conf.entries[i].section, "@pipe") != 0) {
			warnf(&ld, &conf.entries[i], "%s is outside the menu; skipped",
				conf.entries[i].key);
		}
	}
	conf_finish(&conf);
	return true;
}
